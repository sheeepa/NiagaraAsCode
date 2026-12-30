#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/GraphDslServiceTypes.h"
#include "Kismet/BlueprintFunctionLibrary.h"

#include "NiagaraDslToolset.generated.h"

/** Result of an explicit synchronous Niagara system compilation check. */
USTRUCT(BlueprintType)
struct FNiagaraDslCompileResult
{
	GENERATED_BODY()

	/** True when compilation finished with zero script errors. */
	UPROPERTY(BlueprintReadOnly, Category = "NiagaraDsl")
	bool bSuccess = false;

	/** Aggregate compile status string (e.g. UpToDate, UpToDateWithWarnings, Error). */
	UPROPERTY(BlueprintReadOnly, Category = "NiagaraDsl")
	FString Status;

	/** Number of compilable scripts inspected across the system and emitters. */
	UPROPERTY(BlueprintReadOnly, Category = "NiagaraDsl")
	int32 CompiledScripts = 0;

	/** Compile errors collected across all scripts. */
	UPROPERTY(BlueprintReadOnly, Category = "NiagaraDsl")
	TArray<FString> Errors;

	/** Compile warnings collected across all scripts. */
	UPROPERTY(BlueprintReadOnly, Category = "NiagaraDsl")
	TArray<FString> Warnings;
};

/** Result of a batch folder export / disk sync operation. */
USTRUCT(BlueprintType)
struct FNiagaraDslDiskSyncResult
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "NiagaraDsl")
	bool bSuccess = false;

	UPROPERTY(BlueprintReadOnly, Category = "NiagaraDsl")
	int32 ExportedCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "NiagaraDsl")
	TArray<FString> Files;

	UPROPERTY(BlueprintReadOnly, Category = "NiagaraDsl")
	TArray<FString> Errors;
};

/** Result of a silent batch save operation (zero slow-task progress bars; safe for concurrent/batched AI edits). */
USTRUCT(BlueprintType)
struct FNiagaraDslSaveResult
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "NiagaraDsl")
	bool bSuccess = false;

	UPROPERTY(BlueprintReadOnly, Category = "NiagaraDsl")
	int32 SavedCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "NiagaraDsl")
	TArray<FString> SavedAssets;

	UPROPERTY(BlueprintReadOnly, Category = "NiagaraDsl")
	TArray<FString> ExportedDslFiles;

	UPROPERTY(BlueprintReadOnly, Category = "NiagaraDsl")
	TArray<FString> Errors;
};

/**
 * Graph DSL toolset for Unreal Engine UNiagaraSystem, standalone UNiagaraEmitter,
 * and standalone UNiagaraScript (Module / DynamicInput / Function) assets.
 * Provides canonical text Read, transactional Write/Edit, Schema inspection, Diff,
 * zero-template asset creation, synchronous Compile, persistent comments, and Git-ready .ndsl disk sync.
 */
