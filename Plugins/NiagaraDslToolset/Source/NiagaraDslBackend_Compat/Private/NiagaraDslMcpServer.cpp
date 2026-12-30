#include "NiagaraDslMcpServer.h"

#include "NiagaraDslCompat.h"
#include "NiagaraDslNiagaraBridge.h"
#include "NiagaraDslSettings.h"
#include "NiagaraDslToolset.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/PlatformProcess.h"
#include "HttpPath.h"
#include "HttpRequestHandler.h"
#include "HttpResultCallback.h"
#include "HttpServerModule.h"
#include "HttpServerRequest.h"
#include "HttpServerResponse.h"
#include "IHttpRouter.h"
#include "JsonObjectConverter.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/EngineVersion.h"
#include "Misc/Guid.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Templates/IsConstructible.h"
#include "UObject/Class.h"
#include "UObject/Field.h"
#include "UObject/TextProperty.h"
#include "UObject/UnrealType.h"

namespace UE::GraphDsl::NiagaraDsl
{
	namespace
	{
		constexpr const TCHAR* ToolsetFullName = TEXT("NiagaraDslToolset.NiagaraDslToolset");
		constexpr const TCHAR* ToolsetDescription =
			TEXT("Graph DSL toolset for Unreal Engine UNiagaraSystem, standalone UNiagaraEmitter, and standalone UNiagaraScript assets. "
			     "Provides canonical text Read, transactional Write/Edit, Schema inspection, Diff, zero-template asset creation, "
			     "synchronous Compile, persistent comments, and Git-ready .ndsl disk sync.");

		template <typename Fn>
		FHttpRequestHandler MakeCrossVersionHttpHandler(Fn&& Func)
		{
			if constexpr (TIsConstructible<FHttpRequestHandler, Fn>::Value)
			{
				return FHttpRequestHandler(Forward<Fn>(Func));
			}
			else
			{
				return FHttpRequestHandler::CreateLambda(Forward<Fn>(Func));
			}
		}

		FString SerializeJsonCondensed(const TSharedRef<FJsonObject>& Obj)
		{
			FString Output;
			TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
				TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Output);
			FJsonSerializer::Serialize(Obj, Writer);
			return Output;
		}

		FString GetFirstHeaderValue(const FHttpServerRequest& Req, const TCHAR* HeaderName)
		{
			if (const TArray<FString>* Values = Req.Headers.Find(HeaderName))
			{
				if (!Values->IsEmpty())
				{
					return (*Values)[0];
				}
			}
			const FString Lower = FString(HeaderName).ToLower();
			if (const TArray<FString>* Values = Req.Headers.Find(Lower))
			{
				if (!Values->IsEmpty())
				{
					return (*Values)[0];
				}
			}
			return FString();
		}

		bool IsAllowedOrigin(const FString& Origin)
		{
			if (Origin.IsEmpty())
			{
				return true;
			}
			const FString Lower = Origin.ToLower();
			return Lower.StartsWith(TEXT("http://localhost"))
				|| Lower.StartsWith(TEXT("https://localhost"))
				|| Lower.StartsWith(TEXT("http://127.0.0.1"))
				|| Lower.StartsWith(TEXT("https://127.0.0.1"))
				|| Lower.StartsWith(TEXT("http://[::1]"))
				|| Lower.StartsWith(TEXT("https://[::1]"));
		}

		void ApplyCorsHeaders(FHttpServerResponse& Resp, const FString& Origin)
		{
			if (!Origin.IsEmpty() && IsAllowedOrigin(Origin))
			{
				Resp.Headers.Add(TEXT("Access-Control-Allow-Origin"), { Origin });
				Resp.Headers.Add(TEXT("Access-Control-Expose-Headers"), { TEXT("Mcp-Session-Id") });
				Resp.Headers.Add(TEXT("Vary"), { TEXT("Origin") });
			}
		}

		TUniquePtr<FHttpServerResponse> MakeEmptyResponse(EHttpServerResponseCodes Code, const FString& Origin)
		{
			TUniquePtr<FHttpServerResponse> Resp = MakeUnique<FHttpServerResponse>();
			Resp->HttpVersion = HttpVersion::EHttpServerHttpVersion::HTTP_VERSION_1_1;
			Resp->Code = Code;
			ApplyCorsHeaders(*Resp, Origin);
			return Resp;
		}

		TUniquePtr<FHttpServerResponse> MakeJsonResponse(
			const TSharedRef<FJsonObject>& BodyObj,
			EHttpServerResponseCodes Code,
			const FString& Origin,
			const FString& SessionId = FString())
		{
			const FString JsonText = SerializeJsonCondensed(BodyObj);
			TUniquePtr<FHttpServerResponse> Resp = FHttpServerResponse::Create(JsonText, TEXT("application/json"));
			Resp->HttpVersion = HttpVersion::EHttpServerHttpVersion::HTTP_VERSION_1_1;
			Resp->Code = Code;
			if (!SessionId.IsEmpty())
			{
				Resp->Headers.Add(TEXT("Mcp-Session-Id"), { SessionId });
			}
			ApplyCorsHeaders(*Resp, Origin);
			return Resp;
		}

		TSharedRef<FJsonObject> MakeJsonRpcError(const TSharedPtr<FJsonValue>& IdVal, int32 Code, const FString& Message)
		{
			TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
			Root->SetStringField(TEXT("jsonrpc"), TEXT("2.0"));
			Root->SetField(TEXT("id"), IdVal.IsValid() ? IdVal : MakeShared<FJsonValueNull>());
			TSharedRef<FJsonObject> ErrObj = MakeShared<FJsonObject>();
			ErrObj->SetNumberField(TEXT("code"), Code);
			ErrObj->SetStringField(TEXT("message"), Message);
			Root->SetObjectField(TEXT("error"), ErrObj);
			return Root;
		}

