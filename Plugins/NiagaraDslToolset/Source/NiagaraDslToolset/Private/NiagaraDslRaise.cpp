#include "NiagaraDslRaise.h"
#include "NiagaraDslCompat.h"
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
#include "UObject/PropertyOptional.h"
#endif

#include "NiagaraDslComments.h"
#include "NiagaraDslDocs.h"
#include "NiagaraDslErrorCodes.h"
#include "NiagaraDslNiagaraBridge.h"
#include "NiagaraDslScratchPad.h"
#include "NiagaraDslStateless.h"
#include "NiagaraDslValueCodec.h"
#include "GraphDsl/DslNames.h"
#include "GraphDsl/DslValueForms.h"
#include "GraphDsl/GraphDslPropertyCodec.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterHandle.h"
#include "NiagaraNodeAssignment.h"
#include "NiagaraNodeFunctionCall.h"
#include "NiagaraRendererProperties.h"
#include "NiagaraScratchPadContainer.h"
#include "NiagaraScript.h"
#include "NiagaraSimulationStageBase.h"
#include "NiagaraSystem.h"
#include "ViewModels/NiagaraEmitterHandleViewModel.h"
#include "ViewModels/NiagaraSystemViewModel.h"
#include "ViewModels/Stack/NiagaraStackFunctionInput.h"
#include "ViewModels/Stack/NiagaraStackGraphUtilities.h"
#include "ViewModels/Stack/NiagaraStackModuleItem.h"
#include "ViewModels/Stack/NiagaraStackScriptItemGroup.h"

