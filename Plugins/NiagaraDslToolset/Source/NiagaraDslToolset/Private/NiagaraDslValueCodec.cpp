#include "NiagaraDslValueCodec.h"

#include "NiagaraDslNiagaraBridge.h"
#include "NiagaraDslScratchPad.h"
#include "Curves/CurveBase.h"
#include "Curves/RichCurve.h"
#include "EdGraph/EdGraphPin.h"
#include "GraphDsl/DslValueForms.h"
#include "NiagaraDataInterface.h"
#include "NiagaraDataInterfaceColorCurve.h"
#include "NiagaraDataInterfaceCurve.h"
#include "NiagaraDataInterfaceCurveBase.h"
#include "NiagaraNodeFunctionCall.h"
#include "NiagaraNodeInput.h"
#include "NiagaraParameterBinding.h"
#include "NiagaraScript.h"
#include "NiagaraSimCache.h"
#include "NiagaraVariant.h"
#if WITH_NIAGARA_STATELESS
#include "Stateless/NiagaraStatelessDistribution.h"
#endif
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget.h"
#include "Materials/MaterialInterface.h"
#include "UObject/StructOnScope.h"
#include "ViewModels/NiagaraSystemViewModel.h"
#include "ViewModels/Stack/NiagaraStackFunctionInput.h"
#include "ViewModels/Stack/NiagaraStackGraphUtilities.h"

namespace UE::GraphDsl::NiagaraDsl::Codec
{
	namespace
	{
		bool ParseNumericArray(const FDslForm& Form, int32 ExpectedCount, TArray<double>& OutNums, FString& OutError)
		{
			if (!IsListLike(Form) || Form.Items.Num() != ExpectedCount)
			{
				OutError = FString::Printf(TEXT("Expected a %d-element numeric array, got %s."), ExpectedCount, *DescribeForm(Form));
				return false;
			}
			OutNums.Reset(ExpectedCount);
			for (const FDslForm& Elem : Form.Items)
			{
				if (!IsNumberForm(Elem))
				{
					OutError = FString::Printf(TEXT("Expected numeric element inside vector, got %s."), *DescribeForm(Elem));
					return false;
				}
				OutNums.Add(NumberValue(Elem));
			}
			return true;
		}

		double CleanFloatToDouble(float Value)
		{
			if (!FMath::IsFinite(Value))
			{
				return 0.0;
			}
			// Pick the shortest decimal representation that round-trips bit-identically back to 32-bit float.
			for (int32 Digits = 6; Digits <= 9; ++Digits)
			{
				const FString Text = FString::Printf(TEXT("%.*g"), Digits, static_cast<double>(Value));
				const double Candidate = FCString::Atod(*Text);
				if (static_cast<float>(Candidate) == Value)
				{
					return Candidate;
				}
			}
			return static_cast<double>(Value);
		}

		FDslForm MakeFloatArray(std::initializer_list<float> Values)
		{
			TArray<FDslForm> Items;
			Items.Reserve(Values.size());
			for (float V : Values)
			{
				Items.Add(FDslForm::MakeFloat(CleanFloatToDouble(V)));
			}
			return FDslForm::MakeArray(MoveTemp(Items));
		}

		FString InterpModeToString(ERichCurveInterpMode Mode)
		{
			switch (Mode)
			{
			case RCIM_Linear: return TEXT("Linear");
			case RCIM_Constant: return TEXT("Constant");
			case RCIM_Cubic: return TEXT("Cubic");
			default: return TEXT("Linear");
			}
		}

		bool StringToInterpMode(const FString& Str, ERichCurveInterpMode& OutMode)
		{
			if (Str.Equals(TEXT("Linear"), ESearchCase::IgnoreCase)) { OutMode = RCIM_Linear; return true; }
			if (Str.Equals(TEXT("Constant"), ESearchCase::IgnoreCase)) { OutMode = RCIM_Constant; return true; }
			if (Str.Equals(TEXT("Cubic"), ESearchCase::IgnoreCase) || Str.Equals(TEXT("Auto"), ESearchCase::IgnoreCase))
			{
				OutMode = RCIM_Cubic;
				return true;
			}
			return false;
		}

		bool ResolveEnumValueByName(const UEnum* Enum, const FDslForm& Form, int64& OutValue, FString& OutError)
		{
			if (!Enum)
			{
				OutError = TEXT("Missing UEnum definition.");
				return false;
			}
			if (Form.Kind == EDslFormKind::Int)
			{
				OutValue = Form.IntValue;
				return true;
			}
			if (Form.Kind != EDslFormKind::String && Form.Kind != EDslFormKind::Symbol)
			{
				OutError = FString::Printf(TEXT("Expected enum string for '%s', got %s."), *Enum->GetName(), *DescribeForm(Form));
				return false;
			}

			const FString& Target = Form.StringValue;
			const int32 NumEnums = Enum->NumEnums() - 1; // Exclude trailing _MAX.
			for (int32 Idx = 0; Idx < NumEnums; ++Idx)
			{
				const FString FullName = Enum->GetNameStringByIndex(Idx);
				const FString ShortName = Enum->GetNameStringByIndex(Idx);
				FString Unqualified = ShortName;
				int32 ColonIdx = INDEX_NONE;
				if (ShortName.FindLastChar(TEXT(':'), ColonIdx))
				{
					Unqualified = ShortName.Mid(ColonIdx + 1);
				}
				const FString Display = Enum->GetDisplayNameTextByIndex(Idx).ToString();

				if (Target.Equals(FullName, ESearchCase::IgnoreCase)
					|| Target.Equals(Unqualified, ESearchCase::IgnoreCase)
					|| Target.Equals(Display, ESearchCase::IgnoreCase))
				{
					OutValue = Enum->GetValueByIndex(Idx);
					return true;
				}
			}

			TArray<FString> ValidNames;
			for (int32 Idx = 0; Idx < NumEnums; ++Idx)
			{
				ValidNames.Add(Enum->GetNameStringByIndex(Idx));
			}
			OutError = FString::Printf(
				TEXT("Invalid enum value '%s' for '%s'. Valid values: [%s]"),
				*Target,
				*Enum->GetName(),
				*FString::Join(ValidNames, TEXT(", ")));
			return false;
		}

		FString EnumValueToCanonicalString(const UEnum* Enum, int64 Value)
		{
			if (!Enum)
			{
				return LexToString(Value);
			}
			FString Name = Enum->GetNameStringByValue(Value);
			int32 ColonIdx = INDEX_NONE;
			if (Name.FindLastChar(TEXT(':'), ColonIdx))
			{
				Name = Name.Mid(ColonIdx + 1);
			}
			// User-defined Blueprint enums (used heavily by Niagara modules) store internal names like
			// "NewEnumerator0"; prefer their stable authored display name (e.g. "Direct Set", "Non-Uniform").
			if (Name.StartsWith(TEXT("NewEnumerator")))
			{
				const int32 Idx = Enum->GetIndexByValue(Value);
				if (Idx != INDEX_NONE)
				{
					const FString Display = Enum->GetDisplayNameTextByIndex(Idx).ToString();
					if (!Display.IsEmpty())
					{
						return Display;
					}
				}
			}
			return Name;
		}

#if WITH_NIAGARA_STATELESS
		FString DistributionModeToString(ENiagaraDistributionMode Mode)
		{
			switch (Mode)
			{
			case ENiagaraDistributionMode::Array: return TEXT("Array");
			case ENiagaraDistributionMode::Binding: return TEXT("Binding");
			case ENiagaraDistributionMode::Expression: return TEXT("Expression");
			case ENiagaraDistributionMode::UniformConstant: return TEXT("UniformConstant");
			case ENiagaraDistributionMode::NonUniformConstant: return TEXT("NonUniformConstant");
			case ENiagaraDistributionMode::UniformRange: return TEXT("UniformRange");
			case ENiagaraDistributionMode::NonUniformRange: return TEXT("NonUniformRange");
			case ENiagaraDistributionMode::UniformCurve: return TEXT("UniformCurve");
			case ENiagaraDistributionMode::NonUniformCurve: return TEXT("NonUniformCurve");
			case ENiagaraDistributionMode::ColorGradient: return TEXT("ColorGradient");
			default: return TEXT("UniformConstant");
			}
		}

		bool StringToDistributionMode(const FString& Str, ENiagaraDistributionMode& OutMode)
		{
			if (Str.Equals(TEXT("Array"), ESearchCase::IgnoreCase)) { OutMode = ENiagaraDistributionMode::Array; return true; }
			if (Str.Equals(TEXT("Binding"), ESearchCase::IgnoreCase)) { OutMode = ENiagaraDistributionMode::Binding; return true; }
			if (Str.Equals(TEXT("Expression"), ESearchCase::IgnoreCase)) { OutMode = ENiagaraDistributionMode::Expression; return true; }
			if (Str.Equals(TEXT("UniformConstant"), ESearchCase::IgnoreCase)) { OutMode = ENiagaraDistributionMode::UniformConstant; return true; }
			if (Str.Equals(TEXT("NonUniformConstant"), ESearchCase::IgnoreCase)) { OutMode = ENiagaraDistributionMode::NonUniformConstant; return true; }
			if (Str.Equals(TEXT("UniformRange"), ESearchCase::IgnoreCase)) { OutMode = ENiagaraDistributionMode::UniformRange; return true; }
			if (Str.Equals(TEXT("NonUniformRange"), ESearchCase::IgnoreCase)) { OutMode = ENiagaraDistributionMode::NonUniformRange; return true; }
			if (Str.Equals(TEXT("UniformCurve"), ESearchCase::IgnoreCase)) { OutMode = ENiagaraDistributionMode::UniformCurve; return true; }
			if (Str.Equals(TEXT("NonUniformCurve"), ESearchCase::IgnoreCase)) { OutMode = ENiagaraDistributionMode::NonUniformCurve; return true; }
			if (Str.Equals(TEXT("ColorGradient"), ESearchCase::IgnoreCase)) { OutMode = ENiagaraDistributionMode::ColorGradient; return true; }
			return false;
		}
#endif

		FDslForm RaiseRichCurveToForm(const FRichCurve& Curve)
		{
			TArray<FDslForm> Items;
			Items.Add(FDslForm::MakeSymbol(TEXT("curve")));
			const TArray<FRichCurveKey>& Keys = Curve.GetConstRefOfKeys();
			if (Keys.Num() > 0)
			{
				const ERichCurveInterpMode FirstInterp = Keys[0].InterpMode;
				if (FirstInterp != RCIM_Linear)
				{
					Items.Add(FDslForm::MakeSymbol(TEXT(":interp")));
					Items.Add(FDslForm::MakeString(InterpModeToString(FirstInterp)));
				}
				for (const FRichCurveKey& Key : Keys)
				{
					TArray<FDslForm> KeyItems;
					KeyItems.Add(FDslForm::MakeFloat(CleanFloatToDouble(Key.Time)));
					KeyItems.Add(FDslForm::MakeFloat(CleanFloatToDouble(Key.Value)));
					const bool bHasCustomTangents = (Key.InterpMode == RCIM_Cubic && Key.TangentMode != RCTM_Auto && (Key.ArriveTangent != 0.f || Key.LeaveTangent != 0.f));
					if (Key.InterpMode != FirstInterp || bHasCustomTangents)
					{
						KeyItems.Add(FDslForm::MakeString(InterpModeToString(Key.InterpMode)));
						if (bHasCustomTangents)
						{
							KeyItems.Add(FDslForm::MakeFloat(CleanFloatToDouble(Key.ArriveTangent)));
							KeyItems.Add(FDslForm::MakeFloat(CleanFloatToDouble(Key.LeaveTangent)));
						}
					}
					Items.Add(FDslForm::MakeList(MoveTemp(KeyItems)));
				}
			}
			return FDslForm::MakeList(MoveTemp(Items));
		}

		bool LowerRichCurveFromForm(FRichCurve& OutCurve, const FDslForm& Form, FString& OutError)
		{
			if (!IsListForm(Form) || !Form.Head().Equals(TEXT("curve"), ESearchCase::CaseSensitive))
			{
				OutError = FString::Printf(TEXT("Expected (curve ...), got %s."), *DescribeForm(Form));
				return false;
			}
			ERichCurveInterpMode DefaultInterp = RCIM_Linear;
			TArray<const FDslForm*> KeyForms;
			for (int32 Idx = 1; Idx < Form.Items.Num(); ++Idx)
			{
				const FDslForm& Item = Form.Items[Idx];
				if (Item.IsKeyword())
				{
					if (Idx + 1 >= Form.Items.Num()) { OutError = TEXT("Missing keyword value in curve."); return false; }
					const FDslForm& Val = Form.Items[++Idx];
					if (Item.KeywordBody().Equals(TEXT("interp"), ESearchCase::IgnoreCase))
					{
						if (!StringToInterpMode(Val.StringValue, DefaultInterp))
						{
							OutError = FString::Printf(TEXT("Invalid curve :interp '%s'."), *DescribeForm(Val));
							return false;
						}
					}
				}
				else if (IsListForm(Item))
				{
					KeyForms.Add(&Item);
				}
			}

			OutCurve.Reset();
			for (const FDslForm* KeyForm : KeyForms)
			{
				if (KeyForm->Items.Num() < 2 || !IsNumberForm(KeyForm->Items[0]) || !IsNumberForm(KeyForm->Items[1]))
				{
					OutError = FString::Printf(TEXT("Invalid curve key %s."), *DescribeForm(*KeyForm));
					return false;
				}
				const FKeyHandle H = OutCurve.AddKey(static_cast<float>(NumberValue(KeyForm->Items[0])), static_cast<float>(NumberValue(KeyForm->Items[1])));
				ERichCurveInterpMode KeyInterp = DefaultInterp;
				if (KeyForm->Items.Num() >= 3 && !StringToInterpMode(KeyForm->Items[2].StringValue, KeyInterp))
				{
					OutError = FString::Printf(TEXT("Invalid key interp mode '%s'."), *DescribeForm(KeyForm->Items[2]));
					return false;
				}
				OutCurve.SetKeyInterpMode(H, KeyInterp);
				if (KeyForm->Items.Num() >= 5 && IsNumberForm(KeyForm->Items[3]) && IsNumberForm(KeyForm->Items[4]))
				{
					FRichCurveKey& Ref = OutCurve.GetKey(H);
					Ref.TangentMode = RCTM_Break;
					Ref.ArriveTangent = static_cast<float>(NumberValue(KeyForm->Items[3]));
					Ref.LeaveTangent = static_cast<float>(NumberValue(KeyForm->Items[4]));
				}
				else if (KeyInterp == RCIM_Cubic)
				{
					OutCurve.SetKeyTangentMode(H, RCTM_Auto);
				}
			}
			OutCurve.AutoSetTangents();
			return true;
		}

		bool ShouldSerializeDIProperty(const FProperty* Prop)
		{
			if (!Prop)
			{
				return false;
			}
			if (Prop->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_DisableEditOnInstance | CPF_EditConst))
			{
				return false;
			}
			return Prop->HasAnyPropertyFlags(CPF_Edit);
		}

