#include "NiagaraDslSupportAssets.h"
#include "NiagaraDslCompat.h"

#include "NiagaraDslComments.h"
#include "NiagaraDslErrorCodes.h"
#include "NiagaraDslNiagaraBridge.h"
#include "NiagaraDslValueCodec.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "GraphDsl/DslNames.h"
#include "GraphDsl/DslValueForms.h"
#include "GraphDsl/GraphDslLowerKit.h"
#include "GraphDsl/GraphDslPropertyCodec.h"
#include "Materials/MaterialParameterCollection.h"
#include "Misc/PackageName.h"
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
#include "NiagaraDataChannel.h"
#include "NiagaraDataChannelAsset.h"
#include "NiagaraDataChannelVariable.h"
#endif
#include "NiagaraDataInterface.h"
#include "NiagaraEffectType.h"
#include "NiagaraParameterCollection.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

namespace UE::GraphDsl::NiagaraDsl::SupportAssets
{
	namespace
	{
		bool CreateAssetPackage(const FString& AssetName, const FString& FolderPath, UPackage*& OutPackage, FString& OutError)
		{
			OutPackage = nullptr;
			const FString CleanName = AssetName.TrimStartAndEnd();
			if (CleanName.IsEmpty())
			{
				OutError = TEXT("AssetName must not be empty.");
				return false;
			}
			FString CleanFolder = FolderPath.TrimStartAndEnd();
			if (CleanFolder.IsEmpty())
			{
				CleanFolder = TEXT("/Game");
			}
			CleanFolder.RemoveFromEnd(TEXT("/"));
			if (!CleanFolder.StartsWith(TEXT("/")))
			{
				CleanFolder = TEXT("/") + CleanFolder;
			}
			const FString PackageName = CleanFolder + TEXT("/") + CleanName;
			if (!FPackageName::IsValidLongPackageName(PackageName))
			{
				OutError = FString::Printf(TEXT("Invalid package path '%s'."), *PackageName);
				return false;
			}
			OutPackage = CreatePackage(*PackageName);
			if (!OutPackage)
			{
				OutError = FString::Printf(TEXT("Failed to create package '%s'."), *PackageName);
				return false;
			}
			OutPackage->FullyLoad();
			return true;
		}

		FString FormatNpcFullParameterName(const UNiagaraParameterCollection& Collection, const FString& RawName)
		{
			if (RawName.StartsWith(TEXT("NPC."), ESearchCase::IgnoreCase))
			{
				return RawName;
			}
			const FString Ns = Collection.GetNamespace().ToString();
			return Ns.IsEmpty()
				? FString::Printf(TEXT("NPC.%s"), *RawName)
				: FString::Printf(TEXT("NPC.%s.%s"), *Ns, *RawName);
		}

		bool ShouldSerializeEffectTypeProperty(const FProperty* Prop)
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
			if (Name == TEXT("SignificanceHandler") || Name == TEXT("PerformanceBaselineController") || Name == TEXT("ValidationRules"))
			{
				return false;
			}
			return true;
		}

		bool RaiseStoreVarValue(const FNiagaraParameterStore& Store, const FNiagaraVariable& Var, FDslForm& OutForm)
		{
			const FNiagaraTypeDefinition VarType = Var.GetType();
			if (VarType.IsDataInterface())
			{
				if (UNiagaraDataInterface* DI = Store.GetDataInterface(Var))
				{
					return Codec::RaiseDataInterfaceValue(*DI, OutForm);
				}
				return false;
			}
			if (VarType.IsUObject())
			{
				UObject* Obj = Store.GetUObject(Var);
				OutForm = FDslForm::MakeList({
					FDslForm::MakeSymbol(TEXT("object")),
					Obj ? FDslForm::MakeString(Obj->GetPathName()) : FDslForm::MakeSymbol(TEXT("null"))
				});
				return true;
			}
			if (const uint8* DataPtr = Store.GetParameterData(Var))
			{
				const int32 Size = VarType.GetSize();
				if (Size > 0)
				{
					return Codec::RaiseBytesValue(VarType, DataPtr, Size, OutForm);
				}
			}
			return false;
		}

		bool LowerStoreVarValue(
			FNiagaraParameterStore& Store,
			const FNiagaraVariable& Var,
			const FDslForm& DefaultForm,
			FString& OutError)
		{
			const FNiagaraTypeDefinition VarType = Var.GetType();
			if (VarType.IsDataInterface())
			{
				if (UNiagaraDataInterface* DI = Store.GetDataInterface(Var))
				{
					if (!Codec::LowerDataInterfaceForm(*DI, DefaultForm, /*bResetOmittedToCDO=*/true, OutError))
					{
						return false;
					}
					Store.OnInterfaceChange();
				}
				return true;
			}
			if (VarType.IsUObject())
			{
				UObject* LoadedObj = nullptr;
				if (!Codec::ParseObjectForm(DefaultForm, VarType.GetClass(), LoadedObj, OutError))
				{
					return false;
				}
				Store.SetUObject(LoadedObj, Var);
				return true;
			}
			TArray<uint8> Bytes;
			if (!Codec::LowerBytesValue(VarType, DefaultForm, Bytes, OutError))
			{
				return false;
			}
			if (Bytes.Num() > 0)
			{
				Store.SetParameterData(Bytes.GetData(), Var);
			}
			return true;
		}

#if WITH_NIAGARA_DATA_CHANNEL_ASSET
		UClass* ResolveDataChannelClass(const FString& ClassSpec)
		{
			const FString Clean = ClassSpec.TrimStartAndEnd();
			const FString Target = Clean.IsEmpty() ? TEXT("NiagaraDataChannel_Global") : Clean;
			if (UClass* Direct = Bridge::ResolveSubclassByName(Target, UNiagaraDataChannel::StaticClass()))
			{
				if (!Direct->HasAnyClassFlags(CLASS_Abstract))
				{
					return Direct;
				}
			}
			if (!Target.StartsWith(TEXT("NiagaraDataChannel_"), ESearchCase::IgnoreCase))
			{
				if (UClass* Prefixed = Bridge::ResolveSubclassByName(TEXT("NiagaraDataChannel_") + Target, UNiagaraDataChannel::StaticClass()))
				{
					if (!Prefixed->HasAnyClassFlags(CLASS_Abstract))
					{
						return Prefixed;
					}
				}
			}
			return nullptr;
		}

