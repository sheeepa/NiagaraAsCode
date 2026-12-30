---
name: niagara-as-code
description: >-
  Author, read, edit, compile, diff, and Git-sync Unreal Engine 5.3–5.9+ Niagara assets using the
  `NiagaraDslToolset` plugin (`.ndsl` S-expression text DSL). Covers full
  `UNiagaraSystem`, standalone `UNiagaraEmitter` templates & `(inherits ...)`, standalone
  `UNiagaraScript` (`Module`/`DynamicInput`/`Function`), `UNiagaraEffectType`,
  `UNiagaraParameterCollection`, `UNiagaraParameterCollectionInstance`, `UNiagaraDataChannelAsset`
  (UE 5.4+), full `EditAnywhere` System/Emitter/Stateless settings reflection, Scratch Pad 2D graphs
  with all 25 UE `UNiagaraNode` classes (multi-line `CustomHlsl`, `StaticSwitch`, `Convert`,
  `Select`, `MapFor`, `ReadDataSet`/`WriteDataSet`), Stateless/Lightweight emitters (UE 5.7+), Event
  Handlers, GPU Simulation Stages, Scalability & Platforms, UserVars/NDC, in-place module reordering,
  persistent non-compiled `;` comments, and `.ndsl` Git disk mirroring. Activate whenever the user
  asks to create, read, modify, debug, refactor, diff, export, import, or review any UE 5.3–5.9+
  Niagara asset or `.ndsl` file via `NiagaraDslToolset`.
---

# NiagaraAsCode — `NiagaraDslToolset` Plugin Usage Skill

Use this skill to control Unreal Engine 5.3–5.9+ Niagara assets directly as canonical `.ndsl` text via the `NiagaraDslToolset` plugin—with transactional rollback, `Revision` concurrency locking, live open-editor ViewModel sync, and Git-ready `.ndsl` disk mirroring.

> **Plugin Scope**: `NiagaraDslToolset` translates bidirectionally between 7 UE Niagara runtime/authoring asset types (`UNiagaraSystem`, `UNiagaraEmitter`, `UNiagaraScript`, `UNiagaraEffectType`, `UNiagaraParameterCollection`, `UNiagaraParameterCollectionInstance`, and UE 5.4+ `UNiagaraDataChannelAsset`) and `.ndsl` text. Out of scope: non-Niagara assets (Materials, Textures, Meshes, Audio — referenced by path only), binary baked caches (`NiagaraSimCache`, `VolumeCache`), editor QA/autocomplete assets (`NiagaraValidationRuleSet`, `NiagaraParameterDefinitions`, `NiagaraStatelessEmitterTemplate`), and module packaging hint metadata (`ProvidedDependencies`/`RequiredDependencies`).

---

## 0. Connect to Unreal Engine MCP (UE 5.3 – 5.9+)

1. Ensure Unreal Engine 5.3–5.9+ Editor is running with MCP listening (`UnrealEditor.exe "Path/To/Project.uproject" -ModelContextProtocolPort=8000`) and connected to your MCP client:
   - **UE 5.9+**: served by Epic's built-in `ModelContextProtocol`.
   - **UE 5.3 – 5.8**: served by `NiagaraDslToolset`'s embedded Streamable HTTP `/mcp` server (auto-starts on port `8000` by default in Editor sessions, or override via `-ModelContextProtocolPort=<port>` / **Project Settings → Plugins → Niagara DSL**). Both expose the exact same wire protocol and toolset name.
2. Discover the active MCP server and confirm the toolset:
   - Call `list_toolsets` → locate `NiagaraDslToolset` (`NiagaraDslToolset.NiagaraDslToolset`).
   - Call `describe_toolsets` / `describe_tools` whenever you need exact JSON parameter schemas.
   - In unattended UE Python batch scripts, call the same API via `unreal.NiagaraDslToolset.<snake_case_name>(...)`.

---