namespace UE::GraphDsl::NiagaraDsl
{
	// Full EditAnywhere reflection for UNiagaraSystem runtime settings (automatically covers all UE 5.3-5.9+ properties).
	bool ShouldSerializeSystemSettingProperty(const FProperty* Prop)
	{
		if (!Prop || !Prop->HasAnyPropertyFlags(CPF_Edit))
		{
			return false;
		}
		if (Prop->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_EditConst | CPF_DisableEditOnInstance | CPF_InstancedReference | CPF_ContainsInstancedReference))
		{
			return false;
		}
		const FName Name = Prop->GetFName();
		if (Name == TEXT("TemplateAssetDescription")
			|| Name == TEXT("PreviewMoviePath")
			|| Name == TEXT("bDumpDebugSystemInfo")
			|| Name == TEXT("bDumpDebugEmitterInfo")
			|| Name == TEXT("LibraryVisibility")
			|| Name == TEXT("TemplateSpecification")
			|| Name == TEXT("Category"))
		{
			return false;
		}
		return true;
	}

	// Full EditAnywhere reflection for FVersionedNiagaraEmitterData runtime settings (covers InterpolatedSpawnMode/bInterpolatedSpawning,
	// AttributesToPreserve, EmitterDependencies, Importance, SimStageExecutionLoopEditorData, Platforms, ScalabilityOverrides, etc.).
	bool ShouldSerializeEmitterSettingProperty(const FProperty* Prop)
	{
		if (!Prop || !Prop->HasAnyPropertyFlags(CPF_Edit))
		{
			return false;
		}
		if (Prop->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_EditConst | CPF_DisableEditOnInstance | CPF_InstancedReference | CPF_ContainsInstancedReference))
		{
			return false;
		}
		const FName Name = Prop->GetFName();
		if (Name == TEXT("AddEmitterDefaultViewState")
			|| Name == TEXT("bIsInheritable")
			|| Name == TEXT("TemplateAssetDescription")
			|| Name == TEXT("PreviewMoviePath")
			|| Name == TEXT("TemplateSpecification")
			|| Name == TEXT("Category")
			|| Name == TEXT("LibraryVisibility"))
		{
			return false;
		}
		return true;
	}

	namespace
	{
		Props::EReadResult ReadSettingPropertyWithOptional(
			const FProperty* Prop,
			const void* ValuePtr,
			const void* DefaultPtr,
			FDslForm& OutForm,
			FString& OutError,
			const Props::FDslPropertyCodecHooks* Hooks)
		{
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
			if (const FOptionalProperty* OptProp = CastField<FOptionalProperty>(Prop))
			{
				const bool bValSet = OptProp->IsSet(ValuePtr);
				const bool bDefSet = DefaultPtr && OptProp->IsSet(DefaultPtr);
				if (!bValSet)
				{
					if (!bDefSet)
					{
						return Props::EReadResult::AtDefault;
					}
					OutForm = FDslForm::MakeSymbol(TEXT("null"));
					return Props::EReadResult::Value;
				}
				const FProperty* InnerProp = OptProp->GetValueProperty();
				const void* InnerVal = OptProp->GetValuePointerForRead(ValuePtr);
				const void* InnerDef = bDefSet ? OptProp->GetValuePointerForRead(DefaultPtr) : nullptr;
				return Props::ReadPropertyValue(InnerProp, InnerVal, InnerDef, OutForm, OutError, Hooks);
			}
#endif
			return Props::ReadPropertyValue(Prop, ValuePtr, DefaultPtr, OutForm, OutError, Hooks);
		}

		bool ShouldSerializeRendererProperty(const FProperty* Prop)
		{
			if (!Prop) return false;
			if (Prop->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_EditConst | CPF_DisableEditOnInstance))
			{
				return false;
			}
			const FName Name = Prop->GetFName();
			// Skip noisy internal/editor-only metadata fields that don't affect rendering.
			if (Name == TEXT("bIsEnabled") || Name == TEXT("OuterEmitterVersion"))
			{
				return false;
			}
			// Always allow FNiagaraVariableAttributeBinding & Platforms fields (they are EditAnywhere).
			return Prop->HasAnyPropertyFlags(CPF_Edit);
		}

		const TArray<FName>& GetSimStagePropertyNames()
		{
			static const TArray<FName> Names = {
				FName(TEXT("EnabledBinding")),
				FName(TEXT("IterationSource")),
				FName(TEXT("NumIterations")),
				FName(TEXT("ExecuteBehavior")),
				FName(TEXT("bDisablePartialParticleUpdate")),
				FName(TEXT("DataInterface")),
				FName(TEXT("bParticleIterationStateEnabled")),
				FName(TEXT("ParticleIterationStateBinding")),
				FName(TEXT("ParticleIterationStateRange")),
				FName(TEXT("bGpuDispatchForceLinear")),
				FName(TEXT("bOverrideGpuDispatchNumThreads")),
				FName(TEXT("OverrideGpuDispatchNumThreadsX")),
				FName(TEXT("OverrideGpuDispatchNumThreadsY")),
				FName(TEXT("OverrideGpuDispatchNumThreadsZ")),
				FName(TEXT("DirectDispatchType")),
				FName(TEXT("DirectDispatchElementType")),
				FName(TEXT("ElementCountX")),
				FName(TEXT("ElementCountY")),
				FName(TEXT("ElementCountZ")),
			};
			return Names;
		}

		FString ExecutionModeToString(EScriptExecutionMode Mode)
		{
			switch (Mode)
			{
			case EScriptExecutionMode::EveryParticle: return TEXT("EveryParticle");
			case EScriptExecutionMode::SpawnedParticles: return TEXT("SpawnedParticles");
			case EScriptExecutionMode::SingleParticle: return TEXT("SingleParticle");
			default: return TEXT("EveryParticle");
			}
		}

		bool RaiseGroupModulesIntoList(
			UNiagaraStackScriptItemGroup& Group,
			const FVersionedNiagaraEmitterData* EmitterData,
			ENiagaraScriptUsage Usage,
			const FGuid& UsageId,
			TArray<FDslForm>& OutItems,
			FGraphDslError& OutError)
		{
			TArray<UNiagaraStackModuleItem*> Modules;
			Bridge::GetOrderedModuleItems(Group, Modules);

			TSet<FGuid> InheritedGuids;
			if (EmitterData)
			{
				Bridge::CollectInheritedModuleGuids(*EmitterData, Usage, UsageId, InheritedGuids);
			}

			for (UNiagaraStackModuleItem* ModuleItem : Modules)
			{
				if (!ModuleItem)
				{
					continue;
				}
				UNiagaraNodeFunctionCall& Node = ModuleItem->GetModuleNode();
				const bool bIsInherited = InheritedGuids.Contains(Node.NodeGuid) || ModuleItem->GetIsInherited();

				// SetParameters (UNiagaraNodeAssignment) module.
				const bool bModuleEnabled = ModuleItem->GetIsEnabled();
				if (UNiagaraNodeAssignment* AssignNode = Bridge::GetAssignmentNode(*ModuleItem))
				{
					TArray<FDslForm> SetParamItems;
					SetParamItems.Add(FDslForm::MakeSymbol(TEXT("set-params")));
					if (!bModuleEnabled)
					{
						SetParamItems.Add(FDslForm::MakeSymbol(TEXT(":enabled")));
						SetParamItems.Add(FDslForm::MakeBool(false));
					}
					if (bIsInherited)
					{
						SetParamItems.Add(FDslForm::MakeSymbol(TEXT(":inherited")));
						SetParamItems.Add(FDslForm::MakeBool(true));
					}

					TArray<UNiagaraStackFunctionInput*> Inputs;
					Bridge::CollectModuleInputs(*ModuleItem, Inputs);

					const TArray<FNiagaraVariable>& Targets = AssignNode->GetAssignmentTargets();
					for (const FNiagaraVariable& Target : Targets)
					{
						TArray<FDslForm> EntryItems;
						EntryItems.Add(FDslForm::MakeSymbol(TEXT("set")));
						EntryItems.Add(Values::GraphName(Target.GetName().ToString()));
						EntryItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
						EntryItems.Add(FDslForm::MakeString(Codec::NiagaraTypeDefToTypeName(Target.GetType())));

						// Match stack input for this assignment target to capture links/dynamics/curves/values.
						// UNiagaraNodeAssignment names internal input pins "Module.<TargetName>".
						const FName TargetModuleHandle(*FString::Printf(TEXT("Module.%s"), *Target.GetName().ToString()));
						for (UNiagaraStackFunctionInput* Input : Inputs)
						{
							if (Input)
							{
								const FName HandleFull = Input->GetInputParameterHandle().GetParameterHandleString();
								const FName HandleName = Input->GetInputParameterHandle().GetName();
								if (HandleName == Target.GetName() || HandleFull == Target.GetName() || HandleFull == TargetModuleHandle)
								{
									FDslForm ValForm;
									FString ValErr;
									if (!Codec::RaiseStackInputValue(*Input, ValForm, ValErr))
									{
										OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::Internal, ValErr);
										return false;
									}
									EntryItems.Add(FDslForm::MakeSymbol(TEXT(":value")));
									EntryItems.Add(MoveTemp(ValForm));
									break;
								}
							}
						}
						SetParamItems.Add(FDslForm::MakeList(MoveTemp(EntryItems)));
					}

					FDslForm SetParamForm = FDslForm::MakeList(MoveTemp(SetParamItems));
					Comments::AttachFormComment(SetParamForm, Comments::ReadNodeComment(&Node));
					OutItems.Add(MoveTemp(SetParamForm));
					continue;
				}

				// Standard script module.
				UNiagaraScript* Script = Node.FunctionScript;
				const FString ModuleName = Node.GetFunctionName();

				TArray<FDslForm> ModItems;
				ModItems.Add(FDslForm::MakeSymbol(TEXT("module")));
				ModItems.Add(Values::GraphName(ModuleName));
				if (Script)
				{
					ModItems.Add(FDslForm::MakeSymbol(TEXT(":script")));
					ModItems.Add(FDslForm::MakeString(ScratchPad::FormatScriptReference(&Group.GetSystemViewModel()->GetSystem(), Script)));
					const FString NonExposedVer = Bridge::FormatNonExposedScriptVersion(*Script, Node.SelectedScriptVersion);
					if (!NonExposedVer.IsEmpty())
					{
						ModItems.Add(FDslForm::MakeSymbol(TEXT(":version")));
						ModItems.Add(FDslForm::MakeString(NonExposedVer));
					}
				}
				if (!bModuleEnabled)
				{
					ModItems.Add(FDslForm::MakeSymbol(TEXT(":enabled")));
					ModItems.Add(FDslForm::MakeBool(false));
				}
				if (bIsInherited)
				{
					ModItems.Add(FDslForm::MakeSymbol(TEXT(":inherited")));
					ModItems.Add(FDslForm::MakeBool(true));
				}

				TArray<UNiagaraStackFunctionInput*> Inputs;
				Bridge::CollectModuleInputs(*ModuleItem, Inputs);
				TSet<FString> EmittedKeys;
				for (UNiagaraStackFunctionInput* Input : Inputs)
				{
					if (!Input || Input->GetIsHidden() || (Input->GetHasVisibleCondition() && !Input->GetVisibleConditionEnabled()))
					{
						continue;
					}

					// Emit inline edit condition toggle before its gated input when enabled.
					if (Input->GetHasEditCondition() && Input->GetShowEditConditionInline())
					{
						if (TOptional<FNiagaraVariable> CondVar = Input->GetEditConditionVariable())
						{
							const FString CondName = CondVar->GetName().ToString();
							if (Input->GetEditConditionEnabled() && !EmittedKeys.Contains(CondName))
							{
								EmittedKeys.Add(CondName);
								ModItems.Add(Values::KeywordName(CondName));
								ModItems.Add(FDslForm::MakeBool(true));
							}
						}
					}

					if (Input->GetHasEditCondition() && !Input->GetEditConditionEnabled())
					{
						continue;
					}
					if (Codec::IsStackInputAtDefault(*Input))
					{
						continue;
					}

					const FString KeyName = Input->GetInputParameterHandle().GetName().ToString();
					if (EmittedKeys.Contains(KeyName))
					{
						continue;
					}

					FDslForm ValForm;
					FString ValErr;
					if (!Codec::RaiseStackInputValue(*Input, ValForm, ValErr))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::Internal, ValErr);
						return false;
					}
					EmittedKeys.Add(KeyName);
					ModItems.Add(Values::KeywordName(KeyName));
					ModItems.Add(MoveTemp(ValForm));
				}

				FDslForm ModForm = FDslForm::MakeList(MoveTemp(ModItems));
				Comments::AttachFormComment(ModForm, Comments::ReadNodeComment(&Node));
				OutItems.Add(MoveTemp(ModForm));
			}

			return true;
		}

		bool RaiseStage(
			Bridge::FScopedNiagaraEditSession& Session,
			const TSharedPtr<FNiagaraEmitterHandleViewModel>& EmitterHandleVM,
			const FVersionedNiagaraEmitterData* EmitterData,
			ENiagaraScriptUsage Usage,
			bool& bOutHasModules,
			FDslForm& OutStageForm,
			FGraphDslError& OutError)
		{
			bOutHasModules = false;
			UNiagaraStackScriptItemGroup* Group = Session.FindScriptGroup(EmitterHandleVM, Usage);
			if (!Group)
			{
				return true;
			}

			TArray<UNiagaraStackModuleItem*> Modules;
			Bridge::GetOrderedModuleItems(*Group, Modules);
			if (Modules.IsEmpty())
			{
				return true;
			}

			bOutHasModules = true;
			const FString StageName = Bridge::UsageToStageName(Usage);
			TArray<FDslForm> StageItems;
			StageItems.Add(FDslForm::MakeSymbol(TEXT("stage")));
			StageItems.Add(Values::GraphName(StageName));

			if (!RaiseGroupModulesIntoList(*Group, EmitterData, Usage, FGuid(), StageItems, OutError))
			{
				return false;
			}

			OutStageForm = FDslForm::MakeList(MoveTemp(StageItems));
			const UNiagaraStackEditorData* StackData = EmitterData
				? Comments::GetEmitterStackEditorData(*EmitterData)
				: Comments::GetSystemStackEditorData(Session.GetSystem());
			Comments::AttachFormComment(OutStageForm, Comments::ReadStackComment(StackData, Comments::KeyStage(StageName)));
			return true;
		}

		bool RaiseSystemContainer(
			Bridge::FScopedNiagaraEditSession& Session,
			UNiagaraSystem& System,
			FDslForm& OutForm,
			FGraphDslError& OutError)
		{
			TArray<FDslForm> SysItems;
			SysItems.Add(FDslForm::MakeSymbol(TEXT("system")));
			SysItems.Add(Values::GraphName(SystemContainerName));

			// 1. System non-default settings (full EditAnywhere reflection).
			{
				const UNiagaraSystem* CDO = GetDefault<UNiagaraSystem>();
				Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks();
				TArray<FDslForm> SettingItems;
				SettingItems.Add(FDslForm::MakeSymbol(TEXT("settings")));
				FString Err;
				for (TFieldIterator<FProperty> It(UNiagaraSystem::StaticClass()); It; ++It)
				{
					const FProperty* Prop = *It;
					if (!ShouldSerializeSystemSettingProperty(Prop))
					{
						continue;
					}
					FDslForm PropForm;
					const Props::EReadResult Res = ReadSettingPropertyWithOptional(
						Prop,
						Prop->ContainerPtrToValuePtr<void>(&System),
						Prop->ContainerPtrToValuePtr<void>(CDO),
						PropForm,
						Err,
						&Hooks);
					if (Res == Props::EReadResult::Value)
					{
						SettingItems.Add(Values::KeywordName(Prop->GetName()));
						SettingItems.Add(MoveTemp(PropForm));
					}
				}
				if (SettingItems.Num() > 1)
				{
					SysItems.Add(FDslForm::MakeList(MoveTemp(SettingItems)));
				}
			}

			// 2. User Variables.
			{
				const FNiagaraUserRedirectionParameterStore& Exposed = System.GetExposedParameters();
				TArray<FNiagaraVariable> Vars;
				Exposed.GetUserParameters(Vars);
				for (FNiagaraVariable& Var : Vars)
				{
					Exposed.RedirectUserVariable(Var);
				}
				Vars.Sort([](const FNiagaraVariable& A, const FNiagaraVariable& B)
				{
					return A.GetName().LexicalLess(B.GetName());
				});

				if (Vars.Num() > 0)
				{
					TArray<FDslForm> UserVarItems;
					UserVarItems.Add(FDslForm::MakeSymbol(TEXT("user-vars")));
					for (const FNiagaraVariable& Var : Vars)
					{
						TArray<FDslForm> VarItems;
						VarItems.Add(FDslForm::MakeSymbol(TEXT("var")));
						VarItems.Add(Values::GraphName(Var.GetName().ToString()));
						VarItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
						VarItems.Add(FDslForm::MakeString(Codec::NiagaraTypeDefToTypeName(Var.GetType())));

						const FNiagaraTypeDefinition& VarType = Var.GetType();
						FDslForm DefaultForm;
						bool bHasDefaultForm = false;

						// Always check IsDataInterface() before IsUObject()!
						if (VarType.IsDataInterface())
						{
							if (UNiagaraDataInterface* DI = Exposed.GetDataInterface(Var))
							{
								bHasDefaultForm = Codec::RaiseDataInterfaceValue(*DI, DefaultForm);
							}
						}
						else if (VarType.IsUObject())
						{
							UObject* Obj = Exposed.GetUObject(Var);
							DefaultForm = FDslForm::MakeList({
								FDslForm::MakeSymbol(TEXT("object")),
								Obj ? FDslForm::MakeString(Obj->GetPathName()) : FDslForm::MakeSymbol(TEXT("null"))
							});
							bHasDefaultForm = true;
						}
						else if (VarType == FNiagaraTypeDefinition::GetPositionDef())
						{
							const FVector* PosPtr = Exposed.GetPositionParameterValue(Var.GetName());
							const FVector Pos = PosPtr ? *PosPtr : FVector::ZeroVector;
							const FVector3f Pos3f(static_cast<float>(Pos.X), static_cast<float>(Pos.Y), static_cast<float>(Pos.Z));
							bHasDefaultForm = Codec::RaiseBytesValue(VarType, reinterpret_cast<const uint8*>(&Pos3f), sizeof(FVector3f), DefaultForm);
						}
						else if (VarType.GetSize() > 0)
						{
							TArray<uint8> Bytes;
							Bytes.SetNumZeroed(VarType.GetSize());
							if (Exposed.CopyParameterData(Var, Bytes.GetData()))
							{
								bHasDefaultForm = Codec::RaiseBytesValue(VarType, Bytes.GetData(), Bytes.Num(), DefaultForm);
							}
						}

						if (bHasDefaultForm)
						{
							VarItems.Add(FDslForm::MakeSymbol(TEXT(":default")));
							VarItems.Add(MoveTemp(DefaultForm));
						}

						UserVarItems.Add(FDslForm::MakeList(MoveTemp(VarItems)));
					}
					SysItems.Add(FDslForm::MakeList(MoveTemp(UserVarItems)));
				}
			}

			// 3. SystemSpawn & SystemUpdate stages.
			for (ENiagaraScriptUsage Usage : { ENiagaraScriptUsage::SystemSpawnScript, ENiagaraScriptUsage::SystemUpdateScript })
			{
				bool bHasModules = false;
				FDslForm StageForm;
				if (!RaiseStage(Session, nullptr, nullptr, Usage, bHasModules, StageForm, OutError))
				{
					return false;
				}
				if (bHasModules)
				{
					SysItems.Add(MoveTemp(StageForm));
				}
			}

			OutForm = FDslForm::MakeList(MoveTemp(SysItems));
			Comments::AttachFormComment(OutForm, Comments::ReadStackComment(Comments::GetSystemStackEditorData(System), Comments::KeySystem()));
			return true;
		}

		bool RaiseEmitterContainer(
			Bridge::FScopedNiagaraEditSession& Session,
			const FNiagaraEmitterHandle& Handle,
			FDslForm& OutForm,
			FGraphDslError& OutError)
		{
			TArray<FDslForm> EmitterItems;
			EmitterItems.Add(FDslForm::MakeSymbol(TEXT("emitter")));
			EmitterItems.Add(Values::GraphName(Handle.GetName().ToString()));

			if (!Handle.GetIsEnabled())
			{
				EmitterItems.Add(FDslForm::MakeSymbol(TEXT(":enabled")));
				EmitterItems.Add(FDslForm::MakeBool(false));
			}

			// Full first-class Stateless / Lightweight emitter Raise support.
			if (Bridge::IsStatelessEmitter(Handle))
			{
				return Stateless::RaiseStatelessEmitter(Session.GetSystem(), Handle, OutForm, OutError);
			}

			FVersionedNiagaraEmitter VersionedEmitter = Handle.GetInstance();
			FVersionedNiagaraEmitterData* EmitterData = Handle.GetEmitterData();
			if (!VersionedEmitter.Emitter || !EmitterData)
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal,
					FString::Printf(TEXT("Emitter '%s' has null emitter data."), *Handle.GetName().ToString()));
				return false;
			}

			// Inheritance marker (read-only).
			if (EmitterData->GetParent().Emitter != nullptr)
			{
				const FVersionedNiagaraEmitter Parent = EmitterData->GetParent();
				if (Parent.Emitter)
				{
					EmitterItems.Add(FDslForm::MakeList({
						FDslForm::MakeSymbol(TEXT("inherits")),
						FDslForm::MakeString(Parent.Emitter->GetPathName())
					}));
				}
			}

			// 1. Emitter non-default settings (full EditAnywhere reflection).
			{
				FVersionedNiagaraEmitterData DefaultData;
				const Codec::FNiagaraEmitterContext EmitterBase(VersionedEmitter.Emitter, VersionedEmitter.Version);
				Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks(EmitterBase);
				const UScriptStruct* DataStruct = FVersionedNiagaraEmitterData::StaticStruct();
				TArray<FDslForm> SettingItems;
				SettingItems.Add(FDslForm::MakeSymbol(TEXT("settings")));
				FString Err;
				for (TFieldIterator<FProperty> It(DataStruct); It; ++It)
				{
					const FProperty* Prop = *It;
					if (!ShouldSerializeEmitterSettingProperty(Prop))
					{
						continue;
					}
					FDslForm PropForm;
					const Props::EReadResult Res = ReadSettingPropertyWithOptional(
						Prop,
						Prop->ContainerPtrToValuePtr<void>(EmitterData),
						Prop->ContainerPtrToValuePtr<void>(&DefaultData),
						PropForm,
						Err,
						&Hooks);
					if (Res == Props::EReadResult::Value)
					{
						SettingItems.Add(Values::KeywordName(Prop->GetName()));
						SettingItems.Add(MoveTemp(PropForm));
					}
				}
				if (SettingItems.Num() > 1)
				{
					EmitterItems.Add(FDslForm::MakeList(MoveTemp(SettingItems)));
				}
			}

			// 2. Four standard emitter script stacks.
			TSharedPtr<FNiagaraEmitterHandleViewModel> HandleVM = Session.FindEmitterHandleViewModel(Handle.GetName());
			for (ENiagaraScriptUsage Usage : {
				ENiagaraScriptUsage::EmitterSpawnScript,
				ENiagaraScriptUsage::EmitterUpdateScript,
				ENiagaraScriptUsage::ParticleSpawnScript,
				ENiagaraScriptUsage::ParticleUpdateScript })
			{
				bool bHasModules = false;
				FDslForm StageForm;
				if (!RaiseStage(Session, HandleVM, EmitterData, Usage, bHasModules, StageForm, OutError))
				{
					return false;
				}
				if (bHasModules)
				{
					EmitterItems.Add(MoveTemp(StageForm));
				}
			}

			// 3A. Event Handlers (full first-class DSL support).
			{
				const TArray<FNiagaraEventScriptProperties>& EventHandlers = EmitterData->GetEventHandlers();
				for (int32 EvIdx = 0; EvIdx < EventHandlers.Num(); ++EvIdx)
				{
					const FNiagaraEventScriptProperties& Ev = EventHandlers[EvIdx];
					const FGuid UsageId = Ev.Script ? Ev.Script->GetUsageId() : FGuid();
					UNiagaraStackScriptItemGroup* EventGroup = UsageId.IsValid()
						? Session.FindScriptGroup(HandleVM, ENiagaraScriptUsage::ParticleEventScript, UsageId)
						: nullptr;

					TArray<FDslForm> EvItems;
					EvItems.Add(FDslForm::MakeSymbol(TEXT("event-handler")));
					EvItems.Add(Values::GraphName(FString::Printf(TEXT("EventHandler_%d"), EvIdx)));

					if (EventGroup && Bridge::IsEventHandlerInherited(*EventGroup))
					{
						EvItems.Add(FDslForm::MakeSymbol(TEXT(":inherited")));
						EvItems.Add(FDslForm::MakeBool(true));
					}

					// Source emitter resolution: invalid GUID + non-None event name means self-reference.
					if (!Ev.SourceEmitterID.IsValid() && !Ev.SourceEventName.IsNone())
					{
						EvItems.Add(FDslForm::MakeSymbol(TEXT(":source-emitter")));
						EvItems.Add(Values::GraphName(Handle.GetName().ToString()));
					}
					else if (Ev.SourceEmitterID.IsValid())
					{
						FString ResolvedEmitterName;
						for (const FNiagaraEmitterHandle& OtherHandle : Session.GetSystem().GetEmitterHandles())
						{
							if (OtherHandle.GetId() == Ev.SourceEmitterID)
							{
								ResolvedEmitterName = OtherHandle.GetName().ToString();
								break;
							}
						}
						EvItems.Add(FDslForm::MakeSymbol(TEXT(":source-emitter")));
						EvItems.Add(ResolvedEmitterName.IsEmpty()
							? FDslForm::MakeString(Ev.SourceEmitterID.ToString(EGuidFormats::DigitsWithHyphens))
							: Values::GraphName(ResolvedEmitterName));
					}

					if (!Ev.SourceEventName.IsNone())
					{
						EvItems.Add(FDslForm::MakeSymbol(TEXT(":source-event")));
						EvItems.Add(Values::GraphName(Ev.SourceEventName.ToString()));
					}
					if (Ev.ExecutionMode != EScriptExecutionMode::EveryParticle)
					{
						EvItems.Add(FDslForm::MakeSymbol(TEXT(":execution-mode")));
						EvItems.Add(FDslForm::MakeString(ExecutionModeToString(Ev.ExecutionMode)));
					}
					if (Ev.SpawnNumber != 0)
					{
						EvItems.Add(FDslForm::MakeSymbol(TEXT(":spawn-number")));
						EvItems.Add(FDslForm::MakeInt(static_cast<int64>(Ev.SpawnNumber)));
					}
					if (Ev.MaxEventsPerFrame != 0)
					{
						EvItems.Add(FDslForm::MakeSymbol(TEXT(":max-events")));
						EvItems.Add(FDslForm::MakeInt(static_cast<int64>(Ev.MaxEventsPerFrame)));
					}
					if (Ev.bRandomSpawnNumber)
					{
						EvItems.Add(FDslForm::MakeSymbol(TEXT(":random-spawn")));
						EvItems.Add(FDslForm::MakeBool(true));
					}
					if (Ev.MinSpawnNumber != 0)
					{
						EvItems.Add(FDslForm::MakeSymbol(TEXT(":min-spawn-number")));
						EvItems.Add(FDslForm::MakeInt(static_cast<int64>(Ev.MinSpawnNumber)));
					}
					if (!Ev.UpdateAttributeInitialValues)
					{
						EvItems.Add(FDslForm::MakeSymbol(TEXT(":update-initial-values")));
						EvItems.Add(FDslForm::MakeBool(false));
					}

					if (EventGroup)
					{
						if (!RaiseGroupModulesIntoList(*EventGroup, EmitterData, ENiagaraScriptUsage::ParticleEventScript, UsageId, EvItems, OutError))
						{
							return false;
						}
					}

					FDslForm EvForm = FDslForm::MakeList(MoveTemp(EvItems));
					if (UsageId.IsValid())
					{
						Comments::AttachFormComment(EvForm, Comments::ReadStackComment(Comments::GetEmitterStackEditorData(*EmitterData), Comments::KeyEventHandler(UsageId)));
					}
					EmitterItems.Add(MoveTemp(EvForm));
				}
			}

			// 3B. Simulation Stages (full first-class DSL support).
			{
				const TArray<UNiagaraSimulationStageBase*>& SimStages = EmitterData->GetSimulationStages();
				// Use a transient initialized instance (NOT CDO) because UNiagaraSimulationStageGeneric::PostInitProperties
				// skips initializing FNiagaraParameterBindingWithValue::DefaultValue on CDO.
				UNiagaraSimulationStageGeneric* DefaultStageTemplate = SimStages.Num() > 0
					? NewObject<UNiagaraSimulationStageGeneric>(GetTransientPackage())
					: nullptr;
				const Codec::FNiagaraEmitterContext EmitterBase(VersionedEmitter.Emitter, VersionedEmitter.Version);

				for (int32 SIdx = 0; SIdx < SimStages.Num(); ++SIdx)
				{
					UNiagaraSimulationStageBase* SimStage = SimStages[SIdx];
					if (!SimStage)
					{
						continue;
					}
					const FGuid UsageId = SimStage->Script ? SimStage->Script->GetUsageId() : FGuid();
					UNiagaraStackScriptItemGroup* StageGroup = UsageId.IsValid()
						? Session.FindScriptGroup(HandleVM, ENiagaraScriptUsage::ParticleSimulationStageScript, UsageId)
						: nullptr;

					const FString StageName = !SimStage->SimulationStageName.IsNone()
						? SimStage->SimulationStageName.ToString()
						: FString::Printf(TEXT("SimStage_%d"), SIdx);

					TArray<FDslForm> StageItems;
					StageItems.Add(FDslForm::MakeSymbol(TEXT("sim-stage")));
					StageItems.Add(Values::GraphName(StageName));

					if (!SimStage->bEnabled)
					{
						StageItems.Add(FDslForm::MakeSymbol(TEXT(":enabled")));
						StageItems.Add(FDslForm::MakeBool(false));
					}
					if (StageGroup && Bridge::IsSimulationStageInherited(*StageGroup))
					{
						StageItems.Add(FDslForm::MakeSymbol(TEXT(":inherited")));
						StageItems.Add(FDslForm::MakeBool(true));
					}

					if (UNiagaraSimulationStageGeneric* GenericStage = Cast<UNiagaraSimulationStageGeneric>(SimStage))
					{
						FString Err;
						for (const FName PropName : GetSimStagePropertyNames())
						{
							const FProperty* Prop = UNiagaraSimulationStageGeneric::StaticClass()->FindPropertyByName(PropName);
							if (!Prop) continue;
							const ENiagaraRendererSourceDataMode SrcMode = (PropName == TEXT("EnabledBinding"))
								? ENiagaraRendererSourceDataMode::Emitter
								: ENiagaraRendererSourceDataMode::Particles;
							const bool bStaticInt = (PropName == TEXT("OverrideGpuDispatchNumThreadsX")
								|| PropName == TEXT("OverrideGpuDispatchNumThreadsY")
								|| PropName == TEXT("OverrideGpuDispatchNumThreadsZ"));
							Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks(EmitterBase, SrcMode, bStaticInt);
							FDslForm PropForm;
							if (Props::ReadProperty(GenericStage, Prop, DefaultStageTemplate, PropForm, Err, &Hooks) == Props::EReadResult::Value)
							{
								StageItems.Add(Values::KeywordName(Prop->GetName()));
								StageItems.Add(MoveTemp(PropForm));
							}
						}
					}

					if (StageGroup)
					{
						if (!RaiseGroupModulesIntoList(*StageGroup, EmitterData, ENiagaraScriptUsage::ParticleSimulationStageScript, UsageId, StageItems, OutError))
						{
							return false;
						}
					}

					FDslForm SimForm = FDslForm::MakeList(MoveTemp(StageItems));
					Comments::AttachFormComment(SimForm, Comments::ReadStackComment(Comments::GetEmitterStackEditorData(*EmitterData), Comments::KeySimStage(SimStage->GetMergeId())));
					EmitterItems.Add(MoveTemp(SimForm));
				}
			}

			// 4. Renderers.
			const TArray<UNiagaraRendererProperties*>& Renderers = EmitterData->GetRenderers();
			for (int32 RIdx = 0; RIdx < Renderers.Num(); ++RIdx)
			{
				UNiagaraRendererProperties* Renderer = Renderers[RIdx];
				if (!Renderer)
				{
					continue;
				}
				const FString RendererName = FString::Printf(TEXT("%s_%d"), *Renderer->GetClass()->GetName(), RIdx);
				TArray<FDslForm> RendItems;
				RendItems.Add(FDslForm::MakeSymbol(TEXT("renderer")));
				RendItems.Add(Values::GraphName(RendererName));
				RendItems.Add(FDslForm::MakeSymbol(TEXT(":class")));
				RendItems.Add(FDslForm::MakeString(Renderer->GetClass()->GetName()));

				if (!Renderer->GetIsEnabled())
				{
					RendItems.Add(FDslForm::MakeSymbol(TEXT(":enabled")));
					RendItems.Add(FDslForm::MakeBool(false));
				}
				if (Renderer->OuterEmitterVersion.IsValid() && EmitterData->GetParent().Emitter != nullptr)
				{
					if (const FVersionedNiagaraEmitterData* ParentData = EmitterData->GetParent().GetEmitterData())
					{
						for (const UNiagaraRendererProperties* ParentR : ParentData->GetRenderers())
						{
							if (ParentR && ParentR->GetMergeId() == Renderer->GetMergeId())
							{
								RendItems.Add(FDslForm::MakeSymbol(TEXT(":inherited")));
								RendItems.Add(FDslForm::MakeBool(true));
								break;
							}
						}
					}
				}

				const UObject* CDO = Renderer->GetClass()->GetDefaultObject();
				const Codec::FNiagaraEmitterContext EmitterBase(VersionedEmitter.Emitter, VersionedEmitter.Version);
				Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks(EmitterBase, Renderer->GetCurrentSourceMode());
				FString Err;
				for (TFieldIterator<FProperty> It(Renderer->GetClass()); It; ++It)
				{
					FProperty* Prop = *It;
					if (!ShouldSerializeRendererProperty(Prop))
					{
						continue;
					}
					FDslForm PropForm;
					const Props::EReadResult Res = Props::ReadProperty(Renderer, Prop, CDO, PropForm, Err, &Hooks);
					if (Res == Props::EReadResult::Value)
					{
						RendItems.Add(Values::KeywordName(Prop->GetName()));
						RendItems.Add(MoveTemp(PropForm));
					}
				}

				FDslForm RendForm = FDslForm::MakeList(MoveTemp(RendItems));
				Comments::AttachFormComment(RendForm, Comments::ReadStackComment(Comments::GetEmitterStackEditorData(*EmitterData), Comments::KeyRenderer(RendererName)));
				EmitterItems.Add(MoveTemp(RendForm));
			}

			OutForm = FDslForm::MakeList(MoveTemp(EmitterItems));
			Comments::AttachFormComment(OutForm, Comments::ReadStackComment(Comments::GetEmitterStackEditorData(*EmitterData), Comments::KeyEmitter()));
			return true;
		}
	}

	bool RaiseSingleEmitter(
		UNiagaraSystem& System,
		FName EmitterName,
		FDslForm& OutForm,
		FGraphDslError& OutError)
	{
		Bridge::FScopedNiagaraEditSession Session(System);
		for (const FNiagaraEmitterHandle& Handle : System.GetEmitterHandles())
		{
			if (Handle.GetName() == EmitterName)
			{
				return RaiseEmitterContainer(Session, Handle, OutForm, OutError);
			}
		}
		OutError = FGraphDslError::Make(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
			FString::Printf(TEXT("Emitter '%s' was not found in system '%s'."), *EmitterName.ToString(), *System.GetName()));
		return false;
	}

	bool RaiseSystem(
		UNiagaraSystem& System,
		const FString& Scope,
		TArray<FDslForm>& OutForms,
		FGraphDslError& OutError)
	{
		OutForms.Reset();
		Bridge::FScopedNiagaraEditSession Session(System);
		if (!Session.IsValid())
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal,
				TEXT("Failed to initialize FNiagaraSystemViewModel for Raise."));
			return false;
		}

		// Empty scope: whole system ($system + scratch-pads + every emitter).
		if (Scope.IsEmpty())
		{
			FDslForm SysForm;
			if (!RaiseSystemContainer(Session, System, SysForm, OutError))
			{
				return false;
			}
			OutForms.Add(MoveTemp(SysForm));

#if WITH_EDITORONLY_DATA
			TArray<UNiagaraScript*> ScratchScripts;
			TSet<const UNiagaraScript*> SeenScratch;
			for (UNiagaraScript* SP : System.ScratchPadScripts)
			{
				if (SP && !SeenScratch.Contains(SP))
				{
					SeenScratch.Add(SP);
					ScratchScripts.Add(SP);
				}
			}
			for (const FNiagaraEmitterHandle& Handle : System.GetEmitterHandles())
			{
				if (const FVersionedNiagaraEmitterData* Data = Handle.GetEmitterData())
				{
					if (Data->ScratchPads)
					{
						for (UNiagaraScript* SP : Data->ScratchPads->Scripts)
						{
							if (SP && !SeenScratch.Contains(SP))
							{
								SeenScratch.Add(SP);
								ScratchScripts.Add(SP);
							}
						}
					}
				}
			}
			ScratchScripts.Sort([](const UNiagaraScript& A, const UNiagaraScript& B)
			{
				return A.GetName() < B.GetName();
			});
			for (const UNiagaraScript* SP : ScratchScripts)
			{
				FDslForm SPForm;
				if (!ScratchPad::RaiseScratchPadScript(System, *SP, SPForm, OutError))
				{
					return false;
				}
				OutForms.Add(MoveTemp(SPForm));
			}
#endif

			for (const FNiagaraEmitterHandle& Handle : System.GetEmitterHandles())
			{
				FDslForm EmitterForm;
				if (!RaiseEmitterContainer(Session, Handle, EmitterForm, OutError))
				{
					return false;
				}
				OutForms.Add(MoveTemp(EmitterForm));
			}
			return true;
		}

		// Scoped read: "system", "scratch-pad/<Name>", or "emitter/<Name>".
		TArray<FString> Segments;
		if (!Bridge::SplitScopeSegments(Scope, Segments) || Segments.IsEmpty())
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
				FString::Printf(TEXT("Invalid scope '%s'. Use \"\", \"system\", \"scratch-pad/<Name>\", or \"emitter/<Name>\"."), *Scope));
			return false;
		}

		if (Segments.Num() == 1 && Segments[0].Equals(TEXT("system"), ESearchCase::IgnoreCase))
		{
			FDslForm SysForm;
			if (!RaiseSystemContainer(Session, System, SysForm, OutError))
			{
				return false;
			}
			OutForms.Add(MoveTemp(SysForm));
			return true;
		}

		if (Segments.Num() == 2 && Segments[0].Equals(TEXT("scratch-pad"), ESearchCase::IgnoreCase))
		{
			if (const UNiagaraScript* SP = ScratchPad::FindScratchPadScript(System, Segments[1]))
			{
				FDslForm SPForm;
				if (!ScratchPad::RaiseScratchPadScript(System, *SP, SPForm, OutError))
				{
					return false;
				}
				OutForms.Add(MoveTemp(SPForm));
				return true;
			}
			OutError = FGraphDslError::Make(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
				FString::Printf(TEXT("Scratch pad script '%s' was not found in system '%s'."), *Segments[1], *System.GetName()));
			return false;
		}

		if (Segments.Num() == 2 && Segments[0].Equals(TEXT("emitter"), ESearchCase::IgnoreCase))
		{
			const FName EmitterName(*Segments[1]);
			for (const FNiagaraEmitterHandle& Handle : System.GetEmitterHandles())
			{
				if (Handle.GetName() == EmitterName)
				{
					FDslForm EmitterForm;
					if (!RaiseEmitterContainer(Session, Handle, EmitterForm, OutError))
					{
						return false;
					}
					OutForms.Add(MoveTemp(EmitterForm));
					return true;
				}
			}
			OutError = FGraphDslError::Make(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
				FString::Printf(TEXT("Emitter '%s' was not found in system '%s'."), *Segments[1], *System.GetName()));
			return false;
		}

		OutError = FGraphDslError::Make(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
			FString::Printf(TEXT("Invalid scope '%s'. Use \"\", \"system\", \"scratch-pad/<Name>\", or \"emitter/<Name>\"."), *Scope));
		return false;
	}

	bool RaiseStandaloneEmitter(
		UNiagaraEmitter& Emitter,
		const FString& Scope,
		TArray<FDslForm>& OutForms,
		FGraphDslError& OutError)
	{
		OutForms.Reset();
		if (!Scope.IsEmpty() && !Scope.Equals(TEXT("emitter"), ESearchCase::IgnoreCase)
			&& !Scope.Equals(FString::Printf(TEXT("emitter/%s"), *Emitter.GetUniqueEmitterName()), ESearchCase::IgnoreCase))
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
				FString::Printf(TEXT("Invalid scope '%s' for standalone UNiagaraEmitter '%s'. Use \"\"."), *Scope, *Emitter.GetName()));
			return false;
		}

		Bridge::FScopedNiagaraEditSession Session(Emitter);
		if (!Session.IsValid() || Session.GetSystem().GetEmitterHandles().IsEmpty())
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal,
				FString::Printf(TEXT("Failed to initialize standalone edit session for emitter '%s'."), *Emitter.GetName()));
			return false;
		}

#if WITH_EDITORONLY_DATA
		if (const FVersionedNiagaraEmitterData* EmitterData = Emitter.GetLatestEmitterData())
		{
			if (EmitterData->ScratchPads)
			{
				TArray<UNiagaraScript*> ScratchScripts;
				for (UNiagaraScript* SP : EmitterData->ScratchPads->Scripts)
				{
					if (SP) ScratchScripts.Add(SP);
				}
				ScratchScripts.Sort([](const UNiagaraScript& A, const UNiagaraScript& B)
				{
					return A.GetName() < B.GetName();
				});
				for (const UNiagaraScript* SP : ScratchScripts)
				{
					FDslForm SPForm;
					if (!ScratchPad::RaiseScratchPadScript(Session.GetSystem(), *SP, SPForm, OutError))
					{
						return false;
					}
					OutForms.Add(MoveTemp(SPForm));
				}
			}
		}
#endif

		FDslForm EmitterForm;
		if (!RaiseEmitterContainer(Session, Session.GetSystem().GetEmitterHandles()[0], EmitterForm, OutError))
		{
			return false;
		}
		OutForms.Add(MoveTemp(EmitterForm));
		return true;
	}
}
