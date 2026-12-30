#include "NiagaraDslDiskSync.h"
#include "NiagaraDslCompat.h"
#if !NIAGARA_DSL_USE_NATIVE_GRAPHDSL
#include "NiagaraDslMcpServer.h"
#endif

#include "NiagaraDslDomain.h"
#include "NiagaraDslNiagaraBridge.h"
#include "NiagaraDslSettings.h"
#include "NiagaraDslSupportAssets.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "DirectoryWatcherModule.h"
#include "GraphDsl/DslParser.h"
#include "GraphDsl/GraphDslService.h"
#include "HAL/FileManager.h"
#include "IDirectoryWatcher.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Modules/ModuleManager.h"
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
#include "NiagaraDataChannelAsset.h"
#endif
#include "NiagaraEffectType.h"
#include "NiagaraEmitter.h"
#include "NiagaraParameterCollection.h"
#include "NiagaraScript.h"
#include "NiagaraSystem.h"
#include "UObject/ObjectSaveContext.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UObjectHash.h"
#include "UObject/UObjectIterator.h"

UNiagaraDslSettings::UNiagaraDslSettings()
{
	ExcludedContentPrefixes.Add(TEXT("/Game/Tests"));
}

#if WITH_EDITOR
FText UNiagaraDslSettings::GetSectionText() const
{
	return FText::FromString(TEXT("Niagara DSL"));
}

FText UNiagaraDslSettings::GetSectionDescription() const
{
	return FText::FromString(TEXT("Configure Git-friendly .ndsl text mirroring on asset save and optional live reverse file watching."));
}

void UNiagaraDslSettings::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	UE::GraphDsl::NiagaraDsl::FNiagaraDslDiskSync::Get().RefreshWatcherFromSettings();
#if !NIAGARA_DSL_USE_NATIVE_GRAPHDSL
	UE::GraphDsl::NiagaraDsl::FNiagaraDslMcpServer::Get().RestartFromSettings();
#endif
}
#endif

namespace UE::GraphDsl::NiagaraDsl
{
	namespace
	{
		FString NormalizePathForKey(const FString& InPath)
		{
			FString Norm = FPaths::ConvertRelativePathToFull(InPath);
			FPaths::NormalizeFilename(Norm);
			return Norm.ToLower();
		}

		FString NormalizeToObjectPath(const FString& InPath)
		{
			FString Clean = InPath.TrimStartAndEnd();
			if (Clean.IsEmpty())
			{
				return Clean;
			}
			int32 DotIdx = INDEX_NONE;
			if (!Clean.FindLastChar(TEXT('.'), DotIdx))
			{
				const FString AssetName = FPaths::GetBaseFilename(Clean);
				if (!AssetName.IsEmpty())
				{
					Clean = FString::Printf(TEXT("%s.%s"), *Clean, *AssetName);
				}
			}
			return Clean;
		}

		bool SplitPackagePath(const FString& ObjectPath, FString& OutFolder, FString& OutAssetName)
		{
			FString Pkg = ObjectPath;
			int32 DotIdx = INDEX_NONE;
			if (Pkg.FindLastChar(TEXT('.'), DotIdx))
			{
				Pkg = Pkg.Left(DotIdx);
			}
			int32 SlashIdx = INDEX_NONE;
			if (!Pkg.FindLastChar(TEXT('/'), SlashIdx) || SlashIdx <= 0)
			{
				return false;
			}
			OutFolder = Pkg.Left(SlashIdx);
			OutAssetName = Pkg.Mid(SlashIdx + 1);
			return !OutFolder.IsEmpty() && !OutAssetName.IsEmpty();
		}

		bool IsSupportedNiagaraAssetObject(const UObject* Obj)
		{
			return Obj && (Obj->IsA<UNiagaraSystem>()
				|| Obj->IsA<UNiagaraEmitter>()
				|| Obj->IsA<UNiagaraScript>()
				|| Obj->IsA<UNiagaraEffectType>()
				|| Obj->IsA<UNiagaraParameterCollection>()
				|| Obj->IsA<UNiagaraParameterCollectionInstance>()
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
				|| Obj->IsA<UNiagaraDataChannelAsset>()
#endif
				);
		}
	}

	FNiagaraDslDiskSync& FNiagaraDslDiskSync::Get()
	{
		static FNiagaraDslDiskSync Instance;
		return Instance;
	}

	FString FNiagaraDslDiskSync::ComputeSha1Hex(const FString& Text)
	{
		FTCHARToUTF8 Utf8(*Text);
		FSHAHash Hash;
		FSHA1::HashBuffer(Utf8.Get(), Utf8.Length(), Hash.Hash);
		return Hash.ToString();
	}

	void FNiagaraDslDiskSync::Initialize()
	{
		if (bInitialized || !GIsEditor)
		{
			return;
		}
		bInitialized = true;

		PackageSavedHandle = UPackage::PackageSavedWithContextEvent.AddRaw(this, &FNiagaraDslDiskSync::OnPackageSaved);
		RefreshWatcherFromSettings();
	}

