# Compile Verification & Git `.ndsl` Disk Sync Workflow

---

## 1. Compilation & Technical Verification Checklist

1. **Transactional Rollback on `Write` / `Edit`**:
   - Both `Write` and `Edit` validate VM & Niagara-HLSL translation inside a transaction.
   - If any parse, semantic, or compile error is introduced, the asset is automatically rolled back to its prior state. Fix the reported error and retry.
2. **Explicit GPU Shader Compilation & Standalone GPU-Only Modules**:
   - Call `Compile(AssetPath, bWaitForGPUShaders=true, bForce=false)` after modifying GPU emitters, Simulation Stages, Scratch Pads, or HLSL expressions.
   - When `bWaitForGPUShaders=true`, the toolset drains and verifies every enabled GPU emitter's compute shader map (`FNiagaraShader`), returning `bSuccess == false` and exact HLSL compiler diagnostics if shader compilation fails.
   - For standalone GPU-only `UNiagaraScript` assets (for example, modules that call GPU-only Data Interfaces or use `:virtual-includes` / `:absolute-includes` shader headers), `Compile` and `Write` validate graph/translator errors and shader include file resolution while surfacing an advisory warning when CPU Vector VM compilation does not apply; full GPU compute shader codegen is verified when mounted in a GPU emitter.
   - Confirm `bSuccess == true` and `Errors` is empty before considering an asset ready or taking screenshots.
3. **Byte-Idempotence & Warning Check**:
   - Inspect `Warnings` returned by `Write` / `Edit` (e.g., upsert warnings about omitted emitters or unresolved overrides).
   - If verifying a complex edit, calling `Read(AssetPath, Scope)` confirms the exact canonical state stored in the UE asset.
4. **Live Open-Editor & Undo Compatibility**:
   - Changes committed via `Write`/`Edit` refresh open UE Niagara Editor windows immediately and record standard UE Undo transactions (`Ctrl+Z` works in the editor).

---

## 2. Git-Ready `.ndsl` Disk Mirroring

`NiagaraDslToolset` keeps `.uasset` as the live UE truth source while maintaining deterministic UTF-8 `.ndsl` mirrors on disk for Git diff and Pull Request code review.

### Project Settings & Runtime Configuration
Under **Project Settings → Plugins → Niagara DSL** (or dynamically via `SetDiskSyncOptions`):
- `MirrorRootDir`: `"NiagaraDsl"` (default) — maps `/Game/VFX/NS_Foo.NS_Foo` ↔ `<ProjectDir>/NiagaraDsl/VFX/NS_Foo.ndsl`.
- `bAutoExportOnAssetSave`: `true` (default) — saving any supported Niagara asset (`System`, `Emitter`, `Script`, `EffectType`, `ParameterCollection`, `ParameterCollectionInstance`, or UE 5.4+ `DataChannelAsset`) in UE automatically updates its mirrored `.ndsl` file on disk.
- `bAutoImportOnDiskChange`: `false` (default) — keeps `git pull`/`git checkout` from mutating unsaved assets in UE. Enable (`SetDiskSyncOptions(true, true)`) when editing `.ndsl` files externally and wanting debounced (250ms, SHA-1 loop-guarded) live import into UE.

### Core Disk Sync & Silent Save Operations
- **One-shot silent save during write/edit**:
  Pass `bSave: true` to `Write`, `Edit`, or `ImportFromFile` to persist the `.uasset` silently (`UPackage::Save` with `bSlowTask = false` — zero SlowTask progress bar blocking).
- **Silent batch save (explicit list or all dirty Niagara assets)**:
  `SaveAssets(["/Game/VFX/NS_A.NS_A", "/Game/VFX/NM_B.NM_B"], bExportDsl=true)` — or `SaveAssets([], true)` to auto-discover and save **every dirty loaded Niagara asset** and update their `.ndsl` mirrors in a single non-blocking call.
- **Export one asset**:
  `ExportToFile("/Game/VFX/NS_Foo.NS_Foo")` (omit `FilePath` to write to the deterministic mirror path).
- **Batch-export a folder for Git**:
  `SyncFolderToDisk("/Game/VFX")`
- **Import a `.ndsl` file into UE** (e.g., after `git pull` or authoring a `.ndsl` file on disk):
  `ImportFromFile("NiagaraDsl/VFX/NS_Foo.ndsl", "", true)`
  When `bCreateIfMissing=true`, the plugin auto-detects the target asset class (`UNiagaraSystem`, `UNiagaraEmitter`, `UNiagaraScript`, `UNiagaraEffectType`, `UNiagaraParameterCollection`, `UNiagaraParameterCollectionInstance`, or UE 5.4+ `UNiagaraDataChannelAsset`) from the top-level container head and creates the `.uasset` if missing.
- **Diff two assets as canonical text**:
  `Diff("/Game/VFX/NS_Old.NS_Old", "/Game/VFX/NS_New.NS_New")`

### Persistent Non-Compiled `;` Comments
Leading or trailing `;` comments placed on `(system ...)`, `(emitter ...)`, `(stage ...)`, `(module ...)`, `(set-params ...)`, `(event-handler ...)`, `(sim-stage ...)`, `(spawn-info ...)`, `(renderer ...)`, `(scratch-pad ...)`, `(script ...)`, `(effect-type ...)`, `(param-collection ...)`, `(param-collection-instance ...)`, `(data-channel ...)`, and `(bind ...)` nodes are persisted in UE editor metadata (`NodeComment`/`StackNote`/`ScriptMetaData`/`PackageMetaData`). They never enter HLSL compilation and survive every `Read`/`Write`/`Edit`/Save cycle byte-identically.