		TSharedRef<FJsonObject> MakeJsonRpcResult(const TSharedPtr<FJsonValue>& IdVal, const TSharedRef<FJsonObject>& ResultObj)
		{
			TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
			Root->SetStringField(TEXT("jsonrpc"), TEXT("2.0"));
			Root->SetField(TEXT("id"), IdVal.IsValid() ? IdVal : MakeShared<FJsonValueNull>());
			Root->SetObjectField(TEXT("result"), ResultObj);
			return Root;
		}

		FString StandardizePropName(const FProperty* Prop)
		{
			return FJsonObjectConverter::StandardizeCase(Prop->GetAuthoredName());
		}

		TSharedRef<FJsonObject> BuildPropertyJsonSchema(const FProperty* Prop)
		{
			TSharedRef<FJsonObject> Schema = MakeShared<FJsonObject>();
			if (!Prop)
			{
				Schema->SetStringField(TEXT("type"), TEXT("string"));
				return Schema;
			}

#if WITH_EDITOR
			const FString ToolTip = Prop->GetToolTipText().ToString();
			if (!ToolTip.IsEmpty())
			{
				Schema->SetStringField(TEXT("description"), ToolTip);
			}
#endif

			if (CastField<FBoolProperty>(Prop))
			{
				Schema->SetStringField(TEXT("type"), TEXT("boolean"));
			}
			else if (const FNumericProperty* NumProp = CastField<FNumericProperty>(Prop))
			{
				Schema->SetStringField(TEXT("type"), NumProp->IsFloatingPoint() ? TEXT("number") : TEXT("integer"));
			}
			else if (CastField<FStrProperty>(Prop) || CastField<FNameProperty>(Prop) || CastField<FTextProperty>(Prop))
			{
				Schema->SetStringField(TEXT("type"), TEXT("string"));
			}
			else if (const FArrayProperty* ArrProp = CastField<FArrayProperty>(Prop))
			{
				Schema->SetStringField(TEXT("type"), TEXT("array"));
				Schema->SetObjectField(TEXT("items"), BuildPropertyJsonSchema(ArrProp->Inner));
			}
			else if (const FStructProperty* StructProp = CastField<FStructProperty>(Prop))
			{
				Schema->SetStringField(TEXT("type"), TEXT("object"));
				TSharedRef<FJsonObject> PropsObj = MakeShared<FJsonObject>();
				if (StructProp->Struct)
				{
					for (TFieldIterator<FProperty> It(StructProp->Struct); It; ++It)
					{
						const FProperty* Field = *It;
						if (Field && !Field->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated))
						{
							PropsObj->SetObjectField(StandardizePropName(Field), BuildPropertyJsonSchema(Field));
						}
					}
				}
				Schema->SetObjectField(TEXT("properties"), PropsObj);
				Schema->SetBoolField(TEXT("additionalProperties"), false);
			}
			else
			{
				Schema->SetStringField(TEXT("type"), TEXT("string"));
			}
			return Schema;
		}

		FString GetFunctionAccessMode(const UFunction* Func)
		{
#if WITH_EDITOR
			if (Func && Func->HasMetaData(TEXT("AIAccessMode")))
			{
				const FString Mode = Func->GetMetaData(TEXT("AIAccessMode"));
				if (!Mode.IsEmpty())
				{
					return Mode;
				}
			}
#endif
			return TEXT("Execute");
		}

		TArray<UFunction*> CollectCallableFunctions()
		{
			TArray<UFunction*> Result;
			UClass* Cls = UNiagaraDslToolset::StaticClass();
			for (TFieldIterator<UFunction> It(Cls, EFieldIteratorFlags::ExcludeSuper); It; ++It)
			{
				UFunction* Func = *It;
#if WITH_EDITOR
				if (Func && Func->HasMetaData(TEXT("AICallable")))
				{
					Result.Add(Func);
				}
#endif
			}
			Result.Sort([](const UFunction& A, const UFunction& B) { return A.GetName() < B.GetName(); });
			return Result;
		}

		TSharedRef<FJsonObject> BuildFunctionInputSchema(const UFunction* Func)
		{
			TSharedRef<FJsonObject> Schema = MakeShared<FJsonObject>();
			Schema->SetStringField(TEXT("type"), TEXT("object"));
			TSharedRef<FJsonObject> PropsObj = MakeShared<FJsonObject>();
			TArray<TSharedPtr<FJsonValue>> RequiredArr;

			TSet<FString> AutoCreateRefTerms;
#if WITH_EDITOR
			if (Func->HasMetaData(TEXT("AutoCreateRefTerm")))
			{
				TArray<FString> Parts;
				Func->GetMetaData(TEXT("AutoCreateRefTerm")).ParseIntoArray(Parts, TEXT(","), true);
				for (FString& P : Parts)
				{
					AutoCreateRefTerms.Add(P.TrimStartAndEnd());
				}
			}
#endif

			for (TFieldIterator<FProperty> It(Func); It; ++It)
			{
				const FProperty* Prop = *It;
				if (!Prop || !Prop->HasAnyPropertyFlags(CPF_Parm) || Prop->HasAnyPropertyFlags(CPF_ReturnParm))
				{
					continue;
				}
				const FString JsonKey = StandardizePropName(Prop);
				PropsObj->SetObjectField(JsonKey, BuildPropertyJsonSchema(Prop));

				bool bHasDefault = AutoCreateRefTerms.Contains(Prop->GetName());
#if WITH_EDITOR
				const FString DefaultMetaKey = TEXT("CPP_Default_") + Prop->GetName();
				bHasDefault = bHasDefault || Func->HasMetaData(*DefaultMetaKey);
#endif
				if (!bHasDefault)
				{
					RequiredArr.Add(MakeShared<FJsonValueString>(JsonKey));
				}
			}

			Schema->SetObjectField(TEXT("properties"), PropsObj);
			if (!RequiredArr.IsEmpty())
			{
				Schema->SetArrayField(TEXT("required"), RequiredArr);
			}
			Schema->SetBoolField(TEXT("additionalProperties"), false);
			return Schema;
		}

		TSharedRef<FJsonObject> BuildFunctionOutputSchema(const UFunction* Func)
		{
			TSharedRef<FJsonObject> Schema = MakeShared<FJsonObject>();
			Schema->SetStringField(TEXT("type"), TEXT("object"));
			TSharedRef<FJsonObject> PropsObj = MakeShared<FJsonObject>();
			if (const FProperty* RetProp = Func ? Func->GetReturnProperty() : nullptr)
			{
				PropsObj->SetObjectField(TEXT("returnValue"), BuildPropertyJsonSchema(RetProp));
			}
			Schema->SetObjectField(TEXT("properties"), PropsObj);
			return Schema;
		}

		TSharedRef<FJsonObject> BuildToolDescription(const UFunction* Func, bool bIncludeSchemas)
		{
			TSharedRef<FJsonObject> ToolObj = MakeShared<FJsonObject>();
			ToolObj->SetStringField(TEXT("name"), FString::Printf(TEXT("%s.%s"), ToolsetFullName, *Func->GetName()));
#if WITH_EDITOR
			ToolObj->SetStringField(TEXT("description"), Func->GetToolTipText().ToString());
#else
			ToolObj->SetStringField(TEXT("description"), Func->GetName());
#endif
			const FString AccessMode = GetFunctionAccessMode(Func);
			TSharedRef<FJsonObject> Ann = MakeShared<FJsonObject>();
			Ann->SetStringField(TEXT("accessMode"), AccessMode);
			Ann->SetBoolField(TEXT("readOnlyHint"), AccessMode.Equals(TEXT("Read"), ESearchCase::IgnoreCase));
			ToolObj->SetObjectField(TEXT("annotations"), Ann);

			if (bIncludeSchemas)
			{
				ToolObj->SetObjectField(TEXT("inputSchema"), BuildFunctionInputSchema(Func));
				ToolObj->SetObjectField(TEXT("outputSchema"), BuildFunctionOutputSchema(Func));
			}
			return ToolObj;
		}

		TSharedRef<FJsonObject> MakeToolTextResult(const FString& Text, bool bIsError = false, const TSharedPtr<FJsonObject>& StructuredContent = nullptr)
		{
			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			TArray<TSharedPtr<FJsonValue>> Content;
			TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
			Item->SetStringField(TEXT("type"), TEXT("text"));
			Item->SetStringField(TEXT("text"), Text);
			Content.Add(MakeShared<FJsonValueObject>(Item));
			Res->SetArrayField(TEXT("content"), Content);
			if (bIsError)
			{
				Res->SetBoolField(TEXT("isError"), true);
			}
			if (StructuredContent.IsValid())
			{
				Res->SetObjectField(TEXT("structuredContent"), StructuredContent);
			}
			return Res;
		}

		TSharedRef<FJsonObject> InvokeReflectedTool(const FString& RawToolName, const TSharedPtr<FJsonObject>& ArgsObj)
		{
			FString ShortName = RawToolName;
			const FString FullPrefix = FString(ToolsetFullName) + TEXT(".");
			if (ShortName.StartsWith(FullPrefix, ESearchCase::IgnoreCase))
			{
				ShortName = ShortName.Mid(FullPrefix.Len());
			}
			else
			{
				int32 LastDot = INDEX_NONE;
				if (ShortName.FindLastChar(TEXT('.'), LastDot))
				{
					ShortName = ShortName.Mid(LastDot + 1);
				}
			}

			UFunction* Func = nullptr;
			for (UFunction* Candidate : CollectCallableFunctions())
			{
				if (Candidate->GetName().Equals(ShortName, ESearchCase::IgnoreCase))
				{
					Func = Candidate;
					break;
				}
			}
			if (!Func)
			{
				return MakeToolTextResult(FString::Printf(TEXT("Unknown tool '%s' in toolset '%s'."), *RawToolName, ToolsetFullName), true);
			}

			// Validate unknown keys (matching UE 5.9 additionalProperties: false).
			TMap<FString, FProperty*> ParamByJsonKey;
			for (TFieldIterator<FProperty> It(Func); It; ++It)
			{
				FProperty* Prop = *It;
				if (Prop && Prop->HasAnyPropertyFlags(CPF_Parm) && !Prop->HasAnyPropertyFlags(CPF_ReturnParm))
				{
					ParamByJsonKey.Add(StandardizePropName(Prop), Prop);
				}
			}
			if (ArgsObj.IsValid())
			{
				for (const auto& KV : ArgsObj->Values)
				{
					const FString KeyStr(KV.Key);
					if (!ParamByJsonKey.Contains(KeyStr))
					{
						return MakeToolTextResult(
							FString::Printf(TEXT("Unknown argument '%s' for tool '%s'. Check describe_tools for exact camelCase argument names."), *KeyStr, *Func->GetName()),
							true);
					}
				}
			}

			// Allocate and initialize parameter buffer.
			const int32 ParmsSize = FMath::Max<int32>(1, Func->ParmsSize);
			uint8* ParmsBuf = static_cast<uint8*>(FMemory::Malloc(ParmsSize, FMath::Max<int32>(16, Func->GetMinAlignment())));
			FMemory::Memzero(ParmsBuf, ParmsSize);

			for (TFieldIterator<FProperty> It(Func); It; ++It)
			{
				FProperty* Prop = *It;
				if (Prop && Prop->HasAnyPropertyFlags(CPF_Parm))
				{
					Prop->InitializeValue_InContainer(ParmsBuf);
				}
			}

			auto CleanupParms = [&]()
			{
				for (TFieldIterator<FProperty> It(Func); It; ++It)
				{
					FProperty* Prop = *It;
					if (Prop && Prop->HasAnyPropertyFlags(CPF_Parm))
					{
						Prop->DestroyValue_InContainer(ParmsBuf);
					}
				}
				FMemory::Free(ParmsBuf);
			};

			// Populate defaults from UFunction metadata, then apply caller JSON arguments.
			for (TFieldIterator<FProperty> It(Func); It; ++It)
			{
				FProperty* Prop = *It;
				if (!Prop || !Prop->HasAnyPropertyFlags(CPF_Parm) || Prop->HasAnyPropertyFlags(CPF_ReturnParm))
				{
					continue;
				}
				const FString JsonKey = StandardizePropName(Prop);
				const TSharedPtr<FJsonValue> Provided = ArgsObj.IsValid() ? ArgsObj->TryGetField(JsonKey) : nullptr;
				if (Provided.IsValid())
				{
					void* ValPtr = Prop->ContainerPtrToValuePtr<void>(ParmsBuf);
					if (!FJsonObjectConverter::JsonValueToUProperty(Provided, Prop, ValPtr, 0, 0))
					{
						const FString Err = FString::Printf(TEXT("Invalid value for argument '%s' on tool '%s'."), *JsonKey, *Func->GetName());
						CleanupParms();
						return MakeToolTextResult(Err, true);
					}
				}
				else
				{
#if WITH_EDITOR
					const FString DefaultMetaKey = TEXT("CPP_Default_") + Prop->GetName();
					if (Func->HasMetaData(*DefaultMetaKey))
					{
						const FString DefaultStr = Func->GetMetaData(*DefaultMetaKey);
						if (!DefaultStr.IsEmpty())
						{
							Prop->ImportText_InContainer(*DefaultStr, ParmsBuf, nullptr, PPF_None);
						}
					}
					else
					{
						const FString Err = FString::Printf(TEXT("Missing required argument '%s' for tool '%s'."), *JsonKey, *Func->GetName());
						CleanupParms();
						return MakeToolTextResult(Err, true);
					}
#endif
				}
			}

			// Execute on CDO with thread-local script error capture.
			Compat::FScopedScriptErrorCapture ErrorCapture;
			UObject* CDO = UNiagaraDslToolset::StaticClass()->GetDefaultObject();
			CDO->ProcessEvent(Func, ParmsBuf);

			if (ErrorCapture.HasError())
			{
				const FString ErrMsg = ErrorCapture.CapturedError;
				CleanupParms();
				return MakeToolTextResult(ErrMsg, true);
			}

			// Wrap return value into {"returnValue": ...} matching UE 5.9 ObjectFunctionToolCall.
			TSharedRef<FJsonObject> ReturnWrapper = MakeShared<FJsonObject>();
			if (FProperty* RetProp = Func->GetReturnProperty())
			{
				const void* RetPtr = RetProp->ContainerPtrToValuePtr<void>(ParmsBuf);
				TSharedPtr<FJsonValue> RetJson = FJsonObjectConverter::UPropertyToJsonValue(RetProp, RetPtr, 0, 0);
				ReturnWrapper->SetField(TEXT("returnValue"), RetJson.IsValid() ? RetJson : MakeShared<FJsonValueNull>());
			}

			CleanupParms();
			const FString ResultJson = SerializeJsonCondensed(ReturnWrapper);
			return MakeToolTextResult(ResultJson, false, ReturnWrapper);
		}

		TArray<TSharedPtr<FJsonValue>> BuildMetaToolsList()
		{
			TArray<TSharedPtr<FJsonValue>> Tools;

			// 1. call_tool
			{
				TSharedRef<FJsonObject> Tool = MakeShared<FJsonObject>();
				Tool->SetStringField(TEXT("name"), TEXT("call_tool"));
				Tool->SetStringField(TEXT("description"), TEXT("Invoke a tool from a registered Unreal toolset (e.g. NiagaraDslToolset.NiagaraDslToolset)."));
				TSharedRef<FJsonObject> Schema = MakeShared<FJsonObject>();
				Schema->SetStringField(TEXT("type"), TEXT("object"));
				TSharedRef<FJsonObject> Props = MakeShared<FJsonObject>();
				{
					TSharedRef<FJsonObject> P = MakeShared<FJsonObject>();
					P->SetStringField(TEXT("type"), TEXT("string"));
					Props->SetObjectField(TEXT("toolset_name"), P);
				}
				{
					TSharedRef<FJsonObject> P = MakeShared<FJsonObject>();
					P->SetStringField(TEXT("type"), TEXT("string"));
					Props->SetObjectField(TEXT("tool_name"), P);
				}
				{
					TSharedRef<FJsonObject> P = MakeShared<FJsonObject>();
					P->SetStringField(TEXT("type"), TEXT("object"));
					Props->SetObjectField(TEXT("arguments"), P);
				}
				Schema->SetObjectField(TEXT("properties"), Props);
				Schema->SetArrayField(TEXT("required"), { MakeShared<FJsonValueString>(TEXT("tool_name")) });
				Tool->SetObjectField(TEXT("inputSchema"), Schema);
				Tools.Add(MakeShared<FJsonValueObject>(Tool));
			}

			// 2. describe_tools
			{
				TSharedRef<FJsonObject> Tool = MakeShared<FJsonObject>();
				Tool->SetStringField(TEXT("name"), TEXT("describe_tools"));
				Tool->SetStringField(TEXT("description"), TEXT("Return full JSON input/output schemas for specific tools (e.g. 'NiagaraDslToolset.NiagaraDslToolset.Read')."));
				TSharedRef<FJsonObject> Schema = MakeShared<FJsonObject>();
				Schema->SetStringField(TEXT("type"), TEXT("object"));
				TSharedRef<FJsonObject> Props = MakeShared<FJsonObject>();
				{
					TSharedRef<FJsonObject> P = MakeShared<FJsonObject>();
					P->SetStringField(TEXT("type"), TEXT("array"));
					TSharedRef<FJsonObject> Items = MakeShared<FJsonObject>();
					Items->SetStringField(TEXT("type"), TEXT("string"));
					P->SetObjectField(TEXT("items"), Items);
					Props->SetObjectField(TEXT("tool_names"), P);
				}
				Schema->SetObjectField(TEXT("properties"), Props);
				Schema->SetArrayField(TEXT("required"), { MakeShared<FJsonValueString>(TEXT("tool_names")) });
				Tool->SetObjectField(TEXT("inputSchema"), Schema);
				TSharedRef<FJsonObject> Ann = MakeShared<FJsonObject>();
				Ann->SetBoolField(TEXT("readOnlyHint"), true);
				Tool->SetObjectField(TEXT("annotations"), Ann);
				Tools.Add(MakeShared<FJsonValueObject>(Tool));
			}

			// 3. describe_toolsets
			{
				TSharedRef<FJsonObject> Tool = MakeShared<FJsonObject>();
				Tool->SetStringField(TEXT("name"), TEXT("describe_toolsets"));
				Tool->SetStringField(TEXT("description"), TEXT("List tools inside the named toolsets (pass include_schemas=true to include full JSON schemas)."));
				TSharedRef<FJsonObject> Schema = MakeShared<FJsonObject>();
				Schema->SetStringField(TEXT("type"), TEXT("object"));
				TSharedRef<FJsonObject> Props = MakeShared<FJsonObject>();
				{
					TSharedRef<FJsonObject> P = MakeShared<FJsonObject>();
					P->SetStringField(TEXT("type"), TEXT("array"));
					TSharedRef<FJsonObject> Items = MakeShared<FJsonObject>();
					Items->SetStringField(TEXT("type"), TEXT("string"));
					P->SetObjectField(TEXT("items"), Items);
					Props->SetObjectField(TEXT("toolset_names"), P);
				}
				{
					TSharedRef<FJsonObject> P = MakeShared<FJsonObject>();
					P->SetStringField(TEXT("type"), TEXT("boolean"));
					Props->SetObjectField(TEXT("include_schemas"), P);
				}
				Schema->SetObjectField(TEXT("properties"), Props);
				Schema->SetArrayField(TEXT("required"), { MakeShared<FJsonValueString>(TEXT("toolset_names")) });
				Tool->SetObjectField(TEXT("inputSchema"), Schema);
				TSharedRef<FJsonObject> Ann = MakeShared<FJsonObject>();
				Ann->SetBoolField(TEXT("readOnlyHint"), true);
				Tool->SetObjectField(TEXT("annotations"), Ann);
				Tools.Add(MakeShared<FJsonValueObject>(Tool));
			}

			// 4. list_toolsets
			{
				TSharedRef<FJsonObject> Tool = MakeShared<FJsonObject>();
				Tool->SetStringField(TEXT("name"), TEXT("list_toolsets"));
				Tool->SetStringField(TEXT("description"), TEXT("List all available Unreal toolsets."));
				TSharedRef<FJsonObject> Schema = MakeShared<FJsonObject>();
				Schema->SetStringField(TEXT("type"), TEXT("object"));
				Schema->SetObjectField(TEXT("properties"), MakeShared<FJsonObject>());
				Tool->SetObjectField(TEXT("inputSchema"), Schema);
				TSharedRef<FJsonObject> Ann = MakeShared<FJsonObject>();
				Ann->SetBoolField(TEXT("readOnlyHint"), true);
				Tool->SetObjectField(TEXT("annotations"), Ann);
				Tools.Add(MakeShared<FJsonValueObject>(Tool));
			}

			return Tools;
		}
	} // anonymous namespace

	FNiagaraDslMcpServer& FNiagaraDslMcpServer::Get()
	{
		static FNiagaraDslMcpServer Instance;
		return Instance;
	}

	void FNiagaraDslMcpServer::Initialize()
	{
		if (InstanceId.IsEmpty())
		{
			InstanceId = FGuid::NewGuid().ToString(EGuidFormats::DigitsLower);
		}

		if (FParse::Param(FCommandLine::Get(), TEXT("NoNiagaraDslMcp")))
		{
			return;
		}

		int32 CliPort = 0;
		const bool bHasCliPort = FParse::Value(FCommandLine::Get(), TEXT("ModelContextProtocolPort="), CliPort)
			|| FParse::Value(FCommandLine::Get(), TEXT("NiagaraDslMcpPort="), CliPort);

		const UNiagaraDslSettings* Settings = GetDefault<UNiagaraDslSettings>();
		FString RoutePath = Settings && !Settings->EmbeddedMcpPath.IsEmpty() ? Settings->EmbeddedMcpPath : TEXT("/mcp");
		FParse::Value(FCommandLine::Get(), TEXT("ModelContextProtocolPath="), RoutePath);
		if (!RoutePath.StartsWith(TEXT("/")))
		{
			RoutePath = TEXT("/") + RoutePath;
		}

		if (bHasCliPort && CliPort > 0)
		{
			StartOnPort(CliPort, RoutePath);
			return;
		}

		// Never auto-bind port 8000 during unattended commandlets or automation tests unless explicitly requested via CLI.
		if (IsRunningCommandlet() || GIsAutomationTesting)
		{
			return;
		}

		if (Settings && Settings->bAutoStartEmbeddedMcpServer && Settings->EmbeddedMcpPort > 0)
		{
			StartOnPort(Settings->EmbeddedMcpPort, RoutePath);
		}
	}

	void FNiagaraDslMcpServer::Shutdown()
	{
		StopInternal();
	}

	void FNiagaraDslMcpServer::RestartFromSettings()
	{
		StopInternal();
		Initialize();
	}

	void FNiagaraDslMcpServer::StopInternal()
	{
		if (ActiveRouter.IsValid() && RouteHandle.IsValid())
		{
			ActiveRouter->UnbindRoute(RouteHandle);
		}
		RouteHandle.Reset();
		ActiveRouter.Reset();
		ActiveSessions.Reset();
		BoundPort = 0;
		BoundPath.Reset();
		bRunning = false;
	}

	bool FNiagaraDslMcpServer::StartOnPort(int32 Port, const FString& Path)
	{
		StopInternal();

		FHttpServerModule& HttpModule = FHttpServerModule::Get();
		TSharedPtr<IHttpRouter> Router = HttpModule.GetHttpRouter(static_cast<uint32>(Port), /*bFailOnBindFailure=*/true);
		if (!Router.IsValid())
		{
			UE_LOG(LogNiagaraDsl, Warning, TEXT("NiagaraDsl embedded MCP server could not bind HTTP port %d (already in use?)."), Port);
			return false;
		}

		const EHttpServerRequestVerbs Verbs =
			EHttpServerRequestVerbs::VERB_POST
			| EHttpServerRequestVerbs::VERB_GET
			| EHttpServerRequestVerbs::VERB_DELETE
			| EHttpServerRequestVerbs::VERB_OPTIONS;

		RouteHandle = Router->BindRoute(
			FHttpPath(Path),
			Verbs,
			MakeCrossVersionHttpHandler([this](const FHttpServerRequest& Req, const FHttpResultCallback& OnComplete) -> bool
			{
				const FString Origin = GetFirstHeaderValue(Req, TEXT("Origin"));
				if (!IsAllowedOrigin(Origin))
				{
					OnComplete(MakeEmptyResponse(EHttpServerResponseCodes::Forbidden, FString()));
					return true;
				}

				if (Req.Verb == EHttpServerRequestVerbs::VERB_GET)
				{
					TUniquePtr<FHttpServerResponse> Resp = MakeEmptyResponse(EHttpServerResponseCodes::BadMethod, Origin);
					Resp->Headers.Add(TEXT("Allow"), { TEXT("POST, DELETE, OPTIONS") });
					OnComplete(MoveTemp(Resp));
					return true;
				}

				if (Req.Verb == EHttpServerRequestVerbs::VERB_OPTIONS)
				{
					TUniquePtr<FHttpServerResponse> Resp = MakeEmptyResponse(EHttpServerResponseCodes::Ok, Origin);
					if (!GetFirstHeaderValue(Req, TEXT("Access-Control-Request-Method")).IsEmpty())
					{
						Resp->Headers.Add(TEXT("Access-Control-Allow-Methods"), { TEXT("POST, GET, DELETE, OPTIONS") });
						Resp->Headers.Add(TEXT("Access-Control-Allow-Headers"), { TEXT("Content-Type, Accept, Mcp-Session-Id, Mcp-Protocol-Version, Mcp-Method, Mcp-Name") });
						Resp->Headers.Add(TEXT("Access-Control-Max-Age"), { TEXT("60") });
					}
					else
					{
						Resp->Headers.Add(TEXT("Allow"), { TEXT("POST, DELETE, OPTIONS") });
					}
					OnComplete(MoveTemp(Resp));
					return true;
				}

				const FString SessionHeader = GetFirstHeaderValue(Req, TEXT("Mcp-Session-Id"));

				if (Req.Verb == EHttpServerRequestVerbs::VERB_DELETE)
				{
					if (SessionHeader.IsEmpty())
					{
						OnComplete(MakeEmptyResponse(EHttpServerResponseCodes::BadRequest, Origin));
						return true;
					}
					if (!ActiveSessions.Contains(SessionHeader))
					{
						OnComplete(MakeEmptyResponse(EHttpServerResponseCodes::NotFound, Origin));
						return true;
					}
					ActiveSessions.Remove(SessionHeader);
					OnComplete(MakeEmptyResponse(EHttpServerResponseCodes::Accepted, Origin));
					return true;
				}

				// POST /mcp JSON-RPC 2.0
				FUTF8ToTCHAR BodyUtf8(reinterpret_cast<const ANSICHAR*>(Req.Body.GetData()), Req.Body.Num());
				const FString BodyStr(BodyUtf8.Length(), BodyUtf8.Get());

				TSharedPtr<FJsonObject> RpcObj;
				TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(BodyStr);
				if (!FJsonSerializer::Deserialize(Reader, RpcObj) || !RpcObj.IsValid())
				{
					OnComplete(MakeJsonResponse(MakeJsonRpcError(nullptr, -32700, TEXT("Parse error: invalid JSON.")), EHttpServerResponseCodes::BadRequest, Origin));
					return true;
				}

				const TSharedPtr<FJsonValue> IdVal = RpcObj->TryGetField(TEXT("id"));
				FString Method;
				if (!RpcObj->TryGetStringField(TEXT("method"), Method) || Method.IsEmpty())
				{
					OnComplete(MakeJsonResponse(MakeJsonRpcError(IdVal, -32600, TEXT("Invalid Request: missing method.")), EHttpServerResponseCodes::BadRequest, Origin));
					return true;
				}

				// Notifications (no id or notifications/* prefix) -> 202 Accepted.
				if (Method.StartsWith(TEXT("notifications/")) || !IdVal.IsValid())
				{
					OnComplete(MakeEmptyResponse(EHttpServerResponseCodes::Accepted, Origin));
					return true;
				}

				// Validate explicit unknown session ID -> 404 (allows MCP clients to re-initialize cleanly).
				if (!Method.Equals(TEXT("initialize")) && !Method.Equals(TEXT("ping"))
					&& !SessionHeader.IsEmpty() && !ActiveSessions.Contains(SessionHeader))
				{
					OnComplete(MakeEmptyResponse(EHttpServerResponseCodes::NotFound, Origin));
					return true;
				}

				const TSharedPtr<FJsonObject>* ParamsPtr = nullptr;
				RpcObj->TryGetObjectField(TEXT("params"), ParamsPtr);
				TSharedPtr<FJsonObject> ParamsObj = ParamsPtr ? *ParamsPtr : nullptr;

				if (Method.Equals(TEXT("ping")))
				{
					OnComplete(MakeJsonResponse(MakeJsonRpcResult(IdVal, MakeShared<FJsonObject>()), EHttpServerResponseCodes::Ok, Origin, SessionHeader));
					return true;
				}

				if (Method.Equals(TEXT("initialize")))
				{
					FString ClientProto;
					if (ParamsObj.IsValid())
					{
						ParamsObj->TryGetStringField(TEXT("protocolVersion"), ClientProto);
					}
					FString NegotiatedProto = TEXT("2025-11-25");
					if (ClientProto == TEXT("2025-11-25") || ClientProto == TEXT("2025-06-18") || ClientProto == TEXT("2025-03-26") || ClientProto == TEXT("2024-11-05"))
					{
						NegotiatedProto = ClientProto;
					}

					const FString NewSessionId = FGuid::NewGuid().ToString(EGuidFormats::DigitsLower);
					ActiveSessions.Add(NewSessionId);

					TSharedRef<FJsonObject> Result = MakeShared<FJsonObject>();
					Result->SetStringField(TEXT("protocolVersion"), NegotiatedProto);

					TSharedRef<FJsonObject> Caps = MakeShared<FJsonObject>();
					TSharedRef<FJsonObject> ToolsCap = MakeShared<FJsonObject>();
					ToolsCap->SetBoolField(TEXT("listChanged"), true);
					Caps->SetObjectField(TEXT("tools"), ToolsCap);
					Caps->SetObjectField(TEXT("resources"), MakeShared<FJsonObject>());
					Result->SetObjectField(TEXT("capabilities"), Caps);

					TSharedRef<FJsonObject> ServerInfo = MakeShared<FJsonObject>();
					ServerInfo->SetStringField(TEXT("name"), TEXT("unreal-mcp"));
					ServerInfo->SetStringField(TEXT("version"), FEngineVersion::Current().ToString());
					Result->SetObjectField(TEXT("serverInfo"), ServerInfo);

					TSharedRef<FJsonObject> Meta = MakeShared<FJsonObject>();
					TSharedRef<FJsonObject> Inst = MakeShared<FJsonObject>();
					Inst->SetStringField(TEXT("instanceId"), InstanceId);
					Inst->SetNumberField(TEXT("processId"), static_cast<double>(FPlatformProcess::GetCurrentProcessId()));
					Inst->SetStringField(TEXT("engineVersion"), FEngineVersion::Current().ToString());
					Inst->SetStringField(TEXT("projectName"), FApp::GetProjectName());
					Inst->SetStringField(TEXT("engineDirectory"), FPaths::ConvertRelativePathToFull(FPaths::EngineDir()));
					Inst->SetStringField(TEXT("projectDirectory"), FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()));
					Inst->SetStringField(TEXT("projectFile"), FPaths::ConvertRelativePathToFull(FPaths::GetProjectFilePath()));
					Meta->SetObjectField(TEXT("com.epicgames.unrealengine/instance"), Inst);
					Result->SetObjectField(TEXT("_meta"), Meta);

					OnComplete(MakeJsonResponse(MakeJsonRpcResult(IdVal, Result), EHttpServerResponseCodes::Ok, Origin, NewSessionId));
					return true;
				}

				if (Method.Equals(TEXT("resources/list")))
				{
					TSharedRef<FJsonObject> Result = MakeShared<FJsonObject>();
					Result->SetArrayField(TEXT("resources"), {});
					OnComplete(MakeJsonResponse(MakeJsonRpcResult(IdVal, Result), EHttpServerResponseCodes::Ok, Origin, SessionHeader));
					return true;
				}

				if (Method.Equals(TEXT("tools/list")))
				{
					TSharedRef<FJsonObject> Result = MakeShared<FJsonObject>();
					Result->SetArrayField(TEXT("tools"), BuildMetaToolsList());
					OnComplete(MakeJsonResponse(MakeJsonRpcResult(IdVal, Result), EHttpServerResponseCodes::Ok, Origin, SessionHeader));
					return true;
				}

				if (Method.Equals(TEXT("tools/call")))
				{
					if (!ParamsObj.IsValid())
					{
						OnComplete(MakeJsonResponse(MakeJsonRpcError(IdVal, -32602, TEXT("Missing params for tools/call.")), EHttpServerResponseCodes::BadRequest, Origin, SessionHeader));
						return true;
					}
					FString ToolName;
					if (!ParamsObj->TryGetStringField(TEXT("name"), ToolName) || ToolName.IsEmpty())
					{
						OnComplete(MakeJsonResponse(MakeJsonRpcError(IdVal, -32602, TEXT("Missing tool name for tools/call.")), EHttpServerResponseCodes::BadRequest, Origin, SessionHeader));
						return true;
					}
					const TSharedPtr<FJsonObject>* ToolArgsPtr = nullptr;
					ParamsObj->TryGetObjectField(TEXT("arguments"), ToolArgsPtr);
					TSharedPtr<FJsonObject> ToolArgs = ToolArgsPtr ? *ToolArgsPtr : nullptr;

					TSharedPtr<FJsonObject> ToolResult;

					if (ToolName.Equals(TEXT("list_toolsets")))
					{
						const FString Text = FString::Printf(TEXT("- %s: %s\n"), ToolsetFullName, ToolsetDescription);
						ToolResult = MakeToolTextResult(Text);
					}
					else if (ToolName.Equals(TEXT("describe_toolsets")))
					{
						bool bIncludeSchemas = false;
						if (ToolArgs.IsValid())
						{
							ToolArgs->TryGetBoolField(TEXT("include_schemas"), bIncludeSchemas);
						}
						const TArray<TSharedPtr<FJsonValue>>* NamesArr = nullptr;
						if (ToolArgs.IsValid())
						{
							ToolArgs->TryGetArrayField(TEXT("toolset_names"), NamesArr);
						}

						TSharedRef<FJsonObject> ToolsetsOut = MakeShared<FJsonObject>();
						TSharedRef<FJsonObject> ErrorsOut = MakeShared<FJsonObject>();
						if (NamesArr)
						{
							for (const TSharedPtr<FJsonValue>& Val : *NamesArr)
							{
								const FString ReqName = Val.IsValid() ? Val->AsString() : FString();
								if (ReqName.Equals(ToolsetFullName, ESearchCase::IgnoreCase))
								{
									TSharedRef<FJsonObject> TsObj = MakeShared<FJsonObject>();
									TsObj->SetStringField(TEXT("name"), ToolsetFullName);
									TsObj->SetStringField(TEXT("version"), TEXT("1.1"));
									TsObj->SetStringField(TEXT("description"), ToolsetDescription);
									TArray<TSharedPtr<FJsonValue>> ToolsArr;
									for (UFunction* Func : CollectCallableFunctions())
									{
										ToolsArr.Add(MakeShared<FJsonValueObject>(BuildToolDescription(Func, bIncludeSchemas)));
									}
									TsObj->SetArrayField(TEXT("tools"), ToolsArr);
									ToolsetsOut->SetObjectField(ToolsetFullName, TsObj);
								}
								else
								{
									ErrorsOut->SetStringField(ReqName, FString::Printf(TEXT("Toolset '%s' not found. Available toolsets: %s"), *ReqName, ToolsetFullName));
								}
							}
						}
						TSharedRef<FJsonObject> Wrapper = MakeShared<FJsonObject>();
						Wrapper->SetObjectField(TEXT("toolsets"), ToolsetsOut);
						Wrapper->SetObjectField(TEXT("errors"), ErrorsOut);
						ToolResult = MakeToolTextResult(SerializeJsonCondensed(Wrapper), false, Wrapper);
					}
					else if (ToolName.Equals(TEXT("describe_tools")))
					{
						const TArray<TSharedPtr<FJsonValue>>* NamesArr = nullptr;
						if (ToolArgs.IsValid())
						{
							ToolArgs->TryGetArrayField(TEXT("tool_names"), NamesArr);
						}
						TSharedRef<FJsonObject> ToolsOut = MakeShared<FJsonObject>();
						TSharedRef<FJsonObject> ErrorsOut = MakeShared<FJsonObject>();
						const TArray<UFunction*> AllFuncs = CollectCallableFunctions();
						if (NamesArr)
						{
							for (const TSharedPtr<FJsonValue>& Val : *NamesArr)
							{
								const FString ReqName = Val.IsValid() ? Val->AsString() : FString();
								FString ShortName = ReqName;
								int32 LastDot = INDEX_NONE;
								if (ShortName.FindLastChar(TEXT('.'), LastDot))
								{
									ShortName = ShortName.Mid(LastDot + 1);
								}
								UFunction* Found = nullptr;
								for (UFunction* Func : AllFuncs)
								{
									if (Func->GetName().Equals(ShortName, ESearchCase::IgnoreCase))
									{
										Found = Func;
										break;
									}
								}
								if (Found)
								{
									ToolsOut->SetObjectField(ReqName, BuildToolDescription(Found, /*bIncludeSchemas=*/true));
								}
								else
								{
									ErrorsOut->SetStringField(ReqName, FString::Printf(TEXT("Tool '%s' not found."), *ReqName));
								}
							}
						}
						TSharedRef<FJsonObject> Wrapper = MakeShared<FJsonObject>();
						Wrapper->SetObjectField(TEXT("tools"), ToolsOut);
						Wrapper->SetObjectField(TEXT("errors"), ErrorsOut);
						ToolResult = MakeToolTextResult(SerializeJsonCondensed(Wrapper), false, Wrapper);
					}
					else if (ToolName.Equals(TEXT("call_tool")))
					{
						FString InnerToolset;
						FString InnerTool;
						const TSharedPtr<FJsonObject>* InnerArgsPtr = nullptr;
						if (ToolArgs.IsValid())
						{
							ToolArgs->TryGetStringField(TEXT("toolset_name"), InnerToolset);
							ToolArgs->TryGetStringField(TEXT("tool_name"), InnerTool);
							ToolArgs->TryGetObjectField(TEXT("arguments"), InnerArgsPtr);
						}
						if (!InnerToolset.IsEmpty() && !InnerToolset.Equals(ToolsetFullName, ESearchCase::IgnoreCase))
						{
							ToolResult = MakeToolTextResult(FString::Printf(TEXT("Unknown toolset '%s'. Available: %s"), *InnerToolset, ToolsetFullName), true);
						}
						else if (InnerTool.IsEmpty())
						{
							ToolResult = MakeToolTextResult(TEXT("Missing required argument 'tool_name'."), true);
						}
						else
						{
							ToolResult = InvokeReflectedTool(InnerTool, InnerArgsPtr ? *InnerArgsPtr : nullptr);
						}
					}
					else
					{
						// Also allow direct invocation without call_tool wrapper.
						ToolResult = InvokeReflectedTool(ToolName, ToolArgs);
					}

					OnComplete(MakeJsonResponse(MakeJsonRpcResult(IdVal, ToolResult.ToSharedRef()), EHttpServerResponseCodes::Ok, Origin, SessionHeader));
					return true;
				}

				OnComplete(MakeJsonResponse(
					MakeJsonRpcError(IdVal, -32601, FString::Printf(TEXT("Method not found: %s"), *Method)),
					EHttpServerResponseCodes::BadRequest,
					Origin,
					SessionHeader));
				return true;
			}));

		HttpModule.StartAllListeners();
		ActiveRouter = Router;
		BoundPort = Port;
		BoundPath = Path;
		bRunning = true;

		UE_LOG(LogNiagaraDsl, Log, TEXT("NiagaraDsl embedded MCP server listening on http://127.0.0.1:%d%s (toolset '%s')."),
			BoundPort, *BoundPath, ToolsetFullName);
		return true;
	}
}