	void FNiagaraDslDiskSync::Shutdown()
	{
		if (!bInitialized)
		{
			return;
		}
		bInitialized = false;

		if (PackageSavedHandle.IsValid())
		{
			UPackage::PackageSavedWithContextEvent.Remove(PackageSavedHandle);
			PackageSavedHandle.Reset();
		}
		if (DebounceTickerHandle.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(DebounceTickerHandle);
			DebounceTickerHandle.Reset();
		}
		PendingImportFiles.Empty();
		StopWatcher();
	}

	void FNiagaraDslDiskSync::StopWatcher()
	{
		if (DirectoryWatcherHandle.IsValid() && !WatchedDirectory.IsEmpty())
		{
			if (FModuleManager::Get().IsModuleLoaded(TEXT("DirectoryWatcher")))
			{
				FDirectoryWatcherModule& WatcherModule = FModuleManager::GetModuleChecked<FDirectoryWatcherModule>(TEXT("DirectoryWatcher"));
				if (IDirectoryWatcher* Watcher = WatcherModule.Get())
				{
					Watcher->UnregisterDirectoryChangedCallback_Handle(WatchedDirectory, DirectoryWatcherHandle);
				}
			}
			DirectoryWatcherHandle.Reset();
			WatchedDirectory.Empty();
		}
	}

	void FNiagaraDslDiskSync::RefreshWatcherFromSettings()
	{
		StopWatcher();
		if (!bInitialized || !GIsEditor)
		{
			return;
		}
		const UNiagaraDslSettings* Settings = GetDefault<UNiagaraDslSettings>();
		if (!Settings || !Settings->bAutoImportOnDiskChange)
		{
			return;
		}

		const FString WatchDir = GetMirrorRootAbsPath();
		if (WatchDir.IsEmpty())
		{
			return;
		}

		// IDirectoryWatcher on Windows requires the target directory to already exist on disk.
		IFileManager::Get().MakeDirectory(*WatchDir, /*Tree=*/true);

		FDirectoryWatcherModule& WatcherModule = FModuleManager::LoadModuleChecked<FDirectoryWatcherModule>(TEXT("DirectoryWatcher"));
		if (IDirectoryWatcher* Watcher = WatcherModule.Get())
		{
			FDelegateHandle NewHandle;
			const bool bOk = Watcher->RegisterDirectoryChangedCallback_Handle(
				WatchDir,
				IDirectoryWatcher::FDirectoryChanged::CreateRaw(this, &FNiagaraDslDiskSync::OnDirectoryChanged),
				NewHandle,
				/*Flags=*/0);
			if (bOk)
			{
				WatchedDirectory = WatchDir;
				DirectoryWatcherHandle = NewHandle;
				UE_LOG(LogNiagaraDsl, Log, TEXT("NiagaraDsl DiskSync watching '%s' for .ndsl changes."), *WatchDir);
			}
			else
			{
				UE_LOG(LogNiagaraDsl, Warning, TEXT("NiagaraDsl DiskSync failed to register directory watcher for '%s'."), *WatchDir);
			}
		}
	}

	FString FNiagaraDslDiskSync::GetMirrorRootAbsPath() const
	{
		const UNiagaraDslSettings* Settings = GetDefault<UNiagaraDslSettings>();
		FString Root = (Settings && !Settings->MirrorRootDir.IsEmpty()) ? Settings->MirrorRootDir : TEXT("NiagaraDsl");
		if (FPaths::IsRelative(Root))
		{
			Root = FPaths::Combine(FPaths::ProjectDir(), Root);
		}
		Root = FPaths::ConvertRelativePathToFull(Root);
		FPaths::NormalizeDirectoryName(Root);
		return Root;
	}

	FString FNiagaraDslDiskSync::GetMirrorFilePathForAsset(const FString& AssetPath, const FString& OverrideDiskRoot) const
	{
		FString PkgPath = AssetPath.TrimStartAndEnd();
		int32 DotIdx = INDEX_NONE;
		if (PkgPath.FindLastChar(TEXT('.'), DotIdx))
		{
			PkgPath = PkgPath.Left(DotIdx);
		}

		FString DiskRoot = OverrideDiskRoot.IsEmpty() ? GetMirrorRootAbsPath() : OverrideDiskRoot;
		if (FPaths::IsRelative(DiskRoot))
		{
			DiskRoot = FPaths::Combine(FPaths::ProjectDir(), DiskRoot);
		}
		DiskRoot = FPaths::ConvertRelativePathToFull(DiskRoot);
		FPaths::NormalizeDirectoryName(DiskRoot);

		FString RelPath;
		if (PkgPath.StartsWith(TEXT("/Game/"), ESearchCase::IgnoreCase))
		{
			RelPath = PkgPath.Mid(6);
		}
		else if (PkgPath.StartsWith(TEXT("/")))
		{
			RelPath = FString(TEXT("_Plugins/")) + PkgPath.Mid(1);
		}
		else
		{
			RelPath = PkgPath;
		}

		FString OutPath = FPaths::Combine(DiskRoot, RelPath + TEXT(".ndsl"));
		FPaths::NormalizeFilename(OutPath);
		return OutPath;
	}

