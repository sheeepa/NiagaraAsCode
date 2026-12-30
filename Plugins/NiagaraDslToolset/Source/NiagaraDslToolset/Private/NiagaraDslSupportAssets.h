#pragma once

#include "CoreMinimal.h"
#include "NiagaraDslCompat.h"
#include "GraphDsl/DslForm.h"
#include "GraphDsl/GraphDslError.h"

class UNiagaraEffectType;
class UNiagaraParameterCollection;
class UNiagaraParameterCollectionInstance;
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
class UNiagaraDataChannelAsset;
#endif

namespace UE::GraphDsl::NiagaraDsl::SupportAssets
{
	/** Creates a new standalone UNiagaraEffectType asset at FolderPath/AssetName. */
	UNiagaraEffectType* CreateEffectTypeAsset(
		const FString& AssetName,
		const FString& FolderPath,
		FString& OutError);

	/** Creates a new standalone UNiagaraParameterCollection asset at FolderPath/AssetName. */
	UNiagaraParameterCollection* CreateParameterCollectionAsset(
		const FString& AssetName,
		const FString& FolderPath,
		const FString& Namespace,
		FString& OutError);

	/** Creates a new standalone UNiagaraParameterCollectionInstance asset optionally bound to CollectionPath. */
	UNiagaraParameterCollectionInstance* CreateParameterCollectionInstanceAsset(
		const FString& AssetName,
		const FString& FolderPath,
		const FString& CollectionPath,
		FString& OutError);

#if WITH_NIAGARA_DATA_CHANNEL_ASSET
	/** Creates a new standalone UNiagaraDataChannelAsset (UE 5.4+) with the requested channel subclass. */
	UNiagaraDataChannelAsset* CreateDataChannelAsset(
		const FString& AssetName,
		const FString& FolderPath,
		const FString& ChannelClass,
		FString& OutError);
#endif

	/** Decompiles a UNiagaraEffectType asset into canonical (effect-type `Name` ...). */
	bool RaiseEffectType(
		UNiagaraEffectType& EffectType,
		const FString& Scope,
		TArray<FDslForm>& OutForms,
		FGraphDslError& OutError);

	/** Applies an (effect-type ...) DSL document onto EffectType transactionally. */
	bool LowerEffectType(
		UNiagaraEffectType& EffectType,
		const TArray<FDslForm>& Forms,
		FGraphDslError& OutError);

	/** Decompiles a UNiagaraParameterCollection asset into canonical (param-collection `Name` ...). */
	bool RaiseParameterCollection(
		UNiagaraParameterCollection& Collection,
		const FString& Scope,
		TArray<FDslForm>& OutForms,
		FGraphDslError& OutError);

	/** Applies a (param-collection ...) DSL document onto Collection transactionally. */
	bool LowerParameterCollection(
		UNiagaraParameterCollection& Collection,
		const TArray<FDslForm>& Forms,
		FGraphDslError& OutError);

	/** Decompiles a UNiagaraParameterCollectionInstance asset into canonical (param-collection-instance `Name` ...). */
	bool RaiseParameterCollectionInstance(
		UNiagaraParameterCollectionInstance& Instance,
		const FString& Scope,
		TArray<FDslForm>& OutForms,
		FGraphDslError& OutError);

	/** Applies a (param-collection-instance ...) DSL document onto Instance transactionally. */
	bool LowerParameterCollectionInstance(
		UNiagaraParameterCollectionInstance& Instance,
		const TArray<FDslForm>& Forms,
		FGraphDslError& OutError);

#if WITH_NIAGARA_DATA_CHANNEL_ASSET
	/** Decompiles a UNiagaraDataChannelAsset into canonical (data-channel `Name` ...). */
	bool RaiseDataChannel(
		UNiagaraDataChannelAsset& Asset,
		const FString& Scope,
		TArray<FDslForm>& OutForms,
		FGraphDslError& OutError);

	/** Applies a (data-channel ...) DSL document onto Asset transactionally. */
	bool LowerDataChannel(
		UNiagaraDataChannelAsset& Asset,
		const TArray<FDslForm>& Forms,
		FGraphDslError& OutError);
#endif
}
