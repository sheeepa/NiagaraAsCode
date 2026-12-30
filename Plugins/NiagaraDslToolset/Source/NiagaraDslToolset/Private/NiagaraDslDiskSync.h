#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "GraphDsl/GraphDslServiceTypes.h"

class FObjectPostSaveContext;
class UPackage;
struct FFileChangeData;

namespace UE::GraphDsl::NiagaraDsl
{
	/**
	 * Manages Git-ready .ndsl disk mirroring:
	 * - Deterministic /Game/... <-> <ProjectDir>/NiagaraDsl/.../*.ndsl mapping
	 * - Automatic on-save .uasset -> .ndsl export via UPackage::PackageSavedWithContextEvent
	 * - Optional debounced reverse .ndsl -> .uasset watcher via IDirectoryWatcher with self-write loop guard
	 * - Explicit ExportToFile / ImportFromFile / SyncFolderToDisk operations
	 */
	class FNiagaraDslDiskSync
	{
	public:
		static FNiagaraDslDiskSync& Get();

		void Initialize();
		void Shutdown();
		void RefreshWatcherFromSettings();

		/** Absolute normalized path of the configured mirror root folder. */
		FString GetMirrorRootAbsPath() const;

		/** Maps a UE asset/object path (e.g. "/Game/VFX/NS_Fire.NS_Fire") to its mirrored .ndsl file path. */
		FString GetMirrorFilePathForAsset(const FString& AssetPath, const FString& OverrideDiskRoot = FString()) const;

		/** Reverse-maps a .ndsl file inside MirrorRoot back to a UE object path (e.g. "/Game/VFX/NS_Fire.NS_Fire"). */
		FString ResolveAssetPathFromMirrorFile(const FString& FilePath) const;

		/** Returns true if AssetPath matches any ExcludedContentPrefixes entry. */
		bool IsExcludedAssetPath(const FString& AssetPath) const;

		/** Exports a UNiagaraSystem, UNiagaraEmitter, or UNiagaraScript to a clean UTF-8 LF .ndsl file. */
		bool ExportAssetToFile(
			const FString& AssetPath,
			const FString& OptionalFilePath,
			FString& OutWrittenFilePath,
			FString& OutError);

		/** Imports a .ndsl text file into UE (optionally creating missing System/Emitter/Script asset first). */
		bool ImportFileToAsset(
			const FString& FilePath,
			const FString& OptionalAssetPath,
			bool bCreateIfMissing,
			FGraphDslWriteResult& OutWriteResult,
			FString& OutResolvedAssetPath,
			FString& OutError);

		/** Batch-exports all Niagara Systems, Emitters, and Scripts under ContentFolder to mirrored .ndsl files. */
		void SyncFolderToDisk(
			const FString& ContentFolder,
			const FString& OptionalDiskFolder,
			TArray<FString>& OutExportedFiles,
			TArray<FString>& OutErrors);

		/** Programmatically updates disk sync settings and refreshes the live watcher. */
		void SetSyncOptions(
			bool bAutoExportOnAssetSave,
			bool bAutoImportOnDiskChange,
			const FString& OptionalMirrorRootDir = FString());

		/**
		 * Silently saves a single supported Niagara asset (.uasset) via UPackage::Save with bSlowTask=false
		 * (no modal progress bars) and optionally writes its mirrored .ndsl file.
		 */
		bool SaveAssetSilently(
			const FString& AssetPath,
			bool bExportDsl,
			bool bRespectAutoExportSettings,
			FString& OutSavedAssetPath,
			FString& OutExportedDslPath,
			FString& OutError);

		/**
		 * Silently saves multiple Niagara assets (or ALL currently dirty loaded Niagara assets when
		 * AssetPaths is empty) without triggering UE's SlowTask progress bar.
		 */
		void SaveAssetsBatch(
			const TArray<FString>& AssetPaths,
			bool bExportDsl,
			TArray<FString>& OutSavedAssets,
			TArray<FString>& OutExportedDslFiles,
			TArray<FString>& OutErrors);

	private:
		FNiagaraDslDiskSync() = default;

		void OnPackageSaved(const FString& PackageFilename, UPackage* Package, FObjectPostSaveContext SaveContext);
		void OnDirectoryChanged(const TArray<FFileChangeData>& FileChanges);
		bool FlushPendingImports(float DeltaTime);
		void StopWatcher();

		static FString ComputeSha1Hex(const FString& Text);

		bool bInitialized = false;
		bool bSuppressAutoExport = false;
		FDelegateHandle PackageSavedHandle;

		FString WatchedDirectory;
		FDelegateHandle DirectoryWatcherHandle;

		TMap<FString, FString> RecentlyWrittenHashes; // NormalizedFilePath -> SHA1 hex (loop guard)
		TMap<FString, double> PendingImportFiles;     // NormalizedFilePath -> last event platform seconds
		FTSTicker::FDelegateHandle DebounceTickerHandle;
	};
}