		bool EncodeLocalBytesToForm(const FNiagaraTypeDefinition& TypeDef, const uint8* Data, int32 Size, FDslForm& OutForm)
		{
			if (!Data || Size <= 0)
			{
				return false;
			}
			if (TypeDef.IsEnum())
			{
				if (Size >= static_cast<int32>(sizeof(int32)))
				{
					int32 RawVal = 0;
					FMemory::Memcpy(&RawVal, Data, sizeof(int32));
					OutForm = FDslForm::MakeString(EnumValueToCanonicalString(TypeDef.GetEnum(), RawVal));
					return true;
				}
				return false;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetFloatDef())
			{
				float V = 0.f;
				FMemory::Memcpy(&V, Data, sizeof(float));
				OutForm = FDslForm::MakeFloat(CleanFloatToDouble(V));
				return true;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetIntDef())
			{
				int32 V = 0;
				FMemory::Memcpy(&V, Data, sizeof(int32));
				OutForm = FDslForm::MakeInt(V);
				return true;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetBoolDef())
			{
				FNiagaraBool V;
				FMemory::Memcpy(&V, Data, sizeof(FNiagaraBool));
				OutForm = FDslForm::MakeBool(V.GetValue());
				return true;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetVec2Def())
			{
				FVector2f V;
				FMemory::Memcpy(&V, Data, sizeof(FVector2f));
				OutForm = MakeFloatArray({ V.X, V.Y });
				return true;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetVec3Def() || TypeDef == FNiagaraTypeDefinition::GetPositionDef())
			{
				FVector3f V;
				FMemory::Memcpy(&V, Data, sizeof(FVector3f));
				OutForm = MakeFloatArray({ V.X, V.Y, V.Z });
				return true;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetVec4Def())
			{
				FVector4f V;
				FMemory::Memcpy(&V, Data, sizeof(FVector4f));
				OutForm = MakeFloatArray({ V.X, V.Y, V.Z, V.W });
				return true;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetQuatDef())
			{
				FQuat4f V;
				FMemory::Memcpy(&V, Data, sizeof(FQuat4f));
				OutForm = MakeFloatArray({ V.X, V.Y, V.Z, V.W });
				return true;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetColorDef())
			{
				FLinearColor V;
				FMemory::Memcpy(&V, Data, sizeof(FLinearColor));
				OutForm = MakeFloatArray({ V.R, V.G, V.B, V.A });
				return true;
			}
			if (const UScriptStruct* Struct = TypeDef.GetScriptStruct())
			{
				Props::FDslPropertyCodecHooks Hooks = BuildNiagaraPropertyCodecHooks();
				FString Err;
				if (Hooks.IsCustomStruct && Hooks.IsCustomStruct(Struct))
				{
					return Hooks.ReadCustomStruct(Struct, Data, OutForm) == Props::EReadResult::Value;
				}
				// Generic fallback via GraphDslPropertyCodec struct helper.
				FProperty* DummyProp = nullptr;
				(void)DummyProp;
				TArray<FDslForm> Items;
				Items.Add(FDslForm::MakeSymbol(TEXT("struct")));
				Props::FStructScratch DefaultScratch(*Struct);
				for (TFieldIterator<FProperty> It(Struct); It; ++It)
				{
					FProperty* Field = *It;
					if (!Field || Field->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated))
					{
						continue;
					}
					FDslForm FieldForm;
					const Props::EReadResult Res = Props::ReadPropertyValue(
						Field,
						Field->ContainerPtrToValuePtr<void>(Data),
						Field->ContainerPtrToValuePtr<void>(DefaultScratch.Get()),
						FieldForm,
						Err,
						&Hooks);
					if (Res == Props::EReadResult::Value)
					{
						Items.Add(Values::KeywordName(Field->GetName()));
						Items.Add(MoveTemp(FieldForm));
					}
				}
				OutForm = FDslForm::MakeList(MoveTemp(Items));
				return true;
			}
			return false;
		}

		bool DecodeFormToLocalBytes(const FNiagaraTypeDefinition& TypeDef, const FDslForm& Form, uint8* OutData, int32 Size, FString& OutError)
		{
			if (!OutData || Size <= 0)
			{
				OutError = TEXT("Target value buffer is null or empty.");
				return false;
			}
			if (TypeDef.IsEnum())
			{
				int64 EnumVal = 0;
				if (!ResolveEnumValueByName(TypeDef.GetEnum(), Form, EnumVal, OutError))
				{
					return false;
				}
				const int32 Val32 = static_cast<int32>(EnumVal);
				FMemory::Memcpy(OutData, &Val32, sizeof(int32));
				return true;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetFloatDef())
			{
				if (!IsNumberForm(Form))
				{
					OutError = FString::Printf(TEXT("Expected Float literal, got %s."), *DescribeForm(Form));
					return false;
				}
				const float V = static_cast<float>(NumberValue(Form));
				FMemory::Memcpy(OutData, &V, sizeof(float));
				return true;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetIntDef())
			{
				if (Form.Kind != EDslFormKind::Int)
				{
					OutError = FString::Printf(TEXT("Expected Int32 literal, got %s."), *DescribeForm(Form));
					return false;
				}
				const int32 V = static_cast<int32>(Form.IntValue);
				FMemory::Memcpy(OutData, &V, sizeof(int32));
				return true;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetBoolDef())
			{
				if (Form.Kind != EDslFormKind::Bool)
				{
					OutError = FString::Printf(TEXT("Expected Bool literal, got %s."), *DescribeForm(Form));
					return false;
				}
				FNiagaraBool V;
				V.SetValue(Form.bBoolValue);
				FMemory::Memcpy(OutData, &V, sizeof(FNiagaraBool));
				return true;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetVec2Def())
			{
				TArray<double> Nums;
				if (!ParseNumericArray(Form, 2, Nums, OutError)) return false;
				const FVector2f V(static_cast<float>(Nums[0]), static_cast<float>(Nums[1]));
				FMemory::Memcpy(OutData, &V, sizeof(FVector2f));
				return true;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetVec3Def() || TypeDef == FNiagaraTypeDefinition::GetPositionDef())
			{
				TArray<double> Nums;
				if (!ParseNumericArray(Form, 3, Nums, OutError)) return false;
				const FVector3f V(static_cast<float>(Nums[0]), static_cast<float>(Nums[1]), static_cast<float>(Nums[2]));
				FMemory::Memcpy(OutData, &V, sizeof(FVector3f));
				return true;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetVec4Def())
			{
				TArray<double> Nums;
				if (!ParseNumericArray(Form, 4, Nums, OutError)) return false;
				const FVector4f V(static_cast<float>(Nums[0]), static_cast<float>(Nums[1]), static_cast<float>(Nums[2]), static_cast<float>(Nums[3]));
				FMemory::Memcpy(OutData, &V, sizeof(FVector4f));
				return true;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetQuatDef())
			{
				TArray<double> Nums;
				if (!ParseNumericArray(Form, 4, Nums, OutError)) return false;
				const FQuat4f V(static_cast<float>(Nums[0]), static_cast<float>(Nums[1]), static_cast<float>(Nums[2]), static_cast<float>(Nums[3]));
				FMemory::Memcpy(OutData, &V, sizeof(FQuat4f));
				return true;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetColorDef())
			{
				TArray<double> Nums;
				if (!ParseNumericArray(Form, 4, Nums, OutError)) return false;
				const FLinearColor V(static_cast<float>(Nums[0]), static_cast<float>(Nums[1]), static_cast<float>(Nums[2]), static_cast<float>(Nums[3]));
				FMemory::Memcpy(OutData, &V, sizeof(FLinearColor));
				return true;
			}
			if (const UScriptStruct* Struct = TypeDef.GetScriptStruct())
			{
				if (Values::IsStructForm(Form))
				{
					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseStructPairs(Form, Pairs))
					{
						OutError = FString::Printf(TEXT("Malformed struct literal %s."), *DescribeForm(Form));
						return false;
					}
					Props::FDslPropertyCodecHooks Hooks = BuildNiagaraPropertyCodecHooks();
					for (const TPair<FString, const FDslForm*>& Pair : Pairs)
					{
						FProperty* Field = Struct->FindPropertyByName(FName(*Pair.Key));
						if (!Field)
						{
							OutError = FString::Printf(TEXT("Unknown field '%s' on struct '%s'."), *Pair.Key, *Struct->GetName());
							return false;
						}
						if (!Props::WritePropertyValue(Field, Field->ContainerPtrToValuePtr<void>(OutData), *Pair.Value, OutError, &Hooks))
						{
							return false;
						}
					}
					return true;
				}
			}

			OutError = FString::Printf(TEXT("Unsupported Niagara local value type '%s' for form %s."),
				*TypeDef.GetName(),
				*DescribeForm(Form));
			return false;
		}

		// Reads a UObject* default value from the function script's default input node without mutating the graph.
		UObject* GetObjectAssetDefaultNoMutate(UNiagaraStackFunctionInput& Input)
		{
			const UNiagaraNodeFunctionCall& FuncNode = Input.GetInputFunctionCallNode();
			if (UNiagaraScript* Script = FuncNode.FunctionScript)
			{
				(void)Script;
			}
			return nullptr;
		}

		FNiagaraParameterHandle MakeAliasedInputHandleCompat(const UNiagaraStackFunctionInput& Input, const UNiagaraNodeFunctionCall& OwningCall)
		{
			const FNiagaraParameterHandle RawHandle = Input.GetInputParameterHandle();
			if (RawHandle.IsModuleHandle())
			{
				return FNiagaraParameterHandle(FName(*OwningCall.GetFunctionName()), RawHandle.GetName());
			}
			return RawHandle;
		}

		bool ApplyDataInterfaceToStackInput(
			UNiagaraStackFunctionInput& Input,
			UClass* DIClass,
			TFunctionRef<bool(UNiagaraDataInterface*, FString&)> MutateFn,
			FString& OutError)
		{
			UNiagaraDataInterface* ExistingDI = Input.GetDataValueObject();
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 8)
			bool bOk = true;
			FString LambdaError;
			Input.SetDataInterfaceValueExternal(DIClass, [&](UNiagaraDataInterface* PlaceholderDI)
			{
				if (!PlaceholderDI)
				{
					bOk = false;
					LambdaError = TEXT("Null placeholder DataInterface.");
					return;
				}
				if (ExistingDI && ExistingDI->GetClass() == PlaceholderDI->GetClass())
				{
					ExistingDI->CopyTo(PlaceholderDI);
				}
				bOk = MutateFn(PlaceholderDI, LambdaError);
			});
			if (!bOk)
			{
				OutError = LambdaError;
			}
			return bOk;
#else
			UNiagaraNodeFunctionCall* OwningCall = const_cast<UNiagaraNodeFunctionCall*>(&Input.GetInputFunctionCallNode());
			if (!OwningCall)
			{
				OutError = TEXT("Missing owning function call node for DataInterface input.");
				return false;
			}
			const FNiagaraParameterHandle AliasedHandle = MakeAliasedInputHandleCompat(Input, *OwningCall);
			UEdGraphPin& OverridePin = FNiagaraStackGraphUtilities::GetOrCreateStackFunctionInputOverridePin(
				*OwningCall,
				AliasedHandle,
				Input.GetInputType(),
				FGuid(),
				FGuid());
			// Remove any stale linked input node on OverridePin so SetDataInterfaceValueForFunctionInput wires cleanly.
			if (OverridePin.LinkedTo.Num() > 0)
			{
				TArray<UEdGraphNode*> OldLinkedNodes;
				for (UEdGraphPin* LinkedPin : OverridePin.LinkedTo)
				{
					if (LinkedPin && LinkedPin->GetOwningNode())
					{
						OldLinkedNodes.AddUnique(LinkedPin->GetOwningNode());
					}
				}
				OverridePin.BreakAllPinLinks();
				if (UEdGraph* Graph = OwningCall->GetGraph())
				{
					for (UEdGraphNode* OldNode : OldLinkedNodes)
					{
						Graph->RemoveNode(OldNode);
					}
				}
			}
			UNiagaraDataInterface* NewDI = nullptr;
			FNiagaraStackGraphUtilities::SetDataInterfaceValueForFunctionInput(
				OverridePin,
				DIClass,
				AliasedHandle.GetParameterHandleString().ToString(),
				NewDI);
			if (!NewDI)
			{
				OutError = TEXT("Failed to create DataInterface override for function input.");
				return false;
			}
			if (ExistingDI && ExistingDI != NewDI && ExistingDI->GetClass() == NewDI->GetClass())
			{
				ExistingDI->CopyTo(NewDI);
			}
			const bool bOk = MutateFn(NewDI, OutError);
			if (bOk)
			{
				NewDI->Modify();
				FPropertyChangedEvent ChangeEvt(nullptr, EPropertyChangeType::ValueSet);
				NewDI->PostEditChangeProperty(ChangeEvt);
				NewDI->OnChanged().Broadcast();
				Input.RefreshChildren();
			}
			return bOk;
