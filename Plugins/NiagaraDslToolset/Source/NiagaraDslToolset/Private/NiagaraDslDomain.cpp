#include "NiagaraDslDomain.h"
#include "NiagaraDslCompat.h"

#include "NiagaraDslDocs.h"
#include "NiagaraDslErrorCodes.h"
#include "NiagaraDslLower.h"
#include "NiagaraDslNiagaraBridge.h"
#include "NiagaraDslRaise.h"
#include "NiagaraDslScratchPad.h"
#include "NiagaraDslSupportAssets.h"
#include "NiagaraDslToolset.h"
#include "NiagaraDslValueCodec.h"
#include "GraphDsl/GraphDslLowerKit.h"
#include "GraphDsl/GraphDslSchemaForms.h"
#include "EdGraphSchema_Niagara.h"
#include "NiagaraDataInterface.h"
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
#include "NiagaraDataChannel.h"
#include "NiagaraDataChannelAsset.h"
#endif
#include "NiagaraEffectType.h"
#include "NiagaraEmitter.h"
#if WITH_NIAGARA_EXTERNAL_EDIT
#include "NiagaraExternalSystemEditorUtilities.h"
#endif
#include "NiagaraGraph.h"
#include "NiagaraParameterCollection.h"
#include "NiagaraRendererProperties.h"
#include "NiagaraScript.h"
#include "NiagaraScriptSource.h"

namespace UE::GraphDsl::NiagaraDsl
{
	namespace
	{
		void ReportInvalidAssetType(UObject* Asset, FGraphDslError& OutError)
		{
			OutError = FGraphDslError::Make(
				ErrorCodes::InvalidAsset,
				EGraphDslErrorKind::BadArgs,
				FString::Printf(TEXT("Expected a UNiagaraSystem, UNiagaraEmitter, UNiagaraScript, UNiagaraEffectType, UNiagaraParameterCollection, UNiagaraParameterCollectionInstance, or UNiagaraDataChannelAsset, got '%s'."),
					Asset ? *Asset->GetClass()->GetName() : TEXT("null")));
		}

		FDslForm BuildNiagaraInputTypeForm(const FNiagaraTypeDefinition& TypeDef)
		{
			if (TypeDef.IsEnum())
			{
				if (const UEnum* Enum = TypeDef.GetEnum())
				{
					TArray<FDslForm> Items;
					Items.Add(FDslForm::MakeSymbol(TEXT("Enum")));
					const int32 NumEnums = Enum->NumEnums() - 1;
					for (int32 Idx = 0; Idx < NumEnums; ++Idx)
					{
						FString Name = Enum->GetNameStringByIndex(Idx);
						int32 ColonIdx = INDEX_NONE;
						if (Name.FindLastChar(TEXT(':'), ColonIdx))
						{
							Name = Name.Mid(ColonIdx + 1);
						}
						if (Name.StartsWith(TEXT("NewEnumerator")))
						{
							const FString Display = Enum->GetDisplayNameTextByIndex(Idx).ToString();
							if (!Display.IsEmpty())
							{
								Name = Display;
							}
						}
						Items.Add(Name.Contains(TEXT(" ")) ? FDslForm::MakeString(Name) : FDslForm::MakeSymbol(Name));
					}
					return FDslForm::MakeList(MoveTemp(Items));
				}
			}
			return FDslForm::MakeSymbol(Codec::NiagaraTypeDefToTypeName(TypeDef));
		}