		bool ShouldSerializeDataChannelProperty(const FProperty* Prop)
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
			if (Name == TEXT("ChannelVariables") || Name == TEXT("VersionGuid") || Name == TEXT("Variables_DEPRECATED"))
			{
				return false;
			}
			return true;
		}
#endif
	}

	UNiagaraEffectType* CreateEffectTypeAsset(
		const FString& AssetName,
		const FString& FolderPath,
		FString& OutError)
	{
		UPackage* Package = nullptr;
		if (!CreateAssetPackage(AssetName, FolderPath, Package, OutError))
		{
			return nullptr;
		}
		const FString CleanName = AssetName.TrimStartAndEnd();
		if (UNiagaraEffectType* Existing = FindObject<UNiagaraEffectType>(Package, *CleanName))
		{
			return Existing;
		}
		UNiagaraEffectType* NewAsset = NewObject<UNiagaraEffectType>(Package, FName(*CleanName), RF_Public | RF_Standalone | RF_Transactional);
		if (!NewAsset)
		{
			OutError = FString::Printf(TEXT("Failed to allocate UNiagaraEffectType '%s'."), *CleanName);
			return nullptr;
		}
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 5)
		Package->SetAssetAccessSpecifier(EAssetAccessSpecifier::Public);
#endif
		FAssetRegistryModule::AssetCreated(NewAsset);
		Package->MarkPackageDirty();
		return NewAsset;
	}

	UNiagaraParameterCollection* CreateParameterCollectionAsset(
		const FString& AssetName,
		const FString& FolderPath,
		const FString& Namespace,
		FString& OutError)
	{
		UPackage* Package = nullptr;
		if (!CreateAssetPackage(AssetName, FolderPath, Package, OutError))
		{
			return nullptr;
		}
		const FString CleanName = AssetName.TrimStartAndEnd();
		if (UNiagaraParameterCollection* Existing = FindObject<UNiagaraParameterCollection>(Package, *CleanName))
		{
			return Existing;
		}
		UNiagaraParameterCollection* NewAsset = NewObject<UNiagaraParameterCollection>(Package, FName(*CleanName), RF_Public | RF_Standalone | RF_Transactional);
		if (!NewAsset)
		{
			OutError = FString::Printf(TEXT("Failed to allocate UNiagaraParameterCollection '%s'."), *CleanName);
			return nullptr;
		}

		const FString CleanNS = Namespace.TrimStartAndEnd().IsEmpty() ? CleanName : Namespace.TrimStartAndEnd();
		if (FNameProperty* NsProp = FindFProperty<FNameProperty>(UNiagaraParameterCollection::StaticClass(), TEXT("Namespace")))
		{
			NsProp->SetPropertyValue_InContainer(NewAsset, FName(*CleanNS));
			FPropertyChangedEvent Evt(NsProp, EPropertyChangeType::ValueSet);
			NewAsset->PostEditChangeProperty(Evt);
		}

#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 5)
		Package->SetAssetAccessSpecifier(EAssetAccessSpecifier::Public);
#endif
		FAssetRegistryModule::AssetCreated(NewAsset);
		Package->MarkPackageDirty();
		return NewAsset;
	}

	UNiagaraParameterCollectionInstance* CreateParameterCollectionInstanceAsset(
		const FString& AssetName,
		const FString& FolderPath,
		const FString& CollectionPath,
		FString& OutError)
	{
		UNiagaraParameterCollection* ParentCollection = nullptr;
		const FString CleanColPath = CollectionPath.TrimStartAndEnd();
		if (!CleanColPath.IsEmpty() && !CleanColPath.Equals(TEXT("None"), ESearchCase::IgnoreCase))
		{
			ParentCollection = LoadObject<UNiagaraParameterCollection>(nullptr, *CleanColPath);
			if (!ParentCollection)
			{
				OutError = FString::Printf(TEXT("Could not load parent UNiagaraParameterCollection '%s'."), *CleanColPath);
				return nullptr;
			}
		}

		UPackage* Package = nullptr;
		if (!CreateAssetPackage(AssetName, FolderPath, Package, OutError))
		{
			return nullptr;
		}
		const FString CleanName = AssetName.TrimStartAndEnd();
		if (UNiagaraParameterCollectionInstance* Existing = FindObject<UNiagaraParameterCollectionInstance>(Package, *CleanName))
		{
			if (ParentCollection && Existing->GetParent() != ParentCollection)
			{
				Existing->SetParent(ParentCollection);
				Existing->SyncWithCollection();
			}
			return Existing;
		}
		UNiagaraParameterCollectionInstance* NewAsset = NewObject<UNiagaraParameterCollectionInstance>(
			Package, FName(*CleanName), RF_Public | RF_Standalone | RF_Transactional);
		if (!NewAsset)
		{
			OutError = FString::Printf(TEXT("Failed to allocate UNiagaraParameterCollectionInstance '%s'."), *CleanName);
			return nullptr;
		}
		if (ParentCollection)
		{
			NewAsset->SetParent(ParentCollection);
			NewAsset->SyncWithCollection();
		}

#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 5)
		Package->SetAssetAccessSpecifier(EAssetAccessSpecifier::Public);
#endif
		FAssetRegistryModule::AssetCreated(NewAsset);
		Package->MarkPackageDirty();
		return NewAsset;
	}

