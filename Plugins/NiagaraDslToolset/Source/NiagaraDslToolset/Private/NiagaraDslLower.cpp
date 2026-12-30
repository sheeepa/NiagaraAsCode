#include "NiagaraDslLower.h"
#include "NiagaraDslCompat.h"
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
#include "UObject/PropertyOptional.h"
#endif

#include "NiagaraDslComments.h"
#include "NiagaraDslDocs.h"
#include "NiagaraDslErrorCodes.h"
#include "NiagaraDslNiagaraBridge.h"
#include "NiagaraDslRaise.h"
#include "NiagaraDslScratchPad.h"
#include "NiagaraDslStateless.h"
#include "NiagaraDslValueCodec.h"
#include "GraphDsl/DslNames.h"
#include "GraphDsl/DslValueForms.h"
#include "GraphDsl/GraphDslLowerKit.h"
#include "GraphDsl/GraphDslPropertyCodec.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterHandle.h"
#include "NiagaraNodeAssignment.h"
#include "NiagaraNodeFunctionCall.h"
#include "NiagaraRendererProperties.h"
#include "NiagaraScript.h"
#include "NiagaraSimulationStageBase.h"
#include "NiagaraSystem.h"
#include "NiagaraSystemEditorData.h"
#include "ViewModels/NiagaraEmitterHandleViewModel.h"
#include "ViewModels/NiagaraSystemViewModel.h"
#include "ViewModels/Stack/NiagaraStackFunctionInput.h"
#include "ViewModels/Stack/NiagaraStackModuleItem.h"
#include "ViewModels/Stack/NiagaraStackScriptItemGroup.h"

namespace UE::GraphDsl::NiagaraDsl
{
	namespace
	{
		bool WriteSettingPropertyWithOptional(
			FProperty* Prop,
			void* ValuePtr,
			const FDslForm& Form,
			FString& OutError,
			const Props::FDslPropertyCodecHooks* Hooks,
			UObject* OwnerObj)
		{
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
			if (FOptionalProperty* OptProp = CastField<FOptionalProperty>(Prop))
			{
				if (Form.Kind == EDslFormKind::Symbol && (Form.StringValue.Equals(TEXT("null"), ESearchCase::IgnoreCase) || Form.StringValue.Equals(TEXT("None"), ESearchCase::IgnoreCase)))
				{
					OptProp->MarkUnset(ValuePtr);
					return true;
				}
				void* InnerPtr = OptProp->MarkSetAndGetInitializedValuePointerToReplace(ValuePtr);
				if (!Props::WritePropertyValue(OptProp->GetValueProperty(), InnerPtr, Form, OutError, Hooks, OwnerObj))
				{
					OptProp->MarkUnset(ValuePtr);
					return false;
				}
				return true;
			}
#endif
			return Props::WritePropertyValue(Prop, ValuePtr, Form, OutError, Hooks, OwnerObj);
		}

		bool ParseRendererPropertiesObject(
			UNiagaraRendererProperties& Renderer,
			const Codec::FNiagaraEmitterContext& VersionedEmitter,
			const FDslForm& RendForm,
			FLowerDiagnostics& Diag)
		{
			Renderer.Modify();
			TArray<TPair<FString, const FDslForm*>> Pairs;
			if (!Values::ParseKeywordPairs(RendForm, 2, Pairs))
			{
				Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					FString::Printf(TEXT("Malformed keyword pairs in renderer %s."), *DescribeForm(RendForm)),
					FString(), RendForm.Line);
				return false;
			}