#endif
		}

		bool LowerDynamicInputForm(UNiagaraStackFunctionInput& Input, const FDslForm& Form, FString& OutError)
		{
			// Syntax: (dynamic `ShortName` [:script "/Full/Path"] :`ChildInput` value ...)
			if (Form.Items.Num() < 2 || !IsSymbolForm(Form.Items[1]))
			{
				OutError = FString::Printf(TEXT("Dynamic input must start with (dynamic `Name` ...), got %s."), *DescribeForm(Form));
				return false;
			}
			const FString ShortName = Form.Items[1].StringValue;

			TArray<TPair<FString, const FDslForm*>> Pairs;
			if (!Values::ParseKeywordPairs(Form, 2, Pairs))
			{
				OutError = FString::Printf(TEXT("Malformed keyword pairs in dynamic input '%s'."), *ShortName);
				return false;
			}

			FString ScriptSpec = ShortName;
			FString VersionSpec;
			TMap<FString, const FDslForm*> ChildInputForms;
			for (const TPair<FString, const FDslForm*>& Pair : Pairs)
			{
				// Bare `:script` and `:version` specify the dynamic input asset/version; everything else is a child input pin.
				if (Pair.Key.Equals(TEXT("script"), ESearchCase::CaseSensitive) && Pair.Value->Kind == EDslFormKind::String)
				{
					ScriptSpec = Pair.Value->StringValue;
				}
				else if (Pair.Key.Equals(TEXT("version"), ESearchCase::CaseSensitive) && (Pair.Value->Kind == EDslFormKind::String || Pair.Value->Kind == EDslFormKind::Symbol))
				{
					VersionSpec = Pair.Value->StringValue;
				}
				else
				{
					ChildInputForms.Add(Pair.Key, Pair.Value);
				}
			}

			UNiagaraScript* TargetScript = nullptr;
			UNiagaraSystem* ContextSystem = &Input.GetSystemViewModel()->GetSystem();
			if (!Bridge::ResolveScriptAsset(ScriptSpec, ENiagaraScriptUsage::DynamicInput, TargetScript, OutError, ContextSystem))
			{
				return false;
			}
			FGuid TargetVersionGuid;
			if (!Bridge::ResolveScriptVersionGuid(*TargetScript, VersionSpec, TargetVersionGuid, OutError))
			{
				return false;
			}

			const bool bAlreadySameDynamic =
				Input.GetValueMode() == UNiagaraStackFunctionInput::EValueMode::Dynamic
				&& Input.GetDynamicInputNode() != nullptr
				&& Input.GetDynamicInputNode()->FunctionScript == TargetScript
				&& (!TargetScript->IsVersioningEnabled() || Input.GetDynamicInputNode()->SelectedScriptVersion == TargetVersionGuid);

			if (!bAlreadySameDynamic)
			{
				Input.SetDynamicInput(TargetScript, FString(), TargetVersionGuid);
			}

			// Multi-pass convergence loop for child inputs (handles static switches & inline edit conditions inside DI).
			TSet<FString> AppliedKeys;
			constexpr int32 MaxPasses = 6;
			for (int32 Pass = 0; Pass < MaxPasses; ++Pass)
			{
				TArray<UNiagaraStackFunctionInput*> Children;
				Bridge::CollectDynamicInputChildren(Input, Children);

				bool bFlippedConditionOrSwitch = false;
				bool bAnyProgress = false;

				// Pass phase 1: static switches & inline edit conditions first.
				for (UNiagaraStackFunctionInput* Child : Children)
				{
					if (!Child) continue;
					const FString ChildName = Child->GetInputParameterHandle().GetName().ToString();
					if (const FDslForm* const* FoundForm = ChildInputForms.Find(ChildName))
					{
						if (AppliedKeys.Contains(ChildName)) continue;
						if (Child->IsStaticParameter() || Child->GetIsInlineEditConditionToggle())
						{
							if (!LowerStackInputValue(*Child, **FoundForm, OutError))
							{
								return false;
							}
							AppliedKeys.Add(ChildName);
							bFlippedConditionOrSwitch = true;
							bAnyProgress = true;
						}
					}
					else if (Child->GetHasEditCondition() && Child->GetShowEditConditionInline())
					{
						if (TOptional<FNiagaraVariable> CondVar = Child->GetEditConditionVariable())
						{
							const FString CondName = CondVar->GetName().ToString();
							if (const FDslForm* const* CondForm = ChildInputForms.Find(CondName))
							{
								if (!AppliedKeys.Contains(CondName))
								{
									if ((*CondForm)->Kind != EDslFormKind::Bool)
									{
										OutError = FString::Printf(TEXT("Edit condition '%s' requires a Bool literal."), *CondName);
										return false;
									}
									Child->SetEditConditionEnabled((*CondForm)->bBoolValue);
									AppliedKeys.Add(CondName);
									bFlippedConditionOrSwitch = true;
									bAnyProgress = true;
								}
							}
						}
					}
				}

				if (bFlippedConditionOrSwitch)
				{
					Input.RefreshChildren();
					continue;
				}

				// Pass phase 2: regular child inputs + reset omitted ones.
				for (UNiagaraStackFunctionInput* Child : Children)
				{
					if (!Child) continue;
					const FString ChildName = Child->GetInputParameterHandle().GetName().ToString();
					if (const FDslForm* const* FoundForm = ChildInputForms.Find(ChildName))
					{
						if (AppliedKeys.Contains(ChildName)) continue;
						if (!LowerStackInputValue(*Child, **FoundForm, OutError))
						{
							return false;
						}
						AppliedKeys.Add(ChildName);
						bAnyProgress = true;
					}
					else if (!IsStackInputAtDefault(*Child))
					{
						Child->Reset();
					}
				}

				if (!bAnyProgress || AppliedKeys.Num() == ChildInputForms.Num())
				{
					break;
				}
			}

			// Report any unrecognized child input key cleanly.
			for (const TPair<FString, const FDslForm*>& Pair : ChildInputForms)
			{
				if (!AppliedKeys.Contains(Pair.Key))
				{
					OutError = FString::Printf(TEXT("Unknown or hidden input '%s' on dynamic input '%s'."), *Pair.Key, *TargetScript->GetName());
					return false;
				}
			}
			return true;
		}
	}

	Props::FDslPropertyCodecHooks BuildNiagaraPropertyCodecHooks(
		const FNiagaraEmitterContext& ContextEmitter,
		ENiagaraRendererSourceDataMode SourceMode,
		bool bStaticIntParamBinding)
	{
		Props::FDslPropertyCodecHooks Hooks;

		Hooks.IsCustomStruct = [](const UScriptStruct* Struct) -> bool
		{
			if (!Struct) return false;
			return Struct == FNiagaraVariableAttributeBinding::StaticStruct()
				|| Struct == FNiagaraParameterBindingWithValue::StaticStruct()
				|| Struct == FNiagaraVariableDataInterfaceBinding::StaticStruct()
				|| Struct == FNiagaraTypeDefinitionHandle::StaticStruct()
				|| Struct == FNiagaraTypeDefinition::StaticStruct()
#if WITH_NIAGARA_STATELESS
				|| Struct == FNiagaraDistributionRangeInt::StaticStruct()
				|| Struct->IsChildOf(FNiagaraDistributionBase::StaticStruct())
#endif
				|| Struct == TBaseStructure<FIntPoint>::Get()
				|| Struct == FNiagaraTypeDefinition::GetVec2Def().GetScriptStruct()
				|| Struct == FNiagaraTypeDefinition::GetVec3Def().GetScriptStruct()
				|| Struct == FNiagaraTypeDefinition::GetVec4Def().GetScriptStruct()
				|| Struct == FNiagaraTypeDefinition::GetQuatDef().GetScriptStruct()
				|| Struct == FNiagaraTypeDefinition::GetPositionStruct()
				|| Struct == TBaseStructure<FLinearColor>::Get()
				|| Struct == FNiagaraTypeDefinition::GetFloatStruct()
				|| Struct == FNiagaraTypeDefinition::GetIntStruct()
				|| Struct == FNiagaraTypeDefinition::GetBoolStruct();
		};

		Hooks.ReadCustomStruct = [](const UScriptStruct* Struct, const void* StructPtr, FDslForm& OutForm) -> Props::EReadResult
		{
			if (Struct == FNiagaraVariableAttributeBinding::StaticStruct())
			{
				const FNiagaraVariableAttributeBinding& Binding = *static_cast<const FNiagaraVariableAttributeBinding*>(StructPtr);
				FName Name = Binding.GetName();
				if (Name.IsNone())
				{
					Name = Binding.GetParamMapBindableVariable().GetName();
				}
				if (Name.IsNone())
				{
					Name = Binding.GetDataSetBindableVariable().GetName();
				}
				OutForm = Name.IsNone() ? FDslForm::MakeSymbol(TEXT("null")) : Values::GraphName(Name.ToString());
				return Props::EReadResult::Value;
			}
			if (Struct == FNiagaraParameterBindingWithValue::StaticStruct())
			{
				const FNiagaraParameterBindingWithValue& Binding = *static_cast<const FNiagaraParameterBindingWithValue*>(StructPtr);
#if WITH_EDITORONLY_DATA
				const FName ParamName = !Binding.AliasedParameter.GetName().IsNone()
					? Binding.AliasedParameter.GetName()
					: Binding.ResolvedParameter.GetName();
#else
				const FName ParamName = Binding.ResolvedParameter.GetName();
#endif
				if (!ParamName.IsNone())
				{
					OutForm = FDslForm::MakeList({
						FDslForm::MakeSymbol(TEXT("link")),
						Values::GraphName(ParamName.ToString())
					});
					return Props::EReadResult::Value;
				}
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
				const TConstArrayView<uint8> DefBytes = Binding.GetDefaultValueArray();
#elif WITH_EDITORONLY_DATA
				const TConstArrayView<uint8> DefBytes = Binding.GetDefaultValueEditorOnly();
#else
				const TConstArrayView<uint8> DefBytes;
#endif
				if (DefBytes.Num() == 0)
				{
					OutForm = FDslForm::MakeSymbol(TEXT("null"));
					return Props::EReadResult::Value;
				}
#if WITH_EDITORONLY_DATA
				const TConstArrayView<FNiagaraTypeDefinition> AllowedTypes = Binding.GetAllowedTypeDefinitions();
				if (AllowedTypes.Num() > 0 && EncodeLocalBytesToForm(AllowedTypes[0], DefBytes.GetData(), DefBytes.Num(), OutForm))
				{
					return Props::EReadResult::Value;
				}
#endif
				if (DefBytes.Num() == sizeof(int32))
				{
					OutForm = FDslForm::MakeInt(Binding.GetDefaultValue<int32>());
					return Props::EReadResult::Value;
				}
				return Props::EReadResult::Unsupported;
			}
			if (Struct == FNiagaraVariableDataInterfaceBinding::StaticStruct())
			{
				const FNiagaraVariableDataInterfaceBinding& Binding = *static_cast<const FNiagaraVariableDataInterfaceBinding*>(StructPtr);
				const FName Name = Binding.BoundVariable.GetName();
				OutForm = Name.IsNone() ? FDslForm::MakeSymbol(TEXT("null")) : Values::GraphName(Name.ToString());
				return Props::EReadResult::Value;
			}
			if (Struct == FNiagaraTypeDefinitionHandle::StaticStruct())
			{
				// Never serialize process-local RegisteredTypeIndex integers; emit the canonical Niagara type name instead.
				const FNiagaraTypeDefinitionHandle& Handle = *static_cast<const FNiagaraTypeDefinitionHandle*>(StructPtr);
				const FNiagaraTypeDefinition& TypeDef = *Handle;
				if (!TypeDef.IsValid())
				{
					OutForm = FDslForm::MakeSymbol(TEXT("null"));
					return Props::EReadResult::Value;
				}
				OutForm = FDslForm::MakeString(NiagaraTypeDefToTypeName(TypeDef));
				return Props::EReadResult::Value;
			}
			if (Struct == FNiagaraTypeDefinition::StaticStruct())
			{
				const FNiagaraTypeDefinition& TypeDef = *static_cast<const FNiagaraTypeDefinition*>(StructPtr);
				if (!TypeDef.IsValid())
				{
					OutForm = FDslForm::MakeSymbol(TEXT("null"));
					return Props::EReadResult::Value;
				}
				OutForm = FDslForm::MakeString(NiagaraTypeDefToTypeName(TypeDef));
				return Props::EReadResult::Value;
			}
#if WITH_NIAGARA_STATELESS
			if (Struct == FNiagaraDistributionRangeInt::StaticStruct())
			{
				const FNiagaraDistributionRangeInt& D = *static_cast<const FNiagaraDistributionRangeInt*>(StructPtr);
				TArray<FDslForm> Items;
				Items.Add(FDslForm::MakeSymbol(TEXT("dist")));
				Items.Add(FDslForm::MakeSymbol(TEXT(":mode")));
				Items.Add(FDslForm::MakeString(DistributionModeToString(D.Mode)));
				if (D.Mode == ENiagaraDistributionMode::Binding)
				{
					Items.Add(FDslForm::MakeSymbol(TEXT(":binding")));
					Items.Add(Values::GraphName(D.ParameterBinding.GetName().ToString()));
				}
				else if (D.Mode == ENiagaraDistributionMode::UniformRange)
				{
					Items.Add(FDslForm::MakeSymbol(TEXT(":min")));
					Items.Add(FDslForm::MakeInt(D.Min));
					Items.Add(FDslForm::MakeSymbol(TEXT(":max")));
					Items.Add(FDslForm::MakeInt(D.Max));
				}
				else
				{
					Items.Add(FDslForm::MakeSymbol(TEXT(":min")));
					Items.Add(FDslForm::MakeInt(D.Min));
				}
				OutForm = FDslForm::MakeList(MoveTemp(Items));
				return Props::EReadResult::Value;
			}
			if (Struct->IsChildOf(FNiagaraDistributionBase::StaticStruct()))
			{
				const FNiagaraDistributionBase& D = *static_cast<const FNiagaraDistributionBase*>(StructPtr);
				TArray<FDslForm> Items;
				Items.Add(FDslForm::MakeSymbol(TEXT("dist")));
				Items.Add(FDslForm::MakeSymbol(TEXT(":mode")));
				Items.Add(FDslForm::MakeString(DistributionModeToString(D.Mode)));
#if WITH_EDITORONLY_DATA
				if (D.Mode == ENiagaraDistributionMode::Binding)
				{
					Items.Add(FDslForm::MakeSymbol(TEXT(":binding")));
					Items.Add(Values::GraphName(D.ParameterBinding.GetName().ToString()));
				}
				else if (D.Mode == ENiagaraDistributionMode::UniformCurve && D.ChannelCurves.Num() >= 1)
				{
					Items.Add(FDslForm::MakeSymbol(TEXT(":curve")));
					Items.Add(RaiseRichCurveToForm(D.ChannelCurves[0]));
				}
				else if (D.Mode == ENiagaraDistributionMode::ColorGradient && D.ChannelCurves.Num() >= 4)
				{
					TArray<float> Times;
					auto CollectTimes = [&Times](const FRichCurve& C)
					{
						for (const FRichCurveKey& K : C.GetConstRefOfKeys())
						{
							bool bFound = false;
							for (float T : Times) { if (FMath::IsNearlyEqual(T, K.Time, 1e-4f)) { bFound = true; break; } }
							if (!bFound) { Times.Add(K.Time); }
						}
					};
					for (int32 c = 0; c < 4; ++c) { CollectTimes(D.ChannelCurves[c]); }
					Times.Sort();
					auto SampleExact = [](const FRichCurve& C, float Time) -> float
					{
						for (const FRichCurveKey& K : C.GetConstRefOfKeys()) { if (FMath::IsNearlyEqual(K.Time, Time, 1e-4f)) return K.Value; }
						return C.Eval(Time, 1.f);
					};
					TArray<FDslForm> CCItems;
					CCItems.Add(FDslForm::MakeSymbol(TEXT("color-curve")));
					for (float T : Times)
					{
						CCItems.Add(FDslForm::MakeList({
							FDslForm::MakeFloat(CleanFloatToDouble(T)),
							MakeFloatArray({ SampleExact(D.ChannelCurves[0], T), SampleExact(D.ChannelCurves[1], T), SampleExact(D.ChannelCurves[2], T), SampleExact(D.ChannelCurves[3], T) })
						}));
					}
					Items.Add(FDslForm::MakeSymbol(TEXT(":color-curve")));
					Items.Add(FDslForm::MakeList(MoveTemp(CCItems)));
				}
				else if (D.Mode == ENiagaraDistributionMode::NonUniformCurve && D.ChannelCurves.Num() > 0)
				{
					TArray<FDslForm> CurveArr;
					for (const FRichCurve& C : D.ChannelCurves) { CurveArr.Add(RaiseRichCurveToForm(C)); }
					Items.Add(FDslForm::MakeSymbol(TEXT(":curves")));
					Items.Add(FDslForm::MakeArray(MoveTemp(CurveArr)));
				}
				else if (D.ChannelConstantsAndRanges.Num() > 0)
				{
					TArray<FDslForm> ValArr;
					ValArr.Reserve(D.ChannelConstantsAndRanges.Num());
					for (float V : D.ChannelConstantsAndRanges) { ValArr.Add(FDslForm::MakeFloat(CleanFloatToDouble(V))); }
					Items.Add(FDslForm::MakeSymbol(TEXT(":values")));
					Items.Add(FDslForm::MakeArray(MoveTemp(ValArr)));
				}

				if (D.GetInterpolationMode() != ENiagaraDistributionInterpolationMode::Linear)
				{
					Items.Add(FDslForm::MakeSymbol(TEXT(":interp")));
					Items.Add(FDslForm::MakeString(TEXT("None")));
				}
				if (D.GetAddressMode() != ENiagaraDistributionAddressMode::Clamp)
				{
					Items.Add(FDslForm::MakeSymbol(TEXT(":address")));
					Items.Add(FDslForm::MakeString(TEXT("Wrap")));
				}
				if (D.MaxLutSampleCount != 128)
				{
					Items.Add(FDslForm::MakeSymbol(TEXT(":max-lut")));
					Items.Add(FDslForm::MakeInt(D.MaxLutSampleCount));
				}
#endif
				OutForm = FDslForm::MakeList(MoveTemp(Items));
				return Props::EReadResult::Value;
			}
#endif
			if (Struct == TBaseStructure<FIntPoint>::Get())
			{
				const FIntPoint& P = *static_cast<const FIntPoint*>(StructPtr);
				OutForm = FDslForm::MakeArray({ FDslForm::MakeInt(P.X), FDslForm::MakeInt(P.Y) });
				return Props::EReadResult::Value;
			}
			if (Struct == FNiagaraTypeDefinition::GetVec2Def().GetScriptStruct())
			{
				const FVector2f& V = *static_cast<const FVector2f*>(StructPtr);
				OutForm = MakeFloatArray({ V.X, V.Y });
				return Props::EReadResult::Value;
			}
			if (Struct == FNiagaraTypeDefinition::GetVec3Def().GetScriptStruct() || Struct == FNiagaraTypeDefinition::GetPositionStruct())
			{
				const FVector3f& V = *static_cast<const FVector3f*>(StructPtr);
				OutForm = MakeFloatArray({ V.X, V.Y, V.Z });
				return Props::EReadResult::Value;
			}
			if (Struct == FNiagaraTypeDefinition::GetVec4Def().GetScriptStruct())
			{
				const FVector4f& V = *static_cast<const FVector4f*>(StructPtr);
				OutForm = MakeFloatArray({ V.X, V.Y, V.Z, V.W });
				return Props::EReadResult::Value;
			}
			if (Struct == FNiagaraTypeDefinition::GetQuatDef().GetScriptStruct())
			{
				const FQuat4f& V = *static_cast<const FQuat4f*>(StructPtr);
				OutForm = MakeFloatArray({ V.X, V.Y, V.Z, V.W });
				return Props::EReadResult::Value;
			}
			if (Struct == TBaseStructure<FLinearColor>::Get())
			{
				const FLinearColor& C = *static_cast<const FLinearColor*>(StructPtr);
				OutForm = MakeFloatArray({ C.R, C.G, C.B, C.A });
				return Props::EReadResult::Value;
			}
			if (Struct == FNiagaraTypeDefinition::GetFloatStruct())
			{
				const FNiagaraFloat& V = *static_cast<const FNiagaraFloat*>(StructPtr);
				OutForm = FDslForm::MakeFloat(CleanFloatToDouble(V.Value));
				return Props::EReadResult::Value;
			}
			if (Struct == FNiagaraTypeDefinition::GetIntStruct())
			{
				const FNiagaraInt32& V = *static_cast<const FNiagaraInt32*>(StructPtr);
				OutForm = FDslForm::MakeInt(V.Value);
				return Props::EReadResult::Value;
			}
			if (Struct == FNiagaraTypeDefinition::GetBoolStruct())
			{
				const FNiagaraBool& V = *static_cast<const FNiagaraBool*>(StructPtr);
				OutForm = FDslForm::MakeBool(V.GetValue());
				return Props::EReadResult::Value;
			}
			return Props::EReadResult::Unsupported;
		};

		Hooks.WriteCustomStruct = [ContextEmitter, SourceMode, bStaticIntParamBinding](const UScriptStruct* Struct, void* StructPtr, const FDslForm& Value, FString& OutError) -> bool
		{
			if (Struct == FNiagaraVariableAttributeBinding::StaticStruct())
			{
				FNiagaraVariableAttributeBinding& Binding = *static_cast<FNiagaraVariableAttributeBinding*>(StructPtr);
				if (IsSymbolNamed(Value, TEXT("null")))
				{
					Binding.SetValue(NAME_None, ContextEmitter, SourceMode);
					Binding.CacheValues(ContextEmitter, SourceMode);
					return true;
				}
				if (Value.Kind != EDslFormKind::Symbol && Value.Kind != EDslFormKind::String)
				{
					OutError = FString::Printf(TEXT("Expected attribute name for Niagara binding, got %s."), *DescribeForm(Value));
					return false;
				}
				Binding.SetValue(FName(*Value.StringValue), ContextEmitter, SourceMode);
				Binding.CacheValues(ContextEmitter, SourceMode);
				return true;
			}
			if (Struct == FNiagaraParameterBindingWithValue::StaticStruct())
			{
				FNiagaraParameterBindingWithValue& Binding = *static_cast<FNiagaraParameterBindingWithValue*>(StructPtr);
				FString ParamStr;
				const bool bIsExplicitLink = IsListForm(Value) && Value.Head().Equals(TEXT("link"), ESearchCase::CaseSensitive)
					&& Value.Items.Num() == 2 && (Value.Items[1].Kind == EDslFormKind::Symbol || Value.Items[1].Kind == EDslFormKind::String);
				if (bIsExplicitLink)
				{
					ParamStr = Value.Items[1].StringValue;
				}
				else if (Value.Kind == EDslFormKind::Symbol && !IsSymbolNamed(Value, TEXT("null")))
				{
					ParamStr = Value.StringValue;
				}
				if (!ParamStr.IsEmpty())
				{
					FNiagaraTypeDefinition ParamType = bStaticIntParamBinding
						? FNiagaraTypeDefinition::GetIntDef().ToStaticDef()
						: FNiagaraTypeDefinition::GetIntDef();
#if WITH_EDITORONLY_DATA
					const TConstArrayView<FNiagaraTypeDefinition> AllowedTypes = Binding.GetAllowedTypeDefinitions();
					if (AllowedTypes.Num() > 0 && !bStaticIntParamBinding)
					{
						ParamType = AllowedTypes[0];
					}
#endif
					const FNiagaraVariableBase VarBase(ParamType, FName(*ParamStr));
#if WITH_EDITORONLY_DATA
					Binding.AliasedParameter = VarBase;
#endif
					Binding.ResolvedParameter = VarBase;
					if (const UNiagaraEmitter* Emitter = Cast<UNiagaraEmitter>(ContextEmitter.Emitter))
					{
						Binding.OnRenameEmitter(Emitter->GetUniqueEmitterName());
					}
					return true;
				}

				Binding.SetToDefault();
#if WITH_EDITORONLY_DATA
				const TConstArrayView<FNiagaraTypeDefinition> AllowedTypes = Binding.GetAllowedTypeDefinitions();
				if (AllowedTypes.Num() > 0 && AllowedTypes[0].GetSize() > 0)
				{
					TArray<uint8> Bytes;
					Bytes.SetNumZeroed(AllowedTypes[0].GetSize());
					if (!DecodeFormToLocalBytes(AllowedTypes[0], Value, Bytes.GetData(), Bytes.Num(), OutError))
					{
						return false;
					}
					Binding.SetDefaultValueEditorOnly(TConstArrayView<uint8>(Bytes));
					return true;
				}
#endif
				if (Value.Kind == EDslFormKind::Int)
				{
					const int32 IntVal = static_cast<int32>(Value.IntValue);
					Binding.SetDefaultValueEditorOnly(TConstArrayView<uint8>(reinterpret_cast<const uint8*>(&IntVal), sizeof(int32)));
					return true;
				}
				OutError = FString::Printf(TEXT("Expected literal or (link `Param`) for Niagara parameter binding, got %s."), *DescribeForm(Value));
				return false;
			}
			if (Struct == FNiagaraVariableDataInterfaceBinding::StaticStruct())
			{
				FNiagaraVariableDataInterfaceBinding& Binding = *static_cast<FNiagaraVariableDataInterfaceBinding*>(StructPtr);
				if (IsSymbolNamed(Value, TEXT("null")))
				{
					Binding.BoundVariable.SetName(NAME_None);
					return true;
				}
				if (Value.Kind != EDslFormKind::Symbol && Value.Kind != EDslFormKind::String)
				{
					OutError = FString::Printf(TEXT("Expected DataInterface binding name (e.g. `Emitter.Grid2D`), got %s."), *DescribeForm(Value));
					return false;
				}
				Binding.BoundVariable.SetName(FName(*Value.StringValue));
				return true;
			}
			if (Struct == FNiagaraTypeDefinitionHandle::StaticStruct())
			{
				FNiagaraTypeDefinitionHandle& Handle = *static_cast<FNiagaraTypeDefinitionHandle*>(StructPtr);
				if (IsSymbolNamed(Value, TEXT("null")))
				{
					Handle = FNiagaraTypeDefinitionHandle();
					return true;
				}
				if (Values::IsStructForm(Value))
				{
					OutError = TEXT("FNiagaraTypeDefinitionHandle cannot use process-local (struct :RegisteredTypeIndex N); specify a canonical Niagara type name string (e.g. \"Float\", \"/Script/Engine.TextureRenderTarget2D\") or null.");
					return false;
				}
				if (Value.Kind != EDslFormKind::String && Value.Kind != EDslFormKind::Symbol)
				{
					OutError = FString::Printf(TEXT("Expected canonical Niagara type name string or null for FNiagaraTypeDefinitionHandle, got %s."), *DescribeForm(Value));
					return false;
				}
				FNiagaraTypeDefinition ResolvedType;
				if (!TypeNameToNiagaraTypeDef(Value.StringValue, ResolvedType, OutError))
				{
					return false;
				}
				if (!ResolvedType.IsValid())
				{
					OutError = FString::Printf(TEXT("Resolved Niagara type '%s' is invalid."), *Value.StringValue);
					return false;
				}
				Handle = FNiagaraTypeDefinitionHandle(ResolvedType);
				return true;
			}
			if (Struct == FNiagaraTypeDefinition::StaticStruct())
			{
				FNiagaraTypeDefinition& TypeDef = *static_cast<FNiagaraTypeDefinition*>(StructPtr);
				if (IsSymbolNamed(Value, TEXT("null")))
				{
					TypeDef = FNiagaraTypeDefinition();
					return true;
				}
				if (Value.Kind != EDslFormKind::String && Value.Kind != EDslFormKind::Symbol)
				{
					OutError = FString::Printf(TEXT("Expected canonical Niagara type name string or null for FNiagaraTypeDefinition, got %s."), *DescribeForm(Value));
					return false;
				}
				FNiagaraTypeDefinition ResolvedType;
				if (!TypeNameToNiagaraTypeDef(Value.StringValue, ResolvedType, OutError))
				{
					return false;
				}
				TypeDef = ResolvedType;
				return true;
			}
#if WITH_NIAGARA_STATELESS
			if (Struct == FNiagaraDistributionRangeInt::StaticStruct())
			{
				FNiagaraDistributionRangeInt& D = *static_cast<FNiagaraDistributionRangeInt*>(StructPtr);
				if (Value.Kind == EDslFormKind::Int)
				{
					D.InitConstant(static_cast<int32>(Value.IntValue));
					return true;
				}
				if (!IsListForm(Value) || !Value.Head().Equals(TEXT("dist"), ESearchCase::CaseSensitive))
				{
					OutError = FString::Printf(TEXT("Expected Int or (dist ...) for FNiagaraDistributionRangeInt, got %s."), *DescribeForm(Value));
					return false;
				}
				TArray<TPair<FString, const FDslForm*>> Pairs;
				if (!Values::ParseKeywordPairs(Value, 1, Pairs))
				{
					OutError = TEXT("Malformed keywords in (dist ...).");
					return false;
				}
				D.Mode = ENiagaraDistributionMode::UniformConstant;
				D.ParameterBinding = FNiagaraVariableBase();
				D.Min = 0;
				D.Max = 0;
				bool bHasMax = false;
				for (const auto& P : Pairs)
				{
					if (P.Key == TEXT("mode"))
					{
						if (!StringToDistributionMode(P.Value->StringValue, D.Mode))
						{
							OutError = FString::Printf(TEXT("Invalid distribution :mode '%s'."), *P.Value->StringValue);
							return false;
						}
					}
					else if (P.Key == TEXT("binding"))
					{
						D.ParameterBinding = FNiagaraVariableBase(FNiagaraTypeDefinition::GetIntDef(), FName(*P.Value->StringValue));
					}
					else if (P.Key == TEXT("min") && P.Value->Kind == EDslFormKind::Int)
					{
						D.Min = static_cast<int32>(P.Value->IntValue);
					}
					else if (P.Key == TEXT("max") && P.Value->Kind == EDslFormKind::Int)
					{
						D.Max = static_cast<int32>(P.Value->IntValue);
						bHasMax = true;
					}
					else if (P.Key == TEXT("values") && IsListLike(*P.Value) && P.Value->Items.Num() >= 1)
					{
						D.Min = static_cast<int32>(NumberValue(P.Value->Items[0]));
						if (P.Value->Items.Num() >= 2) { D.Max = static_cast<int32>(NumberValue(P.Value->Items[1])); bHasMax = true; }
					}
				}
				if (D.Mode == ENiagaraDistributionMode::UniformConstant && !bHasMax)
				{
					D.Max = D.Min;
				}
				return true;
			}
			if (Struct->IsChildOf(FNiagaraDistributionBase::StaticStruct()))
			{
				FNiagaraDistributionBase& D = *static_cast<FNiagaraDistributionBase*>(StructPtr);
#if WITH_EDITORONLY_DATA
				if (IsNumberForm(Value))
				{
					D.Mode = ENiagaraDistributionMode::UniformConstant;
					D.ChannelConstantsAndRanges = { static_cast<float>(NumberValue(Value)) };
					D.ChannelCurves.Reset();
					D.UpdateValuesFromDistribution();
					return true;
				}
				if (!IsListForm(Value) || !Value.Head().Equals(TEXT("dist"), ESearchCase::CaseSensitive))
				{
					OutError = FString::Printf(TEXT("Expected number or (dist ...) for '%s', got %s."), *Struct->GetName(), *DescribeForm(Value));
					return false;
				}
				TArray<TPair<FString, const FDslForm*>> Pairs;
				if (!Values::ParseKeywordPairs(Value, 1, Pairs))
				{
					OutError = TEXT("Malformed keywords in (dist ...).");
					return false;
				}

				D.Mode = ENiagaraDistributionMode::UniformConstant;
				D.SetInterpolationMode(ENiagaraDistributionInterpolationMode::Linear);
				D.SetAddressMode(ENiagaraDistributionAddressMode::Clamp);
				D.MaxLutSampleCount = 128;
				D.ParameterBinding = FNiagaraVariableBase();
				D.ChannelConstantsAndRanges.Reset();
				D.ChannelCurves.Reset();

				for (const auto& P : Pairs)
				{
					if (P.Key == TEXT("mode"))
					{
						if (!StringToDistributionMode(P.Value->StringValue, D.Mode))
						{
							OutError = FString::Printf(TEXT("Invalid distribution :mode '%s'."), *P.Value->StringValue);
							return false;
						}
					}
					else if (P.Key == TEXT("binding"))
					{
						D.ParameterBinding = FNiagaraVariableBase(D.GetBindingTypeDef(), FName(*P.Value->StringValue));
					}
					else if (P.Key == TEXT("values"))
					{
						if (!IsListLike(*P.Value)) { OutError = TEXT("Distribution :values must be a numeric array."); return false; }
						D.ChannelConstantsAndRanges.Reserve(P.Value->Items.Num());
						for (const FDslForm& Elem : P.Value->Items)
						{
							if (!IsNumberForm(Elem)) { OutError = TEXT("Non-numeric element in distribution :values."); return false; }
							D.ChannelConstantsAndRanges.Add(static_cast<float>(NumberValue(Elem)));
						}
					}
					else if (P.Key == TEXT("curve"))
					{
						FRichCurve C;
						if (!LowerRichCurveFromForm(C, *P.Value, OutError)) return false;
						D.ChannelCurves = { MoveTemp(C) };
					}
					else if (P.Key == TEXT("curves"))
					{
						if (!IsListLike(*P.Value)) { OutError = TEXT("Distribution :curves must be an array of (curve ...)."); return false; }
						D.ChannelCurves.Reset();
						for (const FDslForm& CF : P.Value->Items)
						{
							FRichCurve C;
							if (!LowerRichCurveFromForm(C, CF, OutError)) return false;
							D.ChannelCurves.Add(MoveTemp(C));
						}
					}
					else if (P.Key == TEXT("color-curve"))
					{
						if (!IsListForm(*P.Value) || !P.Value->Head().Equals(TEXT("color-curve"), ESearchCase::CaseSensitive))
						{
							OutError = TEXT("Distribution :color-curve expects (color-curve (t [r g b a]) ...).");
							return false;
						}
						D.ChannelCurves.SetNum(4);
						ERichCurveInterpMode DefInterp = RCIM_Linear;
						for (int32 i = 1; i < P.Value->Items.Num(); ++i)
						{
							const FDslForm& K = P.Value->Items[i];
							if (K.IsKeyword() && i + 1 < P.Value->Items.Num())
							{
								if (K.KeywordBody().Equals(TEXT("interp"), ESearchCase::IgnoreCase))
								{
									StringToInterpMode(P.Value->Items[++i].StringValue, DefInterp);
								}
								continue;
							}
							if (!IsListForm(K) || K.Items.Num() < 2 || !IsNumberForm(K.Items[0])) continue;
							TArray<double> RGBA;
							if (!ParseNumericArray(K.Items[1], 4, RGBA, OutError)) return false;
							const float Time = static_cast<float>(NumberValue(K.Items[0]));
							for (int32 c = 0; c < 4; ++c)
							{
								const FKeyHandle H = D.ChannelCurves[c].AddKey(Time, static_cast<float>(RGBA[c]));
								D.ChannelCurves[c].SetKeyInterpMode(H, DefInterp);
							}
						}
						for (int32 c = 0; c < 4; ++c) { D.ChannelCurves[c].AutoSetTangents(); }
					}
					else if (P.Key == TEXT("interp"))
					{
						D.SetInterpolationMode(P.Value->StringValue.Equals(TEXT("None"), ESearchCase::IgnoreCase)
							? ENiagaraDistributionInterpolationMode::None
							: ENiagaraDistributionInterpolationMode::Linear);
					}
					else if (P.Key == TEXT("address"))
					{
						D.SetAddressMode(P.Value->StringValue.Equals(TEXT("Wrap"), ESearchCase::IgnoreCase)
							? ENiagaraDistributionAddressMode::Wrap
							: ENiagaraDistributionAddressMode::Clamp);
					}
					else if (P.Key == TEXT("max-lut") && P.Value->Kind == EDslFormKind::Int)
					{
						D.MaxLutSampleCount = static_cast<int32>(P.Value->IntValue);
					}
				}
				D.UpdateValuesFromDistribution();
#endif
				return true;
			}
#endif
			if (Struct == TBaseStructure<FIntPoint>::Get())
			{
				if (!IsListLike(Value) || Value.Items.Num() != 2 || Value.Items[0].Kind != EDslFormKind::Int || Value.Items[1].Kind != EDslFormKind::Int)
				{
					OutError = FString::Printf(TEXT("Expected [X Y] IntPoint array, got %s."), *DescribeForm(Value));
					return false;
				}
				*static_cast<FIntPoint*>(StructPtr) = FIntPoint(static_cast<int32>(Value.Items[0].IntValue), static_cast<int32>(Value.Items[1].IntValue));
				return true;
			}
			if (Struct == FNiagaraTypeDefinition::GetVec2Def().GetScriptStruct())
			{
				TArray<double> Nums;
				if (!ParseNumericArray(Value, 2, Nums, OutError)) return false;
				*static_cast<FVector2f*>(StructPtr) = FVector2f(static_cast<float>(Nums[0]), static_cast<float>(Nums[1]));
				return true;
			}
			if (Struct == FNiagaraTypeDefinition::GetVec3Def().GetScriptStruct() || Struct == FNiagaraTypeDefinition::GetPositionStruct())
			{
				TArray<double> Nums;
				if (!ParseNumericArray(Value, 3, Nums, OutError)) return false;
				*static_cast<FVector3f*>(StructPtr) = FVector3f(static_cast<float>(Nums[0]), static_cast<float>(Nums[1]), static_cast<float>(Nums[2]));
				return true;
			}
			if (Struct == FNiagaraTypeDefinition::GetVec4Def().GetScriptStruct())
			{
				TArray<double> Nums;
				if (!ParseNumericArray(Value, 4, Nums, OutError)) return false;
				*static_cast<FVector4f*>(StructPtr) = FVector4f(static_cast<float>(Nums[0]), static_cast<float>(Nums[1]), static_cast<float>(Nums[2]), static_cast<float>(Nums[3]));
				return true;
			}
			if (Struct == FNiagaraTypeDefinition::GetQuatDef().GetScriptStruct())
			{
				TArray<double> Nums;
				if (!ParseNumericArray(Value, 4, Nums, OutError)) return false;
				*static_cast<FQuat4f*>(StructPtr) = FQuat4f(static_cast<float>(Nums[0]), static_cast<float>(Nums[1]), static_cast<float>(Nums[2]), static_cast<float>(Nums[3]));
				return true;
			}
			if (Struct == TBaseStructure<FLinearColor>::Get())
			{
				TArray<double> Nums;
				if (!ParseNumericArray(Value, 4, Nums, OutError)) return false;
				*static_cast<FLinearColor*>(StructPtr) = FLinearColor(static_cast<float>(Nums[0]), static_cast<float>(Nums[1]), static_cast<float>(Nums[2]), static_cast<float>(Nums[3]));
				return true;
			}
			if (Struct == FNiagaraTypeDefinition::GetFloatStruct())
			{
				if (!IsNumberForm(Value)) { OutError = TEXT("Expected Float."); return false; }
				static_cast<FNiagaraFloat*>(StructPtr)->Value = static_cast<float>(NumberValue(Value));
				return true;
			}
			if (Struct == FNiagaraTypeDefinition::GetIntStruct())
			{
				if (Value.Kind != EDslFormKind::Int) { OutError = TEXT("Expected Int32."); return false; }
				static_cast<FNiagaraInt32*>(StructPtr)->Value = static_cast<int32>(Value.IntValue);
				return true;
			}
			if (Struct == FNiagaraTypeDefinition::GetBoolStruct())
			{
				if (Value.Kind != EDslFormKind::Bool) { OutError = TEXT("Expected Bool."); return false; }
				static_cast<FNiagaraBool*>(StructPtr)->SetValue(Value.bBoolValue);
				return true;
			}
			OutError = FString::Printf(TEXT("Unhandled custom struct '%s'."), *Struct->GetName());
			return false;
		};

		Hooks.IsCustomStructAtDefault = [SourceMode](const UScriptStruct* Struct, const void* StructPtr, const void* DefaultPtr) -> TOptional<bool>
		{
			if (!StructPtr || !DefaultPtr)
			{
				return TOptional<bool>();
			}
			if (Struct == FNiagaraVariableAttributeBinding::StaticStruct())
			{
				const FNiagaraVariableAttributeBinding& A = *static_cast<const FNiagaraVariableAttributeBinding*>(StructPtr);
				const FNiagaraVariableAttributeBinding& B = *static_cast<const FNiagaraVariableAttributeBinding*>(DefaultPtr);
				return A.MatchesDefault(B, SourceMode);
			}
			if (Struct == FNiagaraParameterBindingWithValue::StaticStruct())
			{
				const FNiagaraParameterBindingWithValue& A = *static_cast<const FNiagaraParameterBindingWithValue*>(StructPtr);
				const FNiagaraParameterBindingWithValue& B = *static_cast<const FNiagaraParameterBindingWithValue*>(DefaultPtr);
				return A == B;
			}
			if (Struct == FNiagaraVariableDataInterfaceBinding::StaticStruct())
			{
				const FNiagaraVariableDataInterfaceBinding& A = *static_cast<const FNiagaraVariableDataInterfaceBinding*>(StructPtr);
				const FNiagaraVariableDataInterfaceBinding& B = *static_cast<const FNiagaraVariableDataInterfaceBinding*>(DefaultPtr);
				return A.BoundVariable.GetName() == B.BoundVariable.GetName();
			}
			if (Struct == FNiagaraTypeDefinitionHandle::StaticStruct())
			{
				const FNiagaraTypeDefinitionHandle& A = *static_cast<const FNiagaraTypeDefinitionHandle*>(StructPtr);
				const FNiagaraTypeDefinitionHandle& B = *static_cast<const FNiagaraTypeDefinitionHandle*>(DefaultPtr);
				return (*A) == (*B);
			}
			if (Struct == FNiagaraTypeDefinition::StaticStruct())
			{
				const FNiagaraTypeDefinition& A = *static_cast<const FNiagaraTypeDefinition*>(StructPtr);
				const FNiagaraTypeDefinition& B = *static_cast<const FNiagaraTypeDefinition*>(DefaultPtr);
				return A == B;
			}
#if WITH_NIAGARA_STATELESS
			if (Struct == FNiagaraDistributionRangeInt::StaticStruct())
			{
				const FNiagaraDistributionRangeInt& A = *static_cast<const FNiagaraDistributionRangeInt*>(StructPtr);
				const FNiagaraDistributionRangeInt& B = *static_cast<const FNiagaraDistributionRangeInt*>(DefaultPtr);
				return A.Mode == B.Mode && A.Min == B.Min && A.Max == B.Max && A.ParameterBinding == B.ParameterBinding;
			}
			if (Struct->IsChildOf(FNiagaraDistributionBase::StaticStruct()))
			{
#if WITH_EDITORONLY_DATA
				const FNiagaraDistributionBase& A = *static_cast<const FNiagaraDistributionBase*>(StructPtr);
				const FNiagaraDistributionBase& B = *static_cast<const FNiagaraDistributionBase*>(DefaultPtr);
				return A == B;
#endif
			}
#endif
			if (Struct == TBaseStructure<FIntPoint>::Get())
			{
				return *static_cast<const FIntPoint*>(StructPtr) == *static_cast<const FIntPoint*>(DefaultPtr);
			}
			return TOptional<bool>();
		};

		return Hooks;
	}

	bool TypeNameToNiagaraTypeDef(const FString& TypeName, FNiagaraTypeDefinition& OutTypeDef, FString& OutError)
	{
		if (TypeName.StartsWith(TEXT("Static:"), ESearchCase::IgnoreCase))
		{
			FNiagaraTypeDefinition BaseType;
			if (!TypeNameToNiagaraTypeDef(TypeName.Mid(7), BaseType, OutError))
			{
				return false;
			}
			OutTypeDef = BaseType.ToStaticDef();
			return true;
		}
		if (TypeName.Equals(TEXT("Float"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetFloatDef(); return true; }
		if (TypeName.Equals(TEXT("Double"), ESearchCase::IgnoreCase) || TypeName.Equals(TEXT("NiagaraDouble"), ESearchCase::IgnoreCase))
		{
			if (UScriptStruct* DoubleStruct = FindObject<UScriptStruct>(nullptr, TEXT("/Script/Niagara.NiagaraDouble")))
			{
				OutTypeDef = FNiagaraTypeDefinition(DoubleStruct, FNiagaraTypeDefinition::EAllowUnfriendlyStruct::Allow);
				return true;
			}
			OutTypeDef = FNiagaraTypeDefinition::GetFloatDef();
			return true;
		}
		if (TypeName.Equals(TEXT("Int"), ESearchCase::IgnoreCase) || TypeName.Equals(TEXT("Int32"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetIntDef(); return true; }
		if (TypeName.Equals(TEXT("Bool"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetBoolDef(); return true; }
		if (TypeName.Equals(TEXT("Vector2D"), ESearchCase::IgnoreCase) || TypeName.Equals(TEXT("Vector2f"), ESearchCase::IgnoreCase) || TypeName.Equals(TEXT("Vec2"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetVec2Def(); return true; }
		if (TypeName.Equals(TEXT("Vector2d"), ESearchCase::CaseSensitive)) { OutTypeDef = FNiagaraTypeDefinition(TBaseStructure<FVector2D>::Get(), FNiagaraTypeDefinition::EAllowUnfriendlyStruct::Allow); return true; }
		if (TypeName.Equals(TEXT("Vector"), ESearchCase::IgnoreCase) || TypeName.Equals(TEXT("Vector3f"), ESearchCase::IgnoreCase) || TypeName.Equals(TEXT("Vec3"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetVec3Def(); return true; }
		if (TypeName.Equals(TEXT("Vector3d"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition(TBaseStructure<FVector>::Get(), FNiagaraTypeDefinition::EAllowUnfriendlyStruct::Allow); return true; }
		if (TypeName.Equals(TEXT("Vector4"), ESearchCase::IgnoreCase) || TypeName.Equals(TEXT("Vector4f"), ESearchCase::IgnoreCase) || TypeName.Equals(TEXT("Vec4"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetVec4Def(); return true; }
		if (TypeName.Equals(TEXT("Vector4d"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition(TBaseStructure<FVector4>::Get(), FNiagaraTypeDefinition::EAllowUnfriendlyStruct::Allow); return true; }
		if (TypeName.Equals(TEXT("Quat"), ESearchCase::IgnoreCase) || TypeName.Equals(TEXT("Quat4f"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetQuatDef(); return true; }
		if (TypeName.Equals(TEXT("Quat4d"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition(TBaseStructure<FQuat>::Get(), FNiagaraTypeDefinition::EAllowUnfriendlyStruct::Allow); return true; }
		if (TypeName.Equals(TEXT("LinearColor"), ESearchCase::IgnoreCase) || TypeName.Equals(TEXT("Color"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetColorDef(); return true; }
		if (TypeName.Equals(TEXT("Position"), ESearchCase::IgnoreCase) || TypeName.Equals(TEXT("NiagaraPosition"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetPositionDef(); return true; }
		if (TypeName.Equals(TEXT("Matrix4"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetMatrix4Def(); return true; }
		if (TypeName.Equals(TEXT("ParameterMap"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetParameterMapDef(); return true; }
		if (TypeName.Equals(TEXT("Numeric"), ESearchCase::IgnoreCase) || TypeName.Equals(TEXT("GenericNumeric"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetGenericNumericDef(); return true; }
		if (TypeName.Equals(TEXT("Wildcard"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetWildcardDef(); return true; }
		if (TypeName.Equals(TEXT("Half"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetHalfDef(); return true; }
		if (TypeName.Equals(TEXT("HalfVec2"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetHalfVec2Def(); return true; }
		if (TypeName.Equals(TEXT("HalfVec3"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetHalfVec3Def(); return true; }
		if (TypeName.Equals(TEXT("HalfVec4"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetHalfVec4Def(); return true; }
		if (TypeName.Equals(TEXT("NiagaraID"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetIDDef(); return true; }
		if (TypeName.Equals(TEXT("NiagaraRandInfo"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition::GetRandInfoDef(); return true; }
		if (TypeName.Equals(TEXT("Object"), ESearchCase::IgnoreCase) || TypeName.Equals(TEXT("UObject"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition(UObject::StaticClass()); return true; }
		if (TypeName.Equals(TEXT("Material"), ESearchCase::IgnoreCase) || TypeName.Equals(TEXT("MaterialInterface"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition(UMaterialInterface::StaticClass()); return true; }
		if (TypeName.Equals(TEXT("StaticMesh"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition(UStaticMesh::StaticClass()); return true; }
		if (TypeName.Equals(TEXT("SkeletalMesh"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition(USkeletalMesh::StaticClass()); return true; }
		if (TypeName.Equals(TEXT("Texture"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition(UTexture::StaticClass()); return true; }
		if (TypeName.Equals(TEXT("Texture2D"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition(UTexture2D::StaticClass()); return true; }
		if (TypeName.Equals(TEXT("TextureRenderTarget"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition(UTextureRenderTarget::StaticClass()); return true; }
		if (TypeName.Equals(TEXT("SimCache"), ESearchCase::IgnoreCase)) { OutTypeDef = FNiagaraTypeDefinition(UNiagaraSimCache::StaticClass()); return true; }
		if (TypeName.Equals(TEXT("DataChannelAsset"), ESearchCase::IgnoreCase) || TypeName.Equals(TEXT("NiagaraDataChannelAsset"), ESearchCase::IgnoreCase))
		{
			if (UClass* NDCClass = Bridge::ResolveSubclassByName(TEXT("NiagaraDataChannelAsset"), UObject::StaticClass()))
			{
				OutTypeDef = FNiagaraTypeDefinition(NDCClass);
				return true;
			}
		}

		if (TypeName.StartsWith(TEXT("/")))
		{
			UObject* ResolvedObj = FindObject<UObject>(nullptr, *TypeName);
			if (!ResolvedObj)
			{
				ResolvedObj = StaticLoadObject(UObject::StaticClass(), nullptr, *TypeName, nullptr, LOAD_Quiet | LOAD_NoWarn);
			}
			if (UEnum* Enum = Cast<UEnum>(ResolvedObj))
			{
				OutTypeDef = FNiagaraTypeDefinition(Enum);
				return true;
			}
			if (UScriptStruct* Struct = Cast<UScriptStruct>(ResolvedObj))
			{
				if (Struct == FNiagaraTypeDefinition::GetParameterMapStruct()) { OutTypeDef = FNiagaraTypeDefinition::GetParameterMapDef(); return true; }
				if (Struct == FNiagaraTypeDefinition::GetGenericNumericStruct()) { OutTypeDef = FNiagaraTypeDefinition::GetGenericNumericDef(); return true; }
				if (Struct == FNiagaraTypeDefinition::GetWildcardStruct()) { OutTypeDef = FNiagaraTypeDefinition::GetWildcardDef(); return true; }
				if (Struct == FNiagaraTypeDefinition::GetHalfStruct()) { OutTypeDef = FNiagaraTypeDefinition::GetHalfDef(); return true; }
				if (Struct == FNiagaraTypeDefinition::GetHalfVec2Struct()) { OutTypeDef = FNiagaraTypeDefinition::GetHalfVec2Def(); return true; }
				if (Struct == FNiagaraTypeDefinition::GetHalfVec3Struct()) { OutTypeDef = FNiagaraTypeDefinition::GetHalfVec3Def(); return true; }
				if (Struct == FNiagaraTypeDefinition::GetHalfVec4Struct()) { OutTypeDef = FNiagaraTypeDefinition::GetHalfVec4Def(); return true; }
				if (Struct == FNiagaraTypeDefinition::GetIDStruct()) { OutTypeDef = FNiagaraTypeDefinition::GetIDDef(); return true; }
				if (Struct == FNiagaraTypeDefinition::GetRandInfoStruct()) { OutTypeDef = FNiagaraTypeDefinition::GetRandInfoDef(); return true; }
				if (Struct->GetPathName() == TEXT("/Script/Niagara.NiagaraDouble")
					|| Struct == TBaseStructure<FVector2D>::Get()
					|| Struct == TBaseStructure<FVector>::Get()
					|| Struct == TBaseStructure<FVector4>::Get()
					|| Struct == TBaseStructure<FQuat>::Get())
				{
					OutTypeDef = FNiagaraTypeDefinition(Struct, FNiagaraTypeDefinition::EAllowUnfriendlyStruct::Allow);
					return true;
				}
				const FNiagaraTypeDefinition DirectCandidate(Struct, FNiagaraTypeDefinition::EAllowUnfriendlyStruct::Allow);
				if (FNiagaraTypeRegistry::GetRegisteredTypes().Contains(DirectCandidate))
				{
					OutTypeDef = DirectCandidate;
					return true;
				}
				UScriptStruct* Friendly = FNiagaraTypeHelper::FindNiagaraFriendlyTopLevelStruct(Struct, ENiagaraStructConversion::UserFacing);
				if (!Friendly || !FNiagaraTypeHelper::IsNiagaraFriendlyTopLevelStruct(Friendly, ENiagaraStructConversion::UserFacing))
				{
					OutError = FString::Printf(TEXT("Struct '%s' is not a Niagara-compatible user-facing struct."), *TypeName);
					return false;
				}
				OutTypeDef = FNiagaraTypeDefinition(Friendly);
				if (!FNiagaraTypeRegistry::GetRegisteredTypes().Contains(OutTypeDef))
				{
					FNiagaraTypeRegistry::Register(OutTypeDef, ENiagaraTypeRegistryFlags::AllowAnyVariable | ENiagaraTypeRegistryFlags::AllowParameter | ENiagaraTypeRegistryFlags::IsUserDefined);
				}
				return true;
			}
			if (UClass* Class = Cast<UClass>(ResolvedObj))
			{
				OutTypeDef = FNiagaraTypeDefinition(Class);
				return true;
			}
		}

		// Allow short DataInterface or UObject class names (e.g. "NiagaraDataInterfaceCurve", "NiagaraDataInterfaceDataChannelRead").
		if (UClass* DIClass = Bridge::ResolveSubclassByName(TypeName, UNiagaraDataInterface::StaticClass()))
		{
			OutTypeDef = FNiagaraTypeDefinition(DIClass);
			return true;
		}
		if (UClass* ObjClass = Bridge::ResolveSubclassByName(TypeName, UObject::StaticClass()))
		{
			OutTypeDef = FNiagaraTypeDefinition(ObjClass);
			return true;
		}

		OutError = FString::Printf(
			TEXT("Unknown Niagara type '%s'. Supported: Float, Int32, Bool, Vector2D, Vector, Vector4, Quat, LinearColor, Position, Matrix4, MaterialInterface, StaticMesh, SkeletalMesh, Texture, Texture2D, DataChannelAsset, any DataInterface class name, or a full /Script/... Enum/Struct/Class path."),
			*TypeName);
		return false;
	}

	FString NiagaraTypeDefToTypeName(const FNiagaraTypeDefinition& TypeDef)
	{
		if (!TypeDef.IsValid()) return FString();
		if (TypeDef.IsStatic())
		{
			return FString::Printf(TEXT("Static:%s"), *NiagaraTypeDefToTypeName(TypeDef.RemoveStaticDef()));
		}
		if (TypeDef == FNiagaraTypeDefinition::GetFloatDef()) return TEXT("Float");
		if (TypeDef == FNiagaraTypeDefinition::GetIntDef()) return TEXT("Int32");
		if (TypeDef == FNiagaraTypeDefinition::GetBoolDef()) return TEXT("Bool");
		if (TypeDef == FNiagaraTypeDefinition::GetVec2Def()) return TEXT("Vector2D");
		if (TypeDef == FNiagaraTypeDefinition::GetVec3Def()) return TEXT("Vector");
		if (TypeDef == FNiagaraTypeDefinition::GetVec4Def()) return TEXT("Vector4");
		if (TypeDef == FNiagaraTypeDefinition::GetQuatDef()) return TEXT("Quat");
		if (TypeDef == FNiagaraTypeDefinition::GetColorDef()) return TEXT("LinearColor");
		if (TypeDef == FNiagaraTypeDefinition::GetPositionDef()) return TEXT("Position");
		if (TypeDef == FNiagaraTypeDefinition::GetMatrix4Def()) return TEXT("Matrix4");
		if (TypeDef == FNiagaraTypeDefinition::GetParameterMapDef()) return TEXT("ParameterMap");
		if (TypeDef == FNiagaraTypeDefinition::GetGenericNumericDef()) return TEXT("Numeric");
		if (TypeDef == FNiagaraTypeDefinition::GetWildcardDef()) return TEXT("Wildcard");
		if (TypeDef == FNiagaraTypeDefinition::GetHalfDef()) return TEXT("Half");
		if (TypeDef == FNiagaraTypeDefinition::GetHalfVec2Def()) return TEXT("HalfVec2");
		if (TypeDef == FNiagaraTypeDefinition::GetHalfVec3Def()) return TEXT("HalfVec3");
		if (TypeDef == FNiagaraTypeDefinition::GetHalfVec4Def()) return TEXT("HalfVec4");
		if (TypeDef == FNiagaraTypeDefinition::GetIDDef()) return TEXT("NiagaraID");
		if (TypeDef == FNiagaraTypeDefinition::GetRandInfoDef()) return TEXT("NiagaraRandInfo");
		if (TypeDef.IsEnum() && TypeDef.GetEnum()) return TypeDef.GetEnum()->GetPathName();
		// Always check IsDataInterface() before IsUObject().
		if (TypeDef.IsDataInterface() && TypeDef.GetClass()) return TypeDef.GetClass()->GetPathName();
		if (TypeDef.IsUObject() && TypeDef.GetClass()) return TypeDef.GetClass()->GetPathName();
		if (TypeDef.GetClass()) return TypeDef.GetClass()->GetPathName();
		if (const UScriptStruct* Struct = TypeDef.GetScriptStruct())
		{
			if (Struct->GetPathName() == TEXT("/Script/Niagara.NiagaraDouble")) return TEXT("Double");
			if (Struct == TBaseStructure<FVector2D>::Get()) return TEXT("Vector2d");
			if (Struct == TBaseStructure<FVector>::Get()) return TEXT("Vector3d");
			if (Struct == TBaseStructure<FVector4>::Get()) return TEXT("Vector4d");
			if (Struct == TBaseStructure<FQuat>::Get()) return TEXT("Quat4d");
			return Struct->GetPathName();
		}
		return TypeDef.GetName();
	}

	bool RaiseBytesValue(const FNiagaraTypeDefinition& TypeDef, const uint8* Data, int32 Size, FDslForm& OutForm)
	{
		return EncodeLocalBytesToForm(TypeDef, Data, Size, OutForm);
	}

	bool LowerBytesValue(const FNiagaraTypeDefinition& TypeDef, const FDslForm& Form, TArray<uint8>& OutBytes, FString& OutError)
	{
		const int32 Size = TypeDef.GetSize();
		if (Size <= 0)
		{
			OutError = FString::Printf(TEXT("Type '%s' has no byte payload."), *NiagaraTypeDefToTypeName(TypeDef));
			return false;
		}
		OutBytes.SetNumZeroed(Size);
		return DecodeFormToLocalBytes(TypeDef, Form, OutBytes.GetData(), OutBytes.Num(), OutError);
	}

	bool ParseObjectForm(const FDslForm& Form, UClass* ExpectedClass, UObject*& OutObject, FString& OutError)
	{
		OutObject = nullptr;
		const FDslForm* PathForm = &Form;
		if (IsListForm(Form) && Form.Head().Equals(TEXT("object"), ESearchCase::CaseSensitive))
		{
			if (Form.Items.Num() != 2)
			{
				OutError = FString::Printf(TEXT("Expected (object \"/Path.Asset\") or (object null), got %s."), *DescribeForm(Form));
				return false;
			}
			PathForm = &Form.Items[1];
		}

		if (IsSymbolNamed(*PathForm, TEXT("null")))
		{
			OutObject = nullptr;
			return true;
		}
		if (PathForm->Kind != EDslFormKind::String && PathForm->Kind != EDslFormKind::Symbol)
		{
			OutError = FString::Printf(TEXT("Object asset path must be a string or null, got %s."), *DescribeForm(*PathForm));
			return false;
		}
		UObject* Loaded = LoadObject<UObject>(nullptr, *PathForm->StringValue);
		if (!Loaded)
		{
			OutError = FString::Printf(TEXT("Failed to load UObject asset '%s'."), *PathForm->StringValue);
			return false;
		}
		if (ExpectedClass && !Loaded->IsA(ExpectedClass))
		{
			OutError = FString::Printf(TEXT("Asset '%s' (class '%s') is not compatible with expected class '%s'."),
				*PathForm->StringValue, *Loaded->GetClass()->GetName(), *ExpectedClass->GetName());
			return false;
		}
		OutObject = Loaded;
		return true;
	}

	bool LowerDataInterfaceForm(
		UNiagaraDataInterface& TargetDI,
		const FDslForm& Form,
		bool bResetOmittedToCDO,
		FString& OutError)
	{
		if (!IsListForm(Form))
		{
			OutError = FString::Printf(TEXT("DataInterface '%s' expects (curve ...), (color-curve ...), or (di ...), got %s."),
				*TargetDI.GetClass()->GetName(), *DescribeForm(Form));
			return false;
		}
		const FString Head = Form.Head();
		if (Head.Equals(TEXT("curve"), ESearchCase::CaseSensitive))
		{
			UNiagaraDataInterfaceCurve* CurveDI = Cast<UNiagaraDataInterfaceCurve>(&TargetDI);
			if (!CurveDI)
			{
				OutError = FString::Printf(TEXT("DataInterface '%s' is not a UNiagaraDataInterfaceCurve."), *TargetDI.GetClass()->GetName());
				return false;
			}
			return LowerFloatCurveForm(*CurveDI, Form, OutError);
		}
		if (Head.Equals(TEXT("color-curve"), ESearchCase::CaseSensitive))
		{
			UNiagaraDataInterfaceColorCurve* ColorCurveDI = Cast<UNiagaraDataInterfaceColorCurve>(&TargetDI);
			if (!ColorCurveDI)
			{
				OutError = FString::Printf(TEXT("DataInterface '%s' is not a UNiagaraDataInterfaceColorCurve."), *TargetDI.GetClass()->GetName());
				return false;
			}
			return LowerColorCurveForm(*ColorCurveDI, Form, OutError);
		}
		if (!Head.Equals(TEXT("di"), ESearchCase::CaseSensitive))
		{
			OutError = FString::Printf(TEXT("Expected (di ...), (curve ...), or (color-curve ...) for DataInterface '%s', got %s."),
				*TargetDI.GetClass()->GetName(), *DescribeForm(Form));
			return false;
		}

		TArray<TPair<FString, const FDslForm*>> Pairs;
		if (!Values::ParseKeywordPairs(Form, 1, Pairs))
		{
			OutError = FString::Printf(TEXT("Malformed keyword pairs in (di ...) for '%s'."), *TargetDI.GetClass()->GetName());
			return false;
		}

		TargetDI.Modify();
		Props::FDslPropertyCodecHooks Hooks = BuildNiagaraPropertyCodecHooks();

		TMap<FString, const FDslForm*> KeyMap;
		for (const auto& P : Pairs) { KeyMap.Add(P.Key, P.Value); }

		if (bResetOmittedToCDO)
		{
			const UObject* CDO = TargetDI.GetClass()->GetDefaultObject();
			for (TFieldIterator<FProperty> It(TargetDI.GetClass()); It; ++It)
			{
				FProperty* Prop = *It;
				if (!ShouldSerializeDIProperty(Prop)) continue;
				if (!KeyMap.Contains(Prop->GetName()))
				{
					Prop->CopyCompleteValue(
						Prop->ContainerPtrToValuePtr<void>(&TargetDI),
						Prop->ContainerPtrToValuePtr<const void>(CDO));
				}
			}
		}

		for (const TPair<FString, const FDslForm*>& Pair : Pairs)
		{
			FProperty* Prop = TargetDI.GetClass()->FindPropertyByName(FName(*Pair.Key));
			if (!Prop || !ShouldSerializeDIProperty(Prop))
			{
				OutError = FString::Printf(TEXT("Unknown or non-editable property '%s' on DataInterface '%s'."),
					*Pair.Key, *TargetDI.GetClass()->GetName());
				return false;
			}
			if (!Props::WriteProperty(&TargetDI, Prop, *Pair.Value, OutError, &Hooks))
			{
				return false;
			}
			// Essential for NDC (UNiagaraDataInterfaceDataChannelRead/Write::InitAccessContext) and other DIs.
			FPropertyChangedEvent PropEvt(Prop, EPropertyChangeType::ValueSet);
			TargetDI.PostEditChangeProperty(PropEvt);
		}
		if (UNiagaraDataInterfaceCurveBase* CurveBase = Cast<UNiagaraDataInterfaceCurveBase>(&TargetDI))
		{
			CurveBase->UpdateLUT();
		}
		return true;
	}

	bool RaiseVariantValue(const FNiagaraTypeDefinition& TypeDef, const FNiagaraVariant& Variant, FDslForm& OutForm)
	{
		if (Variant.GetMode() == ENiagaraVariantMode::Bytes)
		{
			return EncodeLocalBytesToForm(TypeDef, Variant.GetBytes(), Variant.GetNumBytes(), OutForm);
		}
		if (Variant.GetMode() == ENiagaraVariantMode::Object)
		{
			UObject* Obj = Variant.GetUObject();
			OutForm = FDslForm::MakeList({
				FDslForm::MakeSymbol(TEXT("object")),
				Obj ? FDslForm::MakeString(Obj->GetPathName()) : FDslForm::MakeSymbol(TEXT("null"))
			});
			return true;
		}
		if (Variant.GetMode() == ENiagaraVariantMode::DataInterface)
		{
			if (UNiagaraDataInterface* DI = Variant.GetDataInterface())
			{
				return RaiseDataInterfaceValue(*DI, OutForm);
			}
		}
		return false;
	}

	bool LowerVariantValue(const FNiagaraTypeDefinition& TypeDef, const FDslForm& Form, FNiagaraVariant& OutVariant, FString& OutError)
	{
		const int32 Size = TypeDef.GetSize();
		if (Size <= 0)
		{
			OutError = FString::Printf(TEXT("Type '%s' cannot be initialized from a literal variant in L0."), *NiagaraTypeDefToTypeName(TypeDef));
			return false;
		}
		TArray<uint8> Bytes;
		Bytes.SetNumZeroed(Size);
		if (!DecodeFormToLocalBytes(TypeDef, Form, Bytes.GetData(), Bytes.Num(), OutError))
		{
			return false;
		}
		OutVariant.SetBytes(Bytes.GetData(), Bytes.Num());
		return true;
	}

	bool LowerDefaultValueString(const FNiagaraTypeDefinition& TypeDef, const FDslForm& Form, FString& OutDefaultString, FString& OutError)
	{
		const int32 Size = TypeDef.GetSize();
		if (Size <= 0)
		{
			OutError = FString::Printf(TEXT("Type '%s' has no byte size for set-params default."), *NiagaraTypeDefToTypeName(TypeDef));
			return false;
		}
		TArray<uint8> Bytes;
		Bytes.SetNumZeroed(Size);
		if (!DecodeFormToLocalBytes(TypeDef, Form, Bytes.GetData(), Bytes.Num(), OutError))
		{
			return false;
		}
		if (const UScriptStruct* Struct = TypeDef.GetScriptStruct())
		{
			Struct->ExportText(OutDefaultString, Bytes.GetData(), nullptr, nullptr, PPF_None, nullptr);
			return true;
		}
		if (TypeDef.IsEnum())
		{
			int32 Val = 0;
			FMemory::Memcpy(&Val, Bytes.GetData(), sizeof(int32));
			OutDefaultString = LexToString(Val);
			return true;
		}
		OutError = FString::Printf(TEXT("Cannot export default value string for type '%s'."), *NiagaraTypeDefToTypeName(TypeDef));
		return false;
	}

	bool IsStackInputAtDefault(UNiagaraStackFunctionInput& Input)
	{
		const UNiagaraStackFunctionInput::EValueMode Mode = Input.GetValueMode();
		if (Mode == UNiagaraStackFunctionInput::EValueMode::ObjectAsset)
		{
			// UE 5.9 CanReset() has an inverted == bug for ObjectAsset (NiagaraStackFunctionInput.cpp:2493).
			// Rely on HasOverridenContent() and non-null override check instead.
			if (!Input.HasOverridenContent())
			{
				return true;
			}
			UObject* CurrentObj = Input.GetObjectAssetValue();
			UObject* DefaultObj = GetObjectAssetDefaultNoMutate(Input);
			return CurrentObj == DefaultObj && !Input.HasOverridenContent();
		}
		return !Input.CanReset();
	}

	bool RaiseDataInterfaceValue(UNiagaraDataInterface& DI, FDslForm& OutForm)
	{
		if (UNiagaraDataInterfaceCurve* FloatCurve = Cast<UNiagaraDataInterfaceCurve>(&DI))
		{
			TArray<FDslForm> Items;
			Items.Add(FDslForm::MakeSymbol(TEXT("curve")));
#if WITH_EDITORONLY_DATA
			if (FloatCurve->CurveAsset != nullptr)
			{
				Items.Add(FDslForm::MakeSymbol(TEXT(":asset")));
				Items.Add(FDslForm::MakeString(FloatCurve->CurveAsset->GetPathName()));
			}
			else
#endif
			{
				const TArray<FRichCurveKey>& Keys = FloatCurve->Curve.GetConstRefOfKeys();
				if (Keys.Num() > 0)
				{
					const ERichCurveInterpMode FirstInterp = Keys[0].InterpMode;
					if (FirstInterp != RCIM_Linear)
					{
						Items.Add(FDslForm::MakeSymbol(TEXT(":interp")));
						Items.Add(FDslForm::MakeString(InterpModeToString(FirstInterp)));
					}
					for (const FRichCurveKey& Key : Keys)
					{
						TArray<FDslForm> KeyItems;
						KeyItems.Add(FDslForm::MakeFloat(CleanFloatToDouble(Key.Time)));
						KeyItems.Add(FDslForm::MakeFloat(CleanFloatToDouble(Key.Value)));
						const bool bHasCustomTangents = (Key.InterpMode == RCIM_Cubic && Key.TangentMode != RCTM_Auto && (Key.ArriveTangent != 0.f || Key.LeaveTangent != 0.f));
						if (Key.InterpMode != FirstInterp || bHasCustomTangents)
						{
							KeyItems.Add(FDslForm::MakeString(InterpModeToString(Key.InterpMode)));
							if (bHasCustomTangents)
							{
								KeyItems.Add(FDslForm::MakeFloat(CleanFloatToDouble(Key.ArriveTangent)));
								KeyItems.Add(FDslForm::MakeFloat(CleanFloatToDouble(Key.LeaveTangent)));
							}
						}
						Items.Add(FDslForm::MakeList(MoveTemp(KeyItems)));
					}
				}
			}
			OutForm = FDslForm::MakeList(MoveTemp(Items));
			return true;
		}

		if (UNiagaraDataInterfaceColorCurve* ColorCurve = Cast<UNiagaraDataInterfaceColorCurve>(&DI))
		{
			TArray<FDslForm> Items;
			Items.Add(FDslForm::MakeSymbol(TEXT("color-curve")));
#if WITH_EDITORONLY_DATA
			if (ColorCurve->CurveAsset != nullptr)
			{
				Items.Add(FDslForm::MakeSymbol(TEXT(":asset")));
				Items.Add(FDslForm::MakeString(ColorCurve->CurveAsset->GetPathName()));
			}
			else
#endif
			{
				// Gather sorted union of key times across Red, Green, Blue, Alpha channels.
				TArray<float> Times;
				auto CollectTimes = [&Times](const FRichCurve& C)
				{
					for (const FRichCurveKey& K : C.GetConstRefOfKeys())
					{
						bool bFound = false;
						for (float T : Times)
						{
							if (FMath::IsNearlyEqual(T, K.Time, 1e-4f))
							{
								bFound = true;
								break;
							}
						}
						if (!bFound)
						{
							Times.Add(K.Time);
						}
					}
				};
				CollectTimes(ColorCurve->RedCurve);
				CollectTimes(ColorCurve->GreenCurve);
				CollectTimes(ColorCurve->BlueCurve);
				CollectTimes(ColorCurve->AlphaCurve);
				Times.Sort();

				ERichCurveInterpMode FirstInterp = RCIM_Linear;
				if (ColorCurve->RedCurve.GetNumKeys() > 0)
				{
					FirstInterp = ColorCurve->RedCurve.GetConstRefOfKeys()[0].InterpMode;
				}
				if (FirstInterp != RCIM_Linear)
				{
					Items.Add(FDslForm::MakeSymbol(TEXT(":interp")));
					Items.Add(FDslForm::MakeString(InterpModeToString(FirstInterp)));
				}

				auto SampleCurveExact = [](const FRichCurve& C, float Time) -> float
				{
					for (const FRichCurveKey& K : C.GetConstRefOfKeys())
					{
						if (FMath::IsNearlyEqual(K.Time, Time, 1e-4f))
						{
							return K.Value;
						}
					}
					return C.Eval(Time, 1.f);
				};

				for (float T : Times)
				{
					const float R = SampleCurveExact(ColorCurve->RedCurve, T);
					const float G = SampleCurveExact(ColorCurve->GreenCurve, T);
					const float B = SampleCurveExact(ColorCurve->BlueCurve, T);
					const float A = SampleCurveExact(ColorCurve->AlphaCurve, T);
					Items.Add(FDslForm::MakeList({
						FDslForm::MakeFloat(CleanFloatToDouble(T)),
						MakeFloatArray({ R, G, B, A })
					}));
				}
			}
			OutForm = FDslForm::MakeList(MoveTemp(Items));
			return true;
		}

		// Generic DataInterface: serialize only non-default editable UProperties.
		TArray<FDslForm> Items;
		Items.Add(FDslForm::MakeSymbol(TEXT("di")));
		const UObject* CDO = DI.GetClass()->GetDefaultObject();
		Props::FDslPropertyCodecHooks Hooks = BuildNiagaraPropertyCodecHooks();
		FString Err;
		for (TFieldIterator<FProperty> It(DI.GetClass()); It; ++It)
		{
			FProperty* Prop = *It;
			if (!ShouldSerializeDIProperty(Prop))
			{
				continue;
			}
			FDslForm PropForm;
			const Props::EReadResult Res = Props::ReadProperty(&DI, Prop, CDO, PropForm, Err, &Hooks);
			if (Res == Props::EReadResult::Value)
			{
				Items.Add(Values::KeywordName(Prop->GetName()));
				Items.Add(MoveTemp(PropForm));
			}
		}
		OutForm = FDslForm::MakeList(MoveTemp(Items));
		return true;
	}

	bool LowerFloatCurveForm(UNiagaraDataInterfaceCurve& CurveDI, const FDslForm& Form, FString& OutError)
	{
		CurveDI.Modify();

		ERichCurveInterpMode DefaultInterp = RCIM_Linear;
		FString AssetPath;
		TArray<const FDslForm*> KeyForms;

		for (int32 Idx = 1; Idx < Form.Items.Num(); ++Idx)
		{
			const FDslForm& Item = Form.Items[Idx];
			if (Item.IsKeyword())
			{
				if (Idx + 1 >= Form.Items.Num())
				{
					OutError = FString::Printf(TEXT("Missing value for keyword '%s' in curve."), *Item.StringValue);
					return false;
				}
				const FDslForm& Val = Form.Items[++Idx];
				const FString Key = Item.KeywordBody();
				if (Key.Equals(TEXT("interp"), ESearchCase::IgnoreCase))
				{
					if ((Val.Kind != EDslFormKind::String && Val.Kind != EDslFormKind::Symbol)
						|| !StringToInterpMode(Val.StringValue, DefaultInterp))
					{
						OutError = FString::Printf(TEXT("Invalid curve :interp '%s'. Use Linear, Constant, or Cubic."), *DescribeForm(Val));
						return false;
					}
				}
				else if (Key.Equals(TEXT("asset"), ESearchCase::IgnoreCase))
				{
					if (Val.Kind != EDslFormKind::String)
					{
						OutError = TEXT("Curve :asset must be a string path.");
						return false;
					}
					AssetPath = Val.StringValue;
				}
				else
				{
					OutError = FString::Printf(TEXT("Unknown keyword ':%s' in (curve ...)."), *Key);
					return false;
				}
			}
			else if (IsListForm(Item))
			{
				KeyForms.Add(&Item);
			}
			else
			{
				OutError = FString::Printf(TEXT("Unexpected item %s inside (curve ...)."), *DescribeForm(Item));
				return false;
			}
		}

#if WITH_EDITORONLY_DATA
		if (!AssetPath.IsEmpty())
		{
			UCurveBase* LoadedCurve = LoadObject<UCurveBase>(nullptr, *AssetPath);
			if (!LoadedCurve)
			{
				OutError = FString::Printf(TEXT("Could not load UCurveBase asset '%s'."), *AssetPath);
				return false;
			}
			CurveDI.CurveAsset = LoadedCurve;
			CurveDI.UpdateLUT();
			return true;
		}
		CurveDI.CurveAsset = nullptr;
#endif

		CurveDI.Curve.Reset();
		for (const FDslForm* KeyForm : KeyForms)
		{
			if (KeyForm->Items.Num() < 2 || !IsNumberForm(KeyForm->Items[0]) || !IsNumberForm(KeyForm->Items[1]))
			{
				OutError = FString::Printf(TEXT("Curve key must be (time value [interp arrive leave]), got %s."), *DescribeForm(*KeyForm));
				return false;
			}
			const float Time = static_cast<float>(NumberValue(KeyForm->Items[0]));
			const float Value = static_cast<float>(NumberValue(KeyForm->Items[1]));
			const FKeyHandle Handle = CurveDI.Curve.AddKey(Time, Value);

			ERichCurveInterpMode KeyInterp = DefaultInterp;
			if (KeyForm->Items.Num() >= 3)
			{
				if (!StringToInterpMode(KeyForm->Items[2].StringValue, KeyInterp))
				{
					OutError = FString::Printf(TEXT("Invalid key interp mode '%s'."), *DescribeForm(KeyForm->Items[2]));
					return false;
				}
			}
			CurveDI.Curve.SetKeyInterpMode(Handle, KeyInterp);

			if (KeyForm->Items.Num() >= 5 && IsNumberForm(KeyForm->Items[3]) && IsNumberForm(KeyForm->Items[4]))
			{
				FRichCurveKey& KeyRef = CurveDI.Curve.GetKey(Handle);
				KeyRef.TangentMode = RCTM_Break;
				KeyRef.ArriveTangent = static_cast<float>(NumberValue(KeyForm->Items[3]));
				KeyRef.LeaveTangent = static_cast<float>(NumberValue(KeyForm->Items[4]));
			}
			else if (KeyInterp == RCIM_Cubic)
			{
				CurveDI.Curve.SetKeyTangentMode(Handle, RCTM_Auto);
			}
		}

		CurveDI.Curve.AutoSetTangents();
		// Mandatory: PostEditChangeProperty does NOT rebuild ShaderLUT!
		CurveDI.UpdateLUT();
		return true;
	}

	bool LowerColorCurveForm(UNiagaraDataInterfaceColorCurve& ColorCurveDI, const FDslForm& Form, FString& OutError)
	{
		ColorCurveDI.Modify();

		ERichCurveInterpMode DefaultInterp = RCIM_Linear;
		FString AssetPath;
		TArray<const FDslForm*> KeyForms;

		for (int32 Idx = 1; Idx < Form.Items.Num(); ++Idx)
		{
			const FDslForm& Item = Form.Items[Idx];
			if (Item.IsKeyword())
			{
				if (Idx + 1 >= Form.Items.Num())
				{
					OutError = FString::Printf(TEXT("Missing value for keyword '%s' in color-curve."), *Item.StringValue);
					return false;
				}
				const FDslForm& Val = Form.Items[++Idx];
				const FString Key = Item.KeywordBody();
				if (Key.Equals(TEXT("interp"), ESearchCase::IgnoreCase))
				{
					if ((Val.Kind != EDslFormKind::String && Val.Kind != EDslFormKind::Symbol)
						|| !StringToInterpMode(Val.StringValue, DefaultInterp))
					{
						OutError = FString::Printf(TEXT("Invalid color-curve :interp '%s'."), *DescribeForm(Val));
						return false;
					}
				}
				else if (Key.Equals(TEXT("asset"), ESearchCase::IgnoreCase))
				{
					if (Val.Kind != EDslFormKind::String)
					{
						OutError = TEXT("Color curve :asset must be a string path.");
						return false;
					}
					AssetPath = Val.StringValue;
				}
				else
				{
					OutError = FString::Printf(TEXT("Unknown keyword ':%s' in (color-curve ...)."), *Key);
					return false;
				}
			}
			else if (IsListForm(Item))
			{
				KeyForms.Add(&Item);
			}
			else
			{
				OutError = FString::Printf(TEXT("Unexpected item %s inside (color-curve ...)."), *DescribeForm(Item));
				return false;
			}
		}

#if WITH_EDITORONLY_DATA
		if (!AssetPath.IsEmpty())
		{
			UCurveBase* LoadedCurve = LoadObject<UCurveBase>(nullptr, *AssetPath);
			if (!LoadedCurve)
			{
				OutError = FString::Printf(TEXT("Could not load UCurveBase asset '%s'."), *AssetPath);
				return false;
			}
			ColorCurveDI.CurveAsset = LoadedCurve;
			ColorCurveDI.UpdateLUT();
			return true;
		}
		ColorCurveDI.CurveAsset = nullptr;
#endif

		ColorCurveDI.RedCurve.Reset();
		ColorCurveDI.GreenCurve.Reset();
		ColorCurveDI.BlueCurve.Reset();
		ColorCurveDI.AlphaCurve.Reset();

		for (const FDslForm* KeyForm : KeyForms)
		{
			if (KeyForm->Items.Num() < 2 || !IsNumberForm(KeyForm->Items[0]))
			{
				OutError = FString::Printf(TEXT("Color curve key must be (time [r g b a]), got %s."), *DescribeForm(*KeyForm));
				return false;
			}
			TArray<double> RGBA;
			if (!ParseNumericArray(KeyForm->Items[1], 4, RGBA, OutError))
			{
				return false;
			}
			const float Time = static_cast<float>(NumberValue(KeyForm->Items[0]));
			auto AddChannelKey = [Time, DefaultInterp](FRichCurve& Curve, float Val)
			{
				const FKeyHandle H = Curve.AddKey(Time, Val);
				Curve.SetKeyInterpMode(H, DefaultInterp);
				if (DefaultInterp == RCIM_Cubic)
				{
					Curve.SetKeyTangentMode(H, RCTM_Auto);
				}
			};
			AddChannelKey(ColorCurveDI.RedCurve, static_cast<float>(RGBA[0]));
			AddChannelKey(ColorCurveDI.GreenCurve, static_cast<float>(RGBA[1]));
			AddChannelKey(ColorCurveDI.BlueCurve, static_cast<float>(RGBA[2]));
			AddChannelKey(ColorCurveDI.AlphaCurve, static_cast<float>(RGBA[3]));
		}

		ColorCurveDI.RedCurve.AutoSetTangents();
		ColorCurveDI.GreenCurve.AutoSetTangents();
		ColorCurveDI.BlueCurve.AutoSetTangents();
		ColorCurveDI.AlphaCurve.AutoSetTangents();
		// Mandatory: rebuild ShaderLUT and mark render data dirty!
		ColorCurveDI.UpdateLUT();
		return true;
	}

	bool RaiseStackInputValue(UNiagaraStackFunctionInput& Input, FDslForm& OutForm, FString& OutError)
	{
		using EValueMode = UNiagaraStackFunctionInput::EValueMode;
		const EValueMode Mode = Input.GetValueMode();
		const FNiagaraTypeDefinition& InputType = Input.GetInputType();

		switch (Mode)
		{
		case EValueMode::Local:
		{
			TSharedPtr<const FStructOnScope> LocalStruct = Input.GetLocalValueStruct();
			if (!LocalStruct.IsValid() || !LocalStruct->GetStructMemory())
			{
				OutError = FString::Printf(TEXT("Input '%s' has null local struct memory."), *Input.GetInputParameterHandle().GetName().ToString());
				return false;
			}
			const int32 StructSize = LocalStruct->GetStruct() ? LocalStruct->GetStruct()->GetStructureSize() : InputType.GetSize();
			if (!EncodeLocalBytesToForm(InputType, LocalStruct->GetStructMemory(), StructSize, OutForm))
			{
				OutForm = FDslForm::MakeList({
					FDslForm::MakeSymbol(TEXT("opaque")),
					FDslForm::MakeString(TEXT("LocalStruct")),
					FDslForm::MakeString(NiagaraTypeDefToTypeName(InputType))
				});
			}
			return true;
		}
		case EValueMode::Linked:
		{
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
			const FName LinkedName = Input.GetLinkedParameterValue().GetName();
#else
			const FName LinkedName = Input.GetLinkedValueHandle().GetParameterHandleString();
#endif
			OutForm = FDslForm::MakeList({
				FDslForm::MakeSymbol(TEXT("link")),
				Values::GraphName(LinkedName.ToString())
			});
			return true;
		}
		case EValueMode::Expression:
		{
			OutForm = FDslForm::MakeList({
				FDslForm::MakeSymbol(TEXT("hlsl")),
				FDslForm::MakeString(Input.GetCustomExpressionText().ToString())
			});
			return true;
		}
		case EValueMode::ObjectAsset:
		{
			UObject* Obj = Input.GetObjectAssetValue();
			OutForm = FDslForm::MakeList({
				FDslForm::MakeSymbol(TEXT("object")),
				Obj ? FDslForm::MakeString(Obj->GetPathName()) : FDslForm::MakeSymbol(TEXT("null"))
			});
			return true;
		}
		case EValueMode::Data:
		{
			if (UNiagaraDataInterface* DI = Input.GetDataValueObject())
			{
				return RaiseDataInterfaceValue(*DI, OutForm);
			}
			OutForm = FDslForm::MakeList({ FDslForm::MakeSymbol(TEXT("di")) });
			return true;
		}
		case EValueMode::Dynamic:
		{
			UNiagaraNodeFunctionCall* DynNode = Input.GetDynamicInputNode();
			UNiagaraScript* DynScript = DynNode ? DynNode->FunctionScript : nullptr;
			const FString ShortName = DynScript ? DynScript->GetName() : TEXT("UnknownDynamicInput");

			TArray<FDslForm> Items;
			Items.Add(FDslForm::MakeSymbol(TEXT("dynamic")));
			Items.Add(Values::GraphName(ShortName));
			if (DynScript)
			{
				Items.Add(FDslForm::MakeSymbol(TEXT(":script")));
				Items.Add(FDslForm::MakeString(ScratchPad::FormatScriptReference(&Input.GetSystemViewModel()->GetSystem(), DynScript)));
				if (DynNode)
				{
					const FString NonExposedVer = Bridge::FormatNonExposedScriptVersion(*DynScript, DynNode->SelectedScriptVersion);
					if (!NonExposedVer.IsEmpty())
					{
						Items.Add(FDslForm::MakeSymbol(TEXT(":version")));
						Items.Add(FDslForm::MakeString(NonExposedVer));
					}
				}
			}

			TArray<UNiagaraStackFunctionInput*> Children;
			Bridge::CollectDynamicInputChildren(Input, Children);
			for (UNiagaraStackFunctionInput* Child : Children)
			{
				if (!Child || Child->GetIsHidden() || (Child->GetHasVisibleCondition() && !Child->GetVisibleConditionEnabled()))
				{
					continue;
				}
				// Emit inline edit condition toggle if present and enabled/non-default.
				if (Child->GetHasEditCondition() && Child->GetShowEditConditionInline())
				{
					if (TOptional<FNiagaraVariable> CondVar = Child->GetEditConditionVariable())
					{
						if (Child->GetEditConditionEnabled())
						{
							Items.Add(Values::KeywordName(CondVar->GetName().ToString()));
							Items.Add(FDslForm::MakeBool(true));
						}
					}
				}
				if (Child->GetHasEditCondition() && !Child->GetEditConditionEnabled())
				{
					continue;
				}
				if (IsStackInputAtDefault(*Child))
				{
					continue;
				}
				FDslForm ChildVal;
				if (!RaiseStackInputValue(*Child, ChildVal, OutError))
				{
					return false;
				}
				Items.Add(Values::KeywordName(Child->GetInputParameterHandle().GetName().ToString()));
				Items.Add(MoveTemp(ChildVal));
			}

			OutForm = FDslForm::MakeList(MoveTemp(Items));
			return true;
		}
		default:
		{
			OutForm = FDslForm::MakeList({
				FDslForm::MakeSymbol(TEXT("opaque")),
				FDslForm::MakeString(TEXT("InputValueMode")),
				FDslForm::MakeInt(static_cast<int64>(Mode))
			});
			return true;
		}
		}
	}

	bool LowerStackInputValue(UNiagaraStackFunctionInput& Input, const FDslForm& ValueForm, FString& OutError)
	{
		const FNiagaraTypeDefinition& InputType = Input.GetInputType();
		const FString InputName = Input.GetInputParameterHandle().GetName().ToString();

		if (IsListForm(ValueForm))
		{
			const FString Head = ValueForm.Head();

			if (Head.Equals(TEXT("opaque"), ESearchCase::CaseSensitive))
			{
				// Read-only preservation placeholder: verify unchanged or accept no-op.
				return true;
			}

			if (Head.Equals(TEXT("link"), ESearchCase::CaseSensitive))
			{
				if (ValueForm.Items.Num() != 2 || (ValueForm.Items[1].Kind != EDslFormKind::Symbol && ValueForm.Items[1].Kind != EDslFormKind::String))
				{
					OutError = FString::Printf(TEXT("Input '%s': (link `Param`) expects one parameter name."), *InputName);
					return false;
				}
				const FName ParamName(*ValueForm.Items[1].StringValue);
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
				Input.SetLinkedParameterValue(FNiagaraVariableBase(InputType, ParamName));
#else
				Input.SetLinkedValueHandle(FNiagaraParameterHandle(ParamName));
#endif
				return true;
			}

			if (Head.Equals(TEXT("hlsl"), ESearchCase::CaseSensitive))
			{
				if (ValueForm.Items.Num() != 2 || ValueForm.Items[1].Kind != EDslFormKind::String)
				{
					OutError = FString::Printf(TEXT("Input '%s': (hlsl \"expr\") expects a single string."), *InputName);
					return false;
				}
				Input.SetCustomExpression(ValueForm.Items[1].StringValue);
				return true;
			}

			if (Head.Equals(TEXT("object"), ESearchCase::CaseSensitive))
			{
				if (ValueForm.Items.Num() != 2)
				{
					OutError = FString::Printf(TEXT("Input '%s': (object \"/Path.Asset\") expects one path or null."), *InputName);
					return false;
				}
				UObject* TargetObj = nullptr;
				if (!IsSymbolNamed(ValueForm.Items[1], TEXT("null")))
				{
					if (ValueForm.Items[1].Kind != EDslFormKind::String)
					{
						OutError = FString::Printf(TEXT("Input '%s': object path must be a quoted string or null."), *InputName);
						return false;
					}
					TargetObj = LoadObject<UObject>(nullptr, *ValueForm.Items[1].StringValue);
					if (!TargetObj)
					{
						OutError = FString::Printf(TEXT("Input '%s': failed to load object asset '%s'."), *InputName, *ValueForm.Items[1].StringValue);
						return false;
					}
				}

				// Red-Team P0-4 Defense: SetObjectAssetValue silently no-ops if current mode is Linked!
				// Use Reset() first when switching modes, then write via exported SetObjectAssetValueForFunctionInput if needed.
				if (Input.GetValueMode() != UNiagaraStackFunctionInput::EValueMode::ObjectAsset)
				{
					Input.Reset();
				}
				if (Input.GetValueMode() == UNiagaraStackFunctionInput::EValueMode::ObjectAsset)
				{
					Input.SetObjectAssetValue(TargetObj);
				}
				else if (UNiagaraNodeFunctionCall* OwningCall = const_cast<UNiagaraNodeFunctionCall*>(&Input.GetInputFunctionCallNode()))
				{
					const FNiagaraParameterHandle AliasedHandle = MakeAliasedInputHandleCompat(Input, *OwningCall);
					UEdGraphPin& OverridePin = FNiagaraStackGraphUtilities::GetOrCreateStackFunctionInputOverridePin(
						*OwningCall,
						AliasedHandle,
						InputType,
						FGuid(),
						FGuid());
					UClass* ExpectedClass = InputType.GetClass() ? InputType.GetClass() : UObject::StaticClass();
					FNiagaraStackGraphUtilities::SetObjectAssetValueForFunctionInput(
						OverridePin,
						ExpectedClass,
						AliasedHandle.GetParameterHandleString().ToString(),
						TargetObj);
					Input.RefreshChildren();
				}
				return true;
			}

			if (Head.Equals(TEXT("dynamic"), ESearchCase::CaseSensitive))
			{
				return LowerDynamicInputForm(Input, ValueForm, OutError);
			}

			if (Head.Equals(TEXT("curve"), ESearchCase::CaseSensitive))
			{
				UClass* DIClass = InputType.GetClass();
				if (!DIClass || !DIClass->IsChildOf(UNiagaraDataInterfaceCurve::StaticClass()))
				{
					OutError = FString::Printf(TEXT("Input '%s' is not a Float Curve DataInterface."), *InputName);
					return false;
				}
				return ApplyDataInterfaceToStackInput(Input, DIClass, [&](UNiagaraDataInterface* TargetDI, FString& Err) -> bool
				{
					if (UNiagaraDataInterfaceCurve* CurveDI = Cast<UNiagaraDataInterfaceCurve>(TargetDI))
					{
						return LowerFloatCurveForm(*CurveDI, ValueForm, Err);
					}
					Err = TEXT("Target DI was not a UNiagaraDataInterfaceCurve.");
					return false;
				}, OutError);
			}

			if (Head.Equals(TEXT("color-curve"), ESearchCase::CaseSensitive))
			{
				UClass* DIClass = InputType.GetClass();
				if (!DIClass || !DIClass->IsChildOf(UNiagaraDataInterfaceColorCurve::StaticClass()))
				{
					OutError = FString::Printf(TEXT("Input '%s' is not a Color Curve DataInterface."), *InputName);
					return false;
				}
				return ApplyDataInterfaceToStackInput(Input, DIClass, [&](UNiagaraDataInterface* TargetDI, FString& Err) -> bool
				{
					if (UNiagaraDataInterfaceColorCurve* ColorCurveDI = Cast<UNiagaraDataInterfaceColorCurve>(TargetDI))
					{
						return LowerColorCurveForm(*ColorCurveDI, ValueForm, Err);
					}
					Err = TEXT("Target DI was not a UNiagaraDataInterfaceColorCurve.");
					return false;
				}, OutError);
			}

			if (Head.Equals(TEXT("di"), ESearchCase::CaseSensitive))
			{
				UClass* DIClass = InputType.GetClass();
				if (!DIClass || !DIClass->IsChildOf(UNiagaraDataInterface::StaticClass()))
				{
					OutError = FString::Printf(TEXT("Input '%s' is not a DataInterface."), *InputName);
					return false;
				}
				return ApplyDataInterfaceToStackInput(Input, DIClass, [&](UNiagaraDataInterface* TargetDI, FString& Err) -> bool
				{
					return LowerDataInterfaceForm(*TargetDI, ValueForm, /*bResetOmittedToCDO=*/false, Err);
				}, OutError);
			}
		}

		// Local literal / vector / enum / struct value.
		UScriptStruct* TargetStruct = InputType.GetScriptStruct();
		if (!TargetStruct && InputType.IsEnum())
		{
			TargetStruct = FNiagaraTypeDefinition::GetIntStruct();
		}
		if (!TargetStruct)
		{
			OutError = FString::Printf(TEXT("Input '%s' (type '%s') does not accept local literal %s."),
				*InputName,
				*NiagaraTypeDefToTypeName(InputType),
				*DescribeForm(ValueForm));
			return false;
		}

		TSharedRef<FStructOnScope> ValueStruct = MakeShared<FStructOnScope>(TargetStruct);
		if (!DecodeFormToLocalBytes(InputType, ValueForm, ValueStruct->GetStructMemory(), TargetStruct->GetStructureSize(), OutError))
		{
			return false;
		}
		Input.SetLocalValue(ValueStruct);
		return true;
	}
}