#if WITH_NIAGARA_DATA_CHANNEL_ASSET
	UNiagaraDataChannelAsset* CreateDataChannelAsset(
		const FString& AssetName,
		const FString& FolderPath,
		const FString& ChannelClass,
		FString& OutError)
	{
		UClass* ResolvedClass = ResolveDataChannelClass(ChannelClass);
		if (!ResolvedClass)
		{
			OutError = FString::Printf(TEXT("Unknown or abstract UNiagaraDataChannel class '%s' (expected e.g. \"NiagaraDataChannel_Global\", \"NiagaraDataChannel_Islands\", or \"NiagaraDataChannel_GameplayBurst\")."),
				*ChannelClass);
			return nullptr;
		}

		UPackage* Package = nullptr;
		if (!CreateAssetPackage(AssetName, FolderPath, Package, OutError))
		{
			return nullptr;
		}
		const FString CleanName = AssetName.TrimStartAndEnd();
		if (UNiagaraDataChannelAsset* Existing = FindObject<UNiagaraDataChannelAsset>(Package, *CleanName))
		{
			return Existing;
		}
		UNiagaraDataChannelAsset* NewAsset = NewObject<UNiagaraDataChannelAsset>(
			Package, FName(*CleanName), RF_Public | RF_Standalone | RF_Transactional);
		if (!NewAsset)
		{
			OutError = FString::Printf(TEXT("Failed to allocate UNiagaraDataChannelAsset '%s'."), *CleanName);
			return nullptr;
		}

		if (FObjectPropertyBase* DcProp = FindFProperty<FObjectPropertyBase>(UNiagaraDataChannelAsset::StaticClass(), TEXT("DataChannel")))
		{
			UNiagaraDataChannel* NewChan = NewObject<UNiagaraDataChannel>(NewAsset, ResolvedClass, NAME_None, RF_Transactional);
			DcProp->SetObjectPropertyValue_InContainer(NewAsset, NewChan);
			FPropertyChangedEvent Evt(DcProp, EPropertyChangeType::ValueSet);
			NewAsset->PostEditChangeProperty(Evt);
		}

#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 5)
		Package->SetAssetAccessSpecifier(EAssetAccessSpecifier::Public);
#endif
		FAssetRegistryModule::AssetCreated(NewAsset);
		Package->MarkPackageDirty();
		return NewAsset;
	}