			bool bEnabled = true;
			TMap<FString, const FDslForm*> PropMap;
			for (const TPair<FString, const FDslForm*>& Pair : Pairs)
			{
				if (Pair.Key.Equals(TEXT("class"), ESearchCase::CaseSensitive)
					|| Pair.Key.Equals(TEXT("inherited"), ESearchCase::CaseSensitive))
				{
					continue;
				}
				if (Pair.Key.Equals(TEXT("enabled"), ESearchCase::CaseSensitive))
				{
					if (Pair.Value->Kind != EDslFormKind::Bool)
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
							TEXT("Renderer :enabled must be Bool."), FString(), Pair.Value->Line);
						return false;
					}
					bEnabled = Pair.Value->bBoolValue;
					continue;
				}
				PropMap.Add(Pair.Key, Pair.Value);
			}

			Renderer.SetIsEnabled(bEnabled);

			// Reset omitted editable properties back to CDO defaults first, then apply DSL overrides.
			const UObject* CDO = Renderer.GetClass()->GetDefaultObject();
			Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks(VersionedEmitter, Renderer.GetCurrentSourceMode());
			TSet<FString> Applied;

			for (TFieldIterator<FProperty> It(Renderer.GetClass()); It; ++It)
			{
				FProperty* Prop = *It;
				if (!Prop || !Prop->HasAnyPropertyFlags(CPF_Edit)
					|| Prop->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_EditConst | CPF_DisableEditOnInstance))
				{
					continue;
				}
				const FName PName = Prop->GetFName();
				if (PName == TEXT("bIsEnabled") || PName == TEXT("OuterEmitterVersion"))
				{
					continue;
				}

				if (const FDslForm* const* ValForm = PropMap.Find(Prop->GetName()))
				{
					FString Err;
					if (!Props::WriteProperty(&Renderer, Prop, **ValForm, Err, &Hooks))
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Renderer '%s' property '%s': %s"), *Renderer.GetClass()->GetName(), *Prop->GetName(), *Err),
							FString(), (*ValForm)->Line);
						return false;
					}
					Applied.Add(Prop->GetName());
				}
				else
				{
					// Reset omitted property to CDO default.
					Prop->CopyCompleteValue(Prop->ContainerPtrToValuePtr<void>(&Renderer), Prop->ContainerPtrToValuePtr<const void>(CDO));
				}
			}

			for (const TPair<FString, const FDslForm*>& Pair : PropMap)
			{
				if (!Applied.Contains(Pair.Key))
				{
					Diag.Fail(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Unknown or non-editable property '%s' on renderer '%s'."),
							*Pair.Key, *Renderer.GetClass()->GetName()),
						FString(), Pair.Value->Line);
					return false;
				}
			}

			FPropertyChangedEvent ChangeEvent(nullptr, EPropertyChangeType::ValueSet);
			Renderer.PostEditChangeProperty(ChangeEvent);
			return true;
		}

		// Multi-pass convergence writer for a module's inputs (Red-Team P0-4 static switch defense).
		bool LowerModuleInputs(
			UNiagaraStackModuleItem& ModuleItem,
			const TMap<FString, const FDslForm*>& InputForms,
			int32 ModuleLine,
			FLowerDiagnostics& Diag)
		{
			TSet<FString> AppliedKeys;
			constexpr int32 MaxPasses = 6;

			for (int32 Pass = 0; Pass < MaxPasses; ++Pass)
			{
				TArray<UNiagaraStackFunctionInput*> Inputs;
				Bridge::CollectModuleInputs(ModuleItem, Inputs);

				bool bFlippedSwitchOrCondition = false;
				bool bAnyProgress = false;

				// Phase 1: apply Static Switches and Inline Edit Conditions first, then RefreshChildren().
				for (UNiagaraStackFunctionInput* Input : Inputs)
				{
					if (!Input) continue;

					// Check inline edit condition variable hosted by this input.
					if (Input->GetHasEditCondition() && Input->GetShowEditConditionInline())
					{
						if (TOptional<FNiagaraVariable> CondVar = Input->GetEditConditionVariable())
						{
							const FString CondName = CondVar->GetName().ToString();
							const FString BareCondName = CondName.StartsWith(TEXT("Module.")) ? CondName.Mid(7) : CondName;
							FString MatchedCondKey;
							const FDslForm* CondFormPtr = nullptr;
							if (const FDslForm* const* F = InputForms.Find(CondName))
							{
								MatchedCondKey = CondName;
								CondFormPtr = *F;
							}
							else if (BareCondName != CondName)
							{
								if (const FDslForm* const* F2 = InputForms.Find(BareCondName))
								{
									MatchedCondKey = BareCondName;
									CondFormPtr = *F2;
								}
							}

							if (CondFormPtr)
							{
								if (!AppliedKeys.Contains(MatchedCondKey))
								{
									if (CondFormPtr->Kind != EDslFormKind::Bool)
									{
										Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
											FString::Printf(TEXT("Edit condition '%s' requires a Bool literal."), *MatchedCondKey),
											FString(), CondFormPtr->Line);
										return false;
									}
									if (Input->GetEditConditionEnabled() != CondFormPtr->bBoolValue)
									{
										Input->SetEditConditionEnabled(CondFormPtr->bBoolValue);
										bFlippedSwitchOrCondition = true;
									}
									AppliedKeys.Add(MatchedCondKey);
									bAnyProgress = true;
								}
							}
							else if (Input->GetEditConditionEnabled())
							{
								// Reset omitted inline edit condition back to disabled only if its child input is also omitted.
								const FString HostName = Input->GetInputParameterHandle().GetName().ToString();
								if (!InputForms.Contains(HostName))
								{
									Input->SetEditConditionEnabled(false);
									bFlippedSwitchOrCondition = true;
								}
							}
						}
					}

					const FString KeyName = Input->GetInputParameterHandle().GetName().ToString();
					if (const FDslForm* const* FoundForm = InputForms.Find(KeyName))
					{
						if (AppliedKeys.Contains(KeyName)) continue;
						if (Input->IsStaticParameter() || Input->GetIsInlineEditConditionToggle())
						{
							FString Err;
							if (!Codec::LowerStackInputValue(*Input, **FoundForm, Err))
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
									FString::Printf(TEXT("Module '%s' input '%s': %s"), *ModuleItem.GetModuleNode().GetFunctionName(), *KeyName, *Err),
									FString(), (*FoundForm)->Line);
								return false;
							}
							AppliedKeys.Add(KeyName);
							bFlippedSwitchOrCondition = true;
							bAnyProgress = true;
						}
					}
				}

				if (bFlippedSwitchOrCondition)
				{
					// Mandatory: flipping a Static Switch does NOT refresh parent hierarchy automatically!
					ModuleItem.RefreshChildren();
					continue;
				}

				// Phase 2: apply remaining visible/editable inputs and reset omitted inputs to default.
				for (UNiagaraStackFunctionInput* Input : Inputs)
				{
					if (!Input || Input->GetIsHidden() || (Input->GetHasVisibleCondition() && !Input->GetVisibleConditionEnabled()))
					{
						continue;
					}
					const FString KeyName = Input->GetInputParameterHandle().GetName().ToString();
					if (const FDslForm* const* FoundForm = InputForms.Find(KeyName))
					{
						if (AppliedKeys.Contains(KeyName)) continue;

						// Auto-enable inline edit condition if the caller explicitly set the gated input.
						if (Input->GetHasEditCondition() && Input->GetShowEditConditionInline() && !Input->GetEditConditionEnabled())
						{
							Input->SetEditConditionEnabled(true);
						}

						FString Err;
						if (!Codec::LowerStackInputValue(*Input, **FoundForm, Err))
						{
							Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Module '%s' input '%s': %s"), *ModuleItem.GetModuleNode().GetFunctionName(), *KeyName, *Err),
								FString(), (*FoundForm)->Line);
							return false;
						}
						AppliedKeys.Add(KeyName);
						bAnyProgress = true;
					}
					else if (!Input->GetHasEditCondition() || Input->GetEditConditionEnabled())
					{
						if (!Codec::IsStackInputAtDefault(*Input))
						{
							Input->Reset();
						}
					}
				}

				if (!bAnyProgress || AppliedKeys.Num() == InputForms.Num())
				{
					break;
				}
			}

			// Fail cleanly if any DSL key did not match any visible module input.
			for (const TPair<FString, const FDslForm*>& Pair : InputForms)
			{
				if (!AppliedKeys.Contains(Pair.Key))
				{
					TArray<UNiagaraStackFunctionInput*> DebugInputs;
					Bridge::CollectModuleInputs(ModuleItem, DebugInputs);
					TArray<FString> AvailDesc;
					for (UNiagaraStackFunctionInput* DI : DebugInputs)
					{
						if (DI)
						{
							AvailDesc.Add(FString::Printf(TEXT("%s(hidden=%d,vis=%d,editCond=%d/%d,static=%d)"),
								*DI->GetInputParameterHandle().GetName().ToString(),
								DI->GetIsHidden() ? 1 : 0,
								DI->GetVisibleConditionEnabled() ? 1 : 0,
								DI->GetHasEditCondition() ? 1 : 0,
								DI->GetEditConditionEnabled() ? 1 : 0,
								DI->IsStaticParameter() ? 1 : 0));
						}
					}
					Diag.Fail(ErrorCodes::UnknownInput, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Unknown or hidden input '%s' on module '%s'. Available: [%s]"),
							*Pair.Key,
							*ModuleItem.GetModuleNode().GetFunctionName(),
							*FString::Join(AvailDesc, TEXT(", "))),
						FString(), Pair.Value->Line ? Pair.Value->Line : ModuleLine);
					return false;
				}
			}
			return true;
		}

		struct FParsedSetParamEntry
		{
			FNiagaraVariable Variable;
			FString DefaultValueString;
			const FDslForm* ValueForm = nullptr;
			int32 Line = 0;
		};

		bool ParseSetParamsForm(const FDslForm& Form, bool& bOutEnabled, TArray<FParsedSetParamEntry>& OutEntries, FLowerDiagnostics& Diag)
		{
			bOutEnabled = true;
			OutEntries.Reset();

			for (int32 Idx = 1; Idx < Form.Items.Num(); ++Idx)
			{
				const FDslForm& Item = Form.Items[Idx];
				if (Item.IsKeyword())
				{
					if (Idx + 1 >= Form.Items.Num())
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
							TEXT("Missing keyword value in set-params."), FString(), Item.Line);
						return false;
					}
					const FDslForm& Val = Form.Items[++Idx];
					const FString Key = Item.KeywordBody();
					if (Key.Equals(TEXT("enabled"), ESearchCase::CaseSensitive))
					{
						if (Val.Kind != EDslFormKind::Bool)
						{
							Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								TEXT("set-params :enabled requires Bool."), FString(), Val.Line);
							return false;
						}
						bOutEnabled = Val.bBoolValue;
					}
					else if (!Key.Equals(TEXT("inherited"), ESearchCase::CaseSensitive))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Unknown keyword ':%s' on set-params."), *Key), FString(), Item.Line);
						return false;
					}
					continue;
				}

				if (!IsListForm(Item) || !Item.Head().Equals(TEXT("set"), ESearchCase::CaseSensitive) || Item.Items.Num() < 2 || !IsSymbolForm(Item.Items[1]))
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
						FString::Printf(TEXT("Expected (set `ParamName` :type \"Type\" :value Val), got %s."), *DescribeForm(Item)),
						FString(), Item.Line);
					return false;
				}

				TArray<TPair<FString, const FDslForm*>> Pairs;
				if (!Values::ParseKeywordPairs(Item, 2, Pairs))
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
						FString::Printf(TEXT("Malformed keyword pairs in %s."), *DescribeForm(Item)), FString(), Item.Line);
					return false;
				}

				FString TypeStr;
				const FDslForm* ValForm = nullptr;
				for (const TPair<FString, const FDslForm*>& Pair : Pairs)
				{
					if (Pair.Key.Equals(TEXT("type"), ESearchCase::CaseSensitive))
					{
						TypeStr = Pair.Value->StringValue;
					}
					else if (Pair.Key.Equals(TEXT("value"), ESearchCase::CaseSensitive))
					{
						ValForm = Pair.Value;
					}
					else
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Unknown keyword ':%s' in (set ...)."), *Pair.Key), FString(), Item.Line);
						return false;
					}
				}

				FNiagaraTypeDefinition TypeDef;
				FString TypeErr;
				if (!Codec::TypeNameToNiagaraTypeDef(TypeStr, TypeDef, TypeErr))
				{
					Diag.Fail(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), Item.Line);
					return false;
				}

				FParsedSetParamEntry Entry;
				Entry.Variable = FNiagaraVariable(TypeDef, FName(*Item.Items[1].StringValue));
				Entry.ValueForm = ValForm;
				Entry.Line = Item.Line;
				if (ValForm && !IsListForm(*ValForm) && !TypeDef.IsDataInterface() && !TypeDef.IsUObject())
				{
					FString DefErr;
					Codec::LowerDefaultValueString(TypeDef, *ValForm, Entry.DefaultValueString, DefErr);
				}
				OutEntries.Add(MoveTemp(Entry));
			}
			return true;
		}

		bool ApplySetParamsEntries(UNiagaraStackModuleItem& ModuleItem, const TArray<FParsedSetParamEntry>& Entries, FLowerDiagnostics& Diag)
		{
			UNiagaraNodeAssignment* AssignNode = Bridge::GetAssignmentNode(ModuleItem);
			if (!AssignNode)
			{
				Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Internal, TEXT("Expected UNiagaraNodeAssignment node."));
				return false;
			}
			AssignNode->Modify();

			// Remove targets not in desired list.
			TArray<FNiagaraVariable> ExistingTargets = AssignNode->GetAssignmentTargets();
			for (const FNiagaraVariable& Existing : ExistingTargets)
			{
				const bool bWanted = Entries.ContainsByPredicate([&Existing](const FParsedSetParamEntry& E)
				{
					return E.Variable.GetName() == Existing.GetName() && E.Variable.GetType() == Existing.GetType();
				});
				if (!bWanted)
				{
					AssignNode->RemoveParameter(Existing);
				}
			}

			// Add missing targets.
			for (const FParsedSetParamEntry& E : Entries)
			{
				if (AssignNode->FindAssignmentTarget(E.Variable.GetName(), E.Variable.GetType()) == INDEX_NONE)
				{
					AssignNode->AddParameter(E.Variable, E.DefaultValueString);
				}
			}

			ModuleItem.RefreshChildren();

			// Apply values (including links, dynamics, HLSL, curves) through the stack inputs.
			TArray<UNiagaraStackFunctionInput*> Inputs;
			Bridge::CollectModuleInputs(ModuleItem, Inputs);
			for (const FParsedSetParamEntry& E : Entries)
			{
				if (!E.ValueForm) continue;
				const FName TargetModuleHandle(*FString::Printf(TEXT("Module.%s"), *E.Variable.GetName().ToString()));
				for (UNiagaraStackFunctionInput* Input : Inputs)
				{
					if (Input)
					{
						const FName HandleFull = Input->GetInputParameterHandle().GetParameterHandleString();
						const FName HandleName = Input->GetInputParameterHandle().GetName();
						if (HandleName == E.Variable.GetName() || HandleFull == E.Variable.GetName() || HandleFull == TargetModuleHandle)
						{
							FString Err;
							if (!Codec::LowerStackInputValue(*Input, *E.ValueForm, Err))
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
									FString::Printf(TEXT("set-params '%s': %s"), *E.Variable.GetName().ToString(), *Err),
									FString(), E.Line);
								return false;
							}
							break;
						}
					}
				}
			}
			return true;
		}

		struct FDesiredStageItem
		{
			bool bIsSetParams = false;
			FString ModuleName;
			UNiagaraScript* Script = nullptr;
			FGuid ScriptVersionGuid;
			bool bEnabled = true;
			bool bDeclaredInherited = false;
			TMap<FString, const FDslForm*> InputForms;
			TArray<FParsedSetParamEntry> SetParamEntries;
			FString Comment;
			int32 Line = 0;
		};

		FString ExtractInheritsPath(const FDslForm& EmitterForm)
		{
			for (int32 i = 2; i < EmitterForm.Items.Num(); ++i)
			{
				const FDslForm& Child = EmitterForm.Items[i];
				if (IsListForm(Child) && Child.Head().Equals(TEXT("inherits"), ESearchCase::CaseSensitive)
					&& Child.Items.Num() >= 2 && (Child.Items[1].Kind == EDslFormKind::String || Child.Items[1].Kind == EDslFormKind::Symbol))
				{
					return Child.Items[1].StringValue;
				}
			}
			return FString();
		}

		bool StringToExecutionMode(const FString& Str, EScriptExecutionMode& OutMode)
		{
			if (Str.Equals(TEXT("EveryParticle"), ESearchCase::IgnoreCase)) { OutMode = EScriptExecutionMode::EveryParticle; return true; }
			if (Str.Equals(TEXT("SpawnedParticles"), ESearchCase::IgnoreCase)) { OutMode = EScriptExecutionMode::SpawnedParticles; return true; }
			if (Str.Equals(TEXT("SingleParticle"), ESearchCase::IgnoreCase)) { OutMode = EScriptExecutionMode::SingleParticle; return true; }
			return false;
		}

		// Reconciles a stage (standard, event-handler, or sim-stage) in-place:
		// preserves inherited modules, preserves non-inherited NodeGuid + RI params across reorders via CanDrop/Drop!
		bool LowerStage(
			Bridge::FScopedNiagaraEditSession& Session,
			const TSharedPtr<FNiagaraEmitterHandleViewModel>& EmitterHandleVM,
			ENiagaraScriptUsage Usage,
			const FDslForm* StageForm,
			FLowerDiagnostics& Diag,
			const FGuid& UsageId = FGuid(),
			int32 ModuleFormsStartIdx = 2)
		{
			UNiagaraStackScriptItemGroup* Group = Session.FindScriptGroup(EmitterHandleVM, Usage, UsageId);
			if (!Group)
			{
				if (StageForm && StageForm->Items.Num() > ModuleFormsStartIdx)
				{
					Diag.Fail(ErrorCodes::UnknownStage, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Stage '%s' does not exist on target."), *Bridge::UsageToStageName(Usage)),
						FString(), StageForm->Line);
					return false;
				}
				return true;
			}

			// 1. Parse all desired modules/set-params in stage order.
			TArray<FDesiredStageItem> Desired;
			if (StageForm)
			{
				for (int32 Idx = ModuleFormsStartIdx; Idx < StageForm->Items.Num(); ++Idx)
				{
					const FDslForm& Child = StageForm->Items[Idx];
					if (!IsListForm(Child))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
							FString::Printf(TEXT("Expected (module ...) or (set-params ...) inside stage, got %s."), *DescribeForm(Child)),
							FString(), Child.Line);
						return false;
					}

					const FString Head = Child.Head();
					if (Head.Equals(TEXT("set-params"), ESearchCase::CaseSensitive))
					{
						FDesiredStageItem Item;
						Item.bIsSetParams = true;
						Item.Comment = Comments::ExtractFormComment(Child);
						Item.Line = Child.Line;
						if (!ParseSetParamsForm(Child, Item.bEnabled, Item.SetParamEntries, Diag))
						{
							return false;
						}
						Desired.Add(MoveTemp(Item));
					}
					else if (Head.Equals(TEXT("module"), ESearchCase::CaseSensitive))
					{
						if (Child.Items.Num() < 2 || !IsSymbolForm(Child.Items[1]))
						{
							Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
								FString::Printf(TEXT("Expected (module `Name` ...), got %s."), *DescribeForm(Child)),
								FString(), Child.Line);
							return false;
						}
						TArray<TPair<FString, const FDslForm*>> Pairs;
						if (!Values::ParseKeywordPairs(Child, 2, Pairs))
						{
							Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
								FString::Printf(TEXT("Malformed keyword pairs in module %s."), *DescribeForm(Child)),
								FString(), Child.Line);
							return false;
						}

						FDesiredStageItem Item;
						Item.ModuleName = Child.Items[1].StringValue;
						Item.Comment = Comments::ExtractFormComment(Child);
						Item.Line = Child.Line;
						FString ScriptSpec = Item.ModuleName;
						FString VersionSpec;

						for (const TPair<FString, const FDslForm*>& Pair : Pairs)
						{
							if (Pair.Key.Equals(TEXT("script"), ESearchCase::CaseSensitive) && Pair.Value->Kind == EDslFormKind::String)
							{
								ScriptSpec = Pair.Value->StringValue;
							}
							else if (Pair.Key.Equals(TEXT("version"), ESearchCase::CaseSensitive) && (Pair.Value->Kind == EDslFormKind::String || Pair.Value->Kind == EDslFormKind::Symbol))
							{
								VersionSpec = Pair.Value->StringValue;
							}
							else if (Pair.Key.Equals(TEXT("enabled"), ESearchCase::CaseSensitive) && Pair.Value->Kind == EDslFormKind::Bool)
							{
								Item.bEnabled = Pair.Value->bBoolValue;
							}
							else if (Pair.Key.Equals(TEXT("inherited"), ESearchCase::CaseSensitive) && Pair.Value->Kind == EDslFormKind::Bool)
							{
								Item.bDeclaredInherited = Pair.Value->bBoolValue;
							}
							else
							{
								Item.InputForms.Add(Pair.Key, Pair.Value);
							}
						}

						FString ScriptErr;
						if (!Bridge::ResolveScriptAsset(ScriptSpec, ENiagaraScriptUsage::Module, Item.Script, ScriptErr, &Session.GetSystem()))
						{
							const FName Code = ScriptErr.Contains(TEXT("Ambiguous")) ? ErrorCodes::AmbiguousScript : ErrorCodes::UnknownScript;
							Diag.Fail(Code, EGraphDslErrorKind::BadArgs, ScriptErr, FString(), Child.Line);
							return false;
						}
						FString VerErr;
						if (!Bridge::ResolveScriptVersionGuid(*Item.Script, VersionSpec, Item.ScriptVersionGuid, VerErr))
						{
							Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, VerErr, FString(), Child.Line);
							return false;
						}
						Desired.Add(MoveTemp(Item));
					}
					else
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Unexpected form '%s' inside stage '%s'."), *Head, *Bridge::UsageToStageName(Usage)),
							FString(), Child.Line);
						return false;
					}
				}
			}

			// 2. Collect real inherited module GUIDs (works accurately even when bIsForDataProcessingOnly == true).
			TArray<UNiagaraStackModuleItem*> Existing;
			Bridge::GetOrderedModuleItems(*Group, Existing);

			TSet<FGuid> InheritedGuids;
			if (EmitterHandleVM.IsValid())
			{
				if (const FNiagaraEmitterHandle* Handle = EmitterHandleVM->GetEmitterHandle())
				{
					if (const FVersionedNiagaraEmitterData* EmitterData = Handle->GetEmitterData())
					{
						Bridge::CollectInheritedModuleGuids(*EmitterData, Usage, UsageId, InheritedGuids);
					}
				}
			}

			auto IsExistingInherited = [&](UNiagaraStackModuleItem* Mod) -> bool
			{
				return Mod && (InheritedGuids.Contains(Mod->GetModuleNode().NodeGuid) || Mod->GetIsInherited() || !Mod->CanMoveAndDelete());
			};

			TArray<int32> ExistingToDesired;
			ExistingToDesired.Init(INDEX_NONE, Existing.Num());
			TArray<UNiagaraNodeFunctionCall*> DesiredMatchedNodes;
			DesiredMatchedNodes.Init(nullptr, Desired.Num());

			// Pass 2A: match inherited existing modules strictly in monotone order.
			int32 InheritedSearchStart = 0;
			for (int32 EIdx = 0; EIdx < Existing.Num(); ++EIdx)
			{
				UNiagaraStackModuleItem* Mod = Existing[EIdx];
				if (!IsExistingInherited(Mod))
				{
					continue;
				}
				const bool bExistingIsSetParams = (Bridge::GetAssignmentNode(*Mod) != nullptr);
				UNiagaraScript* ExistingScript = Mod->GetModuleNode().FunctionScript;
				const FString ExistingName = Mod->GetModuleNode().GetFunctionName();

				for (int32 DIdx = InheritedSearchStart; DIdx < Desired.Num(); ++DIdx)
				{
					if (DesiredMatchedNodes[DIdx] != nullptr) continue;
					const FDesiredStageItem& D = Desired[DIdx];
					const bool bTypeMatch = (bExistingIsSetParams && D.bIsSetParams)
						|| (!bExistingIsSetParams && !D.bIsSetParams && ExistingScript == D.Script);
					const bool bNameMatch = bExistingIsSetParams || ExistingName.Equals(D.ModuleName, ESearchCase::IgnoreCase);
					if (bTypeMatch && bNameMatch)
					{
						ExistingToDesired[EIdx] = DIdx;
						DesiredMatchedNodes[DIdx] = &Mod->GetModuleNode();
						InheritedSearchStart = DIdx + 1;
						break;
					}
				}

				if (ExistingToDesired[EIdx] == INDEX_NONE)
				{
					Diag.Fail(ErrorCodes::InheritedImmutable, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Inherited module '%s' in stage '%s' cannot be deleted or reordered relative to other inherited modules; keep it in its inherited order (you may set :enabled false or override its inputs)."),
							*ExistingName, *Bridge::UsageToStageName(Usage)),
						FString(), StageForm ? StageForm->Line : 0);
					return false;
				}
			}

			// Pass 2B: match non-inherited existing modules unconstrained by position (prefer exact name + type, then type match).
			auto MatchNonInheritedPass = [&](bool bRequireExactName)
			{
				for (int32 EIdx = 0; EIdx < Existing.Num(); ++EIdx)
				{
					if (ExistingToDesired[EIdx] != INDEX_NONE) continue;
					UNiagaraStackModuleItem* Mod = Existing[EIdx];
					if (!Mod || IsExistingInherited(Mod)) continue;

					const bool bExistingIsSetParams = (Bridge::GetAssignmentNode(*Mod) != nullptr);
					UNiagaraScript* ExistingScript = Mod->GetModuleNode().FunctionScript;
					const FString ExistingName = Mod->GetModuleNode().GetFunctionName();

					for (int32 DIdx = 0; DIdx < Desired.Num(); ++DIdx)
					{
						if (DesiredMatchedNodes[DIdx] != nullptr) continue;
						const FDesiredStageItem& D = Desired[DIdx];
						const bool bTypeMatch = (bExistingIsSetParams && D.bIsSetParams)
							|| (!bExistingIsSetParams && !D.bIsSetParams && ExistingScript == D.Script);
						if (!bTypeMatch) continue;
						if (bRequireExactName && !bExistingIsSetParams && !ExistingName.Equals(D.ModuleName, ESearchCase::IgnoreCase))
						{
							continue;
						}
						ExistingToDesired[EIdx] = DIdx;
						DesiredMatchedNodes[DIdx] = &Mod->GetModuleNode();
						break;
					}
				}
			};
			MatchNonInheritedPass(/*bRequireExactName=*/true);
			MatchNonInheritedPass(/*bRequireExactName=*/false);

			// 3. Delete unmatched non-inherited existing modules (reverse order so indices stay stable).
			for (int32 EIdx = Existing.Num() - 1; EIdx >= 0; --EIdx)
			{
				if (Existing[EIdx] && ExistingToDesired[EIdx] == INDEX_NONE)
				{
					FString DelErr;
					if (!Bridge::DeleteModuleSafe(*Existing[EIdx], &InheritedGuids, DelErr))
					{
						Diag.Fail(ErrorCodes::InheritedImmutable, EGraphDslErrorKind::BadArgs, DelErr);
						return false;
					}
				}
			}
			Group->RefreshChildren();

			// 4. Reorder matched non-inherited modules in-place and insert brand-new modules at exact DIdx.
			for (int32 DIdx = 0; DIdx < Desired.Num(); ++DIdx)
			{
				const FDesiredStageItem& D = Desired[DIdx];
				TArray<UNiagaraStackModuleItem*> Current;
				Bridge::GetOrderedModuleItems(*Group, Current);

				UNiagaraStackModuleItem* TargetMod = nullptr;
				if (UNiagaraNodeFunctionCall* MatchedNode = DesiredMatchedNodes[DIdx])
				{
					int32 CurIdx = INDEX_NONE;
					for (int32 CIdx = 0; CIdx < Current.Num(); ++CIdx)
					{
						if (Current[CIdx] && &Current[CIdx]->GetModuleNode() == MatchedNode)
						{
							CurIdx = CIdx;
							break;
						}
					}
					if (CurIdx == INDEX_NONE)
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Internal,
							FString::Printf(TEXT("Matched module '%s' disappeared during stage reconciliation."), *D.ModuleName),
							FString(), D.Line);
						return false;
					}
					if (CurIdx != DIdx)
					{
						FString MoveErr;
						if (!Bridge::MoveModuleToIndex(*Group, *Current[CurIdx], DIdx, MoveErr))
						{
							Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Internal, MoveErr, FString(), D.Line);
							return false;
						}
						Bridge::GetOrderedModuleItems(*Group, Current);
						for (UNiagaraStackModuleItem* Cand : Current)
						{
							if (Cand && &Cand->GetModuleNode() == MatchedNode)
							{
								TargetMod = Cand;
								break;
							}
						}
					}
					else
					{
						TargetMod = Current[CurIdx];
					}
				}
				else
				{
					FString AddErr;
					if (D.bIsSetParams)
					{
						TArray<FNiagaraVariable> Vars;
						TArray<FString> Defaults;
						for (const FParsedSetParamEntry& Entry : D.SetParamEntries)
						{
							Vars.Add(Entry.Variable);
							Defaults.Add(Entry.DefaultValueString);
						}
						TargetMod = Bridge::AddSetParametersModuleAtIndex(*Group, Vars, Defaults, DIdx, AddErr);
					}
					else
					{
						TargetMod = Bridge::AddModuleAtIndex(*Group, *D.Script, DIdx, D.ModuleName, AddErr, D.ScriptVersionGuid);
					}
					if (!TargetMod)
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Internal, AddErr, FString(), D.Line);
						return false;
					}
				}

				if (!TargetMod)
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Internal,
						FString::Printf(TEXT("Failed to resolve stack item for module '%s'."), *D.ModuleName),
						FString(), D.Line);
					return false;
				}

				if (!D.bIsSetParams && D.Script && D.Script->IsVersioningEnabled() && D.ScriptVersionGuid.IsValid()
					&& TargetMod->GetModuleNode().SelectedScriptVersion != D.ScriptVersionGuid)
				{
					FNiagaraScriptVersionUpgradeContext UpgradeCtx;
					TargetMod->GetModuleNode().ChangeScriptVersion(D.ScriptVersionGuid, UpgradeCtx, /*bShowNotesInStack=*/false, /*bDeferOverridePinUpdate=*/false);
					TargetMod->RefreshChildren();
				}

				if (TargetMod->GetIsEnabled() != D.bEnabled)
				{
					TargetMod->SetEnabled(D.bEnabled);
				}

				Comments::WriteNodeComment(&TargetMod->GetModuleNode(), D.Comment);

				if (D.bIsSetParams)
				{
					if (!ApplySetParamsEntries(*TargetMod, D.SetParamEntries, Diag))
					{
						return false;
					}
				}
				else
				{
					if (!LowerModuleInputs(*TargetMod, D.InputForms, D.Line, Diag))
					{
						return false;
					}
				}
			}

			return true;
		}

		bool LowerSystemEntry(
			Bridge::FScopedNiagaraEditSession& Session,
			UNiagaraSystem& System,
			const FDslForm& SysForm,
			FLowerDiagnostics& Diag)
		{
			Bridge::ModifySystemAndSubObjects(System);
			Comments::WriteStackComment(Comments::GetSystemStackEditorData(System), Comments::KeySystem(), Comments::ExtractFormComment(SysForm));

			const FDslForm* SettingsForm = nullptr;
			const FDslForm* UserVarsForm = nullptr;
			TMap<ENiagaraScriptUsage, const FDslForm*> StageForms;

			for (int32 Idx = 2; Idx < SysForm.Items.Num(); ++Idx)
			{
				const FDslForm& Child = SysForm.Items[Idx];
				if (!IsListForm(Child))
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
						FString::Printf(TEXT("Unexpected item %s in (system ...)."), *DescribeForm(Child)), FString(), Child.Line);
					return false;
				}
				const FString Head = Child.Head();
				if (Head.Equals(TEXT("settings"), ESearchCase::CaseSensitive))
				{
					SettingsForm = &Child;
				}
				else if (Head.Equals(TEXT("user-vars"), ESearchCase::CaseSensitive))
				{
					UserVarsForm = &Child;
				}
				else if (Head.Equals(TEXT("stage"), ESearchCase::CaseSensitive))
				{
					if (Child.Items.Num() < 2 || !IsSymbolForm(Child.Items[1]))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
							TEXT("Expected (stage `SystemSpawn` ...)."), FString(), Child.Line);
						return false;
					}
					ENiagaraScriptUsage Usage;
					if (!Bridge::StageNameToUsage(Child.Items[1].StringValue, Usage) || !Bridge::IsSystemStage(Usage))
					{
						Diag.Fail(ErrorCodes::UnknownStage, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Invalid system stage '%s'. Use SystemSpawn or SystemUpdate."), *Child.Items[1].StringValue),
							FString(), Child.Line);
						return false;
					}
					StageForms.Add(Usage, &Child);
				}
				else
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Unknown section '%s' inside (system ...)."), *Head), FString(), Child.Line);
					return false;
				}
			}

			// 1. Apply system settings (full EditAnywhere reflection; omitted editable props reset to CDO defaults).
			{
				TMap<FString, const FDslForm*> SettingMap;
				if (SettingsForm)
				{
					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(*SettingsForm, 1, Pairs))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed system (settings ...)."), FString(), SettingsForm->Line);
						return false;
					}
					for (const auto& P : Pairs) { SettingMap.Add(P.Key, P.Value); }
				}

				const UNiagaraSystem* CDO = GetDefault<UNiagaraSystem>();
				Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks();
				TSet<FString> Applied;
				for (TFieldIterator<FProperty> It(UNiagaraSystem::StaticClass()); It; ++It)
				{
					FProperty* Prop = *It;
					if (!ShouldSerializeSystemSettingProperty(Prop))
					{
						continue;
					}
					if (const FDslForm* const* Val = SettingMap.Find(Prop->GetName()))
					{
						FString Err;
						if (!WriteSettingPropertyWithOptional(Prop, Prop->ContainerPtrToValuePtr<void>(&System), **Val, Err, &Hooks, &System))
						{
							Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("System setting '%s': %s"), *Prop->GetName(), *Err), FString(), (*Val)->Line);
							return false;
						}
						Applied.Add(Prop->GetName());
					}
					else
					{
						Prop->CopyCompleteValue(Prop->ContainerPtrToValuePtr<void>(&System), Prop->ContainerPtrToValuePtr<const void>(CDO));
					}
				}
				FPropertyChangedEvent SettingsPropEvent(nullptr, EPropertyChangeType::ValueSet);
				System.PostEditChangeProperty(SettingsPropEvent);
				for (const auto& P : SettingMap)
				{
					if (!Applied.Contains(P.Key))
					{
						Diag.Fail(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Unknown or non-editable system setting '%s'."), *P.Key), FString(), P.Value->Line);
						return false;
					}
				}
			}

			// 2. Sync user variables (full-type support: Primitives, Enums, Position, Custom Structs, UObjects, DataInterfaces, NDC).
			{
				struct FDesiredUserVar
				{
					FName Name;
					FNiagaraTypeDefinition Type;
					const FDslForm* DefaultForm = nullptr;
					int32 Line = 0;
				};
				TArray<FDesiredUserVar> DesiredVars;
				if (UserVarsForm)
				{
					for (int32 Idx = 1; Idx < UserVarsForm->Items.Num(); ++Idx)
					{
						const FDslForm& VarForm = UserVarsForm->Items[Idx];
						if (!IsListForm(VarForm) || !VarForm.Head().Equals(TEXT("var"), ESearchCase::CaseSensitive) || VarForm.Items.Num() < 2 || !IsSymbolForm(VarForm.Items[1]))
						{
							Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
								FString::Printf(TEXT("Expected (var `User.Name` :type \"Float\" :default 1.0), got %s."), *DescribeForm(VarForm)),
								FString(), VarForm.Line);
							return false;
						}
						TArray<TPair<FString, const FDslForm*>> Pairs;
						if (!Values::ParseKeywordPairs(VarForm, 2, Pairs))
						{
							Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed (var ...) keywords."), FString(), VarForm.Line);
							return false;
						}
						FString TypeStr;
						const FDslForm* DefaultForm = nullptr;
						for (const auto& P : Pairs)
						{
							if (P.Key.Equals(TEXT("type"), ESearchCase::CaseSensitive)) TypeStr = P.Value->StringValue;
							else if (P.Key.Equals(TEXT("default"), ESearchCase::CaseSensitive)) DefaultForm = P.Value;
							else
							{
								Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
									FString::Printf(TEXT("Unknown keyword ':%s' in (var ...)."), *P.Key), FString(), VarForm.Line);
								return false;
							}
						}
						FNiagaraTypeDefinition TypeDef;
						FString TypeErr;
						if (!Codec::TypeNameToNiagaraTypeDef(TypeStr, TypeDef, TypeErr))
						{
							Diag.Fail(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), VarForm.Line);
							return false;
						}

						FString VarNameStr = VarForm.Items[1].StringValue;
						if (!VarNameStr.StartsWith(TEXT("User.")))
						{
							VarNameStr = TEXT("User.") + VarNameStr;
						}

						FDesiredUserVar D;
						D.Name = FName(*VarNameStr);
						D.Type = TypeDef;
						D.DefaultForm = DefaultForm;
						D.Line = VarForm.Line;
						DesiredVars.Add(MoveTemp(D));
					}
				}

				if (UNiagaraSystemEditorData* EdData = Cast<UNiagaraSystemEditorData>(System.GetEditorData()))
				{
					EdData->Modify();
				}

				// Use base FNiagaraParameterStore& virtual dispatch (FNiagaraUserRedirectionParameterStore overrides are non-API).
				FNiagaraUserRedirectionParameterStore& Exposed = System.GetExposedParameters();
				FNiagaraParameterStore& Store = Exposed;

				TArray<FNiagaraVariable> CurrentVars;
				Exposed.GetUserParameters(CurrentVars);
				for (FNiagaraVariable& Cur : CurrentVars)
				{
					Exposed.RedirectUserVariable(Cur);
				}

				for (const FNiagaraVariable& Cur : CurrentVars)
				{
					const bool bKeep = DesiredVars.ContainsByPredicate([&Cur](const FDesiredUserVar& D)
					{
						return D.Name == Cur.GetName() && D.Type == Cur.GetType();
					});
					if (!bKeep)
					{
						Store.RemoveParameter(Cur);
						System.HandleVariableRemoved(Cur, /*bUpdateContexts=*/true);
					}
				}

				for (const FDesiredUserVar& D : DesiredVars)
				{
					FNiagaraVariable Var(D.Type, D.Name);
					if (Store.IndexOf(Var) == INDEX_NONE)
					{
						Store.AddParameter(Var, /*bInitialize=*/true, /*bTriggerRebind=*/true);
					}

					// Always check IsDataInterface() BEFORE IsUObject()!
					if (D.Type.IsDataInterface())
					{
						UNiagaraDataInterface* DI = Store.GetDataInterface(Var);
						if (!DI && D.Type.GetClass())
						{
							DI = NewObject<UNiagaraDataInterface>(&System, D.Type.GetClass(), NAME_None, RF_Transactional);
							Store.SetDataInterface(DI, Var);
						}
						if (DI && D.DefaultForm)
						{
							FString DIErr;
							if (!Codec::LowerDataInterfaceForm(*DI, *D.DefaultForm, /*bResetOmittedToCDO=*/true, DIErr))
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
									FString::Printf(TEXT("User DataInterface '%s': %s"), *D.Name.ToString(), *DIErr),
									FString(), D.DefaultForm->Line);
								return false;
							}
						}
						Store.OnInterfaceChange();
					}
					else if (D.Type.IsUObject())
					{
						UObject* TargetObj = nullptr;
						if (D.DefaultForm)
						{
							FString ObjErr;
							if (!Codec::ParseObjectForm(*D.DefaultForm, D.Type.GetClass(), TargetObj, ObjErr))
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
									FString::Printf(TEXT("User Object '%s': %s"), *D.Name.ToString(), *ObjErr),
									FString(), D.DefaultForm->Line);
								return false;
							}
						}
						Store.SetUObject(TargetObj, Var);
					}
					else if (D.Type == FNiagaraTypeDefinition::GetPositionDef())
					{
						FVector PosVal = FVector::ZeroVector;
						if (D.DefaultForm)
						{
							TArray<uint8> Bytes;
							FString PosErr;
							if (!Codec::LowerBytesValue(D.Type, *D.DefaultForm, Bytes, PosErr) || Bytes.Num() < static_cast<int32>(sizeof(FVector3f)))
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
									FString::Printf(TEXT("User Position '%s': %s"), *D.Name.ToString(), *PosErr),
									FString(), D.DefaultForm->Line);
								return false;
							}
							FVector3f Pos3f;
							FMemory::Memcpy(&Pos3f, Bytes.GetData(), sizeof(FVector3f));
							PosVal = FVector(Pos3f.X, Pos3f.Y, Pos3f.Z);
						}
						Store.SetPositionParameterValue(PosVal, D.Name, false);
					}
					else if (D.Type.GetSize() > 0)
					{
						TArray<uint8> Bytes;
						if (D.DefaultForm)
						{
							FString ValErr;
							if (!Codec::LowerBytesValue(D.Type, *D.DefaultForm, Bytes, ValErr))
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
									FString::Printf(TEXT("User variable '%s': %s"), *D.Name.ToString(), *ValErr),
									FString(), D.DefaultForm->Line);
								return false;
							}
						}
						else
						{
							Bytes.SetNumZeroed(D.Type.GetSize());
						}
						Store.SetParameterData(Bytes.GetData(), Var, false);
					}
				}

				if (UNiagaraSystemEditorData* EdData = Cast<UNiagaraSystemEditorData>(System.GetEditorData()))
				{
					EdData->SyncUserScriptVariables(&System);
				}
				FPropertyChangedEvent PropEvent(nullptr, EPropertyChangeType::ValueSet);
				System.PostEditChangeProperty(PropEvent);
			}

			// 3. SystemSpawn & SystemUpdate stages.
			UNiagaraStackEditorData* SysStackData = Comments::GetSystemStackEditorData(System);
			for (ENiagaraScriptUsage Usage : { ENiagaraScriptUsage::SystemSpawnScript, ENiagaraScriptUsage::SystemUpdateScript })
			{
				const FDslForm* const* FoundStage = StageForms.Find(Usage);
				if (!LowerStage(Session, nullptr, Usage, FoundStage ? *FoundStage : nullptr, Diag))
				{
					return false;
				}
				Comments::WriteStackComment(SysStackData, Comments::KeyStage(Bridge::UsageToStageName(Usage)),
					FoundStage ? Comments::ExtractFormComment(**FoundStage) : FString());
			}

			return true;
		}

		bool LowerEmitterEntry(
			Bridge::FScopedNiagaraEditSession& Session,
			UNiagaraSystem& System,
			const FDslForm& EmitterForm,
			bool& bOutEmitterListChanged,
			FLowerDiagnostics& Diag,
			FGraphDslError& OutError)
		{
			if (EmitterForm.Items.Num() < 2 || !IsSymbolForm(EmitterForm.Items[1]))
			{
				Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					TEXT("Expected (emitter `Name` ...)."), FString(), EmitterForm.Line);
				return false;
			}
			const FName EmitterName(*EmitterForm.Items[1].StringValue);

			// Parse optional header keywords (`:enabled`, `:mode`) before section lists.
			bool bEmitterEnabled = true;
			bool bWantStateless = false;
			int32 SectionStart = 2;
			while (SectionStart < EmitterForm.Items.Num() && EmitterForm.Items[SectionStart].IsKeyword())
			{
				if (SectionStart + 1 >= EmitterForm.Items.Num())
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
						TEXT("Missing keyword value in emitter header."), FString(), EmitterForm.Items[SectionStart].Line);
					return false;
				}
				const FString Key = EmitterForm.Items[SectionStart].KeywordBody();
				const FDslForm& Val = EmitterForm.Items[SectionStart + 1];
				if (Key.Equals(TEXT("enabled"), ESearchCase::CaseSensitive))
				{
					if (Val.Kind != EDslFormKind::Bool)
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
							TEXT("Emitter :enabled requires Bool."), FString(), Val.Line);
						return false;
					}
					bEmitterEnabled = Val.bBoolValue;
				}
				else if (Key.Equals(TEXT("mode"), ESearchCase::CaseSensitive))
				{
					if (Val.Kind != EDslFormKind::String && Val.Kind != EDslFormKind::Symbol)
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
							TEXT("Emitter :mode must be \"Standard\" or \"Stateless\"."), FString(), Val.Line);
						return false;
					}
					if (Val.StringValue.Equals(TEXT("Stateless"), ESearchCase::IgnoreCase)
						|| Val.StringValue.Equals(TEXT("Lightweight"), ESearchCase::IgnoreCase))
					{
						bWantStateless = true;
					}
					else if (!Val.StringValue.Equals(TEXT("Standard"), ESearchCase::IgnoreCase))
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Unknown emitter :mode '%s'. Use \"Standard\" or \"Stateless\"."), *Val.StringValue),
							FString(), Val.Line);
						return false;
					}
				}
				else
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Unknown emitter header keyword ':%s'."), *Key), FString(), EmitterForm.Items[SectionStart].Line);
					return false;
				}
				SectionStart += 2;
			}

			// Locate existing emitter or create a new Standard / Stateless / Inherited one.
			TSharedPtr<FNiagaraEmitterHandleViewModel> HandleVM = Session.FindEmitterHandleViewModel(EmitterName);
			if (!HandleVM.IsValid() && Session.IsStandaloneEmitter() && Session.GetSystemViewModel()->GetEmitterHandleViewModels().Num() == 1)
			{
				HandleVM = Session.GetSystemViewModel()->GetEmitterHandleViewModels()[0];
			}
			if (!HandleVM.IsValid())
			{
				const FString InheritsPath = ExtractInheritsPath(EmitterForm);
				FString AddErr;
				if (bWantStateless)
				{
					HandleVM = Bridge::AddStatelessEmitter(Session, EmitterName, AddErr);
				}
				else if (!InheritsPath.IsEmpty())
				{
					HandleVM = Bridge::AddInheritedEmitter(Session, EmitterName, InheritsPath, AddErr);
				}
				else
				{
					HandleVM = Bridge::AddEmptyEmitter(Session, EmitterName, AddErr);
				}
				if (!HandleVM.IsValid())
				{
					const FName Code = AddErr.Contains(TEXT("reserved")) ? ErrorCodes::ReservedEmitterName : ErrorCodes::InvalidForm;
					Diag.Fail(Code, EGraphDslErrorKind::BadArgs, AddErr, FString(), EmitterForm.Line);
					return false;
				}
				bOutEmitterListChanged = true;
			}

			FNiagaraEmitterHandle* Handle = HandleVM->GetEmitterHandle();
			if (!Handle)
			{
				Diag.Fail(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal,
					FString::Printf(TEXT("Null emitter handle for '%s'."), *EmitterName.ToString()));
				return false;
			}

			// Full first-class Stateless / Lightweight emitter Lower support!
			if (bWantStateless || Bridge::IsStatelessEmitter(*Handle))
			{
#if WITH_NIAGARA_STATELESS
				if (bWantStateless && Handle->GetEmitterMode() != ENiagaraEmitterMode::Stateless)
				{
					Handle->SetEmitterMode(System, ENiagaraEmitterMode::Stateless);
				}
				else if (!bWantStateless && Handle->GetEmitterMode() == ENiagaraEmitterMode::Stateless)
				{
					Handle->SetEmitterMode(System, ENiagaraEmitterMode::Standard);
				}

				if (Bridge::IsStatelessEmitter(*Handle))
				{
					if (HandleVM->GetIsEnabled() != bEmitterEnabled)
					{
						HandleVM->SetIsEnabled(bEmitterEnabled, /*bRequestRecompile=*/false);
					}
					return Stateless::LowerStatelessEmitter(Session, System, *Handle, EmitterForm, SectionStart, OutError);
				}
#else
				return Stateless::LowerStatelessEmitter(Session, System, *Handle, EmitterForm, SectionStart, OutError);
#endif
			}

			Bridge::ModifyEmitterAndSubObjects(System, *Handle);
			if (HandleVM->GetIsEnabled() != bEmitterEnabled)
			{
				HandleVM->SetIsEnabled(bEmitterEnabled, /*bRequestRecompile=*/false);
			}

			FVersionedNiagaraEmitter VersionedEmitter = Handle->GetInstance();
			FVersionedNiagaraEmitterData* EmitterData = Handle->GetEmitterData();
			if (!VersionedEmitter.Emitter || !EmitterData)
			{
				Diag.Fail(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal, TEXT("Missing FVersionedNiagaraEmitterData."));
				return false;
			}
			UNiagaraStackEditorData* EmitterStackData = Comments::GetEmitterStackEditorData(*EmitterData);
			Comments::WriteStackComment(EmitterStackData, Comments::KeyEmitter(), Comments::ExtractFormComment(EmitterForm));

			// Parse sections.
			const FDslForm* SettingsForm = nullptr;
			TMap<ENiagaraScriptUsage, const FDslForm*> StageForms;
			TArray<const FDslForm*> EventHandlerForms;
			TArray<const FDslForm*> SimStageForms;
			TArray<const FDslForm*> RendererForms;

			for (int32 Idx = SectionStart; Idx < EmitterForm.Items.Num(); ++Idx)
			{
				const FDslForm& Child = EmitterForm.Items[Idx];
				if (!IsListForm(Child))
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
						FString::Printf(TEXT("Unexpected item %s in emitter '%s'."), *DescribeForm(Child), *EmitterName.ToString()),
						FString(), Child.Line);
					return false;
				}
				const FString Head = Child.Head();
				if (Head.Equals(TEXT("inherits"), ESearchCase::CaseSensitive))
				{
					continue;
				}
				if (Head.Equals(TEXT("opaque"), ESearchCase::CaseSensitive))
				{
					continue;
				}
				if (Head.Equals(TEXT("settings"), ESearchCase::CaseSensitive))
				{
					SettingsForm = &Child;
				}
				else if (Head.Equals(TEXT("stage"), ESearchCase::CaseSensitive))
				{
					if (Child.Items.Num() < 2 || !IsSymbolForm(Child.Items[1]))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Expected (stage `StageName` ...)."), FString(), Child.Line);
						return false;
					}
					ENiagaraScriptUsage Usage;
					if (!Bridge::StageNameToUsage(Child.Items[1].StringValue, Usage) || Bridge::IsSystemStage(Usage))
					{
						Diag.Fail(ErrorCodes::UnknownStage, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Invalid emitter stage '%s'. Use EmitterSpawn, EmitterUpdate, ParticleSpawn, or ParticleUpdate."),
								*Child.Items[1].StringValue),
							FString(), Child.Line);
						return false;
					}
					StageForms.Add(Usage, &Child);
				}
				else if (Head.Equals(TEXT("event-handler"), ESearchCase::CaseSensitive))
				{
					EventHandlerForms.Add(&Child);
				}
				else if (Head.Equals(TEXT("sim-stage"), ESearchCase::CaseSensitive))
				{
					SimStageForms.Add(&Child);
				}
				else if (Head.Equals(TEXT("renderer"), ESearchCase::CaseSensitive))
				{
					RendererForms.Add(&Child);
				}
				else
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Unknown section '%s' in emitter '%s'."), *Head, *EmitterName.ToString()),
						FString(), Child.Line);
					return false;
				}
			}

			// 1. Apply Emitter Settings (full EditAnywhere reflection).
			{
				TMap<FString, const FDslForm*> SettingMap;
				if (SettingsForm)
				{
					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(*SettingsForm, 1, Pairs))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed emitter (settings ...)."), FString(), SettingsForm->Line);
						return false;
					}
					for (const auto& P : Pairs) { SettingMap.Add(P.Key, P.Value); }
				}

				FVersionedNiagaraEmitterData DefaultData;
				const UScriptStruct* DataStruct = FVersionedNiagaraEmitterData::StaticStruct();
				const Codec::FNiagaraEmitterContext EmitterBase(VersionedEmitter.Emitter, VersionedEmitter.Version);
				Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks(EmitterBase);
				TSet<FString> Applied;
				for (TFieldIterator<FProperty> It(DataStruct); It; ++It)
				{
					FProperty* Prop = *It;
					if (!ShouldSerializeEmitterSettingProperty(Prop))
					{
						continue;
					}
					if (const FDslForm* const* Val = SettingMap.Find(Prop->GetName()))
					{
						FString Err;
						if (!WriteSettingPropertyWithOptional(Prop, Prop->ContainerPtrToValuePtr<void>(EmitterData), **Val, Err, &Hooks, VersionedEmitter.Emitter))
						{
							Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Emitter '%s' setting '%s': %s"), *EmitterName.ToString(), *Prop->GetName(), *Err),
								FString(), (*Val)->Line);
							return false;
						}
						Applied.Add(Prop->GetName());
					}
					else
					{
						Prop->CopyCompleteValue(Prop->ContainerPtrToValuePtr<void>(EmitterData), Prop->ContainerPtrToValuePtr<const void>(&DefaultData));
					}
				}
				for (const auto& P : SettingMap)
				{
					if (!Applied.Contains(P.Key))
					{
						Diag.Fail(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Unknown or non-editable emitter setting '%s'."), *P.Key), FString(), P.Value->Line);
						return false;
					}
				}
			}

			// 2. Apply 4 standard emitter script stacks.
			for (ENiagaraScriptUsage Usage : {
				ENiagaraScriptUsage::EmitterSpawnScript,
				ENiagaraScriptUsage::EmitterUpdateScript,
				ENiagaraScriptUsage::ParticleSpawnScript,
				ENiagaraScriptUsage::ParticleUpdateScript })
			{
				const FDslForm* const* FoundStage = StageForms.Find(Usage);
				if (!LowerStage(Session, HandleVM, Usage, FoundStage ? *FoundStage : nullptr, Diag))
				{
					return false;
				}
				Comments::WriteStackComment(EmitterStackData, Comments::KeyStage(Bridge::UsageToStageName(Usage)),
					FoundStage ? Comments::ExtractFormComment(**FoundStage) : FString());
			}

			// 2B. Reconcile Event Handlers (full first-class DSL support).
			{
				struct FDesiredEventHandler
				{
					const FDslForm* Form = nullptr;
					int32 ModulesStartIdx = 2;
					FNiagaraEventScriptProperties Props;
				};

				TArray<FDesiredEventHandler> DesiredEvents;
				for (const FDslForm* EvForm : EventHandlerForms)
				{
					if (EvForm->Items.Num() < 2 || !IsSymbolForm(EvForm->Items[1]))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
							TEXT("Expected (event-handler `Name` :source-emitter `Emitter` :source-event `Event` ...)."),
							FString(), EvForm->Line);
						return false;
					}

					FDesiredEventHandler DE;
					DE.Form = EvForm;
					DE.Props.ExecutionMode = EScriptExecutionMode::EveryParticle;
					DE.Props.SpawnNumber = 0;
					DE.Props.MaxEventsPerFrame = 0;
					DE.Props.bRandomSpawnNumber = false;
					DE.Props.MinSpawnNumber = 0;
					DE.Props.UpdateAttributeInitialValues = true;

					FString SourceEmitterStr;
					int32 Cursor = 2;
					while (Cursor < EvForm->Items.Num() && EvForm->Items[Cursor].IsKeyword())
					{
						if (Cursor + 1 >= EvForm->Items.Num())
						{
							Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
								TEXT("Missing keyword value in (event-handler ...)."), FString(), EvForm->Items[Cursor].Line);
							return false;
						}
						const FString Key = EvForm->Items[Cursor].KeywordBody();
						const FDslForm& Val = EvForm->Items[Cursor + 1];
						Cursor += 2;

						if (Key.Equals(TEXT("inherited"), ESearchCase::CaseSensitive))
						{
							continue;
						}
						if (Key.Equals(TEXT("source-emitter"), ESearchCase::CaseSensitive))
						{
							if (Val.Kind != EDslFormKind::Symbol && Val.Kind != EDslFormKind::String)
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT(":source-emitter requires an emitter name."), FString(), Val.Line);
								return false;
							}
							SourceEmitterStr = Val.StringValue;
						}
						else if (Key.Equals(TEXT("source-event"), ESearchCase::CaseSensitive))
						{
							if (Val.Kind != EDslFormKind::Symbol && Val.Kind != EDslFormKind::String)
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT(":source-event requires an event name."), FString(), Val.Line);
								return false;
							}
							DE.Props.SourceEventName = FName(*Val.StringValue);
						}
						else if (Key.Equals(TEXT("execution-mode"), ESearchCase::CaseSensitive))
						{
							if ((Val.Kind != EDslFormKind::String && Val.Kind != EDslFormKind::Symbol)
								|| !StringToExecutionMode(Val.StringValue, DE.Props.ExecutionMode))
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
									FString::Printf(TEXT("Invalid :execution-mode '%s'. Use EveryParticle or SpawnedParticles."), *DescribeForm(Val)),
									FString(), Val.Line);
								return false;
							}
						}
						else if (Key.Equals(TEXT("spawn-number"), ESearchCase::CaseSensitive))
						{
							if (Val.Kind != EDslFormKind::Int || Val.IntValue < 0)
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT(":spawn-number requires a non-negative Int."), FString(), Val.Line);
								return false;
							}
							DE.Props.SpawnNumber = static_cast<uint32>(Val.IntValue);
						}
						else if (Key.Equals(TEXT("max-events"), ESearchCase::CaseSensitive))
						{
							if (Val.Kind != EDslFormKind::Int || Val.IntValue < 0)
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT(":max-events requires a non-negative Int."), FString(), Val.Line);
								return false;
							}
							DE.Props.MaxEventsPerFrame = static_cast<uint32>(Val.IntValue);
						}
						else if (Key.Equals(TEXT("random-spawn"), ESearchCase::CaseSensitive))
						{
							if (Val.Kind != EDslFormKind::Bool)
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT(":random-spawn requires Bool."), FString(), Val.Line);
								return false;
							}
							DE.Props.bRandomSpawnNumber = Val.bBoolValue;
						}
						else if (Key.Equals(TEXT("min-spawn-number"), ESearchCase::CaseSensitive))
						{
							if (Val.Kind != EDslFormKind::Int || Val.IntValue < 0)
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT(":min-spawn-number requires a non-negative Int."), FString(), Val.Line);
								return false;
							}
							DE.Props.MinSpawnNumber = static_cast<uint32>(Val.IntValue);
						}
						else if (Key.Equals(TEXT("update-initial-values"), ESearchCase::CaseSensitive))
						{
							if (Val.Kind != EDslFormKind::Bool)
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT(":update-initial-values requires Bool."), FString(), Val.Line);
								return false;
							}
							DE.Props.UpdateAttributeInitialValues = Val.bBoolValue;
						}
						else
						{
							Diag.Fail(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Unknown keyword ':%s' on (event-handler ...)."), *Key), FString(), EvForm->Items[Cursor - 2].Line);
							return false;
						}
					}

					// Resolve SourceEmitterID: self-reference MUST use invalid FGuid()!
					if (!SourceEmitterStr.IsEmpty()
						&& !SourceEmitterStr.Equals(TEXT("self"), ESearchCase::IgnoreCase)
						&& !SourceEmitterStr.Equals(EmitterName.ToString(), ESearchCase::IgnoreCase))
					{
						bool bFoundSource = false;
						for (const FNiagaraEmitterHandle& OtherHandle : System.GetEmitterHandles())
						{
							if (OtherHandle.GetName().ToString().Equals(SourceEmitterStr, ESearchCase::IgnoreCase))
							{
								DE.Props.SourceEmitterID = OtherHandle.GetId();
								bFoundSource = true;
								break;
							}
						}
						if (!bFoundSource)
						{
							FGuid ParsedGuid;
							if (FGuid::Parse(SourceEmitterStr, ParsedGuid))
							{
								DE.Props.SourceEmitterID = ParsedGuid;
							}
							else
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
									FString::Printf(TEXT("Event handler references unknown :source-emitter '%s'."), *SourceEmitterStr),
									FString(), EvForm->Line);
								return false;
							}
						}
					}
					else
					{
						DE.Props.SourceEmitterID = FGuid();
					}

					DE.ModulesStartIdx = Cursor;
					DesiredEvents.Add(MoveTemp(DE));
				}

				const TArray<FNiagaraEventScriptProperties>& ExistingEvents = EmitterData->GetEventHandlers();
				TArray<FGuid> ExistingUsageIds;
				ExistingUsageIds.Reserve(ExistingEvents.Num());
				for (const FNiagaraEventScriptProperties& Ev : ExistingEvents)
				{
					ExistingUsageIds.Add(Ev.Script ? Ev.Script->GetUsageId() : FGuid());
				}

				TArray<bool> ExistingMatched;
				ExistingMatched.Init(false, ExistingUsageIds.Num());
				TArray<FGuid> DesiredUsageIds;
				DesiredUsageIds.Init(FGuid(), DesiredEvents.Num());

				for (int32 DIdx = 0; DIdx < DesiredEvents.Num(); ++DIdx)
				{
					if (ExistingUsageIds.IsValidIndex(DIdx) && ExistingUsageIds[DIdx].IsValid())
					{
						ExistingMatched[DIdx] = true;
						DesiredUsageIds[DIdx] = ExistingUsageIds[DIdx];
					}
				}

				for (int32 EIdx = ExistingUsageIds.Num() - 1; EIdx >= 0; --EIdx)
				{
					if (ExistingMatched[EIdx] || !ExistingUsageIds[EIdx].IsValid()) continue;
					UNiagaraStackScriptItemGroup* EvGroup = Session.FindScriptGroup(HandleVM, ENiagaraScriptUsage::ParticleEventScript, ExistingUsageIds[EIdx]);
					if (!EvGroup) continue;
					FString DelErr;
					if (!Bridge::DeleteEventHandlerSafe(*EvGroup, DelErr))
					{
						Diag.Fail(ErrorCodes::InheritedImmutable, EGraphDslErrorKind::BadArgs, DelErr, FString(), EmitterForm.Line);
						return false;
					}
				}

				const bool bTouchedEvents = (DesiredEvents.Num() > 0 || ExistingUsageIds.Num() > 0);
				for (int32 DIdx = 0; DIdx < DesiredEvents.Num(); ++DIdx)
				{
					FDesiredEventHandler& DE = DesiredEvents[DIdx];
					FGuid TargetUsageId = DesiredUsageIds[DIdx];

					if (TargetUsageId.IsValid())
					{
						if (FNiagaraEventScriptProperties* LiveProps = EmitterData->GetEventHandlerByIdUnsafe(TargetUsageId))
						{
							LiveProps->SourceEmitterID = DE.Props.SourceEmitterID;
							LiveProps->SourceEventName = DE.Props.SourceEventName;
							LiveProps->ExecutionMode = DE.Props.ExecutionMode;
							LiveProps->SpawnNumber = DE.Props.SpawnNumber;
							LiveProps->MaxEventsPerFrame = DE.Props.MaxEventsPerFrame;
							LiveProps->bRandomSpawnNumber = DE.Props.bRandomSpawnNumber;
							LiveProps->MinSpawnNumber = DE.Props.MinSpawnNumber;
							LiveProps->UpdateAttributeInitialValues = DE.Props.UpdateAttributeInitialValues;
						}
					}
					else
					{
						FString AddErr;
						if (!Bridge::AddEventHandler(*HandleVM, DE.Props, AddErr))
						{
							Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Internal, AddErr, FString(), DE.Form->Line);
							return false;
						}
						TargetUsageId = DE.Props.Script ? DE.Props.Script->GetUsageId() : FGuid();
					}

					if (!LowerStage(Session, HandleVM, ENiagaraScriptUsage::ParticleEventScript, DE.Form, Diag, TargetUsageId, DE.ModulesStartIdx))
					{
						return false;
					}
					if (TargetUsageId.IsValid())
					{
						Comments::WriteStackComment(EmitterStackData, Comments::KeyEventHandler(TargetUsageId), Comments::ExtractFormComment(*DE.Form));
					}
				}

				if (bTouchedEvents)
				{
					System.RecomputeExecutionOrderForEmitter(VersionedEmitter);
					System.ComputeEmittersExecutionOrder();
					System.RequestCompileForEmitter(VersionedEmitter);
				}
			}

			// 2C. Reconcile Simulation Stages (full first-class DSL support + in-place reordering).
			{
				struct FDesiredSimStage
				{
					const FDslForm* Form = nullptr;
					FName StageName;
					bool bEnabled = true;
					TMap<FString, const FDslForm*> PropMap;
					int32 ModulesStartIdx = 2;
				};

				TArray<FDesiredSimStage> DesiredStages;
				for (const FDslForm* SForm : SimStageForms)
				{
					if (SForm->Items.Num() < 2 || !IsSymbolForm(SForm->Items[1]))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
							TEXT("Expected (sim-stage `StageName` :`IterationSource` \"Particles\" ...)."),
							FString(), SForm->Line);
						return false;
					}

					FDesiredSimStage DS;
					DS.Form = SForm;
					DS.StageName = FName(*SForm->Items[1].StringValue);

					int32 Cursor = 2;
					while (Cursor < SForm->Items.Num() && SForm->Items[Cursor].IsKeyword())
					{
						if (Cursor + 1 >= SForm->Items.Num())
						{
							Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
								TEXT("Missing keyword value in (sim-stage ...)."), FString(), SForm->Items[Cursor].Line);
							return false;
						}
						const FString Key = SForm->Items[Cursor].KeywordBody();
						const FDslForm& Val = SForm->Items[Cursor + 1];
						Cursor += 2;

						if (Key.Equals(TEXT("inherited"), ESearchCase::CaseSensitive))
						{
							continue;
						}
						if (Key.Equals(TEXT("enabled"), ESearchCase::CaseSensitive))
						{
							if (Val.Kind != EDslFormKind::Bool)
							{
								Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT("sim-stage :enabled requires Bool."), FString(), Val.Line);
								return false;
							}
							DS.bEnabled = Val.bBoolValue;
							continue;
						}
						DS.PropMap.Add(Key, &Val);
					}
					DS.ModulesStartIdx = Cursor;
					DesiredStages.Add(MoveTemp(DS));
				}

				TArray<UNiagaraSimulationStageBase*> ExistingStages = EmitterData->GetSimulationStages();
				TArray<bool> ExistingMatched;
				ExistingMatched.Init(false, ExistingStages.Num());
				TArray<UNiagaraSimulationStageBase*> DesiredMatchedStages;
				DesiredMatchedStages.Init(nullptr, DesiredStages.Num());

				// Pass A: match inherited stages in strict monotone order.
				int32 InheritedStageSearch = 0;
				for (int32 EIdx = 0; EIdx < ExistingStages.Num(); ++EIdx)
				{
					UNiagaraSimulationStageBase* St = ExistingStages[EIdx];
					if (!St || !St->Script) continue;
					UNiagaraStackScriptItemGroup* StGroup = Session.FindScriptGroup(HandleVM, ENiagaraScriptUsage::ParticleSimulationStageScript, St->Script->GetUsageId());
					if (!StGroup || !Bridge::IsSimulationStageInherited(*StGroup)) continue;

					for (int32 DIdx = InheritedStageSearch; DIdx < DesiredStages.Num(); ++DIdx)
					{
						if (DesiredMatchedStages[DIdx] != nullptr) continue;
						if (DesiredStages[DIdx].StageName == St->SimulationStageName)
						{
							ExistingMatched[EIdx] = true;
							DesiredMatchedStages[DIdx] = St;
							InheritedStageSearch = DIdx + 1;
							break;
						}
					}
					if (!ExistingMatched[EIdx])
					{
						Diag.Fail(ErrorCodes::InheritedImmutable, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Inherited simulation stage '%s' cannot be deleted or reordered relative to other inherited stages."), *St->SimulationStageName.ToString()),
							FString(), EmitterForm.Line);
						return false;
					}
				}

				// Pass B: match non-inherited stages by name.
				for (int32 EIdx = 0; EIdx < ExistingStages.Num(); ++EIdx)
				{
					if (ExistingMatched[EIdx] || !ExistingStages[EIdx]) continue;
					for (int32 DIdx = 0; DIdx < DesiredStages.Num(); ++DIdx)
					{
						if (DesiredMatchedStages[DIdx] != nullptr) continue;
						if (DesiredStages[DIdx].StageName == ExistingStages[EIdx]->SimulationStageName)
						{
							ExistingMatched[EIdx] = true;
							DesiredMatchedStages[DIdx] = ExistingStages[EIdx];
							break;
						}
					}
				}

				// Delete unmatched non-inherited stages in reverse order.
				for (int32 EIdx = ExistingStages.Num() - 1; EIdx >= 0; --EIdx)
				{
					if (ExistingMatched[EIdx] || !ExistingStages[EIdx] || !ExistingStages[EIdx]->Script) continue;
					UNiagaraStackScriptItemGroup* StGroup = Session.FindScriptGroup(HandleVM, ENiagaraScriptUsage::ParticleSimulationStageScript, ExistingStages[EIdx]->Script->GetUsageId());
					if (!StGroup) continue;
					FString DelErr;
					if (!Bridge::DeleteSimulationStageSafe(*StGroup, DelErr))
					{
						Diag.Fail(ErrorCodes::InheritedImmutable, EGraphDslErrorKind::BadArgs, DelErr, FString(), EmitterForm.Line);
						return false;
					}
				}

				// Use a transient initialized instance (NOT CDO) because UNiagaraSimulationStageGeneric::PostInitProperties
				// skips initializing FNiagaraParameterBindingWithValue::DefaultValue on CDO.
				UNiagaraSimulationStageGeneric* DefaultStageTemplate = DesiredStages.Num() > 0
					? NewObject<UNiagaraSimulationStageGeneric>(GetTransientPackage())
					: nullptr;
				const Codec::FNiagaraEmitterContext EmitterBase(VersionedEmitter.Emitter, VersionedEmitter.Version);
				static const TArray<FName> SimStageProps = {
					FName(TEXT("EnabledBinding")), FName(TEXT("IterationSource")), FName(TEXT("NumIterations")),
					FName(TEXT("ExecuteBehavior")), FName(TEXT("bDisablePartialParticleUpdate")), FName(TEXT("DataInterface")),
					FName(TEXT("bParticleIterationStateEnabled")), FName(TEXT("ParticleIterationStateBinding")),
					FName(TEXT("ParticleIterationStateRange")), FName(TEXT("bGpuDispatchForceLinear")),
					FName(TEXT("bOverrideGpuDispatchNumThreads")), FName(TEXT("OverrideGpuDispatchNumThreadsX")),
					FName(TEXT("OverrideGpuDispatchNumThreadsY")), FName(TEXT("OverrideGpuDispatchNumThreadsZ")),
					FName(TEXT("DirectDispatchType")), FName(TEXT("DirectDispatchElementType")),
					FName(TEXT("ElementCountX")), FName(TEXT("ElementCountY")), FName(TEXT("ElementCountZ")),
				};

				for (int32 DIdx = 0; DIdx < DesiredStages.Num(); ++DIdx)
				{
					const FDesiredSimStage& DS = DesiredStages[DIdx];
					UNiagaraSimulationStageBase* TargetStage = DesiredMatchedStages[DIdx];
					if (!TargetStage)
					{
						FString AddErr;
						TargetStage = Bridge::AddSimulationStage(*HandleVM, DS.StageName, AddErr);
						if (!TargetStage)
						{
							Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Internal, AddErr, FString(), DS.Form->Line);
							return false;
						}
					}

					FString MoveErr;
					if (!Bridge::MoveSimulationStageToIndex(*HandleVM, *TargetStage, DIdx, MoveErr))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Internal, MoveErr, FString(), DS.Form->Line);
						return false;
					}

					TargetStage->Modify();
					TargetStage->SimulationStageName = DS.StageName;
					TargetStage->SetEnabled(DS.bEnabled);

					if (UNiagaraSimulationStageGeneric* GenericStage = Cast<UNiagaraSimulationStageGeneric>(TargetStage))
					{
						TSet<FString> Applied;
						for (const FName PropName : SimStageProps)
						{
							FProperty* Prop = UNiagaraSimulationStageGeneric::StaticClass()->FindPropertyByName(PropName);
							if (!Prop) continue;
							if (const FDslForm* const* Val = DS.PropMap.Find(Prop->GetName()))
							{
								const ENiagaraRendererSourceDataMode SrcMode = (PropName == TEXT("EnabledBinding"))
									? ENiagaraRendererSourceDataMode::Emitter
									: ENiagaraRendererSourceDataMode::Particles;
								const bool bStaticInt = (PropName == TEXT("OverrideGpuDispatchNumThreadsX")
									|| PropName == TEXT("OverrideGpuDispatchNumThreadsY")
									|| PropName == TEXT("OverrideGpuDispatchNumThreadsZ"));
								Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks(EmitterBase, SrcMode, bStaticInt);
								FString Err;
								if (!Props::WriteProperty(GenericStage, Prop, **Val, Err, &Hooks))
								{
									Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
										FString::Printf(TEXT("Simulation stage '%s' property '%s': %s"), *DS.StageName.ToString(), *Prop->GetName(), *Err),
										FString(), (*Val)->Line);
									return false;
								}
								Applied.Add(Prop->GetName());
							}
							else if (DefaultStageTemplate)
							{
								Prop->CopyCompleteValue(Prop->ContainerPtrToValuePtr<void>(GenericStage), Prop->ContainerPtrToValuePtr<const void>(DefaultStageTemplate));
							}
						}
						for (const auto& P : DS.PropMap)
						{
							if (!Applied.Contains(P.Key))
							{
								Diag.Fail(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
									FString::Printf(TEXT("Unknown simulation stage property '%s' on '%s'."), *P.Key, *DS.StageName.ToString()),
									FString(), P.Value->Line);
								return false;
							}
						}
					}

					TargetStage->RequestRecompile();
					TargetStage->OnChanged().Broadcast();

					const FGuid UsageId = TargetStage->Script ? TargetStage->Script->GetUsageId() : FGuid();
					if (!LowerStage(Session, HandleVM, ENiagaraScriptUsage::ParticleSimulationStageScript, DS.Form, Diag, UsageId, DS.ModulesStartIdx))
					{
						return false;
					}
					Comments::WriteStackComment(EmitterStackData, Comments::KeySimStage(TargetStage->GetMergeId()), Comments::ExtractFormComment(*DS.Form));
				}
			}

			// 3. Reconcile Renderers in-place (preserving inherited renderers).
			{
				TArray<UNiagaraRendererProperties*> ExistingRenderers = EmitterData->GetRenderers();

				auto IsInheritedRenderer = [&](const UNiagaraRendererProperties* R) -> bool
				{
					if (!R || EmitterData->GetParent().Emitter == nullptr) return false;
					if (const FVersionedNiagaraEmitterData* ParentData = EmitterData->GetParent().GetEmitterData())
					{
						for (const UNiagaraRendererProperties* PR : ParentData->GetRenderers())
						{
							if (PR && PR->GetMergeId() == R->GetMergeId())
							{
								return true;
							}
						}
					}
					return false;
				};

				struct FDesiredRenderer
				{
					UClass* Class = nullptr;
					const FDslForm* Form = nullptr;
				};
				TArray<FDesiredRenderer> DesiredRenderers;
				for (const FDslForm* RForm : RendererForms)
				{
					if (RForm->Items.Num() < 2 || !IsSymbolForm(RForm->Items[1]))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
							TEXT("Expected (renderer `Name` :class \"NiagaraSpriteRendererProperties\" ...)."), FString(), RForm->Line);
						return false;
					}
					const FDslForm* ClassVal = RForm->FindKeywordValue(TEXT(":class"));
					if (!ClassVal || (ClassVal->Kind != EDslFormKind::String && ClassVal->Kind != EDslFormKind::Symbol))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							TEXT("Renderer requires :class \"Niagara...RendererProperties\"."), FString(), RForm->Line);
						return false;
					}
					UClass* RendClass = Bridge::ResolveSubclassByName(ClassVal->StringValue, UNiagaraRendererProperties::StaticClass());
					if (!RendClass)
					{
						Diag.Fail(ErrorCodes::UnknownClass, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Unknown Niagara renderer class '%s'."), *ClassVal->StringValue), FString(), ClassVal->Line);
						return false;
					}
					DesiredRenderers.Add({ RendClass, RForm });
				}

				TArray<bool> ExistingMatched;
				ExistingMatched.Init(false, ExistingRenderers.Num());
				TArray<UNiagaraRendererProperties*> AssignedRenderers;
				AssignedRenderers.Init(nullptr, DesiredRenderers.Num());

				for (int32 DIdx = 0; DIdx < DesiredRenderers.Num(); ++DIdx)
				{
					for (int32 EIdx = 0; EIdx < ExistingRenderers.Num(); ++EIdx)
					{
						if (!ExistingMatched[EIdx] && ExistingRenderers[EIdx] && ExistingRenderers[EIdx]->GetClass() == DesiredRenderers[DIdx].Class)
						{
							ExistingMatched[EIdx] = true;
							AssignedRenderers[DIdx] = ExistingRenderers[EIdx];
							break;
						}
					}
				}

				// Protect inherited renderers from deletion.
				for (int32 EIdx = 0; EIdx < ExistingRenderers.Num(); ++EIdx)
				{
					if (!ExistingMatched[EIdx] && ExistingRenderers[EIdx] && IsInheritedRenderer(ExistingRenderers[EIdx]))
					{
						Diag.Fail(ErrorCodes::InheritedImmutable, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Inherited renderer '%s' on emitter '%s' cannot be deleted; set :enabled false instead."),
								*ExistingRenderers[EIdx]->GetClass()->GetName(), *EmitterName.ToString()),
							FString(), EmitterForm.Line);
						return false;
					}
				}

				// Remove unmatched non-inherited renderers.
				for (int32 EIdx = ExistingRenderers.Num() - 1; EIdx >= 0; --EIdx)
				{
					if (!ExistingMatched[EIdx] && ExistingRenderers[EIdx])
					{
						VersionedEmitter.Emitter->RemoveRenderer(ExistingRenderers[EIdx], VersionedEmitter.Version);
					}
				}

				// Create missing renderers and apply properties/bindings.
				for (int32 DIdx = 0; DIdx < DesiredRenderers.Num(); ++DIdx)
				{
					UNiagaraRendererProperties* Rend = AssignedRenderers[DIdx];
					if (!Rend)
					{
						Rend = NewObject<UNiagaraRendererProperties>(VersionedEmitter.Emitter, DesiredRenderers[DIdx].Class, NAME_None, RF_Transactional);
						VersionedEmitter.Emitter->AddRenderer(Rend, VersionedEmitter.Version);
					}
					const Codec::FNiagaraEmitterContext EmitterBase(VersionedEmitter.Emitter, VersionedEmitter.Version);
					if (!ParseRendererPropertiesObject(*Rend, EmitterBase, *DesiredRenderers[DIdx].Form, Diag))
					{
						return false;
					}
					const FString RendName = FString::Printf(TEXT("%s_%d"), *Rend->GetClass()->GetName(), DIdx);
					Comments::WriteStackComment(EmitterStackData, Comments::KeyRenderer(RendName), Comments::ExtractFormComment(*DesiredRenderers[DIdx].Form));
				}
				System.ComputeRenderersDrawOrder();
			}

			return true;
		}
		bool ApplySystemSettingsSection(
			UNiagaraSystem& System,
			const FDslForm* SettingsForm,
			FLowerDiagnostics& Diag)
		{
			TMap<FString, const FDslForm*> SettingMap;
			if (SettingsForm)
			{
				TArray<TPair<FString, const FDslForm*>> Pairs;
				if (!Values::ParseKeywordPairs(*SettingsForm, 1, Pairs))
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed system (settings ...)."), FString(), SettingsForm->Line);
					return false;
				}
				for (const auto& P : Pairs) { SettingMap.Add(P.Key, P.Value); }
			}

			const UNiagaraSystem* CDO = GetDefault<UNiagaraSystem>();
			Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks();
			TSet<FString> Applied;
			for (TFieldIterator<FProperty> It(UNiagaraSystem::StaticClass()); It; ++It)
			{
				FProperty* Prop = *It;
				if (!ShouldSerializeSystemSettingProperty(Prop))
				{
					continue;
				}
				if (const FDslForm* const* Val = SettingMap.Find(Prop->GetName()))
				{
					FString Err;
					if (!WriteSettingPropertyWithOptional(Prop, Prop->ContainerPtrToValuePtr<void>(&System), **Val, Err, &Hooks, &System))
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("System setting '%s': %s"), *Prop->GetName(), *Err), FString(), (*Val)->Line);
						return false;
					}
					Applied.Add(Prop->GetName());
				}
				else
				{
					Prop->CopyCompleteValue(Prop->ContainerPtrToValuePtr<void>(&System), Prop->ContainerPtrToValuePtr<const void>(CDO));
				}
			}
			FPropertyChangedEvent SettingsPropEvent(nullptr, EPropertyChangeType::ValueSet);
			System.PostEditChangeProperty(SettingsPropEvent);
			for (const auto& P : SettingMap)
			{
				if (!Applied.Contains(P.Key))
				{
					Diag.Fail(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Unknown or non-editable system setting '%s'."), *P.Key), FString(), P.Value->Line);
					return false;
				}
			}
			return true;
		}

		bool ApplySystemUserVarsSection(
			UNiagaraSystem& System,
			const FDslForm* UserVarsForm,
			FLowerDiagnostics& Diag)
		{
			struct FDesiredUserVar
			{
				FName Name;
				FNiagaraTypeDefinition Type;
				const FDslForm* DefaultForm = nullptr;
				int32 Line = 0;
			};
			TArray<FDesiredUserVar> DesiredVars;
			if (UserVarsForm)
			{
				for (int32 Idx = 1; Idx < UserVarsForm->Items.Num(); ++Idx)
				{
					const FDslForm& VarForm = UserVarsForm->Items[Idx];
					if (!IsListForm(VarForm) || !VarForm.Head().Equals(TEXT("var"), ESearchCase::CaseSensitive) || VarForm.Items.Num() < 2 || !IsSymbolForm(VarForm.Items[1]))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
							FString::Printf(TEXT("Expected (var `User.Name` :type \"Float\" :default 1.0), got %s."), *DescribeForm(VarForm)),
							FString(), VarForm.Line);
						return false;
					}
					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(VarForm, 2, Pairs))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed (var ...) keywords."), FString(), VarForm.Line);
						return false;
					}
					FString TypeStr;
					const FDslForm* DefaultForm = nullptr;
					for (const auto& P : Pairs)
					{
						if (P.Key.Equals(TEXT("type"), ESearchCase::CaseSensitive)) TypeStr = P.Value->StringValue;
						else if (P.Key.Equals(TEXT("default"), ESearchCase::CaseSensitive)) DefaultForm = P.Value;
						else
						{
							Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Unknown keyword ':%s' in (var ...)."), *P.Key), FString(), VarForm.Line);
							return false;
						}
					}
					FNiagaraTypeDefinition TypeDef;
					FString TypeErr;
					if (!Codec::TypeNameToNiagaraTypeDef(TypeStr, TypeDef, TypeErr))
					{
						Diag.Fail(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), VarForm.Line);
						return false;
					}

					FString VarNameStr = VarForm.Items[1].StringValue;
					if (!VarNameStr.StartsWith(TEXT("User.")))
					{
						VarNameStr = TEXT("User.") + VarNameStr;
					}

					FDesiredUserVar D;
					D.Name = FName(*VarNameStr);
					D.Type = TypeDef;
					D.DefaultForm = DefaultForm;
					D.Line = VarForm.Line;
					DesiredVars.Add(MoveTemp(D));
				}
			}

			if (UNiagaraSystemEditorData* EdData = Cast<UNiagaraSystemEditorData>(System.GetEditorData()))
			{
				EdData->Modify();
			}

			FNiagaraUserRedirectionParameterStore& Exposed = System.GetExposedParameters();
			FNiagaraParameterStore& Store = Exposed;

			TArray<FNiagaraVariable> CurrentVars;
			Exposed.GetUserParameters(CurrentVars);
			for (FNiagaraVariable& Cur : CurrentVars)
			{
				Exposed.RedirectUserVariable(Cur);
			}

			for (const FNiagaraVariable& Cur : CurrentVars)
			{
				const bool bKeep = DesiredVars.ContainsByPredicate([&Cur](const FDesiredUserVar& D)
				{
					return D.Name == Cur.GetName() && D.Type == Cur.GetType();
				});
				if (!bKeep)
				{
					Store.RemoveParameter(Cur);
					System.HandleVariableRemoved(Cur, /*bUpdateContexts=*/true);
				}
			}

			for (const FDesiredUserVar& D : DesiredVars)
			{
				FNiagaraVariable Var(D.Type, D.Name);
				if (Store.IndexOf(Var) == INDEX_NONE)
				{
					Store.AddParameter(Var, /*bInitialize=*/true, /*bTriggerRebind=*/true);
				}

				if (D.Type.IsDataInterface())
				{
					UNiagaraDataInterface* DI = Store.GetDataInterface(Var);
					if (!DI && D.Type.GetClass())
					{
						DI = NewObject<UNiagaraDataInterface>(&System, D.Type.GetClass(), NAME_None, RF_Transactional);
						Store.SetDataInterface(DI, Var);
					}
					if (DI && D.DefaultForm)
					{
						FString DIErr;
						if (!Codec::LowerDataInterfaceForm(*DI, *D.DefaultForm, /*bResetOmittedToCDO=*/true, DIErr))
						{
							Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("User DataInterface '%s': %s"), *D.Name.ToString(), *DIErr),
								FString(), D.DefaultForm->Line);
							return false;
						}
					}
					Store.OnInterfaceChange();
				}
				else if (D.Type.IsUObject())
				{
					UObject* TargetObj = nullptr;
					if (D.DefaultForm)
					{
						FString ObjErr;
						if (!Codec::ParseObjectForm(*D.DefaultForm, D.Type.GetClass(), TargetObj, ObjErr))
						{
							Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("User Object '%s': %s"), *D.Name.ToString(), *ObjErr),
								FString(), D.DefaultForm->Line);
							return false;
						}
					}
					Store.SetUObject(TargetObj, Var);
				}
				else if (D.Type == FNiagaraTypeDefinition::GetPositionDef())
				{
					FVector PosVal = FVector::ZeroVector;
					if (D.DefaultForm)
					{
						TArray<uint8> Bytes;
						FString PosErr;
						if (!Codec::LowerBytesValue(D.Type, *D.DefaultForm, Bytes, PosErr) || Bytes.Num() < static_cast<int32>(sizeof(FVector3f)))
						{
							Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("User Position '%s': %s"), *D.Name.ToString(), *PosErr),
								FString(), D.DefaultForm->Line);
							return false;
						}
						FVector3f Pos3f;
						FMemory::Memcpy(&Pos3f, Bytes.GetData(), sizeof(FVector3f));
						PosVal = FVector(Pos3f.X, Pos3f.Y, Pos3f.Z);
					}
					Store.SetPositionParameterValue(PosVal, D.Name, false);
				}
				else if (D.Type.GetSize() > 0)
				{
					TArray<uint8> Bytes;
					if (D.DefaultForm)
					{
						FString ValErr;
						if (!Codec::LowerBytesValue(D.Type, *D.DefaultForm, Bytes, ValErr))
						{
							Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("User variable '%s': %s"), *D.Name.ToString(), *ValErr),
								FString(), D.DefaultForm->Line);
							return false;
						}
					}
					else
					{
						Bytes.SetNumZeroed(D.Type.GetSize());
					}
					Store.SetParameterData(Bytes.GetData(), Var, false);
				}
			}

			if (UNiagaraSystemEditorData* EdData = Cast<UNiagaraSystemEditorData>(System.GetEditorData()))
			{
				EdData->SyncUserScriptVariables(&System);
			}
			FPropertyChangedEvent PropEvent(nullptr, EPropertyChangeType::ValueSet);
			System.PostEditChangeProperty(PropEvent);
			return true;
		}

		bool ApplyEmitterSettingsSection(
			FName EmitterName,
			const FVersionedNiagaraEmitter& VersionedEmitter,
			FVersionedNiagaraEmitterData* EmitterData,
			const FDslForm* SettingsForm,
			FLowerDiagnostics& Diag)
		{
			TMap<FString, const FDslForm*> SettingMap;
			if (SettingsForm)
			{
				TArray<TPair<FString, const FDslForm*>> Pairs;
				if (!Values::ParseKeywordPairs(*SettingsForm, 1, Pairs))
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed emitter (settings ...)."), FString(), SettingsForm->Line);
					return false;
				}
				for (const auto& P : Pairs) { SettingMap.Add(P.Key, P.Value); }
			}

			FVersionedNiagaraEmitterData DefaultData;
			const UScriptStruct* DataStruct = FVersionedNiagaraEmitterData::StaticStruct();
			const Codec::FNiagaraEmitterContext EmitterBase(VersionedEmitter.Emitter, VersionedEmitter.Version);
			Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks(EmitterBase);
			TSet<FString> Applied;
			for (TFieldIterator<FProperty> It(DataStruct); It; ++It)
			{
				FProperty* Prop = *It;
				if (!ShouldSerializeEmitterSettingProperty(Prop))
				{
					continue;
				}
				if (const FDslForm* const* Val = SettingMap.Find(Prop->GetName()))
				{
					FString Err;
					if (!WriteSettingPropertyWithOptional(Prop, Prop->ContainerPtrToValuePtr<void>(EmitterData), **Val, Err, &Hooks, VersionedEmitter.Emitter))
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Emitter '%s' setting '%s': %s"), *EmitterName.ToString(), *Prop->GetName(), *Err),
							FString(), (*Val)->Line);
						return false;
					}
					Applied.Add(Prop->GetName());
				}
				else
				{
					Prop->CopyCompleteValue(Prop->ContainerPtrToValuePtr<void>(EmitterData), Prop->ContainerPtrToValuePtr<const void>(&DefaultData));
				}
			}
			for (const auto& P : SettingMap)
			{
				if (!Applied.Contains(P.Key))
				{
					Diag.Fail(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Unknown or non-editable emitter setting '%s'."), *P.Key), FString(), P.Value->Line);
					return false;
				}
			}
			return true;
		}

		struct FParsedEventHandler
		{
			const FDslForm* Form = nullptr;
			int32 ModulesStartIdx = 2;
			FNiagaraEventScriptProperties Props;
		};

		bool ParseSingleEventHandlerForm(
			UNiagaraSystem& System,
			FName EmitterName,
			const FDslForm* EvForm,
			FParsedEventHandler& OutDE,
			FLowerDiagnostics& Diag)
		{
			if (!EvForm || EvForm->Items.Num() < 2 || !IsSymbolForm(EvForm->Items[1]))
			{
				Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					TEXT("Expected (event-handler `Name` :source-emitter `Emitter` :source-event `Event` ...)."),
					FString(), EvForm ? EvForm->Line : 0);
				return false;
			}

			OutDE = FParsedEventHandler();
			OutDE.Form = EvForm;
			OutDE.Props.ExecutionMode = EScriptExecutionMode::EveryParticle;
			OutDE.Props.SpawnNumber = 0;
			OutDE.Props.MaxEventsPerFrame = 0;
			OutDE.Props.bRandomSpawnNumber = false;
			OutDE.Props.MinSpawnNumber = 0;
			OutDE.Props.UpdateAttributeInitialValues = true;

			FString SourceEmitterStr;
			int32 Cursor = 2;
			while (Cursor < EvForm->Items.Num() && EvForm->Items[Cursor].IsKeyword())
			{
				if (Cursor + 1 >= EvForm->Items.Num())
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
						TEXT("Missing keyword value in (event-handler ...)."), FString(), EvForm->Items[Cursor].Line);
					return false;
				}
				const FString Key = EvForm->Items[Cursor].KeywordBody();
				const FDslForm& Val = EvForm->Items[Cursor + 1];
				Cursor += 2;

				if (Key.Equals(TEXT("inherited"), ESearchCase::CaseSensitive))
				{
					continue;
				}
				if (Key.Equals(TEXT("source-emitter"), ESearchCase::CaseSensitive))
				{
					if (Val.Kind != EDslFormKind::Symbol && Val.Kind != EDslFormKind::String)
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT(":source-emitter requires an emitter name."), FString(), Val.Line);
						return false;
					}
					SourceEmitterStr = Val.StringValue;
				}
				else if (Key.Equals(TEXT("source-event"), ESearchCase::CaseSensitive))
				{
					if (Val.Kind != EDslFormKind::Symbol && Val.Kind != EDslFormKind::String)
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT(":source-event requires an event name."), FString(), Val.Line);
						return false;
					}
					OutDE.Props.SourceEventName = FName(*Val.StringValue);
				}
				else if (Key.Equals(TEXT("execution-mode"), ESearchCase::CaseSensitive))
				{
					if ((Val.Kind != EDslFormKind::String && Val.Kind != EDslFormKind::Symbol)
						|| !StringToExecutionMode(Val.StringValue, OutDE.Props.ExecutionMode))
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Invalid :execution-mode '%s'. Use EveryParticle or SpawnedParticles."), *DescribeForm(Val)),
							FString(), Val.Line);
						return false;
					}
				}
				else if (Key.Equals(TEXT("spawn-number"), ESearchCase::CaseSensitive))
				{
					if (Val.Kind != EDslFormKind::Int || Val.IntValue < 0)
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT(":spawn-number requires a non-negative Int."), FString(), Val.Line);
						return false;
					}
					OutDE.Props.SpawnNumber = static_cast<uint32>(Val.IntValue);
				}
				else if (Key.Equals(TEXT("max-events"), ESearchCase::CaseSensitive))
				{
					if (Val.Kind != EDslFormKind::Int || Val.IntValue < 0)
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT(":max-events requires a non-negative Int."), FString(), Val.Line);
						return false;
					}
					OutDE.Props.MaxEventsPerFrame = static_cast<uint32>(Val.IntValue);
				}
				else if (Key.Equals(TEXT("random-spawn"), ESearchCase::CaseSensitive))
				{
					if (Val.Kind != EDslFormKind::Bool)
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT(":random-spawn requires Bool."), FString(), Val.Line);
						return false;
					}
					OutDE.Props.bRandomSpawnNumber = Val.bBoolValue;
				}
				else if (Key.Equals(TEXT("min-spawn-number"), ESearchCase::CaseSensitive))
				{
					if (Val.Kind != EDslFormKind::Int || Val.IntValue < 0)
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT(":min-spawn-number requires a non-negative Int."), FString(), Val.Line);
						return false;
					}
					OutDE.Props.MinSpawnNumber = static_cast<uint32>(Val.IntValue);
				}
				else if (Key.Equals(TEXT("update-initial-values"), ESearchCase::CaseSensitive))
				{
					if (Val.Kind != EDslFormKind::Bool)
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT(":update-initial-values requires Bool."), FString(), Val.Line);
						return false;
					}
					OutDE.Props.UpdateAttributeInitialValues = Val.bBoolValue;
				}
				else
				{
					Diag.Fail(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Unknown keyword ':%s' on (event-handler ...)."), *Key), FString(), EvForm->Items[Cursor - 2].Line);
					return false;
				}
			}

			if (!SourceEmitterStr.IsEmpty()
				&& !SourceEmitterStr.Equals(TEXT("self"), ESearchCase::IgnoreCase)
				&& !SourceEmitterStr.Equals(EmitterName.ToString(), ESearchCase::IgnoreCase))
			{
				bool bFoundSource = false;
				for (const FNiagaraEmitterHandle& OtherHandle : System.GetEmitterHandles())
				{
					if (OtherHandle.GetName().ToString().Equals(SourceEmitterStr, ESearchCase::IgnoreCase))
					{
						OutDE.Props.SourceEmitterID = OtherHandle.GetId();
						bFoundSource = true;
						break;
					}
				}
				if (!bFoundSource)
				{
					FGuid ParsedGuid;
					if (FGuid::Parse(SourceEmitterStr, ParsedGuid))
					{
						OutDE.Props.SourceEmitterID = ParsedGuid;
					}
					else
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Event handler references unknown :source-emitter '%s'."), *SourceEmitterStr),
							FString(), EvForm->Line);
						return false;
					}
				}
			}
			else
			{
				OutDE.Props.SourceEmitterID = FGuid();
			}

			OutDE.ModulesStartIdx = Cursor;
			return true;
		}

		struct FParsedSimStage
		{
			const FDslForm* Form = nullptr;
			FName StageName;
			bool bEnabled = true;
			TMap<FString, const FDslForm*> PropMap;
			int32 ModulesStartIdx = 2;
		};

		bool ParseSingleSimStageForm(
			const FDslForm* SForm,
			FParsedSimStage& OutDS,
			FLowerDiagnostics& Diag)
		{
			if (!SForm || SForm->Items.Num() < 2 || !IsSymbolForm(SForm->Items[1]))
			{
				Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					TEXT("Expected (sim-stage `StageName` :`IterationSource` \"Particles\" ...)."),
					FString(), SForm ? SForm->Line : 0);
				return false;
			}
			OutDS = FParsedSimStage();
			OutDS.Form = SForm;
			OutDS.StageName = FName(*SForm->Items[1].StringValue);

			int32 Cursor = 2;
			while (Cursor < SForm->Items.Num() && SForm->Items[Cursor].IsKeyword())
			{
				if (Cursor + 1 >= SForm->Items.Num())
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
						TEXT("Missing keyword value in (sim-stage ...)."), FString(), SForm->Items[Cursor].Line);
					return false;
				}
				const FString Key = SForm->Items[Cursor].KeywordBody();
				const FDslForm& Val = SForm->Items[Cursor + 1];
				Cursor += 2;

				if (Key.Equals(TEXT("inherited"), ESearchCase::CaseSensitive))
				{
					continue;
				}
				if (Key.Equals(TEXT("enabled"), ESearchCase::CaseSensitive))
				{
					if (Val.Kind != EDslFormKind::Bool)
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, TEXT("sim-stage :enabled requires Bool."), FString(), Val.Line);
						return false;
					}
					OutDS.bEnabled = Val.bBoolValue;
					continue;
				}
				OutDS.PropMap.Add(Key, &Val);
			}
			OutDS.ModulesStartIdx = Cursor;
			return true;
		}

		bool ApplySingleSimStageInPlace(
			Bridge::FScopedNiagaraEditSession& Session,
			const TSharedPtr<FNiagaraEmitterHandleViewModel>& HandleVM,
			const FVersionedNiagaraEmitter& VersionedEmitter,
			FVersionedNiagaraEmitterData* EmitterData,
			UNiagaraSimulationStageBase* TargetStage,
			const FParsedSimStage& DS,
			UNiagaraSimulationStageGeneric* DefaultStageTemplate,
			FLowerDiagnostics& Diag)
		{
			static const TArray<FName> SimStageProps = {
				FName(TEXT("EnabledBinding")), FName(TEXT("IterationSource")), FName(TEXT("NumIterations")),
				FName(TEXT("ExecuteBehavior")), FName(TEXT("bDisablePartialParticleUpdate")), FName(TEXT("DataInterface")),
				FName(TEXT("bParticleIterationStateEnabled")), FName(TEXT("ParticleIterationStateBinding")),
				FName(TEXT("ParticleIterationStateRange")), FName(TEXT("bGpuDispatchForceLinear")),
				FName(TEXT("bOverrideGpuDispatchNumThreads")), FName(TEXT("OverrideGpuDispatchNumThreadsX")),
				FName(TEXT("OverrideGpuDispatchNumThreadsY")), FName(TEXT("OverrideGpuDispatchNumThreadsZ")),
				FName(TEXT("DirectDispatchType")), FName(TEXT("DirectDispatchElementType")),
				FName(TEXT("ElementCountX")), FName(TEXT("ElementCountY")), FName(TEXT("ElementCountZ")),
			};

			const Codec::FNiagaraEmitterContext EmitterBase(VersionedEmitter.Emitter, VersionedEmitter.Version);
			TargetStage->Modify();
			TargetStage->SimulationStageName = DS.StageName;
			TargetStage->SetEnabled(DS.bEnabled);

			if (UNiagaraSimulationStageGeneric* GenericStage = Cast<UNiagaraSimulationStageGeneric>(TargetStage))
			{
				TSet<FString> Applied;
				for (const FName PropName : SimStageProps)
				{
					FProperty* Prop = UNiagaraSimulationStageGeneric::StaticClass()->FindPropertyByName(PropName);
					if (!Prop) continue;
					if (const FDslForm* const* Val = DS.PropMap.Find(Prop->GetName()))
					{
						const ENiagaraRendererSourceDataMode SrcMode = (PropName == TEXT("EnabledBinding"))
							? ENiagaraRendererSourceDataMode::Emitter
							: ENiagaraRendererSourceDataMode::Particles;
						const bool bStaticInt = (PropName == TEXT("OverrideGpuDispatchNumThreadsX")
							|| PropName == TEXT("OverrideGpuDispatchNumThreadsY")
							|| PropName == TEXT("OverrideGpuDispatchNumThreadsZ"));
						Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks(EmitterBase, SrcMode, bStaticInt);
						FString Err;
						if (!Props::WriteProperty(GenericStage, Prop, **Val, Err, &Hooks))
						{
							Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Simulation stage '%s' property '%s': %s"), *DS.StageName.ToString(), *Prop->GetName(), *Err),
								FString(), (*Val)->Line);
							return false;
						}
						Applied.Add(Prop->GetName());
					}
					else if (DefaultStageTemplate)
					{
						Prop->CopyCompleteValue(Prop->ContainerPtrToValuePtr<void>(GenericStage), Prop->ContainerPtrToValuePtr<const void>(DefaultStageTemplate));
					}
				}
				for (const auto& P : DS.PropMap)
				{
					if (!Applied.Contains(P.Key))
					{
						Diag.Fail(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Unknown simulation stage property '%s' on '%s'."), *P.Key, *DS.StageName.ToString()),
							FString(), P.Value->Line);
						return false;
					}
				}
			}

			TargetStage->RequestRecompile();
			TargetStage->OnChanged().Broadcast();

			const FGuid UsageId = TargetStage->Script ? TargetStage->Script->GetUsageId() : FGuid();
			if (!LowerStage(Session, HandleVM, ENiagaraScriptUsage::ParticleSimulationStageScript, DS.Form, Diag, UsageId, DS.ModulesStartIdx))
			{
				return false;
			}
			UNiagaraStackEditorData* EmitterStackData = Comments::GetEmitterStackEditorData(*EmitterData);
			Comments::WriteStackComment(EmitterStackData, Comments::KeySimStage(TargetStage->GetMergeId()), Comments::ExtractFormComment(*DS.Form));
			return true;
		}

		bool LowerSystemSubScope(
			Bridge::FScopedNiagaraEditSession& Session,
			UNiagaraSystem& System,
			const TArray<FString>& SubSegments,
			const FDslForm& EntryForm,
			FLowerDiagnostics& Diag)
		{
			if (!EntryForm.Head().Equals(TEXT("system"), ESearchCase::IgnoreCase)
				|| EntryForm.Items.Num() < 2
				|| !IsSymbolForm(EntryForm.Items[1])
				|| !EntryForm.Items[1].StringValue.Equals(SystemContainerName, ESearchCase::CaseSensitive))
			{
				Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Scoped system write requires a top-level (system `%s` ...) container."), SystemContainerName),
					FString(), EntryForm.Line);
				return false;
			}

			System.Modify();

			if (SubSegments.Num() == 1 && SubSegments[0].Equals(TEXT("settings"), ESearchCase::IgnoreCase))
			{
				const FDslForm* SettingsForm = nullptr;
				for (int32 i = 2; i < EntryForm.Items.Num(); ++i)
				{
					const FDslForm& Child = EntryForm.Items[i];
					if (!IsListForm(Child) || !Child.Head().Equals(TEXT("settings"), ESearchCase::CaseSensitive))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							TEXT("Scope \"system/settings\" only accepts a single (settings ...) section."), FString(), Child.Line);
						return false;
					}
					SettingsForm = &Child;
				}
				return ApplySystemSettingsSection(System, SettingsForm, Diag);
			}

			if (SubSegments.Num() == 1 && SubSegments[0].Equals(TEXT("user-vars"), ESearchCase::IgnoreCase))
			{
				const FDslForm* UserVarsForm = nullptr;
				for (int32 i = 2; i < EntryForm.Items.Num(); ++i)
				{
					const FDslForm& Child = EntryForm.Items[i];
					if (!IsListForm(Child) || !Child.Head().Equals(TEXT("user-vars"), ESearchCase::CaseSensitive))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							TEXT("Scope \"system/user-vars\" only accepts a single (user-vars ...) section."), FString(), Child.Line);
						return false;
					}
					UserVarsForm = &Child;
				}
				return ApplySystemUserVarsSection(System, UserVarsForm, Diag);
			}

			if (SubSegments.Num() == 2 && SubSegments[0].Equals(TEXT("stage"), ESearchCase::IgnoreCase))
			{
				ENiagaraScriptUsage TargetUsage;
				if (!Bridge::StageNameToUsage(SubSegments[1], TargetUsage) || !Bridge::IsSystemStage(TargetUsage))
				{
					Diag.Fail(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Invalid system stage '%s'. Use \"system/stage/SystemSpawn\" or \"system/stage/SystemUpdate\"."), *SubSegments[1]),
						FString(), EntryForm.Line);
					return false;
				}
				const FDslForm* StageForm = nullptr;
				for (int32 i = 2; i < EntryForm.Items.Num(); ++i)
				{
					const FDslForm& Child = EntryForm.Items[i];
					if (!IsListForm(Child) || !Child.Head().Equals(TEXT("stage"), ESearchCase::CaseSensitive) || Child.Items.Num() < 2 || !IsSymbolForm(Child.Items[1]))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Scope \"system/stage/%s\" only accepts a single (stage `%s` ...) section."), *SubSegments[1], *SubSegments[1]),
							FString(), Child.Line);
						return false;
					}
					ENiagaraScriptUsage ChildUsage;
					if (!Bridge::StageNameToUsage(Child.Items[1].StringValue, ChildUsage) || ChildUsage != TargetUsage)
					{
						Diag.Fail(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Stage `%s` does not match scope \"system/stage/%s\"."), *Child.Items[1].StringValue, *SubSegments[1]),
							FString(), Child.Line);
						return false;
					}
					StageForm = &Child;
				}
				if (!LowerStage(Session, nullptr, TargetUsage, StageForm, Diag))
				{
					return false;
				}
				UNiagaraStackEditorData* SysStackData = Comments::GetSystemStackEditorData(System);
				Comments::WriteStackComment(SysStackData, Comments::KeyStage(Bridge::UsageToStageName(TargetUsage)),
					StageForm ? Comments::ExtractFormComment(*StageForm) : FString());
				return true;
			}

			Diag.Fail(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
				TEXT("Invalid system sub-scope. Use \"system/settings\", \"system/user-vars\", or \"system/stage/<SystemSpawn|SystemUpdate>\"."));
			return false;
		}

		bool LowerEmitterSubScope(
			Bridge::FScopedNiagaraEditSession& Session,
			UNiagaraSystem& System,
			const FName& TargetEmitterName,
			const TArray<FString>& SubSegments,
			const FDslForm& EntryForm,
			FLowerDiagnostics& Diag)
		{
			if (!EntryForm.Head().Equals(TEXT("emitter"), ESearchCase::IgnoreCase)
				|| EntryForm.Items.Num() < 2
				|| !IsSymbolForm(EntryForm.Items[1]))
			{
				Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
					TEXT("Sub-emitter scope requires a top-level (emitter `Name` ...) container."), FString(), EntryForm.Line);
				return false;
			}

			TSharedPtr<FNiagaraEmitterHandleViewModel> HandleVM = Session.FindEmitterHandleViewModel(TargetEmitterName);
			if (!HandleVM.IsValid() && Session.IsStandaloneEmitter() && Session.GetSystemViewModel()->GetEmitterHandleViewModels().Num() == 1)
			{
				HandleVM = Session.GetSystemViewModel()->GetEmitterHandleViewModels()[0];
			}
			if (!HandleVM.IsValid() || !HandleVM->GetEmitterHandle())
			{
				Diag.Fail(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Emitter '%s' was not found for sub-scope edit."), *TargetEmitterName.ToString()),
					FString(), EntryForm.Line);
				return false;
			}

			FNiagaraEmitterHandle* Handle = HandleVM->GetEmitterHandle();
			if (Bridge::IsStatelessEmitter(*Handle))
			{
				Diag.Fail(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Sub-emitter scopes are not supported on Stateless emitter '%s'; use scope \"emitter/%s\"."),
						*Handle->GetName().ToString(), *Handle->GetName().ToString()),
					FString(), EntryForm.Line);
				return false;
			}

			if (!Session.IsStandaloneEmitter() && !EntryForm.Items[1].StringValue.Equals(Handle->GetName().ToString(), ESearchCase::IgnoreCase))
			{
				Diag.Fail(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Emitter `%s` does not match scope target emitter `%s`."),
						*EntryForm.Items[1].StringValue, *Handle->GetName().ToString()),
					FString(), EntryForm.Line);
				return false;
			}

			int32 SectionStart = 2;
			while (SectionStart < EntryForm.Items.Num() && EntryForm.Items[SectionStart].IsKeyword())
			{
				if (SectionStart + 1 >= EntryForm.Items.Num())
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
						TEXT("Missing keyword value in emitter header."), FString(), EntryForm.Items[SectionStart].Line);
					return false;
				}
				SectionStart += 2;
			}

			FVersionedNiagaraEmitter VersionedEmitter = Handle->GetInstance();
			FVersionedNiagaraEmitterData* EmitterData = Handle->GetEmitterData();
			if (!VersionedEmitter.Emitter || !EmitterData)
			{
				Diag.Fail(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal, TEXT("Missing FVersionedNiagaraEmitterData."));
				return false;
			}

			Bridge::ModifyEmitterAndSubObjects(System, *Handle);
			UNiagaraStackEditorData* EmitterStackData = Comments::GetEmitterStackEditorData(*EmitterData);

			auto LowerSingleSimStageScope = [&](const FString& TargetStageName) -> bool
			{
				const FDslForm* SimForm = nullptr;
				for (int32 i = SectionStart; i < EntryForm.Items.Num(); ++i)
				{
					const FDslForm& Child = EntryForm.Items[i];
					if (!IsListForm(Child) || !Child.Head().Equals(TEXT("sim-stage"), ESearchCase::CaseSensitive))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Scope for simulation stage '%s' only accepts a single (sim-stage `%s` ...) section."),
								*TargetStageName, *TargetStageName),
							FString(), Child.Line);
						return false;
					}
					if (SimForm)
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							TEXT("Sub-scope expects at most one (sim-stage ...) section."), FString(), Child.Line);
						return false;
					}
					SimForm = &Child;
				}
				if (!SimForm)
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Expected a (sim-stage `%s` ...) section inside the emitter container."), *TargetStageName),
						FString(), EntryForm.Line);
					return false;
				}

				FParsedSimStage DS;
				if (!ParseSingleSimStageForm(SimForm, DS, Diag))
				{
					return false;
				}
				if (!DS.StageName.ToString().Equals(TargetStageName, ESearchCase::IgnoreCase))
				{
					Diag.Fail(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Simulation stage `%s` does not match scope target '%s'."), *DS.StageName.ToString(), *TargetStageName),
						FString(), SimForm->Line);
					return false;
				}

				UNiagaraSimulationStageBase* TargetStage = nullptr;
				const TArray<UNiagaraSimulationStageBase*>& ExistingStages = EmitterData->GetSimulationStages();
				for (int32 SIdx = 0; SIdx < ExistingStages.Num(); ++SIdx)
				{
					UNiagaraSimulationStageBase* St = ExistingStages[SIdx];
					if (!St) continue;
					const FString StName = !St->SimulationStageName.IsNone()
						? St->SimulationStageName.ToString()
						: FString::Printf(TEXT("SimStage_%d"), SIdx);
					if (StName.Equals(TargetStageName, ESearchCase::IgnoreCase))
					{
						TargetStage = St;
						break;
					}
				}
				if (!TargetStage)
				{
					FString AddErr;
					TargetStage = Bridge::AddSimulationStage(*HandleVM, DS.StageName, AddErr);
					if (!TargetStage)
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::Internal, AddErr, FString(), SimForm->Line);
						return false;
					}
				}
				UNiagaraSimulationStageGeneric* DefaultStageTemplate = NewObject<UNiagaraSimulationStageGeneric>(GetTransientPackage());
				return ApplySingleSimStageInPlace(Session, HandleVM, VersionedEmitter, EmitterData, TargetStage, DS, DefaultStageTemplate, Diag);
			};

			auto LowerSingleEventHandlerScope = [&](const FString& TargetEvName) -> bool
			{
				const FDslForm* EvForm = nullptr;
				for (int32 i = SectionStart; i < EntryForm.Items.Num(); ++i)
				{
					const FDslForm& Child = EntryForm.Items[i];
					if (!IsListForm(Child) || !Child.Head().Equals(TEXT("event-handler"), ESearchCase::CaseSensitive))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Scope for event handler '%s' only accepts a single (event-handler ...) section."), *TargetEvName),
							FString(), Child.Line);
						return false;
					}
					if (EvForm)
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							TEXT("Sub-scope expects at most one (event-handler ...) section."), FString(), Child.Line);
						return false;
					}
					EvForm = &Child;
				}
				if (!EvForm)
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Expected an (event-handler `%s` ...) section."), *TargetEvName),
						FString(), EntryForm.Line);
					return false;
				}

				const TArray<FNiagaraEventScriptProperties>& ExistingEvents = EmitterData->GetEventHandlers();
				int32 MatchIdx = INDEX_NONE;
				for (int32 EvIdx = 0; EvIdx < ExistingEvents.Num(); ++EvIdx)
				{
					if (FString::Printf(TEXT("EventHandler_%d"), EvIdx).Equals(TargetEvName, ESearchCase::IgnoreCase)
						|| FString::FromInt(EvIdx).Equals(TargetEvName))
					{
						MatchIdx = EvIdx;
						break;
					}
				}
				if (MatchIdx == INDEX_NONE)
				{
					Diag.Fail(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Event handler '%s' was not found on emitter '%s'."), *TargetEvName, *Handle->GetName().ToString()),
						FString(), EntryForm.Line);
					return false;
				}

				FParsedEventHandler DE;
				if (!ParseSingleEventHandlerForm(System, Handle->GetName(), EvForm, DE, Diag))
				{
					return false;
				}
				const FGuid TargetUsageId = ExistingEvents[MatchIdx].Script ? ExistingEvents[MatchIdx].Script->GetUsageId() : FGuid();
				if (TargetUsageId.IsValid())
				{
					if (FNiagaraEventScriptProperties* LiveProps = EmitterData->GetEventHandlerByIdUnsafe(TargetUsageId))
					{
						LiveProps->SourceEmitterID = DE.Props.SourceEmitterID;
						LiveProps->SourceEventName = DE.Props.SourceEventName;
						LiveProps->ExecutionMode = DE.Props.ExecutionMode;
						LiveProps->SpawnNumber = DE.Props.SpawnNumber;
						LiveProps->MaxEventsPerFrame = DE.Props.MaxEventsPerFrame;
						LiveProps->bRandomSpawnNumber = DE.Props.bRandomSpawnNumber;
						LiveProps->MinSpawnNumber = DE.Props.MinSpawnNumber;
						LiveProps->UpdateAttributeInitialValues = DE.Props.UpdateAttributeInitialValues;
					}
				}
				if (!LowerStage(Session, HandleVM, ENiagaraScriptUsage::ParticleEventScript, DE.Form, Diag, TargetUsageId, DE.ModulesStartIdx))
				{
					return false;
				}
				if (TargetUsageId.IsValid())
				{
					Comments::WriteStackComment(EmitterStackData, Comments::KeyEventHandler(TargetUsageId), Comments::ExtractFormComment(*DE.Form));
				}
				System.RecomputeExecutionOrderForEmitter(VersionedEmitter);
				System.ComputeEmittersExecutionOrder();
				System.RequestCompileForEmitter(VersionedEmitter);
				return true;
			};

			if (SubSegments.Num() == 1 && SubSegments[0].Equals(TEXT("settings"), ESearchCase::IgnoreCase))
			{
				const FDslForm* SettingsForm = nullptr;
				for (int32 i = SectionStart; i < EntryForm.Items.Num(); ++i)
				{
					const FDslForm& Child = EntryForm.Items[i];
					if (!IsListForm(Child) || !Child.Head().Equals(TEXT("settings"), ESearchCase::CaseSensitive))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							TEXT("Scope \"emitter/<Name>/settings\" only accepts a single (settings ...) section."), FString(), Child.Line);
						return false;
					}
					SettingsForm = &Child;
				}
				return ApplyEmitterSettingsSection(Handle->GetName(), VersionedEmitter, EmitterData, SettingsForm, Diag);
			}

			if (SubSegments.Num() == 2 && SubSegments[0].Equals(TEXT("stage"), ESearchCase::IgnoreCase))
			{
				const FString& TargetName = SubSegments[1];
				ENiagaraScriptUsage Usage;
				if (Bridge::StageNameToUsage(TargetName, Usage) && !Bridge::IsSystemStage(Usage))
				{
					const FDslForm* StageForm = nullptr;
					for (int32 i = SectionStart; i < EntryForm.Items.Num(); ++i)
					{
						const FDslForm& Child = EntryForm.Items[i];
						if (!IsListForm(Child) || !Child.Head().Equals(TEXT("stage"), ESearchCase::CaseSensitive) || Child.Items.Num() < 2 || !IsSymbolForm(Child.Items[1]))
						{
							Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Stage scope '%s' only accepts a single (stage `%s` ...) section."), *TargetName, *TargetName),
								FString(), Child.Line);
							return false;
						}
						ENiagaraScriptUsage ChildUsage;
						if (!Bridge::StageNameToUsage(Child.Items[1].StringValue, ChildUsage) || ChildUsage != Usage)
						{
							Diag.Fail(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Stage `%s` does not match scope stage '%s'."), *Child.Items[1].StringValue, *TargetName),
								FString(), Child.Line);
							return false;
						}
						StageForm = &Child;
					}
					if (!LowerStage(Session, HandleVM, Usage, StageForm, Diag))
					{
						return false;
					}
					Comments::WriteStackComment(EmitterStackData, Comments::KeyStage(Bridge::UsageToStageName(Usage)),
						StageForm ? Comments::ExtractFormComment(*StageForm) : FString());
					return true;
				}

				// Smart fallback: if TargetName matches a Simulation Stage or the DSL contains (sim-stage ...), lower as sim-stage.
				for (int32 SIdx = 0; SIdx < EmitterData->GetSimulationStages().Num(); ++SIdx)
				{
					UNiagaraSimulationStageBase* St = EmitterData->GetSimulationStages()[SIdx];
					if (!St) continue;
					const FString StName = !St->SimulationStageName.IsNone()
						? St->SimulationStageName.ToString()
						: FString::Printf(TEXT("SimStage_%d"), SIdx);
					if (StName.Equals(TargetName, ESearchCase::IgnoreCase))
					{
						return LowerSingleSimStageScope(TargetName);
					}
				}
				for (int32 EvIdx = 0; EvIdx < EmitterData->GetEventHandlers().Num(); ++EvIdx)
				{
					if (FString::Printf(TEXT("EventHandler_%d"), EvIdx).Equals(TargetName, ESearchCase::IgnoreCase))
					{
						return LowerSingleEventHandlerScope(TargetName);
					}
				}
				// Allow creating a brand-new sim-stage via stage/<Name> if the body explicitly declares (sim-stage ...).
				for (int32 i = SectionStart; i < EntryForm.Items.Num(); ++i)
				{
					if (IsListForm(EntryForm.Items[i]) && EntryForm.Items[i].Head().Equals(TEXT("sim-stage"), ESearchCase::CaseSensitive))
					{
						return LowerSingleSimStageScope(TargetName);
					}
				}

				Diag.Fail(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Stage or simulation stage '%s' was not found on emitter '%s'."), *TargetName, *Handle->GetName().ToString()),
					FString(), EntryForm.Line);
				return false;
			}

			if (SubSegments.Num() == 2 && SubSegments[0].Equals(TEXT("sim-stage"), ESearchCase::IgnoreCase))
			{
				return LowerSingleSimStageScope(SubSegments[1]);
			}

			if (SubSegments.Num() == 2 && SubSegments[0].Equals(TEXT("event-handler"), ESearchCase::IgnoreCase))
			{
				return LowerSingleEventHandlerScope(SubSegments[1]);
			}

			if (SubSegments.Num() == 2 && SubSegments[0].Equals(TEXT("renderer"), ESearchCase::IgnoreCase))
			{
				const FString& TargetRend = SubSegments[1];
				const FDslForm* RendForm = nullptr;
				for (int32 i = SectionStart; i < EntryForm.Items.Num(); ++i)
				{
					const FDslForm& Child = EntryForm.Items[i];
					if (!IsListForm(Child) || !Child.Head().Equals(TEXT("renderer"), ESearchCase::CaseSensitive))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Renderer scope '%s' only accepts a single (renderer ...) section."), *TargetRend),
							FString(), Child.Line);
						return false;
					}
					if (RendForm)
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							TEXT("Renderer sub-scope expects at most one (renderer ...) section."), FString(), Child.Line);
						return false;
					}
					RendForm = &Child;
				}
				if (!RendForm)
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Expected a (renderer `%s` :class ...) section."), *TargetRend), FString(), EntryForm.Line);
					return false;
				}

				const TArray<UNiagaraRendererProperties*>& Renderers = EmitterData->GetRenderers();
				UNiagaraRendererProperties* TargetObj = nullptr;
				int32 MatchIdx = INDEX_NONE;
				for (int32 RIdx = 0; RIdx < Renderers.Num(); ++RIdx)
				{
					UNiagaraRendererProperties* R = Renderers[RIdx];
					if (!R) continue;
					const FString RendName = FString::Printf(TEXT("%s_%d"), *R->GetClass()->GetName(), RIdx);
					if (RendName.Equals(TargetRend, ESearchCase::IgnoreCase) || FString::FromInt(RIdx).Equals(TargetRend))
					{
						TargetObj = R;
						MatchIdx = RIdx;
						break;
					}
				}
				if (!TargetObj)
				{
					Diag.Fail(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Renderer '%s' was not found on emitter '%s'."), *TargetRend, *Handle->GetName().ToString()),
						FString(), EntryForm.Line);
					return false;
				}

				if (const FDslForm* ClassVal = RendForm->FindKeywordValue(TEXT(":class")))
				{
					UClass* ReqClass = Bridge::ResolveSubclassByName(ClassVal->StringValue, UNiagaraRendererProperties::StaticClass());
					if (ReqClass != TargetObj->GetClass())
					{
						Diag.Fail(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Renderer sub-scope cannot change class from '%s' to '%s'; use scope \"emitter/%s\"."),
								*TargetObj->GetClass()->GetName(), *ClassVal->StringValue, *Handle->GetName().ToString()),
							FString(), ClassVal->Line);
						return false;
					}
				}

				const Codec::FNiagaraEmitterContext EmitterBase(VersionedEmitter.Emitter, VersionedEmitter.Version);
				if (!ParseRendererPropertiesObject(*TargetObj, EmitterBase, *RendForm, Diag))
				{
					return false;
				}
				const FString RendName = FString::Printf(TEXT("%s_%d"), *TargetObj->GetClass()->GetName(), MatchIdx);
				Comments::WriteStackComment(EmitterStackData, Comments::KeyRenderer(RendName), Comments::ExtractFormComment(*RendForm));
				System.ComputeRenderersDrawOrder();
				return true;
			}

			Diag.Fail(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
				TEXT("Invalid emitter sub-scope. Use \"emitter/<Name>/settings\", \"emitter/<Name>/stage/<StageOrSimStage>\", \"emitter/<Name>/sim-stage/<Name>\", \"emitter/<Name>/event-handler/<EventHandler_N>\", or \"emitter/<Name>/renderer/<RendererName>\"."));
			return false;
		}
	}

	EGraphDslOpResult LowerSingleEntry(
		UNiagaraSystem& System,
		const FGraphDslOpContext& Ctx,
		const FDslForm& EntryForm,
		bool& bOutEmitterListChanged,
		TArray<FString>& OutWarnings,
		FGraphDslError& OutError)
	{
		FLowerDiagnostics Diag(OutError, OutWarnings);
		Bridge::FScopedNiagaraEditSession Session(System);
		if (!Session.IsValid())
		{
			Diag.Fail(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal, TEXT("Failed to initialize edit session."));
			return EGraphDslOpResult::Failed;
		}

		if (!Ctx.Scope.IsEmpty())
		{
			TArray<FString> Segments;
			if (Bridge::SplitScopeSegments(Ctx.Scope, Segments))
			{
				if (Segments.Num() >= 2 && Segments[0].Equals(TEXT("system"), ESearchCase::IgnoreCase))
				{
					TArray<FString> SubSegments;
					for (int32 i = 1; i < Segments.Num(); ++i) { SubSegments.Add(Segments[i]); }
					return LowerSystemSubScope(Session, System, SubSegments, EntryForm, Diag)
						? EGraphDslOpResult::Succeeded : EGraphDslOpResult::Failed;
				}
				if (Segments.Num() >= 3 && Segments[0].Equals(TEXT("emitter"), ESearchCase::IgnoreCase))
				{
					TArray<FString> SubSegments;
					for (int32 i = 2; i < Segments.Num(); ++i) { SubSegments.Add(Segments[i]); }
					return LowerEmitterSubScope(Session, System, FName(*Segments[1]), SubSegments, EntryForm, Diag)
						? EGraphDslOpResult::Succeeded : EGraphDslOpResult::Failed;
				}
			}
		}

		const FString Head = EntryForm.Head();
		if (Head.Equals(TEXT("system"), ESearchCase::IgnoreCase))
		{
			return LowerSystemEntry(Session, System, EntryForm, Diag) ? EGraphDslOpResult::Succeeded : EGraphDslOpResult::Failed;
		}
		if (Head.Equals(TEXT("scratch-pad"), ESearchCase::IgnoreCase))
		{
			return ScratchPad::LowerScratchPadScript(Session, System, EntryForm, OutError) ? EGraphDslOpResult::Succeeded : EGraphDslOpResult::Failed;
		}
		if (Head.Equals(TEXT("emitter"), ESearchCase::IgnoreCase))
		{
			return LowerEmitterEntry(Session, System, EntryForm, bOutEmitterListChanged, Diag, OutError) ? EGraphDslOpResult::Succeeded : EGraphDslOpResult::Failed;
		}

		Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
			FString::Printf(TEXT("Unknown top-level container '%s'."), *Head), FString(), EntryForm.Line);
		return EGraphDslOpResult::Failed;
	}

	EGraphDslDeleteEntry DeleteSingleEntry(
		UNiagaraSystem& System,
		const FString& Scope,
		const FString& Head,
		const FString& Name,
		bool& bOutEmitterListChanged,
		FGraphDslError& OutError)
	{
		if (Head.Equals(TEXT("system"), ESearchCase::IgnoreCase))
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
				TEXT("The top-level (system `$system` ...) container cannot be deleted."));
			return EGraphDslDeleteEntry::Failed;
		}
		if (Head.Equals(TEXT("scratch-pad"), ESearchCase::IgnoreCase))
		{
			Bridge::FScopedNiagaraEditSession Session(System);
			return ScratchPad::DeleteScratchPadScript(Session, System, Name, OutError);
		}
		if (!Head.Equals(TEXT("emitter"), ESearchCase::IgnoreCase))
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
				FString::Printf(TEXT("Unsupported tombstone container '%s'."), *Head));
			return EGraphDslDeleteEntry::NotSupported;
		}

		Bridge::FScopedNiagaraEditSession Session(System);
		if (!Session.FindEmitterHandleViewModel(FName(*Name)).IsValid())
		{
			return EGraphDslDeleteEntry::NotFound;
		}

		FString Err;
		if (!Bridge::DeleteEmitterByName(Session, FName(*Name), Err))
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Internal, Err);
			return EGraphDslDeleteEntry::Failed;
		}
		bOutEmitterListChanged = true;
		return EGraphDslDeleteEntry::Deleted;
	}

	bool LowerSystem(
		UNiagaraSystem& System,
		const FString& Scope,
		const TArray<FDslForm>& Forms,
		bool& bOutEmitterListChanged,
		TArray<FString>& OutWarnings,
		FGraphDslError& OutError)
	{
		static const TArray<FString> ContainerHeads = { TEXT("system"), TEXT("scratch-pad"), TEXT("emitter") };
		TArray<Forms::FDslDocument> Docs;
		if (!Forms::PartitionDocuments(Forms, ContainerHeads, Docs, OutError))
		{
			return false;
		}

		FLowerDiagnostics Diag(OutError, OutWarnings);

		// Scoped write: validate that the document matches the requested Scope.
		if (!Scope.IsEmpty())
		{
			TArray<FString> Segments;
			if (!Bridge::SplitScopeSegments(Scope, Segments) || Segments.IsEmpty())
			{
				Diag.Fail(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Invalid scope '%s'."), *Scope));
				return false;
			}

			if (Segments.Num() >= 1 && Segments[0].Equals(TEXT("system"), ESearchCase::IgnoreCase))
			{
				const Forms::FDslDocument* SysDoc = Forms::MatchScopedDocument(Docs, Scope, SystemContainerName, TEXT("system"), OutError);
				if (!SysDoc)
				{
					return false;
				}
				Bridge::FScopedNiagaraEditSession Session(System);
				if (Segments.Num() == 1)
				{
					return LowerSystemEntry(Session, System, *SysDoc->Form, Diag);
				}
				TArray<FString> SubSegments;
				for (int32 i = 1; i < Segments.Num(); ++i) { SubSegments.Add(Segments[i]); }
				return LowerSystemSubScope(Session, System, SubSegments, *SysDoc->Form, Diag);
			}

			if (Segments.Num() == 2 && Segments[0].Equals(TEXT("scratch-pad"), ESearchCase::IgnoreCase))
			{
				const Forms::FDslDocument* SPDoc = Forms::MatchScopedDocument(Docs, Scope, Segments[1], TEXT("scratch-pad"), OutError);
				if (!SPDoc)
				{
					return false;
				}
				Bridge::FScopedNiagaraEditSession Session(System);
				return ScratchPad::LowerScratchPadScript(Session, System, *SPDoc->Form, OutError);
			}

			if (Segments.Num() >= 2 && Segments[0].Equals(TEXT("emitter"), ESearchCase::IgnoreCase))
			{
				const Forms::FDslDocument* EmitterDoc = Forms::MatchScopedDocument(Docs, Scope, Segments[1], TEXT("emitter"), OutError);
				if (!EmitterDoc)
				{
					return false;
				}
				Bridge::FScopedNiagaraEditSession Session(System);
				if (Segments.Num() == 2)
				{
					return LowerEmitterEntry(Session, System, *EmitterDoc->Form, bOutEmitterListChanged, Diag, OutError);
				}
				TArray<FString> SubSegments;
				for (int32 i = 2; i < Segments.Num(); ++i) { SubSegments.Add(Segments[i]); }
				return LowerEmitterSubScope(Session, System, FName(*Segments[1]), SubSegments, *EmitterDoc->Form, Diag);
			}

			Diag.Fail(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
				FString::Printf(TEXT("Invalid scope '%s'. Use \"\", \"system\", \"system/settings\", \"system/user-vars\", \"system/stage/<Name>\", \"scratch-pad/<Name>\", \"emitter/<Name>\", or \"emitter/<Name>/<settings|stage|sim-stage|event-handler|renderer>/<Target>\"."), *Scope));
			return false;
		}

		// Whole-asset write: upsert semantics + skip unchanged sibling emitters.
		TSet<FName> WrittenEmitters;
		TSet<FString> WrittenScratchPads;
		bool bWroteSystem = false;

		// Snapshot baseline forms for existing emitters to skip untouched siblings.
		TMap<FName, FDslForm> ExistingEmitterBaseline;
		for (const FNiagaraEmitterHandle& Handle : System.GetEmitterHandles())
		{
			FDslForm BaseForm;
			FGraphDslError IgnoreErr;
			if (RaiseSingleEmitter(System, Handle.GetName(), BaseForm, IgnoreErr))
			{
				ExistingEmitterBaseline.Add(Handle.GetName(), MoveTemp(BaseForm));
			}
		}

		{
			Bridge::FScopedNiagaraEditSession Session(System);
			if (!Session.IsValid())
			{
				Diag.Fail(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal, TEXT("Failed to initialize edit session."));
				return false;
			}

			// 1. Process (system ...) first so UserVars exist before scratch-pads and emitters link to them.
			for (const Forms::FDslDocument& Doc : Docs)
			{
				if (Doc.Head.Equals(TEXT("system"), ESearchCase::IgnoreCase))
				{
					if (!Doc.Name.Equals(SystemContainerName, ESearchCase::CaseSensitive))
					{
						Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("The system container must be named `%s`, got `%s`."), SystemContainerName, *Doc.Name),
							FString(), Doc.Form->Line);
						return false;
					}
					if (!LowerSystemEntry(Session, System, *Doc.Form, Diag))
					{
						return false;
					}
					bWroteSystem = true;
				}
			}

			// 2. Pre-create any missing emitters BEFORE lowering scratch-pads so inherited emitters populate
			// their ParentScratchPads (preventing duplicate scratch-pads) and forward EventHandler refs resolve.
			for (const Forms::FDslDocument& Doc : Docs)
			{
				if (Doc.Head.Equals(TEXT("emitter"), ESearchCase::IgnoreCase))
				{
					const FName EmitterName(*Doc.Name);
					if (!Session.FindEmitterHandleViewModel(EmitterName).IsValid())
					{
						const FDslForm* ModeVal = Doc.Form ? Doc.Form->FindKeywordValue(TEXT(":mode")) : nullptr;
						const bool bIsStateless = ModeVal
							&& (ModeVal->StringValue.Equals(TEXT("Stateless"), ESearchCase::IgnoreCase)
								|| ModeVal->StringValue.Equals(TEXT("Lightweight"), ESearchCase::IgnoreCase));
						const FString InheritsPath = Doc.Form ? ExtractInheritsPath(*Doc.Form) : FString();
						FString AddErr;
						TSharedPtr<FNiagaraEmitterHandleViewModel> NewHandleVM;
						if (bIsStateless)
						{
							NewHandleVM = Bridge::AddStatelessEmitter(Session, EmitterName, AddErr);
						}
						else if (!InheritsPath.IsEmpty())
						{
							NewHandleVM = Bridge::AddInheritedEmitter(Session, EmitterName, InheritsPath, AddErr);
						}
						else
						{
							NewHandleVM = Bridge::AddEmptyEmitter(Session, EmitterName, AddErr);
						}
						if (!NewHandleVM.IsValid())
						{
							const FName Code = AddErr.Contains(TEXT("reserved")) ? ErrorCodes::ReservedEmitterName : ErrorCodes::InvalidForm;
							Diag.Fail(Code, EGraphDslErrorKind::BadArgs, AddErr, FString(), Doc.Form->Line);
							return false;
						}
						bOutEmitterListChanged = true;
					}
				}
			}

			// 3. Process (scratch-pad ...) scripts BEFORE lowering emitter stages so modules can immediately mount them!
			for (const Forms::FDslDocument& Doc : Docs)
			{
				if (Doc.Head.Equals(TEXT("scratch-pad"), ESearchCase::IgnoreCase))
				{
					WrittenScratchPads.Add(Doc.Name.ToLower());
					if (!ScratchPad::LowerScratchPadScript(Session, System, *Doc.Form, OutError))
					{
						return false;
					}
				}
			}

			// 4. Lower all emitters.
			for (const Forms::FDslDocument& Doc : Docs)
			{
				if (Doc.Head.Equals(TEXT("emitter"), ESearchCase::IgnoreCase))
				{
					const FName EmitterName(*Doc.Name);
					WrittenEmitters.Add(EmitterName);

					if (const FDslForm* Baseline = ExistingEmitterBaseline.Find(EmitterName))
					{
						if (Comments::FormsEqualWithComments(*Baseline, *Doc.Form, /*bIgnoreMetaKeywords=*/false))
						{
							continue;
						}
					}

					if (!LowerEmitterEntry(Session, System, *Doc.Form, bOutEmitterListChanged, Diag, OutError))
					{
						return false;
					}
				}
			}
		}

		// Emit GraphDsl standard Upsert warnings for omitted existing scratch-pad scripts and emitters.