	FString FNiagaraDslDiskSync::ResolveAssetPathFromMirrorFile(const FString& FilePath) const
	{
		FString FullFile = FPaths::ConvertRelativePathToFull(FilePath);
		FPaths::NormalizeFilename(FullFile);
		const FString Root = GetMirrorRootAbsPath() + TEXT("/");

		if (!FullFile.StartsWith(Root, ESearchCase::IgnoreCase) || !FullFile.EndsWith(TEXT(".ndsl"), ESearchCase::IgnoreCase))
		{
			return FString();
		}

		FString Rel = FullFile.Mid(Root.Len());
		Rel.LeftChopInline(5); // strip ".ndsl"

		FString PkgPath;
		if (Rel.StartsWith(TEXT("_Plugins/"), ESearchCase::IgnoreCase))
		{
			PkgPath = TEXT("/") + Rel.Mid(9);
		}
		else
		{
			PkgPath = TEXT("/Game/") + Rel;
		}

		const FString AssetName = FPaths::GetBaseFilename(PkgPath);
		return FString::Printf(TEXT("%s.%s"), *PkgPath, *AssetName);
	}

	bool FNiagaraDslDiskSync::IsExcludedAssetPath(const FString& AssetPath) const
	{
		const UNiagaraDslSettings* Settings = GetDefault<UNiagaraDslSettings>();
		if (!Settings)
		{
			return false;
		}
		for (const FString& Prefix : Settings->ExcludedContentPrefixes)
		{
			if (!Prefix.IsEmpty() && AssetPath.StartsWith(Prefix, ESearchCase::IgnoreCase))
			{
				return true;
			}
		}
		return false;
	}