#endif

	bool RaiseEffectType(
		UNiagaraEffectType& EffectType,
		const FString& Scope,
		TArray<FDslForm>& OutForms,
		FGraphDslError& OutError)
	{
		if (!Scope.IsEmpty() && !Scope.Equals(TEXT("effect-type"), ESearchCase::IgnoreCase))
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
				FString::Printf(TEXT("Invalid scope '%s' for UNiagaraEffectType '%s'. Use \"\"."), *Scope, *EffectType.GetName()));
			return false;
		}

		TArray<FDslForm> Items;
		Items.Add(FDslForm::MakeSymbol(TEXT("effect-type")));
		Items.Add(Values::GraphName(EffectType.GetName()));

		if (const FObjectPropertyBase* SigProp = FindFProperty<FObjectPropertyBase>(UNiagaraEffectType::StaticClass(), TEXT("SignificanceHandler")))
		{
			if (const UObject* Handler = SigProp->GetObjectPropertyValue_InContainer(&EffectType))
			{
				Items.Add(FDslForm::MakeSymbol(TEXT(":significance-handler")));
				Items.Add(FDslForm::MakeString(Handler->GetClass()->GetName()));
			}
		}

		const UObject* CDO = EffectType.GetClass()->GetDefaultObject();
		Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks();
		FString Err;
		for (TFieldIterator<FProperty> It(EffectType.GetClass()); It; ++It)
		{
			const FProperty* Prop = *It;
			if (!ShouldSerializeEffectTypeProperty(Prop))
			{
				continue;
			}
			FDslForm PropForm;
			if (Props::ReadProperty(&EffectType, Prop, CDO, PropForm, Err, &Hooks) == Props::EReadResult::Value)
			{
				Items.Add(Values::KeywordName(Prop->GetName()));
				Items.Add(MoveTemp(PropForm));
			}
		}

		FDslForm RootForm = FDslForm::MakeList(MoveTemp(Items));
		Comments::AttachFormComment(RootForm, Comments::ReadObjectMetaComment(&EffectType));
		OutForms.Reset();
		OutForms.Add(MoveTemp(RootForm));
		return true;
	}

	bool LowerEffectType(
		UNiagaraEffectType& EffectType,
		const TArray<FDslForm>& Forms,
		FGraphDslError& OutError)
	{
		static const TArray<FString> Heads = { TEXT("effect-type") };
		TArray<Forms::FDslDocument> Docs;
		if (!Forms::PartitionDocuments(Forms, Heads, Docs, OutError))
		{
			return false;
		}
		if (Docs.Num() != 1 || !Docs[0].Form)
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
				TEXT("A UNiagaraEffectType document must contain exactly one top-level (effect-type `Name` ...) container."));
			return false;
		}

		const FDslForm& Form = *Docs[0].Form;
		TArray<TPair<FString, const FDslForm*>> Pairs;
		if (!Values::ParseKeywordPairs(Form, 2, Pairs))
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
				TEXT("Malformed keyword pairs in (effect-type ...)."), FString(), Form.Line);
			return false;
		}

		EffectType.Modify();
		Comments::WriteObjectMetaComment(&EffectType, Comments::ExtractFormComment(Form));

		TMap<FString, const FDslForm*> PropMap;
		FString SigClassStr;
		int32 SigLine = Form.Line;
		for (const auto& P : Pairs)
		{
			if (P.Key.Equals(TEXT("significance-handler"), ESearchCase::CaseSensitive))
			{
				SigClassStr = P.Value->StringValue;
				SigLine = P.Value->Line;
			}
			else
			{
				PropMap.Add(P.Key, P.Value);
			}
		}

		if (FObjectPropertyBase* SigProp = FindFProperty<FObjectPropertyBase>(UNiagaraEffectType::StaticClass(), TEXT("SignificanceHandler")))
		{
			if (SigClassStr.IsEmpty())
			{
				SigProp->SetObjectPropertyValue_InContainer(&EffectType, nullptr);
			}
			else
			{
				UClass* HandlerClass = Bridge::ResolveSubclassByName(SigClassStr, UNiagaraSignificanceHandler::StaticClass());
				if (!HandlerClass || HandlerClass->HasAnyClassFlags(CLASS_Abstract))
				{
					OutError = FGraphDslError::Make(ErrorCodes::UnknownClass, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Unknown UNiagaraSignificanceHandler class '%s'."), *SigClassStr), FString(), SigLine);
					return false;
				}
				UObject* Existing = SigProp->GetObjectPropertyValue_InContainer(&EffectType);
				if (!Existing || Existing->GetClass() != HandlerClass)
				{
					UObject* NewHandler = NewObject<UObject>(&EffectType, HandlerClass, NAME_None, RF_Transactional);
					SigProp->SetObjectPropertyValue_InContainer(&EffectType, NewHandler);
				}
			}
		}

		const UObject* CDO = EffectType.GetClass()->GetDefaultObject();
		Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks();
		TSet<FString> Applied;
		for (TFieldIterator<FProperty> It(EffectType.GetClass()); It; ++It)
		{
			FProperty* Prop = *It;
			if (!ShouldSerializeEffectTypeProperty(Prop))
			{
				continue;
			}
			if (const FDslForm* const* Val = PropMap.Find(Prop->GetName()))
			{
				FString Err;
				if (!Props::WriteProperty(&EffectType, Prop, **Val, Err, &Hooks))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("EffectType property '%s': %s"), *Prop->GetName(), *Err), FString(), (*Val)->Line);
					return false;
				}
				Applied.Add(Prop->GetName());
			}
			else
			{
				Prop->CopyCompleteValue(Prop->ContainerPtrToValuePtr<void>(&EffectType), Prop->ContainerPtrToValuePtr<const void>(CDO));
			}
		}

		for (const auto& KV : PropMap)
		{
			if (!Applied.Contains(KV.Key))
			{
				OutError = FGraphDslError::Make(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Unknown or non-editable property '%s' on UNiagaraEffectType."), *KV.Key),
					FString(), KV.Value->Line);
				return false;
			}
		}

		FProperty* NotifyProp = FindFProperty<FProperty>(UNiagaraEffectType::StaticClass(), TEXT("SystemScalabilitySettings"));
		FPropertyChangedEvent Evt(NotifyProp, EPropertyChangeType::ValueSet);
		EffectType.PostEditChangeProperty(Evt);
		return true;
	}

	bool RaiseParameterCollection(
		UNiagaraParameterCollection& Collection,
		const FString& Scope,
		TArray<FDslForm>& OutForms,
		FGraphDslError& OutError)
	{
		if (!Scope.IsEmpty() && !Scope.Equals(TEXT("param-collection"), ESearchCase::IgnoreCase))
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
				FString::Printf(TEXT("Invalid scope '%s' for UNiagaraParameterCollection '%s'. Use \"\"."), *Scope, *Collection.GetName()));
			return false;
		}

		TArray<FDslForm> Items;
		Items.Add(FDslForm::MakeSymbol(TEXT("param-collection")));
		Items.Add(Values::GraphName(Collection.GetName()));

		if (!Collection.GetNamespace().IsNone())
		{
			Items.Add(FDslForm::MakeSymbol(TEXT(":namespace")));
			Items.Add(Values::GraphName(Collection.GetNamespace().ToString()));
		}

		if (const FObjectPropertyBase* MpcProp = FindFProperty<FObjectPropertyBase>(UNiagaraParameterCollection::StaticClass(), TEXT("SourceMaterialCollection")))
		{
			if (const UObject* Mpc = MpcProp->GetObjectPropertyValue_InContainer(&Collection))
			{
				Items.Add(FDslForm::MakeSymbol(TEXT(":material-collection")));
				Items.Add(FDslForm::MakeString(Mpc->GetPathName()));
			}
		}

		const UNiagaraParameterCollectionInstance* DefInst = Collection.GetDefaultInstance();
		const FNiagaraParameterStore* Store = DefInst ? &DefInst->GetParameterStore() : nullptr;

		TArray<FNiagaraVariable> SortedVars = Collection.GetParameters();
		SortedVars.Sort([](const FNiagaraVariable& A, const FNiagaraVariable& B)
		{
			return A.GetName().LexicalLess(B.GetName());
		});

		for (const FNiagaraVariable& Var : SortedVars)
		{
			TArray<FDslForm> VarItems;
			VarItems.Add(FDslForm::MakeSymbol(TEXT("var")));
			VarItems.Add(Values::GraphName(Var.GetName().ToString()));
			VarItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
			VarItems.Add(FDslForm::MakeString(Codec::NiagaraTypeDefToTypeName(Var.GetType())));

			FDslForm DefForm;
			if (Store && RaiseStoreVarValue(*Store, Var, DefForm))
			{
				VarItems.Add(FDslForm::MakeSymbol(TEXT(":default")));
				VarItems.Add(MoveTemp(DefForm));
			}
			Items.Add(FDslForm::MakeList(MoveTemp(VarItems)));
		}

		FDslForm RootForm = FDslForm::MakeList(MoveTemp(Items));
		Comments::AttachFormComment(RootForm, Comments::ReadObjectMetaComment(&Collection));
		OutForms.Reset();
		OutForms.Add(MoveTemp(RootForm));
		return true;
	}

	bool LowerParameterCollection(
		UNiagaraParameterCollection& Collection,
		const TArray<FDslForm>& Forms,
		FGraphDslError& OutError)
	{
		static const TArray<FString> Heads = { TEXT("param-collection") };
		TArray<Forms::FDslDocument> Docs;
		if (!Forms::PartitionDocuments(Forms, Heads, Docs, OutError))
		{
			return false;
		}
		if (Docs.Num() != 1 || !Docs[0].Form)
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
				TEXT("A UNiagaraParameterCollection document must contain exactly one top-level (param-collection `Name` ...) container."));
			return false;
		}

		const FDslForm& Form = *Docs[0].Form;
		FString DesiredNamespace;
		FString MpcPath;
		int32 MpcLine = Form.Line;

		int32 Cursor = 2;
		while (Cursor < Form.Items.Num() && Form.Items[Cursor].IsKeyword())
		{
			if (Cursor + 1 >= Form.Items.Num())
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					TEXT("Trailing keyword without value in (param-collection ...)."), FString(), Form.Items[Cursor].Line);
				return false;
			}
			const FString Key = Form.Items[Cursor].KeywordBody();
			const FDslForm& Val = Form.Items[Cursor + 1];
			Cursor += 2;
			if (Key.Equals(TEXT("namespace"), ESearchCase::CaseSensitive))
			{
				DesiredNamespace = Val.StringValue;
			}
			else if (Key.Equals(TEXT("material-collection"), ESearchCase::CaseSensitive))
			{
				MpcPath = Val.StringValue;
				MpcLine = Val.Line;
			}
			else
			{
				OutError = FGraphDslError::Make(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Unknown keyword ':%s' on (param-collection ...)."), *Key), FString(), Val.Line);
				return false;
			}
		}

		struct FVarSpec
		{
			FString RawName;
			FNiagaraTypeDefinition TypeDef;
			const FDslForm* DefaultForm = nullptr;
			int32 Line = 0;
		};
		TArray<FVarSpec> VarSpecs;
		for (int32 i = Cursor; i < Form.Items.Num(); ++i)
		{
			const FDslForm& Entry = Form.Items[i];
			if (!IsListForm(Entry) || !Entry.Head().Equals(TEXT("var"), ESearchCase::CaseSensitive) || Entry.Items.Num() < 2 || !IsSymbolForm(Entry.Items[1]))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					TEXT("Expected (var `Name` :type \"Type\" [:default Val]) inside (param-collection ...)."), FString(), Entry.Line);
				return false;
			}
			TArray<TPair<FString, const FDslForm*>> Pairs;
			if (!Values::ParseKeywordPairs(Entry, 2, Pairs))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					TEXT("Malformed keyword pairs in (var ...)."), FString(), Entry.Line);
				return false;
			}
			FString TypeStr;
			const FDslForm* DefForm = nullptr;
			for (const auto& P : Pairs)
			{
				if (P.Key == TEXT("type")) TypeStr = P.Value->StringValue;
				else if (P.Key == TEXT("default")) DefForm = P.Value;
				else
				{
					OutError = FGraphDslError::Make(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Unknown keyword ':%s' in (var ...)."), *P.Key), FString(), P.Value->Line);
					return false;
				}
			}
			FNiagaraTypeDefinition TypeDef;
			FString TypeErr;
			if (!Codec::TypeNameToNiagaraTypeDef(TypeStr, TypeDef, TypeErr))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), Entry.Line);
				return false;
			}
			VarSpecs.Add({ Entry.Items[1].StringValue, TypeDef, DefForm, Entry.Line });
		}

		UMaterialParameterCollection* LoadedMpc = nullptr;
		if (!MpcPath.IsEmpty() && !MpcPath.Equals(TEXT("None"), ESearchCase::IgnoreCase))
		{
			LoadedMpc = LoadObject<UMaterialParameterCollection>(nullptr, *MpcPath);
			if (!LoadedMpc)
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Could not load UMaterialParameterCollection '%s'."), *MpcPath), FString(), MpcLine);
				return false;
			}
		}

		Collection.Modify();
		if (UNiagaraParameterCollectionInstance* DefInst = Collection.GetDefaultInstance())
		{
			DefInst->Modify();
		}
		Comments::WriteObjectMetaComment(&Collection, Comments::ExtractFormComment(Form));

		if (!DesiredNamespace.IsEmpty())
		{
			if (FNameProperty* NsProp = FindFProperty<FNameProperty>(UNiagaraParameterCollection::StaticClass(), TEXT("Namespace")))
			{
				NsProp->SetPropertyValue_InContainer(&Collection, FName(*DesiredNamespace));
				FPropertyChangedEvent NsEvt(NsProp, EPropertyChangeType::ValueSet);
				Collection.PostEditChangeProperty(NsEvt);
			}
		}

		if (FObjectPropertyBase* MpcProp = FindFProperty<FObjectPropertyBase>(UNiagaraParameterCollection::StaticClass(), TEXT("SourceMaterialCollection")))
		{
			const UObject* CurrentMpc = MpcProp->GetObjectPropertyValue_InContainer(&Collection);
			if (CurrentMpc != LoadedMpc)
			{
				MpcProp->SetObjectPropertyValue_InContainer(&Collection, LoadedMpc);
				FPropertyChangedEvent MpcEvt(MpcProp, EPropertyChangeType::ValueSet);
				Collection.PostEditChangeProperty(MpcEvt);
			}
		}

		if (!LoadedMpc)
		{
			const TArray<FNiagaraVariable> ExistingVars = Collection.GetParameters();
			for (const FNiagaraVariable& OldVar : ExistingVars)
			{
				Collection.RemoveParameter(OldVar);
			}

			UNiagaraParameterCollectionInstance* DefInst = Collection.GetDefaultInstance();
			for (const FVarSpec& Spec : VarSpecs)
			{
				const FString FullVarName = FormatNpcFullParameterName(Collection, Spec.RawName);
				const FNiagaraVariable Var(Spec.TypeDef, FName(*FullVarName));
				Collection.AddParameter(Var);

				if (DefInst && Spec.DefaultForm)
				{
					FString ValErr;
					if (!LowerStoreVarValue(DefInst->GetParameterStore(), Var, *Spec.DefaultForm, ValErr))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, ValErr, FString(), Spec.DefaultForm->Line);
						return false;
					}
				}
			}
			if (DefInst)
			{
				DefInst->GetParameterStore().PostGenericEditChange();
			}
		}

		return true;
	}

	bool RaiseParameterCollectionInstance(
		UNiagaraParameterCollectionInstance& Instance,
		const FString& Scope,
		TArray<FDslForm>& OutForms,
		FGraphDslError& OutError)
	{
		if (!Scope.IsEmpty() && !Scope.Equals(TEXT("param-collection-instance"), ESearchCase::IgnoreCase))
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
				FString::Printf(TEXT("Invalid scope '%s' for UNiagaraParameterCollectionInstance '%s'. Use \"\"."), *Scope, *Instance.GetName()));
			return false;
		}

		TArray<FDslForm> Items;
		Items.Add(FDslForm::MakeSymbol(TEXT("param-collection-instance")));
		Items.Add(Values::GraphName(Instance.GetName()));

		UNiagaraParameterCollection* Parent = Instance.GetParent();
		if (Parent)
		{
			Items.Add(FDslForm::MakeSymbol(TEXT(":collection")));
			Items.Add(FDslForm::MakeString(Parent->GetPathName()));

			TArray<FNiagaraVariable> OverriddenVars;
			for (const FNiagaraVariable& Var : Parent->GetParameters())
			{
				if (Instance.OverridesParameter(Var))
				{
					OverriddenVars.Add(Var);
				}
			}
			OverriddenVars.Sort([](const FNiagaraVariable& A, const FNiagaraVariable& B)
			{
				return A.GetName().LexicalLess(B.GetName());
			});

			const FNiagaraParameterStore& Store = Instance.GetParameterStore();
			for (const FNiagaraVariable& Var : OverriddenVars)
			{
				TArray<FDslForm> VarItems;
				VarItems.Add(FDslForm::MakeSymbol(TEXT("var")));
				VarItems.Add(Values::GraphName(Var.GetName().ToString()));
				VarItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
				VarItems.Add(FDslForm::MakeString(Codec::NiagaraTypeDefToTypeName(Var.GetType())));

				FDslForm ValForm;
				if (RaiseStoreVarValue(Store, Var, ValForm))
				{
					VarItems.Add(FDslForm::MakeSymbol(TEXT(":default")));
					VarItems.Add(MoveTemp(ValForm));
				}
				Items.Add(FDslForm::MakeList(MoveTemp(VarItems)));
			}
		}

		FDslForm RootForm = FDslForm::MakeList(MoveTemp(Items));
		Comments::AttachFormComment(RootForm, Comments::ReadObjectMetaComment(&Instance));
		OutForms.Reset();
		OutForms.Add(MoveTemp(RootForm));
		return true;
	}

	bool LowerParameterCollectionInstance(
		UNiagaraParameterCollectionInstance& Instance,
		const TArray<FDslForm>& Forms,
		FGraphDslError& OutError)
	{
		static const TArray<FString> Heads = { TEXT("param-collection-instance") };
		TArray<Forms::FDslDocument> Docs;
		if (!Forms::PartitionDocuments(Forms, Heads, Docs, OutError))
		{
			return false;
		}
		if (Docs.Num() != 1 || !Docs[0].Form)
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
				TEXT("A UNiagaraParameterCollectionInstance document must contain exactly one top-level (param-collection-instance `Name` ...) container."));
			return false;
		}

		const FDslForm& Form = *Docs[0].Form;
		FString CollectionPath;
		int32 CollectionLine = Form.Line;

		int32 Cursor = 2;
		while (Cursor < Form.Items.Num() && Form.Items[Cursor].IsKeyword())
		{
			if (Cursor + 1 >= Form.Items.Num())
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					TEXT("Trailing keyword without value in (param-collection-instance ...)."), FString(), Form.Items[Cursor].Line);
				return false;
			}
			const FString Key = Form.Items[Cursor].KeywordBody();
			const FDslForm& Val = Form.Items[Cursor + 1];
			Cursor += 2;
			if (Key.Equals(TEXT("collection"), ESearchCase::CaseSensitive))
			{
				CollectionPath = Val.StringValue;
				CollectionLine = Val.Line;
			}
			else
			{
				OutError = FGraphDslError::Make(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Unknown keyword ':%s' on (param-collection-instance ...)."), *Key), FString(), Val.Line);
				return false;
			}
		}

		struct FOverrideSpec
		{
			FString RawName;
			FNiagaraTypeDefinition TypeDef;
			const FDslForm* ValueForm = nullptr;
			int32 Line = 0;
		};
		TArray<FOverrideSpec> OverrideSpecs;
		for (int32 i = Cursor; i < Form.Items.Num(); ++i)
		{
			const FDslForm& Entry = Form.Items[i];
			if (!IsListForm(Entry) || !Entry.Head().Equals(TEXT("var"), ESearchCase::CaseSensitive) || Entry.Items.Num() < 2 || !IsSymbolForm(Entry.Items[1]))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					TEXT("Expected (var `Name` :type \"Type\" :default Val) inside (param-collection-instance ...)."), FString(), Entry.Line);
				return false;
			}
			TArray<TPair<FString, const FDslForm*>> Pairs;
			if (!Values::ParseKeywordPairs(Entry, 2, Pairs))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					TEXT("Malformed keyword pairs in (var ...)."), FString(), Entry.Line);
				return false;
			}
			FString TypeStr;
			const FDslForm* ValForm = nullptr;
			for (const auto& P : Pairs)
			{
				if (P.Key == TEXT("type")) TypeStr = P.Value->StringValue;
				else if (P.Key == TEXT("default") || P.Key == TEXT("value")) ValForm = P.Value;
				else
				{
					OutError = FGraphDslError::Make(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Unknown keyword ':%s' in (var ...)."), *P.Key), FString(), P.Value->Line);
					return false;
				}
			}
			FNiagaraTypeDefinition TypeDef;
			if (!TypeStr.IsEmpty())
			{
				FString TypeErr;
				if (!Codec::TypeNameToNiagaraTypeDef(TypeStr, TypeDef, TypeErr))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), Entry.Line);
					return false;
				}
			}
			OverrideSpecs.Add({ Entry.Items[1].StringValue, TypeDef, ValForm, Entry.Line });
		}

		UNiagaraParameterCollection* ParentCollection = nullptr;
		if (!CollectionPath.IsEmpty() && !CollectionPath.Equals(TEXT("None"), ESearchCase::IgnoreCase))
		{
			ParentCollection = LoadObject<UNiagaraParameterCollection>(nullptr, *CollectionPath);
			if (!ParentCollection)
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Could not load UNiagaraParameterCollection '%s'."), *CollectionPath), FString(), CollectionLine);
				return false;
			}
		}

		if (!ParentCollection && OverrideSpecs.Num() > 0)
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
				TEXT("(param-collection-instance ...) requires :collection \"/Path/To/NPC.NPC\" before overriding parameters."), FString(), Form.Line);
			return false;
		}

		Instance.Modify();
		Comments::WriteObjectMetaComment(&Instance, Comments::ExtractFormComment(Form));

		if (Instance.GetParent() != ParentCollection)
		{
			Instance.SetParent(ParentCollection);
		}

		if (ParentCollection)
		{
			const TArray<FNiagaraVariable>& ParentParams = ParentCollection->GetParameters();
			for (const FNiagaraVariable& PVar : ParentParams)
			{
				if (Instance.OverridesParameter(PVar))
				{
					Instance.SetOverridesParameter(PVar, false);
				}
			}
			Instance.SyncWithCollection();

			for (const FOverrideSpec& Spec : OverrideSpecs)
			{
				const FString FullVarName = FormatNpcFullParameterName(*ParentCollection, Spec.RawName);

				const FNiagaraVariable* MatchedParentVar = nullptr;
				for (const FNiagaraVariable& PVar : ParentParams)
				{
					if (PVar.GetName() == FName(*FullVarName))
					{
						MatchedParentVar = &PVar;
						break;
					}
				}
				if (!MatchedParentVar)
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Parameter '%s' does not exist in parent collection '%s'."), *FullVarName, *ParentCollection->GetPathName()),
						FString(), Spec.Line);
					return false;
				}
				if (Spec.TypeDef.IsValid() && Spec.TypeDef != MatchedParentVar->GetType())
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Type mismatch for '%s': parent collection defines '%s', DSL declared '%s'."),
							*FullVarName, *Codec::NiagaraTypeDefToTypeName(MatchedParentVar->GetType()), *Codec::NiagaraTypeDefToTypeName(Spec.TypeDef)),
						FString(), Spec.Line);
					return false;
				}

				Instance.SetOverridesParameter(*MatchedParentVar, true);
				if (Spec.ValueForm)
				{
					FString ValErr;
					if (!LowerStoreVarValue(Instance.GetParameterStore(), *MatchedParentVar, *Spec.ValueForm, ValErr))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, ValErr, FString(), Spec.ValueForm->Line);
						return false;
					}
				}
			}

			Instance.GetParameterStore().PostGenericEditChange();
		}

		FProperty* NotifyProp = FindFProperty<FProperty>(UNiagaraParameterCollectionInstance::StaticClass(), TEXT("Collection"));
		FPropertyChangedEvent Evt(NotifyProp, EPropertyChangeType::ValueSet);
		static_cast<UObject&>(Instance).PostEditChangeProperty(Evt);
		return true;
	}