UCLASS(BlueprintType)
class NIAGARADSLTOOLSET_API UNiagaraDslToolset : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:

	/**
	 * Creates a new empty UNiagaraSystem asset (no template required) and returns its canonical
	 * object path (e.g. "/Game/VFX/NS_Sparks.NS_Sparks") ready for Write or Read.
	 *
	 * @param AssetName  Name of the new Niagara System asset (without extension).
	 * @param FolderPath Content folder path (e.g. "/Game/VFX").
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Write"), Category = "NiagaraDsl")
	static FString CreateSystem(const FString& AssetName, const FString& FolderPath);

	/**
	 * Creates a new standalone UNiagaraEmitter template asset (empty or inheriting from ParentEmitterPath)
	 * and returns its canonical object path (e.g. "/Game/VFX/NE_BaseSparks.NE_BaseSparks").
	 *
	 * @param AssetName         Name of the new standalone Niagara Emitter asset.
	 * @param FolderPath        Content folder path (e.g. "/Game/VFX").
	 * @param ParentEmitterPath Optional parent UNiagaraEmitter path to inherit from.
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Write"), Category = "NiagaraDsl")
	static FString CreateEmitter(
		const FString& AssetName,
		const FString& FolderPath,
		const FString& ParentEmitterPath = TEXT(""));

	/**
	 * Creates a new standalone UNiagaraScript asset (Module, DynamicInput, or Function)
	 * and returns its canonical object path (e.g. "/Game/VFX/NM_SpiralForce.NM_SpiralForce").
	 *
	 * @param AssetName  Name of the new standalone Niagara Script asset.
	 * @param FolderPath Content folder path (e.g. "/Game/VFX").
	 * @param Usage      "Module", "DynamicInput", or "Function" (defaults to "Module").
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Write"), Category = "NiagaraDsl")
	static FString CreateScript(
		const FString& AssetName,
		const FString& FolderPath,
		const FString& Usage = TEXT("Module"));

	/**
	 * Creates a new standalone UNiagaraEffectType asset (scalability, culling, budget & significance rules)
	 * and returns its canonical object path (e.g. "/Game/VFX/ET_Combat.ET_Combat").
	 *
	 * @param AssetName  Name of the new Niagara Effect Type asset.
	 * @param FolderPath Content folder path (e.g. "/Game/VFX").
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Write"), Category = "NiagaraDsl")
	static FString CreateEffectType(
		const FString& AssetName,
		const FString& FolderPath);

	/**
	 * Creates a new standalone UNiagaraParameterCollection (NPC) asset for global shared Niagara parameters
	 * and returns its canonical object path (e.g. "/Game/VFX/NPC_Weather.NPC_Weather").
	 *
	 * @param AssetName  Name of the new Niagara Parameter Collection asset.
	 * @param FolderPath Content folder path (e.g. "/Game/VFX").
	 * @param Namespace  Optional parameter namespace (defaults to AssetName).
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Write"), Category = "NiagaraDsl")
	static FString CreateParameterCollection(
		const FString& AssetName,
		const FString& FolderPath,
		const FString& Namespace = TEXT(""));

	/**
	 * Creates a new standalone UNiagaraParameterCollectionInstance (NPCI) asset that overrides selected
	 * parameters of a parent UNiagaraParameterCollection and can be mounted on UNiagaraSystem::ParameterCollectionOverrides.
	 *
	 * @param AssetName      Name of the new Parameter Collection Instance asset.
	 * @param FolderPath     Content folder path (e.g. "/Game/VFX").
	 * @param CollectionPath Optional parent UNiagaraParameterCollection path (e.g. "/Game/VFX/NPC_Weather.NPC_Weather").
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Write"), Category = "NiagaraDsl")
	static FString CreateParameterCollectionInstance(
		const FString& AssetName,
		const FString& FolderPath,
		const FString& CollectionPath = TEXT(""));

	/**
	 * Creates a new standalone UNiagaraDataChannelAsset (NDC, UE 5.4+) for gameplay <-> Niagara and
	 * cross-system data communication, returning its canonical object path.
	 *
	 * @param AssetName    Name of the new Niagara Data Channel asset.
	 * @param FolderPath   Content folder path (e.g. "/Game/VFX").
	 * @param ChannelClass Concrete UNiagaraDataChannel subclass (e.g. "NiagaraDataChannel_Global",
	 *                     "NiagaraDataChannel_Islands", or "NiagaraDataChannel_GameplayBurst").
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Write"), Category = "NiagaraDsl")
	static FString CreateDataChannel(
		const FString& AssetName,
		const FString& FolderPath,
		const FString& ChannelClass = TEXT("NiagaraDataChannel_Global"));

	/**
	 * Reads a Niagara asset (or a fine-grained scope) as canonical S-expression DSL and returns
	 * the Revision token required by Edit.
	 *
	 * Supported scopes:
	 * - ""                                          Whole asset
	 * - "system" | "system/settings" | "system/user-vars" | "system/stage/<SystemSpawn|SystemUpdate>"
	 * - "scratch-pad/<Name>"                        Single embedded scratch-pad script
	 * - "emitter/<Name>"                            Whole emitter
	 * - "emitter/<Name>/settings"                   Emitter settings only
	 * - "emitter/<Name>/stage/<StageOrSimStage>"    Standard stage or matching Simulation Stage / Event Handler
	 * - "emitter/<Name>/sim-stage/<SimStageName>"   Single GPU Simulation Stage
	 * - "emitter/<Name>/event-handler/<Name>"       Single Event Handler (e.g. EventHandler_0)
	 * - "emitter/<Name>/renderer/<RendererName>"    Single Renderer (e.g. NiagaraSpriteRendererProperties_0)
	 * Backtick-quote any segment containing spaces or `/`.
	 *
	 * @param AssetPath Path to any supported Niagara asset, e.g. "/Game/VFX/NS_Sparks.NS_Sparks".
	 * @param Scope     Sub-document selector; empty selects the whole asset.
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Read"), Category = "NiagaraDsl")
	static FGraphDslReadResult Read(
		const FString& AssetPath,
		const FString& Scope = TEXT(""));

	/**
	 * Reads a compact outline view of a Niagara asset (or any scope) with long string literals
	 * (such as large inline `(hlsl "...")` expressions or CustomHlsl `:code` blocks) truncated to
	 * MaxStringChars characters so very large systems never overflow tool output limits.
	 *
	 * Also records a live Read session and returns the exact canonical Revision token for the
	 * untruncated Scope — you can immediately call Edit() on any non-truncated line using the
	 * returned Revision and Scope, or drill into a specific stage via Read(AssetPath, "emitter/<Name>/stage/<Stage>").
	 *
	 * @param AssetPath      Path to any supported Niagara asset.
	 * @param Scope          Sub-document selector (same scopes as Read); empty selects the whole asset.
	 * @param MaxStringChars Max characters kept per string literal before truncating (default 160; 0 omits HLSL/code bodies and summarizes long curves).
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Read"), Category = "NiagaraDsl")
	static FGraphDslReadResult ReadOutline(
		const FString& AssetPath,
		const FString& Scope = TEXT(""),
		int32 MaxStringChars = 160);

	/**
	 * Transactionally applies a Niagara DSL document and returns its canonical form and a new
	 * revision. Any parse, semantic, or compile-regression error rolls the asset back cleanly.
	 *
	 * Top-level entries use upsert semantics: omitted entries remain with a warning. Delete an
	 * emitter explicitly with (emitter `Name` :!delete).
	 *
	 * @param AssetPath Path to the Niagara asset.
	 * @param Dsl       Complete DSL document for the selected scope.
	 * @param Scope     Sub-document selector; empty selects the whole asset.
	 * @param bSave     When true, silently saves the .uasset package to disk right after committing (no SlowTask modal dialog).
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Write", NonTransactableToolCall), Category = "NiagaraDsl")
	static FGraphDslWriteResult Write(
		const FString& AssetPath,
		const FString& Dsl,
		const FString& Scope = TEXT(""),
		bool bSave = false);

	/**
	 * Applies ordered exact string replacements to the latest session text and commits
	 * transactionally. Revision must match the latest Read, ReadOutline, Write, or Edit for the
	 * same asset and scope. Any failure leaves the asset unchanged.
	 *
	 * @param AssetPath Path to the Niagara asset.
	 * @param Edits     Ordered list of exact text replacements to apply.
	 * @param Revision  Revision token from the most recent Read/ReadOutline/Write/Edit on this asset/scope.
	 * @param Scope     Sub-document selector from the operation that returned Revision.
	 * @param bSave     When true, silently saves the .uasset package to disk right after committing (no SlowTask modal dialog).
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Write", NonTransactableToolCall), Category = "NiagaraDsl")
	static FGraphDslWriteResult Edit(
		const FString& AssetPath,
		const TArray<FGraphDslTextReplacement>& Edits,
		const FString& Revision,
		const FString& Scope = TEXT(""),
		bool bSave = false);

	/**
	 * Explicitly compiles a Niagara System and waits synchronously until compilation completes
	 * (including GPU compute shaders when bWaitForGPUShaders is true). Use this before visual
	 * testing whenever GPU emitters or custom HLSL expressions were edited.
	 *
	 * @param AssetPath          Path to the Niagara System.
	 * @param bWaitForGPUShaders When true, also waits for GPU compute shader compilation.
	 * @param bForce             When true, forces a full recompile even if cached.
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Execute"), Category = "NiagaraDsl")
	static FNiagaraDslCompileResult Compile(
		const FString& AssetPath,
		bool bWaitForGPUShaders = true,
		bool bForce = false);

	/**
	 * Returns the Graph DSL common grammar followed by the complete Niagara DSL dialect reference.
	 * Read this before your first Write or Edit.
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Read"), Category = "NiagaraDsl")
	static FString Docs();

	/**
	 * Returns the canonical DSL schema `(node ...)` for a Niagara Module script, Dynamic Input
	 * script, Renderer class, or Data Interface class. Accepts either a full asset/class path
	 * or an unambiguous short name (e.g. "InitializeParticle", "UniformRangedFloat",
	 * "NiagaraSpriteRendererProperties", "NiagaraDataInterfaceCurve").
	 *
	 * @param AssetPath Context Niagara System asset path (may be any valid Niagara System).
	 * @param NodeType  Module/DynamicInput script path or short name, or Renderer/DI class name.
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Read"), Category = "NiagaraDsl")
	static FString Schema(const FString& AssetPath, const FString& NodeType);

	/**
	 * Returns a unified line diff of two Niagara assets (Systems, Emitters, or Scripts) rendered as canonical DSL.
	 * Returns an empty string when both assets are canonically identical.
	 *
	 * @param OldAssetPath Path to the baseline Niagara asset.
	 * @param NewAssetPath Path to the updated Niagara asset.
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Read"), Category = "NiagaraDsl")
	static FString Diff(const FString& OldAssetPath, const FString& NewAssetPath);

	/**
	 * Exports a UNiagaraSystem, UNiagaraEmitter, or UNiagaraScript to a Git-ready UTF-8 .ndsl file on disk.
	 * When FilePath is omitted, writes to the deterministic mirrored path under <ProjectDir>/NiagaraDsl/.
	 * Returns the absolute written file path.
	 *
	 * @param AssetPath Path to the Niagara asset.
	 * @param FilePath  Optional explicit output .ndsl file path (project-relative or absolute).
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Write"), Category = "NiagaraDsl")
	static FString ExportToFile(const FString& AssetPath, const FString& FilePath = TEXT(""));

	/**
	 * Imports a .ndsl text file from disk into a Unreal Niagara asset transactionally (with compile rollback).
	 * When AssetPath is omitted, infers it from the file's path under <ProjectDir>/NiagaraDsl/.
	 * When bCreateIfMissing is true, automatically creates a missing System, Emitter, or Script asset first.
	 *
	 * @param FilePath         Path to the .ndsl file (project-relative or absolute).
	 * @param AssetPath        Optional explicit target UE asset path.
	 * @param bCreateIfMissing Create the target Niagara asset automatically if it does not yet exist.
	 * @param bSave            When true, silently saves the .uasset package to disk right after committing.
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Write", NonTransactableToolCall), Category = "NiagaraDsl")
	static FGraphDslWriteResult ImportFromFile(
		const FString& FilePath,
		const FString& AssetPath = TEXT(""),
		bool bCreateIfMissing = true,
		bool bSave = false);

	/**
	 * Silently saves one or more Niagara assets (.uasset) to disk without triggering UE's
	 * SlowTask progress bar (safe for concurrent or batched AI edits) and optionally writes
	 * their mirrored .ndsl files for Git sync.
	 *
	 * Pass an empty AssetPaths array to save ALL currently dirty loaded Niagara assets in one call.
	 *
	 * @param AssetPaths Niagara asset paths to save; empty array saves all dirty loaded Niagara assets.
	 * @param bExportDsl When true, also writes each saved asset's mirrored .ndsl file to disk.
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Write", AutoCreateRefTerm = "AssetPaths"), Category = "NiagaraDsl")
	static FNiagaraDslSaveResult SaveAssets(
		const TArray<FString>& AssetPaths,
		bool bExportDsl = true);

	/**
	 * Batch-exports all Niagara Systems, Emitters, and Scripts under ContentFolder (default "/Game")
	 * into deterministic mirrored .ndsl text files for Git version control and text code review.
	 *
	 * @param ContentFolder Content root to scan (default "/Game").
	 * @param DiskFolder    Optional override disk root (defaults to Project Settings MirrorRootDir).
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Write"), Category = "NiagaraDsl")
	static FNiagaraDslDiskSyncResult SyncFolderToDisk(
		const FString& ContentFolder = TEXT("/Game"),
		const FString& DiskFolder = TEXT(""));

	/**
	 * Updates Git disk sync settings (auto-export on .uasset save, live reverse file watcher on .ndsl edits,
	 * and optional mirror folder path) and immediately refreshes the active directory watcher.
	 */
	UFUNCTION(BlueprintCallable, meta = (AICallable, AIAccessMode = "Write"), Category = "NiagaraDsl")
	static FString SetDiskSyncOptions(
		bool bAutoExportOnAssetSave = true,
		bool bAutoImportOnDiskChange = false,
		const FString& MirrorRootDir = TEXT(""));
};