	bool FNiagaraDslDiskSync::ExportAssetToFile(
		const FString& AssetPath,
		const FString& OptionalFilePath,
		FString& OutWrittenFilePath,
		FString& OutError)
	{
		const FString NormAsset = NormalizeToObjectPath(AssetPath);
		TValueOrError<FGraphDslResult, FGraphDslError> ReadRes = FGraphDslService::Get().Read(
			FNiagaraDslDomain::Get(), NormAsset, TEXT(""), /*bIncludePositions=*/false);
		if (ReadRes.HasError())
		{
			OutError = ReadRes.GetError().FormatForModel();
			return false;
		}

		FString TargetFile = OptionalFilePath.TrimStartAndEnd();
		if (TargetFile.IsEmpty())
		{
			TargetFile = GetMirrorFilePathForAsset(NormAsset);
		}
		else
		{
			if (FPaths::IsRelative(TargetFile))
			{
				TargetFile = FPaths::Combine(FPaths::ProjectDir(), TargetFile);
			}
			TargetFile = FPaths::ConvertRelativePathToFull(TargetFile);
			FPaths::NormalizeFilename(TargetFile);
		}

		const FString ParentDir = FPaths::GetPath(TargetFile);
		if (!ParentDir.IsEmpty())
		{
			IFileManager::Get().MakeDirectory(*ParentDir, /*Tree=*/true);
		}

		FString CanonicalText = ReadRes.GetValue().Dsl;
		CanonicalText.ReplaceInline(TEXT("\r\n"), TEXT("\n"));
		if (!CanonicalText.EndsWith(TEXT("\n")))
		{
			CanonicalText.AppendChar(TEXT('\n'));
		}

		const FString NewHash = ComputeSha1Hex(CanonicalText);
		const FString FileKey = NormalizePathForKey(TargetFile);

		// Avoid rewriting identical disk files so Git timestamps and watchers stay quiet.
		FString ExistingText;
		if (FFileHelper::LoadFileToString(ExistingText, *TargetFile))
		{
			ExistingText.ReplaceInline(TEXT("\r\n"), TEXT("\n"));
			if (ComputeSha1Hex(ExistingText) == NewHash)
			{
				RecentlyWrittenHashes.Add(FileKey, NewHash);
				OutWrittenFilePath = TargetFile;
				return true;
			}
		}

		RecentlyWrittenHashes.Add(FileKey, NewHash);
		if (!FFileHelper::SaveStringToFile(CanonicalText, *TargetFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			OutError = FString::Printf(TEXT("Failed to write .ndsl file '%s'."), *TargetFile);
			return false;
		}

		OutWrittenFilePath = TargetFile;
		return true;
	}

	bool FNiagaraDslDiskSync::ImportFileToAsset(
		const FString& FilePath,
		const FString& OptionalAssetPath,
		bool bCreateIfMissing,
		FGraphDslWriteResult& OutWriteResult,
		FString& OutResolvedAssetPath,
		FString& OutError)
	{
		OutWriteResult = FGraphDslWriteResult();

		FString AbsFile = FilePath.TrimStartAndEnd();
		if (FPaths::IsRelative(AbsFile))
		{
			AbsFile = FPaths::Combine(FPaths::ProjectDir(), AbsFile);
		}
		AbsFile = FPaths::ConvertRelativePathToFull(AbsFile);
		FPaths::NormalizeFilename(AbsFile);

		FString DslText;
		if (!FFileHelper::LoadFileToString(DslText, *AbsFile))
		{
			OutError = FString::Printf(TEXT("Could not read .ndsl file '%s'."), *AbsFile);
			return false;
		}
		DslText.ReplaceInline(TEXT("\r\n"), TEXT("\n"));

		FString TargetAsset = OptionalAssetPath.TrimStartAndEnd();
		if (TargetAsset.IsEmpty())
		{
			TargetAsset = ResolveAssetPathFromMirrorFile(AbsFile);
		}
		TargetAsset = NormalizeToObjectPath(TargetAsset);
		if (TargetAsset.IsEmpty())
		{
			OutError = FString::Printf(TEXT("Could not infer target UE asset path for '%s'; pass AssetPath explicitly or place the file under '%s'."),
				*AbsFile, *GetMirrorRootAbsPath());
			return false;
		}
		OutResolvedAssetPath = TargetAsset;

		// Check if asset already exists (without logging noisy "Object not found" warnings for new imports).
		UObject* ExistingObj = FindObject<UObject>(nullptr, *TargetAsset);
		if (!ExistingObj)
		{
			FString PkgName = TargetAsset;
			int32 DotIdx = INDEX_NONE;
			if (PkgName.FindLastChar(TEXT('.'), DotIdx))
			{
				PkgName = PkgName.Left(DotIdx);
			}
			if (FPackageName::DoesPackageExist(PkgName))
			{
				ExistingObj = StaticLoadObject(UObject::StaticClass(), nullptr, *TargetAsset, nullptr, LOAD_Quiet | LOAD_NoWarn);
			}
		}
		if (!ExistingObj)
		{
			if (!bCreateIfMissing)
			{
				OutError = FString::Printf(TEXT("Target Niagara asset '%s' does not exist (bCreateIfMissing=false)."), *TargetAsset);
				return false;
			}

			FString FolderPath, AssetName;
			if (!SplitPackagePath(TargetAsset, FolderPath, AssetName))
			{
				OutError = FString::Printf(TEXT("Invalid target asset path '%s'."), *TargetAsset);
				return false;
			}

			TValueOrError<TArray<FDslForm>, FDslParseError> ParseRes = FDslParser::Parse(DslText);
			if (ParseRes.HasError() || ParseRes.GetValue().IsEmpty())
			{
				if (ParseRes.HasError())
				{
					OutError = FString::Printf(TEXT("Parse error in '%s' line %d: %s"), *AbsFile, ParseRes.GetError().Line, *ParseRes.GetError().Message);
				}
				else
				{
					OutError = FString::Printf(TEXT("Empty .ndsl file '%s'."), *AbsFile);
				}
				return false;
			}
			const TArray<FDslForm>& ParsedForms = ParseRes.GetValue();

			const FString FirstHead = ParsedForms[0].Head();
			FString CreateErr;
			if (FirstHead.Equals(TEXT("system"), ESearchCase::IgnoreCase))
			{
				if (!Bridge::CreateEmptyNiagaraSystemAsset(AssetName, FolderPath, CreateErr))
				{
					OutError = CreateErr;
					return false;
				}
			}
			else if (FirstHead.Equals(TEXT("emitter"), ESearchCase::IgnoreCase))
			{
				FString ParentPath;
				for (int32 i = 2; i < ParsedForms[0].Items.Num(); ++i)
				{
					const FDslForm& Child = ParsedForms[0].Items[i];
					if (IsListForm(Child) && Child.Head().Equals(TEXT("inherits"), ESearchCase::CaseSensitive) && Child.Items.Num() >= 2)
					{
						ParentPath = Child.Items[1].StringValue;
						break;
					}
				}
				if (!Bridge::CreateStandaloneEmitterAsset(AssetName, FolderPath, ParentPath, CreateErr))
				{
					OutError = CreateErr;
					return false;
				}
			}
			else if (FirstHead.Equals(TEXT("script"), ESearchCase::IgnoreCase))
			{
				ENiagaraScriptUsage Usage = ENiagaraScriptUsage::Module;
				if (const FDslForm* UsageVal = ParsedForms[0].FindKeywordValue(TEXT(":usage")))
				{
					if (UsageVal->StringValue.Equals(TEXT("DynamicInput"), ESearchCase::IgnoreCase)) Usage = ENiagaraScriptUsage::DynamicInput;
					else if (UsageVal->StringValue.Equals(TEXT("Function"), ESearchCase::IgnoreCase)) Usage = ENiagaraScriptUsage::Function;
				}
				if (!Bridge::CreateStandaloneScriptAsset(AssetName, FolderPath, Usage, CreateErr))
				{
					OutError = CreateErr;
					return false;
				}
			}
			else if (FirstHead.Equals(TEXT("effect-type"), ESearchCase::IgnoreCase))
			{
				if (!SupportAssets::CreateEffectTypeAsset(AssetName, FolderPath, CreateErr))
				{
					OutError = CreateErr;
					return false;
				}
			}
			else if (FirstHead.Equals(TEXT("param-collection"), ESearchCase::IgnoreCase))
			{
				FString NamespaceStr;
				if (const FDslForm* NsVal = ParsedForms[0].FindKeywordValue(TEXT(":namespace")))
				{
					NamespaceStr = NsVal->StringValue;
				}
				if (!SupportAssets::CreateParameterCollectionAsset(AssetName, FolderPath, NamespaceStr, CreateErr))
				{
					OutError = CreateErr;
					return false;
				}
			}
			else if (FirstHead.Equals(TEXT("param-collection-instance"), ESearchCase::IgnoreCase))
			{
				FString CollectionStr;
				if (const FDslForm* ColVal = ParsedForms[0].FindKeywordValue(TEXT(":collection")))
				{
					CollectionStr = ColVal->StringValue;
				}
				if (!SupportAssets::CreateParameterCollectionInstanceAsset(AssetName, FolderPath, CollectionStr, CreateErr))
				{
					OutError = CreateErr;
					return false;
				}
			}
			else if (FirstHead.Equals(TEXT("data-channel"), ESearchCase::IgnoreCase))
			{
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
				FString ClassStr;
				if (const FDslForm* ClsVal = ParsedForms[0].FindKeywordValue(TEXT(":class")))
				{
					ClassStr = ClsVal->StringValue;
				}
				if (!SupportAssets::CreateDataChannelAsset(AssetName, FolderPath, ClassStr, CreateErr))
				{
					OutError = CreateErr;
					return false;
				}
#else
				OutError = TEXT("UNiagaraDataChannelAsset (.ndsl data-channel) requires Unreal Engine 5.4+.");
				return false;
#endif
			}
			else
			{
				OutError = FString::Printf(TEXT("Cannot auto-create asset from top-level form '(%s ...)'; expected system, emitter, script, effect-type, param-collection, param-collection-instance, or data-channel."), *FirstHead);
				return false;
			}
		}

		TValueOrError<FGraphDslResult, FGraphDslError> WriteRes = FGraphDslService::Get().Write(
			FNiagaraDslDomain::Get(), TargetAsset, DslText, TEXT(""));
		if (WriteRes.HasError())
		{
			OutError = WriteRes.GetError().FormatForModel();
			return false;
		}

		const FGraphDslResult& Val = WriteRes.GetValue();
		OutWriteResult.Dsl = Val.bDslMatchesInput ? FString() : Val.Dsl;
		OutWriteResult.bDslOmitted = Val.bDslMatchesInput;
		OutWriteResult.Revision = Val.Revision;
		OutWriteResult.Warnings = Val.Warnings;
		return true;
	}

	void FNiagaraDslDiskSync::SyncFolderToDisk(
		const FString& ContentFolder,
		const FString& OptionalDiskFolder,
		TArray<FString>& OutExportedFiles,
		TArray<FString>& OutErrors)
	{
		OutExportedFiles.Reset();
		OutErrors.Reset();

		FString CleanFolder = ContentFolder.TrimStartAndEnd();
		if (CleanFolder.IsEmpty())
		{
			CleanFolder = TEXT("/Game");
		}
		CleanFolder.RemoveFromEnd(TEXT("/"));

		FAssetRegistryModule& AssetRegistryMod = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		FARFilter Filter;
		Filter.PackagePaths.Add(FName(*CleanFolder));
		Filter.bRecursivePaths = true;
		Filter.ClassPaths.Add(UNiagaraSystem::StaticClass()->GetClassPathName());
		Filter.ClassPaths.Add(UNiagaraEmitter::StaticClass()->GetClassPathName());
		Filter.ClassPaths.Add(UNiagaraScript::StaticClass()->GetClassPathName());
		Filter.ClassPaths.Add(UNiagaraEffectType::StaticClass()->GetClassPathName());
		Filter.ClassPaths.Add(UNiagaraParameterCollection::StaticClass()->GetClassPathName());
		Filter.ClassPaths.Add(UNiagaraParameterCollectionInstance::StaticClass()->GetClassPathName());
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
		Filter.ClassPaths.Add(UNiagaraDataChannelAsset::StaticClass()->GetClassPathName());
#endif

		TArray<FAssetData> Assets;
		AssetRegistryMod.Get().GetAssets(Filter, Assets);
		Assets.Sort([](const FAssetData& A, const FAssetData& B)
		{
			return A.GetObjectPathString() < B.GetObjectPathString();
		});

		for (const FAssetData& Data : Assets)
		{
			const FString ObjPath = Data.GetObjectPathString();
			if (IsExcludedAssetPath(ObjPath))
			{
				continue;
			}
			// For UNiagaraScript, skip non-standalone scripts if any ever appear in AssetRegistry.
			if (Data.AssetClassPath == UNiagaraScript::StaticClass()->GetClassPathName())
			{
				if (const UNiagaraScript* Script = Cast<UNiagaraScript>(Data.GetAsset()))
				{
					const ENiagaraScriptUsage U = Script->GetUsage();
					if (U != ENiagaraScriptUsage::Module && U != ENiagaraScriptUsage::DynamicInput && U != ENiagaraScriptUsage::Function)
					{
						continue;
					}
				}
			}

			const FString DestFile = OptionalDiskFolder.IsEmpty()
				? FString()
				: GetMirrorFilePathForAsset(ObjPath, OptionalDiskFolder);
			FString WrittenFile, Err;
			if (ExportAssetToFile(ObjPath, DestFile, WrittenFile, Err))
			{
				OutExportedFiles.Add(WrittenFile);
			}
			else
			{
				OutErrors.Add(FString::Printf(TEXT("%s: %s"), *ObjPath, *Err));
			}
		}
	}

	void FNiagaraDslDiskSync::SetSyncOptions(
		bool bAutoExportOnAssetSave,
		bool bAutoImportOnDiskChange,
		const FString& OptionalMirrorRootDir)
	{
		if (UNiagaraDslSettings* Settings = GetMutableDefault<UNiagaraDslSettings>())
		{
			Settings->bAutoExportOnAssetSave = bAutoExportOnAssetSave;
			Settings->bAutoImportOnDiskChange = bAutoImportOnDiskChange;
			if (!OptionalMirrorRootDir.TrimStartAndEnd().IsEmpty())
			{
				Settings->MirrorRootDir = OptionalMirrorRootDir.TrimStartAndEnd();
			}
			Settings->SaveConfig();
		}
		RefreshWatcherFromSettings();
	}

	void FNiagaraDslDiskSync::OnPackageSaved(const FString& PackageFilename, UPackage* Package, FObjectPostSaveContext SaveContext)
	{
		if (bSuppressAutoExport || !Package || Package == GetTransientPackage() || Package->HasAnyFlags(RF_Transient))
		{
			return;
		}
		const bool bIsFromAutoSave = (SaveContext.GetSaveFlags() & SAVE_FromAutosave) != 0;
		if (!SaveContext.SaveSucceeded() || SaveContext.IsCooking() || SaveContext.IsProceduralSave() || bIsFromAutoSave)
		{
			return;
		}
		const UNiagaraDslSettings* Settings = GetDefault<UNiagaraDslSettings>();
		if (!Settings || !Settings->bAutoExportOnAssetSave)
		{
			return;
		}

		TArray<UObject*> TopLevelAssets;
		ForEachObjectWithPackage(Package, [&TopLevelAssets, Package](UObject* Obj)
		{
			if (!Obj || Obj->GetOuter() != Package || Obj->HasAnyFlags(RF_Transient | RF_ClassDefaultObject))
			{
				return true;
			}
			if (Obj->IsA<UNiagaraSystem>()
				|| Obj->IsA<UNiagaraEmitter>()
				|| Obj->IsA<UNiagaraEffectType>()
				|| Obj->IsA<UNiagaraParameterCollection>()
				|| Obj->IsA<UNiagaraParameterCollectionInstance>()
#if WITH_NIAGARA_DATA_CHANNEL_ASSET
				|| Obj->IsA<UNiagaraDataChannelAsset>()
#endif
				)
			{
				TopLevelAssets.Add(Obj);
			}
			else if (const UNiagaraScript* Script = Cast<UNiagaraScript>(Obj))
			{
				const ENiagaraScriptUsage U = Script->GetUsage();
				if (U == ENiagaraScriptUsage::Module || U == ENiagaraScriptUsage::DynamicInput || U == ENiagaraScriptUsage::Function)
				{
					TopLevelAssets.Add(Obj);
				}
			}
			return true;
		},
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 8)
		EGetObjectsFlags::None
#else
		/*bIncludeNestedObjects=*/false
#endif
		);

		TGuardValue<bool> ReentrancyGuard(bSuppressAutoExport, true);
		for (UObject* Asset : TopLevelAssets)
		{
			const FString AssetPath = Asset->GetPathName();
			if (IsExcludedAssetPath(AssetPath))
			{
				continue;
			}
			FString WrittenFile, Err;
			if (ExportAssetToFile(AssetPath, FString(), WrittenFile, Err))
			{
				UE_LOG(LogNiagaraDsl, Log, TEXT("NiagaraDsl auto-exported '%s' -> '%s'."), *AssetPath, *WrittenFile);
			}
			else
			{
				UE_LOG(LogNiagaraDsl, Warning, TEXT("NiagaraDsl auto-export failed for '%s': %s"), *AssetPath, *Err);
			}
		}
	}