#if WITH_NIAGARA_DATA_CHANNEL_ASSET
	bool RaiseDataChannel(
		UNiagaraDataChannelAsset& Asset,
		const FString& Scope,
		TArray<FDslForm>& OutForms,
		FGraphDslError& OutError)
	{
		if (!Scope.IsEmpty() && !Scope.Equals(TEXT("data-channel"), ESearchCase::IgnoreCase))
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidScope, EGraphDslErrorKind::BadArgs,
				FString::Printf(TEXT("Invalid scope '%s' for UNiagaraDataChannelAsset '%s'. Use \"\"."), *Scope, *Asset.GetName()));
			return false;
		}

		TArray<FDslForm> Items;
		Items.Add(FDslForm::MakeSymbol(TEXT("data-channel")));
		Items.Add(Values::GraphName(Asset.GetName()));

		if (UNiagaraDataChannel* Channel = Asset.Get())
		{
			Items.Add(FDslForm::MakeSymbol(TEXT(":class")));
			Items.Add(FDslForm::MakeString(Channel->GetClass()->GetName()));

			const UObject* CDO = Channel->GetClass()->GetDefaultObject();
			Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks();
			FString Err;
			for (TFieldIterator<FProperty> It(Channel->GetClass()); It; ++It)
			{
				const FProperty* Prop = *It;
				if (!ShouldSerializeDataChannelProperty(Prop))
				{
					continue;
				}
				FDslForm PropForm;
				if (Props::ReadProperty(Channel, Prop, CDO, PropForm, Err, &Hooks) == Props::EReadResult::Value)
				{
					Items.Add(Values::KeywordName(Prop->GetName()));
					Items.Add(MoveTemp(PropForm));
				}
			}

			for (const FNiagaraDataChannelVariable& Var : Channel->GetVariables())
			{
				TArray<FDslForm> VarItems;
				VarItems.Add(FDslForm::MakeSymbol(TEXT("var")));
				VarItems.Add(Values::GraphName(Var.GetName().ToString()));
				VarItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
				VarItems.Add(FDslForm::MakeString(Codec::NiagaraTypeDefToTypeName(Var.GetType())));
				Items.Add(FDslForm::MakeList(MoveTemp(VarItems)));
			}
		}

		FDslForm RootForm = FDslForm::MakeList(MoveTemp(Items));
		Comments::AttachFormComment(RootForm, Comments::ReadObjectMetaComment(&Asset));
		OutForms.Reset();
		OutForms.Add(MoveTemp(RootForm));
		return true;
	}

	bool LowerDataChannel(
		UNiagaraDataChannelAsset& Asset,
		const TArray<FDslForm>& Forms,
		FGraphDslError& OutError)
	{
		static const TArray<FString> Heads = { TEXT("data-channel") };
		TArray<Forms::FDslDocument> Docs;
		if (!Forms::PartitionDocuments(Forms, Heads, Docs, OutError))
		{
			return false;
		}
		if (Docs.Num() != 1 || !Docs[0].Form)
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
				TEXT("A UNiagaraDataChannelAsset document must contain exactly one top-level (data-channel `Name` ...) container."));
			return false;
		}

		const FDslForm& Form = *Docs[0].Form;
		FString DesiredClassStr;
		int32 ClassLine = Form.Line;
		TMap<FString, const FDslForm*> PropMap;

		int32 Cursor = 2;
		while (Cursor < Form.Items.Num() && Form.Items[Cursor].IsKeyword())
		{
			if (Cursor + 1 >= Form.Items.Num())
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					TEXT("Trailing keyword without value in (data-channel ...)."), FString(), Form.Items[Cursor].Line);
				return false;
			}
			const FString Key = Form.Items[Cursor].KeywordBody();
			const FDslForm& Val = Form.Items[Cursor + 1];
			Cursor += 2;
			if (Key.Equals(TEXT("class"), ESearchCase::CaseSensitive))
			{
				DesiredClassStr = Val.StringValue;
				ClassLine = Val.Line;
			}
			else
			{
				PropMap.Add(Key, &Val);
			}
		}

		struct FNdcVarSpec
		{
			FName Name;
			FNiagaraTypeDefinition TypeDef;
			int32 Line = 0;
		};
		TArray<FNdcVarSpec> VarSpecs;
		TSet<FName> SeenVarNames;
		for (int32 i = Cursor; i < Form.Items.Num(); ++i)
		{
			const FDslForm& Entry = Form.Items[i];
			if (!IsListForm(Entry) || !Entry.Head().Equals(TEXT("var"), ESearchCase::CaseSensitive) || Entry.Items.Num() < 2 || !IsSymbolForm(Entry.Items[1]))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					TEXT("Expected (var `Name` :type \"Type\") inside (data-channel ...)."), FString(), Entry.Line);
				return false;
			}
			TArray<TPair<FString, const FDslForm*>> Pairs;
			if (!Values::ParseKeywordPairs(Entry, 2, Pairs))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					TEXT("Malformed keyword pairs in (var ...)."), FString(), Entry.Line);
				return false;
			}
			FString TypeStr;
			for (const auto& P : Pairs)
			{
				if (P.Key == TEXT("type")) TypeStr = P.Value->StringValue;
				else
				{
					OutError = FGraphDslError::Make(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Unknown keyword ':%s' in data-channel (var ...)."), *P.Key), FString(), P.Value->Line);
					return false;
				}
			}
			FNiagaraTypeDefinition TypeDef;
			FString TypeErr;
			if (!Codec::TypeNameToNiagaraTypeDef(TypeStr, TypeDef, TypeErr))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), Entry.Line);
				return false;
			}
			TypeDef = FNiagaraDataChannelVariable::ToDataChannelType(TypeDef);