## 1. Tool Surface (`NiagaraDslToolset.NiagaraDslToolset` — 20 Functions)

> **Exact MCP Call Convention (UE 5.3 – 5.9+)**: Always pass `toolset_name: "NiagaraDslToolset.NiagaraDslToolset"` and **exact `camelCase` JSON keys** (strict schema enforces `additionalProperties: false`). In UE Python, use `unreal.NiagaraDslToolset.<snake_case>(...)`.

| Category | `tool_name` | Exact MCP JSON Arguments (`camelCase`) | Purpose |
|---|---|---|---|
| **Create** | `CreateSystem` | `assetName`, `folderPath` | Creates empty `UNiagaraSystem` → returns canonical `AssetPath` |
| **Create** | `CreateEmitter` | `assetName`, `folderPath`, `parentEmitterPath?` | Creates standalone `UNiagaraEmitter` (empty or inheriting parent) |
| **Create** | `CreateScript` | `assetName`, `folderPath`, `usage?` (`"Module"`\|`"DynamicInput"`\|`"Function"`) | Creates standalone `UNiagaraScript` |
| **Create** | `CreateEffectType` | `assetName`, `folderPath` | Creates standalone `UNiagaraEffectType` (scalability, culling, budget, significance) |
| **Create** | `CreateParameterCollection` | `assetName`, `folderPath`, `namespace?` | Creates standalone `UNiagaraParameterCollection` (global shared parameters) |
| **Create** | `CreateParameterCollectionInstance` | `assetName`, `folderPath`, `collectionPath?` | Creates standalone `UNiagaraParameterCollectionInstance` (per-system/biome overrides) |
| **Create** | `CreateDataChannel` | `assetName`, `folderPath`, `channelClass?` | Creates standalone `UNiagaraDataChannelAsset` (UE 5.4+, Global/Islands/GameplayBurst) |
| **Read/Write** | `Read` | `assetPath`, `scope?` | Reads canonical `.ndsl` + `revision` token (full asset or fine-grained sub-scope) |
| **Read/Write** | `ReadOutline` | `assetPath`, `scope?`, `maxStringChars?` (`160`) | Compact outline view truncating long `(hlsl "...")` / `:code` strings (`0` = pure skeleton) while returning the **real canonical `revision`** usable directly by `Edit` |
| **Read/Write** | `Write` | `assetPath`, `dsl`, `scope?`, `bSave?` (`false`) | Full-scope transactional write (upserts entries; auto-rollbacks on compile error; optional silent `.uasset` save) |
| **Read/Write** | `Edit` | `assetPath`, `edits: [{oldString, newString, bReplaceAll?}]`, `revision`, `scope?`, `bSave?` (`false`) | Ordered exact string replacements guarded by `revision` (optional silent `.uasset` save) |
| **Compile** | `Compile` | `assetPath`, `bWaitForGPUShaders?` (`true`), `bForce?` (`false`) | Synchronous compile + GPU compute shader wait + `errors`/`warnings` |
| **Save** | `SaveAssets` | `assetPaths?` (`[]`), `bExportDsl?` (`true`) | Silently saves `.uasset` packages with **zero SlowTask modal blocking** (empty `assetPaths` saves all dirty loaded Niagara assets) and optionally exports `.ndsl` mirrors |
| **Inspect** | `Docs` | `{}` | Returns live GraphDsl + NiagaraDsl dialect documentation |
| **Inspect** | `Schema` | `assetPath`, `nodeType` | Inspects inputs, types, enums, StaticSwitches for Module/DynamicInput/Renderer/DI/StatelessModule/System/EffectType/DataChannel |
| **Inspect** | `Diff` | `oldAssetPath`, `newAssetPath` | Canonical unified line diff between any two supported Niagara assets |
| **Git Sync** | `ExportToFile` | `assetPath`, `filePath?` | Exports asset to `<ProjectDir>/NiagaraDsl/.../*.ndsl` (or explicit path) |
| **Git Sync** | `ImportFromFile` | `filePath`, `assetPath?`, `bCreateIfMissing?` (`true`), `bSave?` (`false`) | Imports `.ndsl` file transactionally (auto-creates all 7 supported asset types; optional silent save) |
| **Git Sync** | `SyncFolderToDisk` | `contentFolder?` (`"/Game"`), `diskFolder?` | Batch-exports all supported Niagara assets under `contentFolder` to `.ndsl` |
| **Git Sync** | `SetDiskSyncOptions` | `bAutoExportOnAssetSave?`, `bAutoImportOnDiskChange?`, `mirrorRootDir?` | Toggles auto-export on UE save and optional reverse file watcher |