	void FNiagaraDslDiskSync::OnDirectoryChanged(const TArray<FFileChangeData>& FileChanges)
	{
		const double Now = FPlatformTime::Seconds();
		bool bAnyQueued = false;

		for (const FFileChangeData& Change : FileChanges)
		{
			if (Change.Action == FFileChangeData::FCA_RescanRequired)
			{
				TArray<FString> FoundFiles;
				IFileManager::Get().FindFilesRecursive(FoundFiles, *WatchedDirectory, TEXT("*.ndsl"), /*Files=*/true, /*Directories=*/false);
				for (const FString& F : FoundFiles)
				{
					PendingImportFiles.Add(F, Now);
					bAnyQueued = true;
				}
				continue;
			}
			if (Change.Action != FFileChangeData::FCA_Added && Change.Action != FFileChangeData::FCA_Modified)
			{
				continue;
			}
			if (!Change.Filename.EndsWith(TEXT(".ndsl"), ESearchCase::IgnoreCase))
			{
				continue;
			}
			PendingImportFiles.Add(Change.Filename, Now);
			bAnyQueued = true;
		}

		if (bAnyQueued && !DebounceTickerHandle.IsValid())
		{
			DebounceTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
				FTickerDelegate::CreateRaw(this, &FNiagaraDslDiskSync::FlushPendingImports),
				0.2f);
		}
	}

	bool FNiagaraDslDiskSync::FlushPendingImports(float DeltaTime)
	{
		const double Now = FPlatformTime::Seconds();
		constexpr double DebounceSeconds = 0.25;

		TArray<FString> ReadyFiles;
		for (const TPair<FString, double>& Pair : PendingImportFiles)
		{
			if (Now - Pair.Value >= DebounceSeconds)
			{
				ReadyFiles.Add(Pair.Key);
			}
		}

		for (const FString& File : ReadyFiles)
		{
			PendingImportFiles.Remove(File);

			FString FileText;
			if (!FFileHelper::LoadFileToString(FileText, *File))
			{
				continue;
			}
			FileText.ReplaceInline(TEXT("\r\n"), TEXT("\n"));
			const FString CurrentHash = ComputeSha1Hex(FileText);
			const FString FileKey = NormalizePathForKey(File);

			if (const FString* LastSelfHash = RecentlyWrittenHashes.Find(FileKey))
			{
				if (*LastSelfHash == CurrentHash)
				{
					continue; // Self-write echo from ExportAssetToFile; skip!
				}
			}

			FGraphDslWriteResult WriteRes;
			FString ResolvedAsset, Err;
			if (ImportFileToAsset(File, FString(), /*bCreateIfMissing=*/true, WriteRes, ResolvedAsset, Err))
			{
				RecentlyWrittenHashes.Add(FileKey, CurrentHash);
				UE_LOG(LogNiagaraDsl, Log, TEXT("NiagaraDsl live-imported '%s' -> '%s'."), *File, *ResolvedAsset);
			}
			else
			{
				UE_LOG(LogNiagaraDsl, Error, TEXT("NiagaraDsl live-import failed for '%s': %s"), *File, *Err);
			}
		}

		if (PendingImportFiles.IsEmpty())
		{
			DebounceTickerHandle.Reset();
			return false;
		}
		return true;
	}

	bool FNiagaraDslDiskSync::SaveAssetSilently(
		const FString& AssetPath,
		bool bExportDsl,
		bool bRespectAutoExportSettings,
		FString& OutSavedAssetPath,
		FString& OutExportedDslPath,
		FString& OutError)
	{
		OutSavedAssetPath.Empty();
		OutExportedDslPath.Empty();
		OutError.Empty();

		const FString NormAsset = NormalizeToObjectPath(AssetPath);
		if (NormAsset.IsEmpty())
		{
			OutError = TEXT("AssetPath must not be empty.");
			return false;
		}

		UObject* Asset = StaticLoadObject(UObject::StaticClass(), nullptr, *NormAsset, nullptr, LOAD_Quiet | LOAD_NoWarn);
		if (!Asset || !IsSupportedNiagaraAssetObject(Asset))
		{
			OutError = FString::Printf(TEXT("Could not load a supported Niagara asset at '%s'."), *NormAsset);
			return false;
		}

		UPackage* Package = Asset->GetOutermost();
		if (!Package || Package == GetTransientPackage())
		{
			OutError = FString::Printf(TEXT("Cannot save transient asset '%s'."), *NormAsset);
			return false;
		}

		FString PackageFilename;
		if (!FPackageName::TryConvertLongPackageNameToFilename(Package->GetName(), PackageFilename, FPackageName::GetAssetPackageExtension()))
		{
			OutError = FString::Printf(TEXT("Package '%s' is not mounted on a writable content root."), *Package->GetName());
			return false;
		}
		PackageFilename = FPaths::ConvertRelativePathToFull(PackageFilename);

		if (IFileManager::Get().FileExists(*PackageFilename) && IFileManager::Get().IsReadOnly(*PackageFilename))
		{
			OutError = FString::Printf(TEXT("Cannot save '%s': file '%s' is read-only (check out from source control first)."),
				*NormAsset, *PackageFilename);
			return false;
		}

		const FString ParentDir = FPaths::GetPath(PackageFilename);
		if (!ParentDir.IsEmpty())
		{
			IFileManager::Get().MakeDirectory(*ParentDir, /*Tree=*/true);
		}

		// Suppress the passive OnPackageSaved hook during UPackage::Save so we control .ndsl export
		// deterministically (zero duplicate writes) and return the exact written path to the caller.
		TGuardValue<bool> SuppressGuard(bSuppressAutoExport, true);

		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		SaveArgs.bSlowTask = false;
		SaveArgs.bWarnOfLongFilename = false;

		const FSavePackageResultStruct SaveRes = UPackage::Save(Package, Asset, *PackageFilename, SaveArgs);
		if (SaveRes.Result != ESavePackageResult::Success)
		{
			OutError = FString::Printf(TEXT("UPackage::Save failed for '%s' (ESavePackageResult=%d, file='%s')."),
				*NormAsset, static_cast<int32>(SaveRes.Result), *PackageFilename);
			return false;
		}

		Package->SetDirtyFlag(false);
		OutSavedAssetPath = Asset->GetPathName();

		bool bShouldExport = bExportDsl;
		if (bRespectAutoExportSettings)
		{
			const UNiagaraDslSettings* Settings = GetDefault<UNiagaraDslSettings>();
			bShouldExport = bShouldExport && Settings && Settings->bAutoExportOnAssetSave && !IsExcludedAssetPath(OutSavedAssetPath);
		}

		if (bShouldExport)
		{
			FString WrittenDsl, ExportErr;
			if (ExportAssetToFile(OutSavedAssetPath, FString(), WrittenDsl, ExportErr))
			{
				OutExportedDslPath = MoveTemp(WrittenDsl);
			}
			else
			{
				UE_LOG(LogNiagaraDsl, Warning, TEXT("NiagaraDsl SaveAssetSilently saved '%s' but .ndsl export failed: %s"),
					*OutSavedAssetPath, *ExportErr);
			}
		}

		return true;
	}

	void FNiagaraDslDiskSync::SaveAssetsBatch(
		const TArray<FString>& AssetPaths,
		bool bExportDsl,
		TArray<FString>& OutSavedAssets,
		TArray<FString>& OutExportedDslFiles,
		TArray<FString>& OutErrors)
	{
		OutSavedAssets.Reset();
		OutExportedDslFiles.Reset();
		OutErrors.Reset();

		TArray<FString> Targets;
		TSet<FString> SeenLower;

		auto AddTarget = [&](const FString& Path)
		{
			const FString Norm = NormalizeToObjectPath(Path);
			if (!Norm.IsEmpty() && !SeenLower.Contains(Norm.ToLower()))
			{
				SeenLower.Add(Norm.ToLower());
				Targets.Add(Norm);
			}
		};

		if (!AssetPaths.IsEmpty())
		{
			for (const FString& Path : AssetPaths)
			{
				AddTarget(Path);
			}
		}
		else
		{
			// Empty AssetPaths -> discover all currently dirty loaded Niagara assets under writable mounts.
			TArray<UClass*> SupportedClasses = {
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

			for (UClass* AssetClass : SupportedClasses)
			{
				ForEachObjectOfClass(AssetClass, [&](UObject* Obj)
				{
					if (!IsValid(Obj) || Obj->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
					{
						return;
					}
					if (!Obj->HasAnyFlags(RF_Public) || Obj->GetOuter() != Obj->GetOutermost())
					{
						return;
					}
					UPackage* Pkg = Obj->GetOutermost();
					if (!Pkg || Pkg == GetTransientPackage() || !Pkg->IsDirty())
					{
						return;
					}
					const FString PkgName = Pkg->GetName();
					if (PkgName.StartsWith(TEXT("/Engine/"), ESearchCase::IgnoreCase)
						|| PkgName.StartsWith(TEXT("/Temp/"), ESearchCase::IgnoreCase)
						|| PkgName.StartsWith(TEXT("/Niagara/"), ESearchCase::IgnoreCase))
					{
						return;
					}
					FString DummyFilename;
					if (!FPackageName::TryConvertLongPackageNameToFilename(PkgName, DummyFilename, FPackageName::GetAssetPackageExtension()))
					{
						return;
					}
					AddTarget(Obj->GetPathName());
				}, /*bIncludeDerivedClasses=*/true);
			}
			Targets.Sort();
		}

		for (const FString& Target : Targets)
		{
			FString SavedAsset, ExportedDsl, Err;
			if (SaveAssetSilently(Target, bExportDsl, /*bRespectAutoExportSettings=*/false, SavedAsset, ExportedDsl, Err))
			{
				OutSavedAssets.Add(MoveTemp(SavedAsset));
				if (!ExportedDsl.IsEmpty())
				{
					OutExportedDslFiles.Add(MoveTemp(ExportedDsl));
				}
			}
			else
			{
				OutErrors.Add(FString::Printf(TEXT("%s: %s"), *Target, *Err));
			}
		}
	}
}