#if WITH_EDITORONLY_DATA
			if (!FNiagaraDataChannelVariable::IsAllowedType(TypeDef))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Type '%s' is not allowed in a Niagara Data Channel."), *TypeStr), FString(), Entry.Line);
				return false;
			}
#endif
			const FName VarName(*Entry.Items[1].StringValue);
			if (SeenVarNames.Contains(VarName))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Duplicate data-channel variable '%s'."), *VarName.ToString()), FString(), Entry.Line);
				return false;
			}
			SeenVarNames.Add(VarName);
			VarSpecs.Add({ VarName, TypeDef, Entry.Line });
		}

		UClass* TargetClass = nullptr;
		if (!DesiredClassStr.IsEmpty())
		{
			TargetClass = ResolveDataChannelClass(DesiredClassStr);
			if (!TargetClass)
			{
				OutError = FGraphDslError::Make(ErrorCodes::UnknownClass, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Unknown or abstract UNiagaraDataChannel class '%s'."), *DesiredClassStr), FString(), ClassLine);
				return false;
			}
		}
		else if (Asset.Get())
		{
			TargetClass = Asset.Get()->GetClass();
		}
		else
		{
			TargetClass = ResolveDataChannelClass(TEXT("NiagaraDataChannel_Global"));
		}

		if (!TargetClass)
		{
			OutError = FGraphDslError::Make(ErrorCodes::UnknownClass, EGraphDslErrorKind::Internal,
				TEXT("Could not resolve default UNiagaraDataChannel_Global class."));
			return false;
		}

		Asset.Modify();
		Comments::WriteObjectMetaComment(&Asset, Comments::ExtractFormComment(Form));

		UNiagaraDataChannel* Channel = Asset.Get();
		FObjectPropertyBase* DcProp = FindFProperty<FObjectPropertyBase>(UNiagaraDataChannelAsset::StaticClass(), TEXT("DataChannel"));
		if (!Channel || Channel->GetClass() != TargetClass)
		{
			if (!DcProp)
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal,
					TEXT("UNiagaraDataChannelAsset missing reflected DataChannel property."));
				return false;
			}
			Channel = NewObject<UNiagaraDataChannel>(&Asset, TargetClass, NAME_None, RF_Transactional);
			DcProp->SetObjectPropertyValue_InContainer(&Asset, Channel);
		}
		Channel->Modify();

		// Preserve existing variable GUIDs by name where possible so downstream bindings stay intact.
		TMap<FName, FGuid> ExistingVersions;