		bool BuildClassSchema(UClass* TargetClass, FGraphDslNodeSchema& OutSchema)
		{
			TArray<FDslForm> ParamDecls;
			Schema::FPropertyTypeHook TypeHook = [](const FProperty& Prop, FDslForm& OutForm) -> bool
			{
				if (const FStructProperty* StructProp = CastField<FStructProperty>(&Prop))
				{
					if (StructProp->Struct == FNiagaraVariableAttributeBinding::StaticStruct())
					{
						OutForm = FDslForm::MakeSymbol(TEXT("AttributeBinding"));
						return true;
					}
					if (StructProp->Struct == FNiagaraTypeDefinition::GetVec2Def().GetScriptStruct())
					{
						OutForm = FDslForm::MakeSymbol(TEXT("Vector2f"));
						return true;
					}
					if (StructProp->Struct == FNiagaraTypeDefinition::GetVec3Def().GetScriptStruct() || StructProp->Struct == FNiagaraTypeDefinition::GetPositionStruct())
					{
						OutForm = FDslForm::MakeSymbol(TEXT("Vector3f"));
						return true;
					}
					if (StructProp->Struct == FNiagaraTypeDefinition::GetVec4Def().GetScriptStruct())
					{
						OutForm = FDslForm::MakeSymbol(TEXT("Vector4f"));
						return true;
					}
					if (StructProp->Struct == TBaseStructure<FLinearColor>::Get())
					{
						OutForm = FDslForm::MakeSymbol(TEXT("LinearColor"));
						return true;
					}
				}
				return false;
			};

			for (TFieldIterator<FProperty> It(TargetClass); It; ++It)
			{
				const FProperty* Prop = *It;
				if (!Prop || !Prop->HasAnyPropertyFlags(CPF_Edit)
					|| Prop->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_EditConst | CPF_DisableEditOnInstance))
				{
					continue;
				}
				ParamDecls.Add(Schema::MakeDecl(Prop->GetName(), Schema::PropertyTypeForm(*Prop, TypeHook)));
			}

