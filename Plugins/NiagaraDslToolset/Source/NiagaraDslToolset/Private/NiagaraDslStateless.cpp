#include "NiagaraDslStateless.h"
#include "NiagaraDslCompat.h"

#include "NiagaraDslComments.h"
#include "NiagaraDslErrorCodes.h"
#include "NiagaraDslValueCodec.h"
#include "GraphDsl/DslNames.h"
#include "GraphDsl/DslValueForms.h"
#include "GraphDsl/GraphDslPropertyCodec.h"
#if WITH_NIAGARA_STATELESS
#include "NiagaraEmitterBase.h"
#endif
#include "NiagaraEmitterHandle.h"
#include "NiagaraRendererProperties.h"
#include "NiagaraSystem.h"
#include "UObject/Package.h"

#if WITH_NIAGARA_STATELESS

namespace UE::GraphDsl::NiagaraDsl::Stateless
{
	namespace
	{
		bool ShouldSerializeStatelessModuleProp(const FProperty* Prop)
		{
			if (!Prop || !Prop->HasAnyPropertyFlags(CPF_Edit)) return false;
			if (Prop->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_EditConst | CPF_DisableEditOnInstance)) return false;
			const FName Name = Prop->GetFName();
			if (Name == TEXT("bModuleEnabled") || Name == TEXT("bDebugDrawEnabled")) return false;
			return true;
		}