---

## 2. The 7 Usage Rules

1. **Query `Schema` Before Guessing**: Never invent module input names, enum entries, renderer properties, or Data Interface field names. Call `Schema(AssetPath, NodeType)` (or `Docs()` once if needed).
2. **`Read` / `ReadOutline` Before `Edit` & Narrow Your `Scope`**: Always pass the latest `Revision` and exact `Scope` (`""`, `"system"`, `"system/settings"`, `"system/user-vars"`, `"system/stage/<Name>"`, `"scratch-pad/<Name>"`, `"emitter/<Name>"`, `"emitter/<Name>/settings"`, `"emitter/<Name>/stage/<StageOrSimStage>"`, `"emitter/<Name>/sim-stage/<Name>"`, `"emitter/<Name>/event-handler/<Name>"`, or `"emitter/<Name>/renderer/<Name>"`). On very large systems with long inline HLSL, start with `ReadOutline` (which still returns the real `Revision` for direct `Edit`) or read a specific stage/sim-stage sub-scope directly.
3. **Respect Upsert & Explicit Deletion**: Omitting a top-level `(emitter ...)` or `(scratch-pad ...)` on `Write` **keeps** it (with a warning). Delete explicitly via `(emitter `Name` :!delete)` or `(scratch-pad `Name` :!delete)`.
4. **Never Delete or Reorder `:inherited true` Items**: Inherited modules/renderers come from a parent emitter. Keep them in place; edit their `:enabled` state and input overrides only.
5. **Run `Compile(bWaitForGPUShaders=true)` After Editing**: `Write`/`Edit` validates VM & HLSL translation transactionally and rolls back automatically on error, while GPU compute shaders finish compiling asynchronously—always call `Compile(AssetPath, true)` and confirm `bSuccess == true` and zero `Errors`.
6. **Use `;` Comments for Documentation**: Leading/trailing `;` comments on top-level containers, stages, modules, `set-params`, events, sim-stages, renderers, and 2D `(bind ...)` nodes persist in non-compiled UE metadata (`NodeComment`/`StackNote`/`ScriptMetaData`) without affecting HLSL compilation.
7. **Reference Verified Asset Paths Only**: Confirm external Material/Mesh/Texture paths exist before writing them into `:Material` or `(object "...")`. Default fallback: `"/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"`.

---

## 3. Asset & Mode Selection Map