			OutSchema = Schema::MakeNodeSchema(TargetClass->GetName(), {}, {}, MoveTemp(ParamDecls), {});
			return true;
		}
	}

	FNiagaraDslDomain& FNiagaraDslDomain::Get()
	{
		static FNiagaraDslDomain Instance;
		return Instance;
	}

	FNiagaraDslDomain::FNiagaraDslDomain()
	{
		Info.DomainName = FName(TEXT("niagara"));
		Info.AssetClasses = {
			UNiagaraSystem::StaticClass(),
			UNiagaraEmitter::StaticClass(),
			UNiagaraScript::StaticClass(),
			UNiagaraEffectType::StaticClass(),
			UNiagaraParameterCollection::StaticClass(),
			UNiagaraParameterCollectionInstance::StaticClass(),
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
			UNiagaraDataChannelAsset::StaticClass(),
#endif
		};

		// Top-level independently diffable & rebuildable containers.
		Info.ContainerHeads = {
			TEXT("system"),
			TEXT("scratch-pad"),
			TEXT("emitter"),
			TEXT("script"),
			TEXT("effect-type"),
			TEXT("param-collection"),
			TEXT("param-collection-instance"),
			TEXT("data-channel"),
		};

		// Body section statements (strictly disjoint from ContainerHeads, ValueFormHeads, and 17 core reserved heads).
		Info.StatementHeads = {
			TEXT("settings"),
			TEXT("user-vars"),
			TEXT("var"),
			TEXT("stage"),
			TEXT("event-handler"),
			TEXT("sim-stage"),
			TEXT("spawn-info"),
			TEXT("module"),
			TEXT("set-params"),
			TEXT("set"),
			TEXT("renderer"),
			TEXT("pin"),
			TEXT("connect"),
			TEXT("inherits"),
			TEXT("opaque"),
		};

		// Expression/value list forms (strictly disjoint from ContainerHeads & StatementHeads).
		Info.ValueFormHeads = {
			TEXT("link"),
			TEXT("dynamic"),
			TEXT("hlsl"),
			TEXT("object"),
			TEXT("curve"),
			TEXT("color-curve"),
			TEXT("di"),
			TEXT("dist"),
		};

		// Multi-line block formatting heads (subset of Vocabulary).
		Info.DisplayBlockHeads = {
			TEXT("system"),
			TEXT("scratch-pad"),
			TEXT("emitter"),
			TEXT("script"),
			TEXT("effect-type"),
			TEXT("param-collection"),
			TEXT("param-collection-instance"),
			TEXT("data-channel"),
			TEXT("user-vars"),
			TEXT("stage"),
			TEXT("event-handler"),
			TEXT("sim-stage"),
			TEXT("spawn-info"),
			TEXT("module"),
			TEXT("set-params"),
			TEXT("renderer"),
			TEXT("dynamic"),
			TEXT("curve"),
			TEXT("color-curve"),
		};

		// Full union of all dialect-owned heads (zero overlap with GraphDsl's 17 reserved heads).
		Info.Vocabulary = {
			TEXT("system"),
			TEXT("scratch-pad"),
			TEXT("emitter"),
			TEXT("script"),
			TEXT("effect-type"),
			TEXT("param-collection"),
			TEXT("param-collection-instance"),
			TEXT("data-channel"),
			TEXT("settings"),
			TEXT("user-vars"),
			TEXT("var"),
			TEXT("stage"),
			TEXT("event-handler"),
			TEXT("sim-stage"),
			TEXT("spawn-info"),
			TEXT("module"),
			TEXT("set-params"),
			TEXT("set"),
			TEXT("renderer"),
			TEXT("pin"),
			TEXT("connect"),
			TEXT("inherits"),
			TEXT("opaque"),
			TEXT("link"),
			TEXT("dynamic"),
			TEXT("hlsl"),
			TEXT("object"),
			TEXT("curve"),
			TEXT("color-curve"),
			TEXT("di"),
			TEXT("dist"),
		};

		// Niagara is a hierarchical ordered stack tree, NOT a 2D wire-node graph.
		Info.bExecStatementBodies = false;
		Info.bWireValueForms = false;
		Info.bStatementMatching = true;
		Info.bStatementDeleteForms = false;
		Info.bDomainOwnsLayout = true;
		Info.AcceptedCoreMetaKeywords = {};
		Info.DialectDocs = UsageDocs();
	}

	const FGraphDslDomainInfo& FNiagaraDslDomain::GetInfo() const
	{
		return Info;
	}

	bool FNiagaraDslDomain::Raise(UObject* Asset, const FString& Scope, TArray<FDslForm>& OutForms, FGraphDslError& OutError)
	{
		if (UNiagaraSystem* System = Cast<UNiagaraSystem>(Asset))
		{
			return RaiseSystem(*System, Scope, OutForms, OutError);
		}
		if (UNiagaraEmitter* Emitter = Cast<UNiagaraEmitter>(Asset))
		{
			return RaiseStandaloneEmitter(*Emitter, Scope, OutForms, OutError);
		}
		if (UNiagaraScript* Script = Cast<UNiagaraScript>(Asset))
		{
			if (!Scope.IsEmpty() && !Scope.Equals(TEXT("script"), ESearchCase::IgnoreCase))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Invalid scope '%s' for standalone UNiagaraScript '%s'. Use \"\"."), *Scope, *Script->GetName()));
				return false;
			}
			FDslForm ScriptForm;
			if (!ScratchPad::RaiseStandaloneScript(*Script, ScriptForm, OutError))
			{
				return false;
			}
			OutForms.Reset();
			OutForms.Add(MoveTemp(ScriptForm));
			return true;
		}
		if (UNiagaraEffectType* EffectType = Cast<UNiagaraEffectType>(Asset))
		{
			return SupportAssets::RaiseEffectType(*EffectType, Scope, OutForms, OutError);
		}
		if (UNiagaraParameterCollection* Collection = Cast<UNiagaraParameterCollection>(Asset))
		{
			return SupportAssets::RaiseParameterCollection(*Collection, Scope, OutForms, OutError);
		}
		if (UNiagaraParameterCollectionInstance* Instance = Cast<UNiagaraParameterCollectionInstance>(Asset))
		{
			return SupportAssets::RaiseParameterCollectionInstance(*Instance, Scope, OutForms, OutError);
		}
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
		if (UNiagaraDataChannelAsset* DataChannel = Cast<UNiagaraDataChannelAsset>(Asset))
		{
			return SupportAssets::RaiseDataChannel(*DataChannel, Scope, OutForms, OutError);
		}