#if WITH_EDITORONLY_DATA
		{
			TArray<ScratchPad::FCollectedScratchPad> CollectedScratchPads;
			ScratchPad::CollectSystemScratchPads(System, CollectedScratchPads);
			for (const ScratchPad::FCollectedScratchPad& Entry : CollectedScratchPads)
			{
				if (Entry.Script && !WrittenScratchPads.Contains(Entry.DslName.ToLower())
					&& !WrittenScratchPads.Contains(Entry.Script->GetName().ToLower()))
				{
					Diag.Warn(UpsertKeptWarning(
						FString::Printf(TEXT("scratch-pad `%s`"), *Entry.DslName),
						TEXT("scratch-pad"),
						FString::Printf(TEXT("`%s`"), *Entry.DslName)));
				}
			}
		}
#endif
		for (const FNiagaraEmitterHandle& Handle : System.GetEmitterHandles())
		{
			if (!WrittenEmitters.Contains(Handle.GetName()))
			{
				Diag.Warn(UpsertKeptWarning(
					FString::Printf(TEXT("emitter `%s`"), *Handle.GetName().ToString()),
					TEXT("emitter"),
					FString::Printf(TEXT("`%s`"), *Handle.GetName().ToString())));
			}
		}
		(void)bWroteSystem;
		return true;
	}

	bool LowerStandaloneEmitter(
		UNiagaraEmitter& Emitter,
		const FString& Scope,
		const TArray<FDslForm>& Forms,
		TArray<FString>& OutWarnings,
		FGraphDslError& OutError)
	{
		static const TArray<FString> ContainerHeads = { TEXT("scratch-pad"), TEXT("emitter") };
		TArray<Forms::FDslDocument> Docs;
		if (!Forms::PartitionDocuments(Forms, ContainerHeads, Docs, OutError))
		{
			return false;
		}
		const Forms::FDslDocument* EmitterDoc = nullptr;
		TArray<const Forms::FDslDocument*> ScratchPadDocs;
		for (const Forms::FDslDocument& Doc : Docs)
		{
			if (Doc.Head.Equals(TEXT("emitter"), ESearchCase::IgnoreCase))
			{
				if (EmitterDoc)
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
						TEXT("A standalone UNiagaraEmitter document must contain exactly one top-level (emitter `Name` ...) container."));
					return false;
				}
				EmitterDoc = &Doc;
			}
			else if (Doc.Head.Equals(TEXT("scratch-pad"), ESearchCase::IgnoreCase))
			{
				ScratchPadDocs.Add(&Doc);
			}
		}
		FLowerDiagnostics Diag(OutError, OutWarnings);
		Bridge::FScopedNiagaraEditSession Session(Emitter);
		if (!Session.IsValid())
		{
			Diag.Fail(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal,
				FString::Printf(TEXT("Failed to initialize standalone edit session for emitter '%s'."), *Emitter.GetName()));
			return false;
		}

		// Handle scoped standalone emitter writes: scratch-pad/<Name> or sub-emitter scopes (settings / stage / sim-stage / event-handler / renderer).
		if (!Scope.IsEmpty())
		{
			TArray<FString> Segments;
			if (!Bridge::SplitScopeSegments(Scope, Segments) || Segments.IsEmpty())
			{
				Diag.Fail(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Invalid scope '%s' for standalone emitter '%s'."), *Scope, *Emitter.GetName()));
				return false;
			}
			if (Segments.Num() == 2 && Segments[0].Equals(TEXT("scratch-pad"), ESearchCase::IgnoreCase))
			{
				if (ScratchPadDocs.Num() != 1 || !ScratchPadDocs[0]->Form)
				{
					Diag.Fail(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Scope \"%s\" requires a single (scratch-pad `%s` ...) container."), *Scope, *Segments[1]));
					return false;
				}
				return ScratchPad::LowerScratchPadScript(Session, Session.GetSystem(), *ScratchPadDocs[0]->Form, OutError);
			}
			if (!EmitterDoc || !EmitterDoc->Form)
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
					TEXT("A standalone UNiagaraEmitter document must contain a top-level (emitter `Name` ...) container."));
				return false;
			}
			TArray<FString> SubSegments = Segments;
			if (SubSegments[0].Equals(TEXT("emitter"), ESearchCase::IgnoreCase))
			{
				SubSegments.RemoveAt(0);
				if (!SubSegments.IsEmpty()
					&& (SubSegments[0].Equals(Emitter.GetUniqueEmitterName(), ESearchCase::IgnoreCase)
						|| SubSegments[0].Equals(Emitter.GetName(), ESearchCase::IgnoreCase)
						|| (!Session.GetSystem().GetEmitterHandles().IsEmpty()
							&& SubSegments[0].Equals(Session.GetSystem().GetEmitterHandles()[0].GetName().ToString(), ESearchCase::IgnoreCase))))
				{
					SubSegments.RemoveAt(0);
				}
			}
			if (!SubSegments.IsEmpty())
			{
				const FName HandleName = !Session.GetSystem().GetEmitterHandles().IsEmpty()
					? Session.GetSystem().GetEmitterHandles()[0].GetName()
					: FName(*Emitter.GetUniqueEmitterName());
				return LowerEmitterSubScope(Session, Session.GetSystem(), HandleName, SubSegments, *EmitterDoc->Form, Diag);
			}
		}

		if (!EmitterDoc || !EmitterDoc->Form)
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
				TEXT("A standalone UNiagaraEmitter document must contain a top-level (emitter `Name` ...) container."));
			return false;
		}
		const FDslForm* ModeVal = EmitterDoc->Form->FindKeywordValue(TEXT(":mode"));
		if (ModeVal && (ModeVal->StringValue.Equals(TEXT("Stateless"), ESearchCase::IgnoreCase)
			|| ModeVal->StringValue.Equals(TEXT("Lightweight"), ESearchCase::IgnoreCase)))
		{
			OutError = FGraphDslError::Make(ErrorCodes::StatelessUnsupported, EGraphDslErrorKind::BadArgs,
				TEXT("UE 5.9 does not support standalone Stateless UNiagaraEmitter assets; declare :mode \"Stateless\" inside a UNiagaraSystem."),
				FString(), ModeVal->Line);
			return false;
		}

		// Lower emitter-owned scratch pad scripts BEFORE the emitter so modules can mount "scratch-pad/<Name>".
		for (const Forms::FDslDocument* SPDoc : ScratchPadDocs)
		{
			if (SPDoc && SPDoc->Form)
			{
				if (!ScratchPad::LowerScratchPadScript(Session, Session.GetSystem(), *SPDoc->Form, OutError))
				{
					return false;
				}
			}
		}

		bool bDummyListChanged = false;
		if (!LowerEmitterEntry(Session, Session.GetSystem(), *EmitterDoc->Form, bDummyListChanged, Diag, OutError))
		{
			return false;
		}

		return true;
	}
}