| Need | Plugin Feature to Use | Key `.ndsl` Construct |
|---|---|---|
| Standard CPU particle stack | Standard Emitter inside `UNiagaraSystem` | `(emitter `Name` (stage `EmitterUpdate` ...) (stage `ParticleSpawn` ...) (stage `ParticleUpdate` ...) ...)` |
| High-count GPU sim or Simulation Stages | GPU Emitter inside `UNiagaraSystem` | `(settings :`SimTarget` "GPUComputeSim" :`CalculateBoundsMode` "Fixed")` + optional `(sim-stage ...)` |
| Lightweight / Stateless emitter (UE 5.7+) | Stateless Emitter inside `UNiagaraSystem` | `(emitter `Name` :mode "Stateless" (spawn-info ...) (module `NiagaraStatelessModule_...` ...) ...)` |
| Cross-emitter event triggering | Event Handler stack | Source: `bRequiresPersistentIDs true` + `Generate*Event`; Target: `(event-handler ... :source-emitter ...)` |
| System-local custom graph / multi-line HLSL | Embedded Scratch Pad | `(scratch-pad `Name` (bind ...))` mounted via `:script "scratch-pad/Name"` |
| Project-wide reusable Module / DynamicInput / Function | Standalone `UNiagaraScript` | `CreateScript(...)` → `(script `Name` :usage "Module" ... (bind `sw_1` (`StaticSwitch` ...)))` |
| Project-wide reusable Emitter template | Standalone `UNiagaraEmitter` + Inheritance | `CreateEmitter(...)` → child emitter uses `(inherits "/Game/.../NE_Base.NE_Base")` |
| Distance/budget culling & platform scalability | Standalone `UNiagaraEffectType` + System/Emitter `(settings ...)` | `CreateEffectType(...)` → `(effect-type ...)` referenced via System `:`EffectType`` |
| Global shared VFX parameters & biome overrides | `UNiagaraParameterCollection` & `UNiagaraParameterCollectionInstance` | `CreateParameterCollection(...)` → `(param-collection ...)` / `CreateParameterCollectionInstance(...)` → `(param-collection-instance ...)` |
| Gameplay ↔ Niagara / cross-system data bus (UE 5.4+) | Standalone `UNiagaraDataChannelAsset` | `CreateDataChannel(...)` → `(data-channel `Name` :class "NiagaraDataChannel_Global" (var ...))` |

> **Engine Limits**: Stateless mode (`:mode "Stateless"`) requires **UE 5.7+** inside `UNiagaraSystem`; standalone `UNiagaraDataChannelAsset` (`CreateDataChannel` / `(data-channel ...)`) requires **UE 5.4+** (UE 5.3 returns a clear diagnostic error instead of crashing).

---

## 4. Standard 4-Step Execution Flow

1. **Discover**: Call `Schema(AssetPath, NodeType)` for any unfamiliar module, dynamic input, renderer, or DI; verify external material/mesh paths if referencing project assets.
2. **Create or Read**:
   - New asset: `CreateSystem` / `CreateEmitter` / `CreateScript`, then `Write(AssetPath, Dsl, "")`.
   - Existing asset: `Read(AssetPath, Scope)` to obtain canonical `.ndsl` + `Revision`, then apply targeted `Edit(AssetPath, Edits, Revision, Scope)`.
   - If `Write`/`Edit` fails, the asset was rolled back cleanly—fix the reported error and retry.
3. **Compile & Verify**: Call `Compile(AssetPath, bWaitForGPUShaders=true)` and confirm `bSuccess == true` and empty `Errors`. Check `Warnings` and canonical output from `Write`/`Edit` to confirm no properties were dropped.
4. **Save & Git Sync**: Pass `bSave: true` on `Write` / `Edit` / `ImportFromFile` for one-shot silent saving, or call `SaveAssets(assetPaths=[], bExportDsl=true)` after batched edits to silently save all dirty Niagara `.uasset` files without UE's SlowTask modal progress bar while keeping `.ndsl` Git mirrors synchronized.

---

## 5. Reference Manuals (Read On Demand)

- **Exact `.ndsl` Grammar, All 12 Value Forms, Scratch Pad / StaticSwitch / Stateless Syntax & Technical Pitfalls**:
  [references/dsl-syntax-and-pitfalls.md](./references/dsl-syntax-and-pitfalls.md)
- **Verified Canonical `.ndsl` Examples (All Plugin Features)**:
  [references/dsl-examples.md](./references/dsl-examples.md)
- **Compile Verification & Git `.ndsl` Disk Sync Workflow**:
  [references/git-sync-and-verification.md](./references/git-sync-and-verification.md)