#endif
		ReportInvalidAssetType(Asset, OutError);
		return false;
	}

	bool FNiagaraDslDomain::Lower(UObject* Asset, const FString& Scope, const TArray<FDslForm>& Forms, TArray<FString>& OutWarnings, FGraphDslError& OutError)
	{
		if (UNiagaraSystem* System = Cast<UNiagaraSystem>(Asset))
		{
			FNiagaraDslMutationScratch& Scratch = ScratchFor(System);
			const bool bOk = LowerSystem(*System, Scope, Forms, Scratch.bEmitterListChanged, OutWarnings, OutError);
			if (bOk && Bridge::HasAnyGpuEmitter(*System))
			{
				OutWarnings.Add(TEXT("System contains GPU emitter(s): VM and Niagara-HLSL translation passed; call NiagaraDslToolset.Compile(AssetPath, bWaitForGPUShaders=true) before visual testing to finish GPU compute shader compilation."));
			}
			return bOk;
		}
		if (UNiagaraEmitter* Emitter = Cast<UNiagaraEmitter>(Asset))
		{
			const bool bOk = LowerStandaloneEmitter(*Emitter, Scope, Forms, OutWarnings, OutError);
			if (bOk && Bridge::IsGpuEmitter(*Emitter))
			{
				OutWarnings.Add(TEXT("Standalone emitter uses GPUComputeSim: VM and Niagara-HLSL translation passed; call NiagaraDslToolset.Compile(AssetPath, bWaitForGPUShaders=true) to verify GPU compute shader compilation."));
			}
			return bOk;
		}
		if (UNiagaraScript* Script = Cast<UNiagaraScript>(Asset))
		{
			static const TArray<FString> ScriptHeads = { TEXT("script") };
			TArray<Forms::FDslDocument> Docs;
			if (!Forms::PartitionDocuments(Forms, ScriptHeads, Docs, OutError))
			{
				return false;
			}
			if (Docs.Num() != 1 || !Docs[0].Head.Equals(TEXT("script"), ESearchCase::IgnoreCase) || !Docs[0].Form)
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
					TEXT("A standalone UNiagaraScript document must contain exactly one top-level (script `Name` ...) container."));
				return false;
			}
			const bool bOk = ScratchPad::LowerStandaloneScript(*Script, *Docs[0].Form, OutError);
			if (bOk && Bridge::IsGpuOnlyStandaloneScript(*Script))
			{
				OutWarnings.Add(TEXT("Standalone script targets GPU-only execution (e.g. Simulation Stage or GPU-only DataInterface): Niagara graph and HLSL translation passed; compile a host GPU UNiagaraSystem with bWaitForGPUShaders=true to validate GPU compute shaders."));
			}
			return bOk;
		}
		if (UNiagaraEffectType* EffectType = Cast<UNiagaraEffectType>(Asset))
		{
			return SupportAssets::LowerEffectType(*EffectType, Forms, OutError);
		}
		if (UNiagaraParameterCollection* Collection = Cast<UNiagaraParameterCollection>(Asset))
		{
			return SupportAssets::LowerParameterCollection(*Collection, Forms, OutError);
		}
		if (UNiagaraParameterCollectionInstance* Instance = Cast<UNiagaraParameterCollectionInstance>(Asset))
		{
			return SupportAssets::LowerParameterCollectionInstance(*Instance, Forms, OutError);
		}
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
		if (UNiagaraDataChannelAsset* DataChannel = Cast<UNiagaraDataChannelAsset>(Asset))
		{
			return SupportAssets::LowerDataChannel(*DataChannel, Forms, OutError);
		}