		bool ShouldSerializeStatelessRendererProp(const FProperty* Prop)
		{
			if (!Prop || !Prop->HasAnyPropertyFlags(CPF_Edit)) return false;
			if (Prop->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_EditConst | CPF_DisableEditOnInstance)) return false;
			const FName Name = Prop->GetFName();
			if (Name == TEXT("bIsEnabled") || Name == TEXT("OuterEmitterVersion")) return false;
			return true;
		}

		// Full EditAnywhere reflection for UNiagaraStatelessEmitter settings (EmitterState, Platforms, ScalabilityOverrides, etc.).
		bool ShouldSerializeStatelessSettingProp(const FProperty* Prop)
		{
			if (!Prop || !Prop->HasAnyPropertyFlags(CPF_Edit)) return false;
			if (Prop->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_EditConst | CPF_DisableEditOnInstance | CPF_InstancedReference | CPF_ContainsInstancedReference)) return false;
			const FName Name = Prop->GetFName();
			if (Name == TEXT("SpawnInfos")
				|| Name == TEXT("Modules")
				|| Name == TEXT("RendererProperties")
				|| Name == TEXT("TemplateAssetDescription")
				|| Name == TEXT("PreviewMoviePath")
				|| Name == TEXT("bIsInheritable"))
			{
				return false;
			}
			return true;
		}

		bool GetModuleEnabledFlag(const UObject* ModuleObj)
		{
			if (!ModuleObj) return false;
			if (const FBoolProperty* EnabledProp = FindFProperty<FBoolProperty>(ModuleObj->GetClass(), TEXT("bModuleEnabled")))
			{
				return EnabledProp->GetPropertyValue_InContainer(ModuleObj);
			}
			return true;
		}

		void SetModuleEnabledFlag(UObject* ModuleObj, bool bEnabled)
		{
			if (!ModuleObj) return;
			if (FBoolProperty* EnabledProp = FindFProperty<FBoolProperty>(ModuleObj->GetClass(), TEXT("bModuleEnabled")))
			{
				EnabledProp->SetPropertyValue_InContainer(ModuleObj, bEnabled);
			}
		}

		// Strips ExplicitEmitter bindings on stateless renderers (matches UNiagaraStatelessEmitter::AddRenderer).
		void SanitizeStatelessRendererBindings(UNiagaraRendererProperties& Renderer, const FVersionedNiagaraEmitterBase& EmitterBase)
		{
			const UObject* CDO = Renderer.GetClass()->GetDefaultObject();
			for (TFieldIterator<FStructProperty> It(Renderer.GetClass()); It; ++It)
			{
				FStructProperty* SP = *It;
				if (SP && SP->Struct == FNiagaraVariableAttributeBinding::StaticStruct())
				{
					FNiagaraVariableAttributeBinding* Binding = SP->ContainerPtrToValuePtr<FNiagaraVariableAttributeBinding>(&Renderer);
					if (Binding && Binding->GetBindingSourceMode() == ENiagaraBindingSource::ExplicitEmitter)
					{
						SP->CopyCompleteValue(Binding, SP->ContainerPtrToValuePtr<const void>(CDO));
					}
					if (Binding)
					{
						Binding->CacheValues(EmitterBase, Renderer.GetCurrentSourceMode());
					}
				}
			}
		}
	}

	bool RaiseStatelessEmitter(
		const UNiagaraSystem& System,
		const FNiagaraEmitterHandle& Handle,
		FDslForm& OutForm,
		FGraphDslError& OutError)
	{
		UNiagaraEmitterBase* EmitterObj = Handle.GetEmitterBase();
		if (!EmitterObj)
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal,
				FString::Printf(TEXT("Stateless emitter '%s' has null UNiagaraEmitterBase."), *Handle.GetName().ToString()));
			return false;
		}
		const UNiagaraStackEditorData* StackData = Comments::GetSystemStackEditorData(System);
		const FGuid HandleId = Handle.GetId();

		const UClass* EmitterClass = EmitterObj->GetClass();
		const UObject* EmitterCDO = EmitterClass->GetDefaultObject();
		const FVersionedNiagaraEmitterBase EmitterBase(EmitterObj, FGuid());
		Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks(EmitterBase);

		TArray<FDslForm> EmitterItems;
		EmitterItems.Add(FDslForm::MakeSymbol(TEXT("emitter")));
		EmitterItems.Add(Values::GraphName(Handle.GetName().ToString()));
		EmitterItems.Add(FDslForm::MakeSymbol(TEXT(":mode")));
		EmitterItems.Add(FDslForm::MakeString(TEXT("Stateless")));

		if (!Handle.GetIsEnabled())
		{
			EmitterItems.Add(FDslForm::MakeSymbol(TEXT(":enabled")));
			EmitterItems.Add(FDslForm::MakeBool(false));
		}

		// 1. Non-default Stateless emitter settings (full EditAnywhere reflection).
		{
			const UObject* EmitterDefault = NewObject<UObject>(GetTransientPackage(), const_cast<UClass*>(EmitterClass));
			TArray<FDslForm> SettingItems;
			SettingItems.Add(FDslForm::MakeSymbol(TEXT("settings")));
			FString Err;
			for (TFieldIterator<FProperty> It(EmitterClass); It; ++It)
			{
				const FProperty* Prop = *It;
				if (!ShouldSerializeStatelessSettingProp(Prop)) continue;
				// Omit default EmitterTemplate unless overridden from a freshly constructed stateless emitter.
				if (Prop->GetFName() == TEXT("EmitterTemplate"))
				{
					const FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Prop);
					const UObject* CurTpl = ObjProp ? ObjProp->GetObjectPropertyValue_InContainer(EmitterObj) : nullptr;
					const UObject* DefTpl = ObjProp ? ObjProp->GetObjectPropertyValue_InContainer(EmitterDefault) : nullptr;
					if (CurTpl == DefTpl
						|| (CurTpl && (CurTpl->GetClass()->GetName().Equals(TEXT("NiagaraStatelessEmitterDefault"), ESearchCase::IgnoreCase)
							|| CurTpl->GetClass()->GetName().Equals(TEXT("NiagaraStatelessEmitterDefaultTemplate"), ESearchCase::IgnoreCase))))
					{
						continue;
					}
				}
				FDslForm PropForm;
				if (Props::ReadProperty(EmitterObj, Prop, EmitterDefault ? EmitterDefault : EmitterCDO, PropForm, Err, &Hooks) == Props::EReadResult::Value)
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

		// 2. SpawnInfos (`TArray<FNiagaraStatelessSpawnInfo>`).
		if (const FArrayProperty* SpawnArrProp = FindFProperty<FArrayProperty>(EmitterClass, TEXT("SpawnInfos")))
		{
			if (const FStructProperty* ElemStructProp = CastField<FStructProperty>(SpawnArrProp->Inner))
			{
				const UScriptStruct* SpawnStruct = ElemStructProp->Struct;
				Props::FStructScratch DefaultSpawn(*SpawnStruct);
				FScriptArrayHelper ArrHelper(SpawnArrProp, SpawnArrProp->ContainerPtrToValuePtr<void>(EmitterObj));
				FString Err;

				for (int32 SIdx = 0; SIdx < ArrHelper.Num(); ++SIdx)
				{
					const void* ElemPtr = ArrHelper.GetRawPtr(SIdx);
					TArray<FDslForm> SpawnItems;
					SpawnItems.Add(FDslForm::MakeSymbol(TEXT("spawn-info")));
					SpawnItems.Add(Values::GraphName(FString::Printf(TEXT("Spawn_%d"), SIdx)));

					for (TFieldIterator<FProperty> It(SpawnStruct); It; ++It)
					{
						const FProperty* Field = *It;
						if (!Field || !Field->HasAnyPropertyFlags(CPF_Edit)
							|| Field->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_EditConst))
						{
							continue;
						}
						FDslForm FieldForm;
						const Props::EReadResult Res = Props::ReadPropertyValue(
							Field,
							Field->ContainerPtrToValuePtr<void>(ElemPtr),
							Field->ContainerPtrToValuePtr<void>(DefaultSpawn.Get()),
							FieldForm,
							Err,
							&Hooks);
						if (Res == Props::EReadResult::Value)
						{
							SpawnItems.Add(Values::KeywordName(Field->GetName()));
							SpawnItems.Add(MoveTemp(FieldForm));
						}
					}
					FDslForm SpawnForm = FDslForm::MakeList(MoveTemp(SpawnItems));
					Comments::AttachFormComment(SpawnForm, Comments::ReadStackComment(StackData, Comments::KeyStatelessSpawnInfo(HandleId, SIdx)));
					EmitterItems.Add(MoveTemp(SpawnForm));
				}
			}
		}

		// 3. Enabled Stateless Modules (from fixed template list `Modules`).
		if (const FArrayProperty* ModArrProp = FindFProperty<FArrayProperty>(EmitterClass, TEXT("Modules")))
		{
			if (const FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(ModArrProp->Inner))
			{
				FScriptArrayHelper ArrHelper(ModArrProp, ModArrProp->ContainerPtrToValuePtr<void>(EmitterObj));
				FString Err;
				for (int32 MIdx = 0; MIdx < ArrHelper.Num(); ++MIdx)
				{
					UObject* ModObj = ObjProp->GetObjectPropertyValue(ArrHelper.GetRawPtr(MIdx));
					if (!ModObj || !GetModuleEnabledFlag(ModObj))
					{
						continue;
					}

					const UClass* ModClass = ModObj->GetClass();
					// Use a transient initialized instance instead of CDO so PostInitProperties defaults (like ScaleCurveRange) match.
					const UObject* ModDefault = NewObject<UObject>(GetTransientPackage(), const_cast<UClass*>(ModClass));

					TArray<FDslForm> ModItems;
					ModItems.Add(FDslForm::MakeSymbol(TEXT("module")));
					ModItems.Add(Values::GraphName(ModClass->GetName()));

					for (TFieldIterator<FProperty> It(ModClass); It; ++It)
					{
						const FProperty* Prop = *It;
						if (!ShouldSerializeStatelessModuleProp(Prop)) continue;
						FDslForm PropForm;
						if (Props::ReadProperty(ModObj, Prop, ModDefault, PropForm, Err, &Hooks) == Props::EReadResult::Value)
						{
							ModItems.Add(Values::KeywordName(Prop->GetName()));
							ModItems.Add(MoveTemp(PropForm));
						}
					}
					FDslForm ModForm = FDslForm::MakeList(MoveTemp(ModItems));
					Comments::AttachFormComment(ModForm, Comments::ReadStackComment(StackData, Comments::KeyStatelessModule(HandleId, MIdx)));
					EmitterItems.Add(MoveTemp(ModForm));
				}
			}
		}

		// 4. Renderers (`RendererProperties`).
		if (const FArrayProperty* RendArrProp = FindFProperty<FArrayProperty>(EmitterClass, TEXT("RendererProperties")))
		{
			if (const FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(RendArrProp->Inner))
			{
				FScriptArrayHelper ArrHelper(RendArrProp, RendArrProp->ContainerPtrToValuePtr<void>(EmitterObj));
				FString Err;
				for (int32 RIdx = 0; RIdx < ArrHelper.Num(); ++RIdx)
				{
					UNiagaraRendererProperties* Renderer = Cast<UNiagaraRendererProperties>(ObjProp->GetObjectPropertyValue(ArrHelper.GetRawPtr(RIdx)));
					if (!Renderer) continue;

					TArray<FDslForm> RendItems;
					RendItems.Add(FDslForm::MakeSymbol(TEXT("renderer")));
					RendItems.Add(Values::GraphName(FString::Printf(TEXT("%s_%d"), *Renderer->GetClass()->GetName(), RIdx)));
					RendItems.Add(FDslForm::MakeSymbol(TEXT(":class")));
					RendItems.Add(FDslForm::MakeString(Renderer->GetClass()->GetName()));
					if (!Renderer->GetIsEnabled())
					{
						RendItems.Add(FDslForm::MakeSymbol(TEXT(":enabled")));
						RendItems.Add(FDslForm::MakeBool(false));
					}

					const UObject* CDO = Renderer->GetClass()->GetDefaultObject();
					Props::FDslPropertyCodecHooks RendHooks = Codec::BuildNiagaraPropertyCodecHooks(EmitterBase, Renderer->GetCurrentSourceMode());
					for (TFieldIterator<FProperty> It(Renderer->GetClass()); It; ++It)
					{
						const FProperty* Prop = *It;
						if (!ShouldSerializeStatelessRendererProp(Prop)) continue;
						FDslForm PropForm;
						if (Props::ReadProperty(Renderer, Prop, CDO, PropForm, Err, &RendHooks) == Props::EReadResult::Value)
						{
							RendItems.Add(Values::KeywordName(Prop->GetName()));
							RendItems.Add(MoveTemp(PropForm));
						}
					}
					const FString RendName = FString::Printf(TEXT("%s_%d"), *Renderer->GetClass()->GetName(), RIdx);
					FDslForm RendForm = FDslForm::MakeList(MoveTemp(RendItems));
					Comments::AttachFormComment(RendForm, Comments::ReadStackComment(StackData, Comments::KeyRenderer(HandleId.ToString(EGuidFormats::Digits) + TEXT(":") + RendName)));
					EmitterItems.Add(MoveTemp(RendForm));
				}
			}
		}

		OutForm = FDslForm::MakeList(MoveTemp(EmitterItems));
		Comments::AttachFormComment(OutForm, Comments::ReadStackComment(StackData, Comments::KeyStatelessEmitter(HandleId)));
		return true;
	}

	bool LowerStatelessEmitter(
		Bridge::FScopedNiagaraEditSession& Session,
		UNiagaraSystem& System,
		FNiagaraEmitterHandle& Handle,
		const FDslForm& EmitterForm,
		int32 SectionStart,
		FGraphDslError& OutError)
	{
		UNiagaraEmitterBase* EmitterObj = Handle.GetEmitterBase();
		if (!EmitterObj || Handle.GetEmitterMode() != ENiagaraEmitterMode::Stateless)
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal,
				FString::Printf(TEXT("Emitter '%s' is not in Stateless mode."), *Handle.GetName().ToString()));
			return false;
		}

		EmitterObj->Modify();
		UNiagaraStackEditorData* StackData = Comments::GetSystemStackEditorData(System);
		const FGuid HandleId = Handle.GetId();
		Comments::WriteStackComment(StackData, Comments::KeyStatelessEmitter(HandleId), Comments::ExtractFormComment(EmitterForm));
		const UClass* EmitterClass = EmitterObj->GetClass();
		const UObject* EmitterCDO = EmitterClass->GetDefaultObject();
		const FVersionedNiagaraEmitterBase EmitterBase(EmitterObj, FGuid());
		Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks(EmitterBase);

		const FDslForm* SettingsForm = nullptr;
		TArray<const FDslForm*> SpawnForms;
		TArray<const FDslForm*> ModuleForms;
		TArray<const FDslForm*> RendererForms;

		for (int32 Idx = SectionStart; Idx < EmitterForm.Items.Num(); ++Idx)
		{
			const FDslForm& Child = EmitterForm.Items[Idx];
			if (!IsListForm(Child))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					FString::Printf(TEXT("Unexpected item %s in stateless emitter '%s'."), *DescribeForm(Child), *Handle.GetName().ToString()),
					FString(), Child.Line);
				return false;
			}
			const FString Head = Child.Head();
			if (Head == TEXT("settings")) SettingsForm = &Child;
			else if (Head == TEXT("spawn-info")) SpawnForms.Add(&Child);
			else if (Head == TEXT("module")) ModuleForms.Add(&Child);
			else if (Head == TEXT("renderer")) RendererForms.Add(&Child);
			else if (Head == TEXT("opaque")) continue;
			else
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Unsupported section '%s' in stateless emitter '%s'. Use settings, spawn-info, module, or renderer."),
						*Head, *Handle.GetName().ToString()), FString(), Child.Line);
				return false;
			}
		}

		// 1. Settings (full EditAnywhere reflection; omitted props reset to default except EmitterTemplate).
		{
			TMap<FString, const FDslForm*> SettingMap;
			if (SettingsForm)
			{
				TArray<TPair<FString, const FDslForm*>> Pairs;
				if (!Values::ParseKeywordPairs(*SettingsForm, 1, Pairs))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed stateless (settings ...)."), FString(), SettingsForm->Line);
					return false;
				}
				for (const auto& P : Pairs) { SettingMap.Add(P.Key, P.Value); }
			}
			const UObject* EmitterDefault = NewObject<UObject>(GetTransientPackage(), const_cast<UClass*>(EmitterClass));
			TSet<FString> Applied;
			for (TFieldIterator<FProperty> It(EmitterClass); It; ++It)
			{
				FProperty* Prop = *It;
				if (!ShouldSerializeStatelessSettingProp(Prop)) continue;
				if (const FDslForm* const* Val = SettingMap.Find(Prop->GetName()))
				{
					FString Err;
					if (!Props::WriteProperty(EmitterObj, Prop, **Val, Err, &Hooks))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Stateless setting '%s': %s"), *Prop->GetName(), *Err), FString(), (*Val)->Line);
						return false;
					}
					Applied.Add(Prop->GetName());
				}
				else if (Prop->GetFName() != TEXT("EmitterTemplate"))
				{
					const UObject* DefSrc = EmitterDefault ? EmitterDefault : EmitterCDO;
					Prop->CopyCompleteValue(Prop->ContainerPtrToValuePtr<void>(EmitterObj), Prop->ContainerPtrToValuePtr<const void>(DefSrc));
				}
			}
			for (const auto& P : SettingMap)
			{
				if (!Applied.Contains(P.Key))
				{
					OutError = FGraphDslError::Make(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Unknown or non-editable stateless emitter setting '%s'."), *P.Key), FString(), P.Value->Line);
					return false;
				}
			}
		}

		// 2. SpawnInfos (`TArray<FNiagaraStatelessSpawnInfo>`).
		if (FArrayProperty* SpawnArrProp = FindFProperty<FArrayProperty>(EmitterClass, TEXT("SpawnInfos")))
		{
			if (const FStructProperty* ElemStructProp = CastField<FStructProperty>(SpawnArrProp->Inner))
			{
				const UScriptStruct* SpawnStruct = ElemStructProp->Struct;
				FScriptArrayHelper ArrHelper(SpawnArrProp, SpawnArrProp->ContainerPtrToValuePtr<void>(EmitterObj));
				ArrHelper.Resize(SpawnForms.Num());

				FStructProperty* SourceIdProp = FindFProperty<FStructProperty>(SpawnStruct, TEXT("SourceId"));
				for (int32 SIdx = 0; SIdx < SpawnForms.Num(); ++SIdx)
				{
					const FDslForm* SForm = SpawnForms[SIdx];
					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(*SForm, 2, Pairs))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed (spawn-info ...)."), FString(), SForm->Line);
						return false;
					}
					TMap<FString, const FDslForm*> KeyMap;
					for (const auto& P : Pairs) { KeyMap.Add(P.Key, P.Value); }

					void* ElemPtr = ArrHelper.GetRawPtr(SIdx);
					Props::FStructScratch DefaultSpawn(*SpawnStruct);
					SpawnStruct->CopyScriptStruct(ElemPtr, DefaultSpawn.Get());

					if (SourceIdProp && SourceIdProp->Struct == TBaseStructure<FGuid>::Get())
					{
						*SourceIdProp->ContainerPtrToValuePtr<FGuid>(ElemPtr) = FGuid::NewGuid();
					}

					TSet<FString> Applied;
					for (TFieldIterator<FProperty> It(SpawnStruct); It; ++It)
					{
						FProperty* Field = *It;
						if (!Field || !Field->HasAnyPropertyFlags(CPF_Edit)
							|| Field->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_EditConst))
						{
							continue;
						}
						if (const FDslForm* const* Val = KeyMap.Find(Field->GetName()))
						{
							FString Err;
							if (!Props::WritePropertyValue(Field, Field->ContainerPtrToValuePtr<void>(ElemPtr), **Val, Err, &Hooks, EmitterObj))
							{
								OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
									FString::Printf(TEXT("spawn-info property '%s': %s"), *Field->GetName(), *Err), FString(), (*Val)->Line);
								return false;
							}
							Applied.Add(Field->GetName());
						}
					}
					for (const auto& P : KeyMap)
					{
						if (!Applied.Contains(P.Key))
						{
							OutError = FGraphDslError::Make(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Unknown spawn-info property '%s'."), *P.Key), FString(), P.Value->Line);
							return false;
						}
					}
					Comments::WriteStackComment(StackData, Comments::KeyStatelessSpawnInfo(HandleId, SIdx), Comments::ExtractFormComment(*SForm));
				}
			}
		}

		// 3. Template-fixed Stateless Modules: enable + configure declared modules, disable omitted optional modules.
		if (FArrayProperty* ModArrProp = FindFProperty<FArrayProperty>(EmitterClass, TEXT("Modules")))
		{
			if (const FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(ModArrProp->Inner))
			{
				FScriptArrayHelper ArrHelper(ModArrProp, ModArrProp->ContainerPtrToValuePtr<void>(EmitterObj));
				TMap<FString, UObject*> ModuleByName;
				TArray<UObject*> AllModules;
				for (int32 MIdx = 0; MIdx < ArrHelper.Num(); ++MIdx)
				{
					if (UObject* ModObj = ObjProp->GetObjectPropertyValue(ArrHelper.GetRawPtr(MIdx)))
					{
						AllModules.Add(ModObj);
						const FString FullName = ModObj->GetClass()->GetName();
						ModuleByName.Add(FullName.ToLower(), ModObj);
						// Also allow friendly short name without "NiagaraStatelessModule_" prefix!
						static const FString Prefix = TEXT("NiagaraStatelessModule_");
						if (FullName.StartsWith(Prefix))
						{
							ModuleByName.Add(FullName.Mid(Prefix.Len()).ToLower(), ModObj);
						}
					}
				}

				TSet<UObject*> DeclaredModules;
				for (const FDslForm* MForm : ModuleForms)
				{
					if (MForm->Items.Num() < 2 || !IsSymbolForm(MForm->Items[1]))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
							TEXT("Expected (module `NiagaraStatelessModule_...` ...)."), FString(), MForm->Line);
						return false;
					}
					const FString ModName = MForm->Items[1].StringValue;
					UObject* const* FoundMod = ModuleByName.Find(ModName.ToLower());
					if (!FoundMod || !(*FoundMod))
					{
						OutError = FGraphDslError::Make(ErrorCodes::UnknownClass, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Unknown stateless module '%s' on emitter '%s'."), *ModName, *Handle.GetName().ToString()),
							FString(), MForm->Line);
						return false;
					}
					UObject* ModObj = *FoundMod;
					DeclaredModules.Add(ModObj);
					ModObj->Modify();

					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(*MForm, 2, Pairs))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
							FString::Printf(TEXT("Malformed keywords in stateless module '%s'."), *ModName), FString(), MForm->Line);
						return false;
					}
					bool bModEnabled = true;
					TMap<FString, const FDslForm*> KeyMap;
					for (const auto& P : Pairs)
					{
						if (P.Key == TEXT("enabled") && P.Value->Kind == EDslFormKind::Bool) { bModEnabled = P.Value->bBoolValue; }
						else { KeyMap.Add(P.Key, P.Value); }
					}
					SetModuleEnabledFlag(ModObj, bModEnabled);

					const UClass* ModClass = ModObj->GetClass();
					const UObject* ModDefault = NewObject<UObject>(GetTransientPackage(), const_cast<UClass*>(ModClass));
					TSet<FString> Applied;
					for (TFieldIterator<FProperty> It(ModClass); It; ++It)
					{
						FProperty* Prop = *It;
						if (!ShouldSerializeStatelessModuleProp(Prop)) continue;
						if (const FDslForm* const* Val = KeyMap.Find(Prop->GetName()))
						{
							FString Err;
							if (!Props::WriteProperty(ModObj, Prop, **Val, Err, &Hooks))
							{
								OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
									FString::Printf(TEXT("Stateless module '%s' property '%s': %s"), *ModName, *Prop->GetName(), *Err),
									FString(), (*Val)->Line);
								return false;
							}
							Applied.Add(Prop->GetName());
						}
						else
						{
							Prop->CopyCompleteValue(Prop->ContainerPtrToValuePtr<void>(ModObj), Prop->ContainerPtrToValuePtr<const void>(ModDefault));
						}
					}
					for (const auto& P : KeyMap)
					{
						if (!Applied.Contains(P.Key))
						{
							OutError = FGraphDslError::Make(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Unknown property '%s' on stateless module '%s'."), *P.Key, *ModName),
								FString(), P.Value->Line);
							return false;
						}
					}
					FPropertyChangedEvent Evt(nullptr, EPropertyChangeType::ValueSet);
					ModObj->PostEditChangeProperty(Evt);
					const int32 ModSlotIdx = AllModules.IndexOfByKey(ModObj);
					if (ModSlotIdx != INDEX_NONE)
					{
						Comments::WriteStackComment(StackData, Comments::KeyStatelessModule(HandleId, ModSlotIdx), Comments::ExtractFormComment(*MForm));
					}
				}

				// Disable and reset any omitted optional modules (InitializeParticle stays enabled).
				for (UObject* ModObj : AllModules)
				{
					if (!ModObj || DeclaredModules.Contains(ModObj)) continue;
					if (ModObj->GetClass()->GetName().Equals(TEXT("NiagaraStatelessModule_InitializeParticle"), ESearchCase::IgnoreCase))
					{
						continue;
					}
					ModObj->Modify();
					SetModuleEnabledFlag(ModObj, false);
					const UObject* ModDefault = NewObject<UObject>(GetTransientPackage(), ModObj->GetClass());
					for (TFieldIterator<FProperty> It(ModObj->GetClass()); It; ++It)
					{
						FProperty* Prop = *It;
						if (ShouldSerializeStatelessModuleProp(Prop))
						{
							Prop->CopyCompleteValue(Prop->ContainerPtrToValuePtr<void>(ModObj), Prop->ContainerPtrToValuePtr<const void>(ModDefault));
						}
					}
				}
			}
		}

		// 4. Renderers (`RendererProperties`).
		if (FArrayProperty* RendArrProp = FindFProperty<FArrayProperty>(EmitterClass, TEXT("RendererProperties")))
		{
			if (const FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(RendArrProp->Inner))
			{
				FScriptArrayHelper ArrHelper(RendArrProp, RendArrProp->ContainerPtrToValuePtr<void>(EmitterObj));
				TArray<UNiagaraRendererProperties*> Existing;
				for (int32 i = 0; i < ArrHelper.Num(); ++i)
				{
					Existing.Add(Cast<UNiagaraRendererProperties>(ObjProp->GetObjectPropertyValue(ArrHelper.GetRawPtr(i))));
				}

				TArray<UNiagaraRendererProperties*> NewRenderers;
				TArray<bool> UsedExisting;
				UsedExisting.Init(false, Existing.Num());

				for (const FDslForm* RForm : RendererForms)
				{
					const FDslForm* ClassVal = RForm->FindKeywordValue(TEXT(":class"));
					if (!ClassVal || (ClassVal->Kind != EDslFormKind::String && ClassVal->Kind != EDslFormKind::Symbol))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
							TEXT("Stateless renderer requires :class \"Niagara...RendererProperties\"."), FString(), RForm->Line);
						return false;
					}
					UClass* RendClass = Bridge::ResolveSubclassByName(ClassVal->StringValue, UNiagaraRendererProperties::StaticClass());
					if (!RendClass)
					{
						OutError = FGraphDslError::Make(ErrorCodes::UnknownClass, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Unknown renderer class '%s'."), *ClassVal->StringValue), FString(), ClassVal->Line);
						return false;
					}

					UNiagaraRendererProperties* Rend = nullptr;
					for (int32 e = 0; e < Existing.Num(); ++e)
					{
						if (!UsedExisting[e] && Existing[e] && Existing[e]->GetClass() == RendClass)
						{
							UsedExisting[e] = true;
							Rend = Existing[e];
							break;
						}
					}
					if (!Rend)
					{
						Rend = NewObject<UNiagaraRendererProperties>(EmitterObj, RendClass, NAME_None, RF_Transactional);
					}
					Rend->Modify();

					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(*RForm, 2, Pairs))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed stateless renderer keywords."), FString(), RForm->Line);
						return false;
					}
					bool bRendEnabled = true;
					TMap<FString, const FDslForm*> KeyMap;
					for (const auto& P : Pairs)
					{
						if (P.Key == TEXT("class") || P.Key == TEXT("inherited")) continue;
						if (P.Key == TEXT("enabled") && P.Value->Kind == EDslFormKind::Bool) { bRendEnabled = P.Value->bBoolValue; continue; }
						KeyMap.Add(P.Key, P.Value);
					}
					Rend->SetIsEnabled(bRendEnabled);

					const UObject* CDO = Rend->GetClass()->GetDefaultObject();
					Props::FDslPropertyCodecHooks RendHooks = Codec::BuildNiagaraPropertyCodecHooks(EmitterBase, Rend->GetCurrentSourceMode());
					TSet<FString> Applied;
					for (TFieldIterator<FProperty> It(Rend->GetClass()); It; ++It)
					{
						FProperty* Prop = *It;
						if (!ShouldSerializeStatelessRendererProp(Prop)) continue;
						if (const FDslForm* const* Val = KeyMap.Find(Prop->GetName()))
						{
							FString Err;
							if (!Props::WriteProperty(Rend, Prop, **Val, Err, &RendHooks))
							{
								OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
									FString::Printf(TEXT("Stateless renderer property '%s': %s"), *Prop->GetName(), *Err), FString(), (*Val)->Line);
								return false;
							}
							Applied.Add(Prop->GetName());
						}
						else
						{
							Prop->CopyCompleteValue(Prop->ContainerPtrToValuePtr<void>(Rend), Prop->ContainerPtrToValuePtr<const void>(CDO));
						}
					}
					for (const auto& P : KeyMap)
					{
						if (!Applied.Contains(P.Key))
						{
							OutError = FGraphDslError::Make(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Unknown property '%s' on stateless renderer '%s'."), *P.Key, *Rend->GetClass()->GetName()),
								FString(), P.Value->Line);
							return false;
						}
					}
					SanitizeStatelessRendererBindings(*Rend, EmitterBase);
					FPropertyChangedEvent RendEvt(nullptr, EPropertyChangeType::ValueSet);
					Rend->PostEditChangeProperty(RendEvt);
					const FString RendName = FString::Printf(TEXT("%s_%d"), *Rend->GetClass()->GetName(), NewRenderers.Num());
					Comments::WriteStackComment(StackData, Comments::KeyRenderer(HandleId.ToString(EGuidFormats::Digits) + TEXT(":") + RendName), Comments::ExtractFormComment(*RForm));
					NewRenderers.Add(Rend);
				}

				ArrHelper.Resize(NewRenderers.Num());
				for (int32 i = 0; i < NewRenderers.Num(); ++i)
				{
					ObjProp->SetObjectPropertyValue(ArrHelper.GetRawPtr(i), NewRenderers[i]);
				}
			}
		}

		FPropertyChangedEvent EmitterEvt(nullptr, EPropertyChangeType::ValueSet);
		EmitterObj->PostEditChangeProperty(EmitterEvt);
		System.ComputeRenderersDrawOrder();
		return true;
	}
}
#else
namespace UE::GraphDsl::NiagaraDsl::Stateless
{
	bool RaiseStatelessEmitter(
		const UNiagaraSystem& System,
		const FNiagaraEmitterHandle& Handle,
		FDslForm& OutForm,
		FGraphDslError& OutError)
	{
		OutError = FGraphDslError::Make(
			ErrorCodes::StatelessUnsupported,
			EGraphDslErrorKind::BadArgs,
			TEXT("Stateless / Lightweight emitters are not available in this Unreal Engine version."));
		return false;
	}

	bool LowerStatelessEmitter(
		Bridge::FScopedNiagaraEditSession& Session,
		UNiagaraSystem& System,
		FNiagaraEmitterHandle& Handle,
		const FDslForm& EmitterForm,
		int32 SectionStart,
		FGraphDslError& OutError)
	{
		OutError = FGraphDslError::Make(
			ErrorCodes::StatelessUnsupported,
			EGraphDslErrorKind::BadArgs,
			TEXT("Stateless / Lightweight emitters (:mode \"Stateless\") require Unreal Engine 5.7+."));
		return false;
	}
}
#endif