#if WITH_EDITORONLY_DATA
		for (const FNiagaraDataChannelVariable& OldVar : Channel->GetVariables())
		{
			ExistingVersions.Add(OldVar.GetName(), OldVar.Version);
		}
#endif

		// Apply reflected EditAnywhere properties on the concrete UNiagaraDataChannel subclass.
		const UObject* CDO = Channel->GetClass()->GetDefaultObject();
		Props::FDslPropertyCodecHooks Hooks = Codec::BuildNiagaraPropertyCodecHooks();
		TSet<FString> Applied;
		for (TFieldIterator<FProperty> It(Channel->GetClass()); It; ++It)
		{
			FProperty* Prop = *It;
			if (!ShouldSerializeDataChannelProperty(Prop))
			{
				continue;
			}
			if (const FDslForm* const* Val = PropMap.Find(Prop->GetName()))
			{
				FString Err;
				if (!Props::WriteProperty(Channel, Prop, **Val, Err, &Hooks))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("DataChannel property '%s': %s"), *Prop->GetName(), *Err), FString(), (*Val)->Line);
					return false;
				}
				Applied.Add(Prop->GetName());
			}
			else
			{
				Prop->CopyCompleteValue(Prop->ContainerPtrToValuePtr<void>(Channel), Prop->ContainerPtrToValuePtr<const void>(CDO));
			}
		}

		for (const auto& KV : PropMap)
		{
			if (!Applied.Contains(KV.Key))
			{
				OutError = FGraphDslError::Make(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Unknown or non-editable property '%s' on '%s'."), *KV.Key, *Channel->GetClass()->GetName()),
					FString(), KV.Value->Line);
				return false;
			}
		}

		// Write ChannelVariables array via reflection.
		if (FArrayProperty* VarsProp = FindFProperty<FArrayProperty>(UNiagaraDataChannel::StaticClass(), TEXT("ChannelVariables")))
		{
			TArray<FNiagaraDataChannelVariable>* VarsPtr = VarsProp->ContainerPtrToValuePtr<TArray<FNiagaraDataChannelVariable>>(Channel);
			VarsPtr->Reset(VarSpecs.Num());
			for (const FNdcVarSpec& Spec : VarSpecs)
			{
				FNiagaraDataChannelVariable NewVar;
				NewVar.SetName(Spec.Name);
				NewVar.SetType(Spec.TypeDef);
#if WITH_EDITORONLY_DATA
				if (const FGuid* PrevVer = ExistingVersions.Find(Spec.Name))
				{
					NewVar.Version = *PrevVer;
				}
#endif
				VarsPtr->Add(MoveTemp(NewVar));
			}
			FPropertyChangedEvent VarsEvt(VarsProp, EPropertyChangeType::ValueSet);
			Channel->PostEditChangeProperty(VarsEvt);
		}
		else
		{
			FPropertyChangedEvent ChanEvt(nullptr, EPropertyChangeType::ValueSet);
			Channel->PostEditChangeProperty(ChanEvt);
		}

		FPropertyChangedEvent AssetEvt(DcProp, EPropertyChangeType::ValueSet);
		Asset.PostEditChangeProperty(AssetEvt);
		return true;
	}
#endif
}