#endif
		ReportInvalidAssetType(Asset, OutError);
		return false;
	}

	EGraphDslOpResult FNiagaraDslDomain::LowerEntry(UObject* Asset, const FGraphDslOpContext& Ctx, const FDslForm& EntryForm, TArray<FString>& OutWarnings, FGraphDslError& OutError)
	{
		if (UNiagaraSystem* System = Cast<UNiagaraSystem>(Asset))
		{
			FNiagaraDslMutationScratch& Scratch = ScratchFor(System);
			const EGraphDslOpResult Res = LowerSingleEntry(*System, Ctx, EntryForm, Scratch.bEmitterListChanged, OutWarnings, OutError);
			if (Res == EGraphDslOpResult::Succeeded && Bridge::HasAnyGpuEmitter(*System))
			{
				AddOpWarning(System, TEXT("System contains GPU emitter(s): VM and Niagara-HLSL translation passed; call NiagaraDslToolset.Compile(AssetPath, bWaitForGPUShaders=true) before visual testing to finish GPU compute shader compilation."));
			}
			return Res;
		}
		if (UNiagaraEmitter* Emitter = Cast<UNiagaraEmitter>(Asset))
		{
			if (!EntryForm.Head().Equals(TEXT("emitter"), ESearchCase::IgnoreCase)
				&& !EntryForm.Head().Equals(TEXT("scratch-pad"), ESearchCase::IgnoreCase))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
					TEXT("Standalone UNiagaraEmitter only accepts top-level (emitter ...) or (scratch-pad ...) containers."), FString(), EntryForm.Line);
				return EGraphDslOpResult::Failed;
			}
			TArray<FDslForm> Single = { EntryForm };
			return LowerStandaloneEmitter(*Emitter, Ctx.Scope, Single, OutWarnings, OutError)
				? EGraphDslOpResult::Succeeded
				: EGraphDslOpResult::Failed;
		}
		if (UNiagaraScript* Script = Cast<UNiagaraScript>(Asset))
		{
			if (!EntryForm.Head().Equals(TEXT("script"), ESearchCase::IgnoreCase))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
					TEXT("Standalone UNiagaraScript only accepts a top-level (script ...) container."), FString(), EntryForm.Line);
				return EGraphDslOpResult::Failed;
			}
			const EGraphDslOpResult Res = ScratchPad::LowerStandaloneScript(*Script, EntryForm, OutError)
				? EGraphDslOpResult::Succeeded
				: EGraphDslOpResult::Failed;
			if (Res == EGraphDslOpResult::Succeeded && Bridge::IsGpuOnlyStandaloneScript(*Script))
			{
				AddOpWarning(Script, TEXT("Standalone script targets GPU-only execution (e.g. Simulation Stage or GPU-only DataInterface): Niagara graph and HLSL translation passed; compile a host GPU UNiagaraSystem with bWaitForGPUShaders=true to validate GPU compute shaders."));
			}
			return Res;
		}
		if (UNiagaraEffectType* EffectType = Cast<UNiagaraEffectType>(Asset))
		{
			TArray<FDslForm> Single = { EntryForm };
			return SupportAssets::LowerEffectType(*EffectType, Single, OutError)
				? EGraphDslOpResult::Succeeded
				: EGraphDslOpResult::Failed;
		}
		if (UNiagaraParameterCollection* Collection = Cast<UNiagaraParameterCollection>(Asset))
		{
			TArray<FDslForm> Single = { EntryForm };
			return SupportAssets::LowerParameterCollection(*Collection, Single, OutError)
				? EGraphDslOpResult::Succeeded
				: EGraphDslOpResult::Failed;
		}
		if (UNiagaraParameterCollectionInstance* Instance = Cast<UNiagaraParameterCollectionInstance>(Asset))
		{
			TArray<FDslForm> Single = { EntryForm };
			return SupportAssets::LowerParameterCollectionInstance(*Instance, Single, OutError)
				? EGraphDslOpResult::Succeeded
				: EGraphDslOpResult::Failed;
		}
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
		if (UNiagaraDataChannelAsset* DataChannel = Cast<UNiagaraDataChannelAsset>(Asset))
		{
			TArray<FDslForm> Single = { EntryForm };
			return SupportAssets::LowerDataChannel(*DataChannel, Single, OutError)
				? EGraphDslOpResult::Succeeded
				: EGraphDslOpResult::Failed;
		}
#endif
		ReportInvalidAssetType(Asset, OutError);
		return EGraphDslOpResult::Failed;
	}

	EGraphDslDeleteEntry FNiagaraDslDomain::DeleteEntry(UObject* Asset, const FString& Scope, const FString& Head, const FString& Name, FGraphDslError& OutError)
	{
		if (UNiagaraSystem* System = Cast<UNiagaraSystem>(Asset))
		{
			FNiagaraDslMutationScratch& Scratch = ScratchFor(System);
			return DeleteSingleEntry(*System, Scope, Head, Name, Scratch.bEmitterListChanged, OutError);
		}
		OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
			TEXT("Top-level :!delete tombstones are only supported inside a UNiagaraSystem asset."));
		return EGraphDslDeleteEntry::NotSupported;
	}

	void FNiagaraDslDomain::OnBeginMutation(UObject* Asset, const FString& Scope)
	{
		if (!Asset)
		{
			return;
		}
		FNiagaraDslMutationScratch& Scratch = ScratchFor(Asset);
		Scratch.bEmitterListChanged = false;
		if (UNiagaraSystem* System = Cast<UNiagaraSystem>(Asset))
		{
			// Synchronously join any in-flight async compilation worker BEFORE mutating UNiagaraGraph
			// so worker threads never dereference freed/modified graph nodes during Lower or rollback.
			if (System->HasOutstandingCompilationRequests(/*bIncludingGPUShaders=*/false))
			{
				System->WaitForCompilationComplete(/*bIncludingGPUShaders=*/false, /*bShowProgress=*/false);
			}
			Scratch.BaselineCompileErrors = Bridge::CountCurrentCompileErrors(*System);
		}
		else if (UNiagaraEmitter* Emitter = Cast<UNiagaraEmitter>(Asset))
		{
			Scratch.BaselineCompileErrors = Bridge::CountCurrentEmitterCompileErrors(*Emitter);
		}
		else if (UNiagaraScript* Script = Cast<UNiagaraScript>(Asset))
		{
			Scratch.BaselineCompileErrors = Bridge::CountCurrentScriptCompileErrors(*Script);
		}
	}

	bool FNiagaraDslDomain::VerifyAfterMutation(UObject* Asset, const FString& Scope, FGraphDslError& OutError)
	{
		FNiagaraDslCompileResult CompileResult;
		if (UNiagaraSystem* System = Cast<UNiagaraSystem>(Asset))
		{
			Bridge::CompileSystemSynchronously(*System, /*bWaitForGPUShaders=*/false, /*bForce=*/false, CompileResult);
		}
		else if (UNiagaraEmitter* Emitter = Cast<UNiagaraEmitter>(Asset))
		{
			Bridge::CompileStandaloneEmitterSynchronously(*Emitter, /*bWaitForGPUShaders=*/false, /*bForce=*/false, CompileResult);
		}
		else if (UNiagaraScript* Script = Cast<UNiagaraScript>(Asset))
		{
			Bridge::CompileStandaloneScriptSynchronously(*Script, /*bForce=*/true, CompileResult);
		}
		else if (Cast<UNiagaraEffectType>(Asset)
			|| Cast<UNiagaraParameterCollection>(Asset)
			|| Cast<UNiagaraParameterCollectionInstance>(Asset)
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
			|| Cast<UNiagaraDataChannelAsset>(Asset)
#endif
			)
		{
			return true;
		}
		else
		{
			ReportInvalidAssetType(Asset, OutError);
			return false;
		}

		const FNiagaraDslMutationScratch* Scratch = FindScratch(Asset);
		const int32 BaselineErrors = Scratch ? Scratch->BaselineCompileErrors : 0;

		if (!CompileResult.bSuccess && CompileResult.Errors.Num() > BaselineErrors)
		{
			if (UNiagaraSystem* System = Cast<UNiagaraSystem>(Asset))
			{
				if (System->HasOutstandingCompilationRequests(/*bIncludingGPUShaders=*/false))
				{
					System->WaitForCompilationComplete(/*bIncludingGPUShaders=*/false, /*bShowProgress=*/false);
				}
				System->KillAllActiveCompilations();
			}

			OutError = FGraphDslError::Make(
				ErrorCodes::CompileFailed,
				EGraphDslErrorKind::ApplyFailed,
				FString::Printf(TEXT("Niagara compilation failed with %d error(s) (baseline had %d); transaction rolled back: %s"),
					CompileResult.Errors.Num(),
					BaselineErrors,
					*CompileResult.Errors[0]));
			for (int32 Idx = 1; Idx < CompileResult.Errors.Num(); ++Idx)
			{
				OutError.Items.Add({ ErrorCodes::CompileFailed, CompileResult.Errors[Idx], FString(), 0 });
			}
			return false;
		}

		return true;
	}

	void FNiagaraDslDomain::OnEndMutation(UObject* Asset, const FString& Scope, bool bSuccess, FNiagaraDslMutationScratch* Scratch)
	{
		if (!Asset)
		{
			return;
		}
		if (UNiagaraSystem* System = Cast<UNiagaraSystem>(Asset))
		{
			const bool bEmitterListChanged = Scratch ? Scratch->bEmitterListChanged : true;
			if (bSuccess)
			{
				Bridge::SyncOpenEditorViewModel(System, bEmitterListChanged);
			}
			else
			{
				if (System->HasOutstandingCompilationRequests(/*bIncludingGPUShaders=*/false))
				{
					System->WaitForCompilationComplete(/*bIncludingGPUShaders=*/false, /*bShowProgress=*/false);
				}
				System->KillAllActiveCompilations();
				Bridge::SyncOpenEditorViewModel(System, /*bEmitterListChanged=*/true);
			}
		}
		else if (UNiagaraEmitter* Emitter = Cast<UNiagaraEmitter>(Asset))
		{
			if (bSuccess)
			{
				Bridge::SyncDependentEmittersFromParent(*Emitter);
			}
		}
	}

	bool FNiagaraDslDomain::GetNodeSchema(UObject* Asset, const FString& NodeType, FGraphDslNodeSchema& OutSchema, FGraphDslError& OutError) const
	{
		// 1. Try Renderer subclass.
		if (UClass* RendererClass = Bridge::ResolveSubclassByName(NodeType, UNiagaraRendererProperties::StaticClass()))
		{
			return BuildClassSchema(RendererClass, OutSchema);
		}

		// 2. Try DataInterface subclass.
		if (UClass* DIClass = Bridge::ResolveSubclassByName(NodeType, UNiagaraDataInterface::StaticClass()))
		{
			return BuildClassSchema(DIClass, OutSchema);
		}

		// 2B. Try Stateless Module subclass (UNiagaraStatelessModule_*, reflected without Engine Internal headers).
		if (UClass* StatelessModuleBase = FindObject<UClass>(nullptr, TEXT("/Script/Niagara.NiagaraStatelessModule")))
		{
			if (UClass* StatelessClass = Bridge::ResolveSubclassByName(NodeType, StatelessModuleBase))
			{
				return BuildClassSchema(StatelessClass, OutSchema);
			}
		}

		// 2C. Try UNiagaraEffectType / UNiagaraSystem / UNiagaraDataChannel schema lookups.
		if (NodeType.Equals(TEXT("NiagaraEffectType"), ESearchCase::IgnoreCase)
			|| NodeType.Equals(TEXT("UNiagaraEffectType"), ESearchCase::IgnoreCase)
			|| NodeType.Equals(TEXT("effect-type"), ESearchCase::IgnoreCase))
		{
			return BuildClassSchema(UNiagaraEffectType::StaticClass(), OutSchema);
		}
		if (NodeType.Equals(TEXT("NiagaraSystem"), ESearchCase::IgnoreCase)
			|| NodeType.Equals(TEXT("UNiagaraSystem"), ESearchCase::IgnoreCase)
			|| NodeType.Equals(TEXT("system"), ESearchCase::IgnoreCase))
		{
			return BuildClassSchema(UNiagaraSystem::StaticClass(), OutSchema);
		}
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
		if (UClass* DcClass = Bridge::ResolveSubclassByName(NodeType, UNiagaraDataChannel::StaticClass()))
		{
			return BuildClassSchema(DcClass, OutSchema);
		}
#endif

		// 3. Try Module UNiagaraScript.
		auto CollectGraphScriptInputs = [](const UNiagaraScript* InScript, TArray<FDslForm>& InDecls, TArray<FString>& DeterminingKeys, TSet<FString>& SeenNames)
		{
			const UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(InScript->GetLatestSource());
			const UNiagaraGraph* Graph = Source ? Source->NodeGraph : nullptr;
			if (!Graph)
			{
				return;
			}
			for (const FNiagaraVariable& SwitchVar : Graph->FindStaticSwitchInputs())
			{
				const FString SwitchName = SwitchVar.GetName().ToString();
				if (!SeenNames.Contains(SwitchName))
				{
					SeenNames.Add(SwitchName);
					InDecls.Add(Schema::MakeDecl(SwitchName, BuildNiagaraInputTypeForm(SwitchVar.GetType())));
					DeterminingKeys.Add(SwitchName);
				}
			}
#if !WITH_NIAGARA_EXTERNAL_EDIT
			const UEdGraphSchema_Niagara* NiagaraSchema = GetDefault<UEdGraphSchema_Niagara>();
			UClass* MapGetClass = FindObject<UClass>(nullptr, TEXT("/Script/NiagaraEditor.NiagaraNodeParameterMapGet"));
			for (const UEdGraphNode* Node : Graph->Nodes)
			{
				if (!Node || !MapGetClass || !Node->IsA(MapGetClass))
				{
					continue;
				}
				for (const UEdGraphPin* Pin : Node->Pins)
				{
					if (!Pin || Pin->Direction != EGPD_Output)
					{
						continue;
					}
					const FString PinName = Pin->PinName.ToString();
					if (!PinName.StartsWith(TEXT("Module.")))
					{
						continue;
					}
					const FString ShortName = PinName.Mid(7);
					if (ShortName.IsEmpty() || SeenNames.Contains(ShortName))
					{
						continue;
					}
					const FNiagaraVariable Var = NiagaraSchema->PinToNiagaraVariable(Pin, /*bNeedsValue=*/false);
					if (!Var.IsValid())
					{
						continue;
					}
					SeenNames.Add(ShortName);
					InDecls.Add(Schema::MakeDecl(ShortName, BuildNiagaraInputTypeForm(Var.GetType())));
					if (Var.GetType().IsStatic())
					{
						DeterminingKeys.Add(ShortName);
					}
				}
			}
#endif
		};

		UNiagaraScript* Script = nullptr;
		FString ModErr;
		if (Bridge::ResolveScriptAsset(NodeType, ENiagaraScriptUsage::Module, Script, ModErr) && Script)
		{
			TArray<FDslForm> InDecls;
			TArray<FString> DeterminingKeys;
			TSet<FString> SeenNames;
			CollectGraphScriptInputs(Script, InDecls, DeterminingKeys, SeenNames);

#if WITH_NIAGARA_EXTERNAL_EDIT
			FNiagaraExt_ModuleSchema ModSchema;
			FNiagaraExternalEditContext Context;
			UNiagaraExternalEditUtilities::GetModuleSchema(Script, ModSchema, Context);
			if (Context.HasErrors())
			{
				OutError = FGraphDslError::Make(ErrorCodes::UnknownSchemaTarget, EGraphDslErrorKind::Internal, Context.Errors[0].ToString());
				return false;
			}
			for (const FNiagaraExt_StackInputSchema& InSchema : ModSchema.Inputs)
			{
				const FString Name = InSchema.Name.ToString();
				if (SeenNames.Contains(Name))
				{
					continue;
				}
				SeenNames.Add(Name);
				InDecls.Add(Schema::MakeDecl(Name, BuildNiagaraInputTypeForm(InSchema.Type)));
				if (InSchema.Type.IsStatic())
				{
					DeterminingKeys.Add(Name);
				}
			}
#endif

			OutSchema = Schema::MakeNodeSchema(Script->GetPathName(), MoveTemp(InDecls), {}, {}, MoveTemp(DeterminingKeys));
			return true;
		}

		// 4. Try Dynamic Input UNiagaraScript.
		FString DynErr;
		if (Bridge::ResolveScriptAsset(NodeType, ENiagaraScriptUsage::DynamicInput, Script, DynErr) && Script)
		{
			TArray<FDslForm> InDecls;
			TArray<FString> DeterminingKeys;
			TSet<FString> SeenNames;
			CollectGraphScriptInputs(Script, InDecls, DeterminingKeys, SeenNames);

#if WITH_NIAGARA_EXTERNAL_EDIT
			FNiagaraExt_DynamicInputSchema DynSchema;
			FNiagaraExternalEditContext Context;
			UNiagaraExternalEditUtilities::GetDynamicInputSchema(Script, DynSchema, Context);
			if (Context.HasErrors())
			{
				OutError = FGraphDslError::Make(ErrorCodes::UnknownSchemaTarget, EGraphDslErrorKind::Internal, Context.Errors[0].ToString());
				return false;
			}
			for (const FNiagaraExt_StackInputSchema& InSchema : DynSchema.Inputs)
			{
				const FString Name = InSchema.Name.ToString();
				if (SeenNames.Contains(Name))
				{
					continue;
				}
				SeenNames.Add(Name);
				InDecls.Add(Schema::MakeDecl(Name, BuildNiagaraInputTypeForm(InSchema.Type)));
				if (InSchema.Type.IsStatic())
				{
					DeterminingKeys.Add(Name);
				}
			}
#endif

			OutSchema = Schema::MakeNodeSchema(Script->GetPathName(), MoveTemp(InDecls), {}, {}, MoveTemp(DeterminingKeys));
			return true;
		}

		OutError = FGraphDslError::Make(
			ErrorCodes::UnknownSchemaTarget,
			EGraphDslErrorKind::BadArgs,
			FString::Printf(TEXT("Could not resolve '%s' as a Niagara Module, Dynamic Input, Renderer class, or DataInterface class. (%s)"),
				*NodeType, *ModErr));
		return false;
	}
}
