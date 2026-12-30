# Niagara DSL Toolset (`NiagaraAsCode`)

> Universal **Unreal Engine 5.3 – 5.9+** Editor plugin for **1:1 bidirectional text authoring, reading, surgical editing, compilation, diffing, and Git `.ndsl` mirroring** of Niagara VFX assets.

---

## Why NiagaraAsCode?

- **Dual-Backend Engine Compatibility (`UE 5.3 – 5.9+`)**: One single plugin package auto-detects your engine at build time:
  - **UE 5.9+ (`NiagaraDslBackend_UE59`)**: Builds directly on Epic's native `GraphDsl` + `ToolsetRegistry` + UE 5.9's built-in `ModelContextProtocol`.
  - **UE 5.3 – 5.8 (`NiagaraDslBackend_Compat`)**: Switches automatically to our standalone MIT S-expression DSL core + embedded UE `HTTPServer` Streamable HTTP `/mcp` server speaking the **exact same UE 5.9 MCP wire protocol** (`http://127.0.0.1:8000/mcp`).
- **Artists & AI Coexist Without Overwriting Each Other**: `.uasset` stays the live Unreal Engine truth source. Edits applied via MCP/Python refresh open Niagara Editor windows immediately, support standard `Ctrl+Z` Undo, and automatically roll back on any parse, semantic, or compile regression. Saving an asset in UE automatically updates its deterministic `.ndsl` mirror on disk for Git PR review.
- **Complete Niagara Feature Coverage**:
  - **7 Core & Supporting Assets**: `UNiagaraSystem`, standalone `UNiagaraEmitter` templates (with `(inherits ...)` inheritance), standalone `UNiagaraScript` (`Module` / `DynamicInput` / `Function`), `UNiagaraEffectType`, `UNiagaraParameterCollection`, `UNiagaraParameterCollectionInstance`, and `UNiagaraDataChannelAsset` (UE 5.4+; safely gated on UE 5.3).
  - **Full `EditAnywhere` Reflected Settings**: Automatic reflection on System, Standard Emitter, Stateless Emitter, and all Renderer subclasses — covering `EffectType`, `ScalabilityOverrides`, `Platforms`, render overrides (`bCastShadow`, `TranslucencySortPriority`, CustomDepth), `ParameterCollectionOverrides`, `AttributesToPreserve`, `EmitterDependencies`, `InterpolatedSpawnMode` / `bInterpolatedSpawning`, Stateless `EmitterState`, and cook toggles.
  - **Stateless / Lightweight Emitters (UE 5.7+)** (`:mode "Stateless"`, `EmitterState`, `Platforms`, `spawn-info`, all 12 `FNiagaraDistribution*` types; safely gated on UE 5.3–5.6).
  - **100% Complete 2D Graph Coverage** (all 25 UE `UNiagaraNode` classes in UE 5.3–5.9): `Input`, `MapGet`, `MapSet`, `MapFor`, `MapForContinue`, `MapForIndex`, multi-line `CustomHlsl`, `Op`, `FunctionCall` (including Data Interface member functions), `If`, `StaticSwitch`, `Select`, `UsageSelector`, `SimTargetSelector`, `Convert`, `OutputTag`, `ReadDataSet`, `WriteDataSet`, `Output`.
  - **Event Handlers**, **GPU Simulation Stages**, **in-place non-inherited module/stage reordering**, **full-type UserVars / SetParams / Niagara Data Channels**, and **script version preservation** (`:version "Major.Minor"`).
  - **Persistent Non-Compiled `;` Comments**: Stored in UE editor metadata (`NodeComment` / `StackNote` / `ScriptMetaData` / `PackageMetaData`) — zero HLSL/VM impact, survives every `Read` / `Write` / `Edit` / Save cycle byte-identically.
  - **Git-Ready `.ndsl` Disk Mirroring**: Auto-export on `.uasset` save (`<ProjectDir>/NiagaraDsl/.../*.ndsl`) plus optional debounced `IDirectoryWatcher` live reverse import.
  - **Explicitly Out of Scope**: Non-Niagara assets (Materials, Textures, Meshes, Audio — referenced by path only), binary baked caches (`UNiagaraSimCache`, `UVolumeCache`), QA linter / autocomplete / C++ template list assets (`UNiagaraValidationRuleSet`, `UNiagaraParameterDefinitions`, `UNiagaraStatelessEmitterTemplate`), and editor-only preview/UI-hint metadata (`PreviewMoviePath`, `TemplateAssetDescription`, `ProvidedDependencies`/`RequiredDependencies`).

---

## Requirements

- **Unreal Engine 5.3 – 5.9+** (Editor plugin — verified on UE 5.3, UE 5.7, UE 5.8, and UE 5.9 Win64)
- Built-in `Niagara` plugin enabled (on UE 5.9+, `GraphDsl`, `ToolsetRegistry`, and `ModelContextProtocol` are picked up automatically when present; on UE 5.3–5.8 they are optional and skipped cleanly without errors)

---

## Quick Start (3 Minutes)

### 1. Install the Plugin
Copy the `NiagaraDslToolset` folder into your UE 5.3–5.9+ project's `Plugins/` directory:
```text
YourProject/
└── Plugins/
    └── NiagaraDslToolset/
        ├── NiagaraDslToolset.uplugin
        ├── Source/
        ├── Resources/
        └── Skills/niagara-as-code/
```
Enable **Niagara DSL Toolset** in **Edit → Plugins** (or add `"NiagaraDslToolset"` to your `.uproject`), and build your Editor target.

### 2. Connect Your AI Agent via MCP (UE 5.3 – 5.9+)
Launch Unreal Editor (same CLI flag on every version):
```powershell
UnrealEditor.exe "Path/To/YourProject.uproject" -ModelContextProtocolPort=8000
```
- On **UE 5.9+**, UE's built-in `ModelContextProtocol` serves `http://127.0.0.1:8000/mcp`.
- On **UE 5.3 – 5.8**, the plugin's embedded MCP server listens automatically on `http://127.0.0.1:8000/mcp` (also configurable in **Project Settings → Plugins → Niagara DSL** without CLI flags).
Point your MCP-compatible AI client (Antigravity, Claude Code, Cursor, etc.) at `http://127.0.0.1:8000/mcp`. Discover the toolset via `list_toolsets` → **`NiagaraDslToolset.NiagaraDslToolset`** (all MCP JSON arguments use `camelCase`, e.g. `assetPath`, `nodeType`, `bWaitForGPUShaders`).

### 3. Install the Bundled AI Agent Skill
Copy `Plugins/NiagaraDslToolset/Skills/niagara-as-code/` into your agent's skill directory:
- **Workspace-scoped** (shared via Git with your team): `<YourProject>/.agents/skills/niagara-as-code/`
- **Global** (available across all UE 5.3–5.9+ projects on your machine): `~/.gemini/config/skills/niagara-as-code/`

---

## Tool Surface (`UNiagaraDslToolset` — 20 Functions: MCP, Python & Blueprint)

| Tool | Description |
|---|---|
| `CreateSystem(AssetName, FolderPath)` | Creates a blank `UNiagaraSystem` (zero template required) |
| `CreateEmitter(AssetName, FolderPath, ParentEmitterPath="")` | Creates a standalone `UNiagaraEmitter` (blank or inheriting from parent) |
| `CreateScript(AssetName, FolderPath, Usage="Module")` | Creates a standalone `UNiagaraScript` (`Module`, `DynamicInput`, or `Function`) |
| `CreateEffectType(AssetName, FolderPath)` | Creates a standalone `UNiagaraEffectType` (scalability, culling, budget & significance) |
| `CreateParameterCollection(AssetName, FolderPath, Namespace="")` | Creates a standalone `UNiagaraParameterCollection` (global shared parameters) |
| `CreateParameterCollectionInstance(AssetName, FolderPath, CollectionPath="")` | Creates a standalone `UNiagaraParameterCollectionInstance` (per-system/biome overrides) |
| `CreateDataChannel(AssetName, FolderPath, ChannelClass="NiagaraDataChannel_Global")` | Creates a standalone `UNiagaraDataChannelAsset` (UE 5.4+, Global / Islands / GameplayBurst) |
| `Read(AssetPath, Scope="")` | Reads canonical `.ndsl` + `Revision` across all 7 asset types and fine-grained sub-scopes (`emitter/<Name>/stage/<StageOrSimStage>`, `sim-stage`, `event-handler`, `renderer`, `settings`, `system/user-vars`) |
| `ReadOutline(AssetPath, Scope="", MaxStringChars=160)` | Compact outline truncating long `(hlsl "...")` / `:code` strings (`0` = pure skeleton) while returning the **real canonical `Revision`** usable directly by `Edit` |
| `Write(AssetPath, Dsl, Scope="", bSave=false)` | Transactionally applies `.ndsl` with upsert semantics, automatic compile-error rollback & optional silent `.uasset` save |
| `Edit(AssetPath, Edits[], Revision, Scope="", bSave=false)` | Ordered exact string replacements guarded by `Revision` lock & optional silent `.uasset` save |
| `Compile(AssetPath, bWaitForGPUShaders=true, bForce=false)` | Synchronous compile & GPU compute shader wait with structured errors/warnings |
| `SaveAssets(AssetPaths=[], bExportDsl=true)` | Silently saves `.uasset` packages with zero SlowTask modal dialogs (empty `AssetPaths` saves all dirty loaded Niagara assets) and optionally exports `.ndsl` mirrors |
| `Docs()` | Returns the complete live GraphDsl + NiagaraDsl dialect specification |
| `Schema(AssetPath, NodeType)` | Inspects exact inputs, types, enums, StaticSwitches, and bindings for any Module/DynamicInput/Renderer/DI/StatelessModule/System/EffectType/DataChannel |
| `Diff(OldAssetPath, NewAssetPath)` | Canonical unified line diff between any two supported Niagara assets |
| `ExportToFile(AssetPath, FilePath="")` | Exports asset to UTF-8 `.ndsl` (defaults to `<ProjectDir>/NiagaraDsl/...`) |
| `ImportFromFile(FilePath, AssetPath="", bCreateIfMissing=true, bSave=false)` | Transactionally imports `.ndsl` from disk (auto-creates all 7 supported asset types, optional silent save) |
| `SyncFolderToDisk(ContentFolder="/Game", DiskFolder="")` | Batch-exports all supported Niagara assets under a folder for Git review |
| `SetDiskSyncOptions(AutoExportOnSave, AutoImportOnDiskChange, MirrorRootDir="")` | Configures auto-export on UE save and optional reverse live file watcher |

---

## Minimal `.ndsl` Example

```lisp
; CPU Sparks with exposed User parameters and age-ramped drag
(system `$system`
  (settings :`WarmupTime` 0.5)
  (user-vars
    (var `User.Speed` :type "Float" :default 220.0)))

(emitter `Sparks`
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 60.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle`
      :`Lifetime` (dynamic `UniformRangedFloat` :`Minimum` 0.8 :`Maximum` 2.0)
      :`Sprite Size Mode` "Uniform" :`Uniform Sprite Size` 14.0)
    (module `AddVelocityInCone` :`Velocity Strength` (link `User.Speed`) :`Cone Angle` 28.0))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `GravityForce` :`Gravity` [0.0 0.0 -320.0])
    (module `Drag` :`Drag` (hlsl "lerp(0.15, 1.8, Particles.NormalizedAge)"))
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"))
```

---

## Project Settings (Git Disk Sync & Embedded MCP)

Configure under **Project Settings → Plugins → Niagara DSL** (`UNiagaraDslSettings`):
- **Mirror Root Dir**: `"NiagaraDsl"` (default) — maps `/Game/VFX/NS_Fire` ↔ `<ProjectDir>/NiagaraDsl/VFX/NS_Fire.ndsl`.
- **Auto Export On Asset Save**: `true` (default) — keeps Git `.ndsl` mirrors in sync automatically whenever artists or AI save in UE.
- **Auto Import On Disk Change**: `false` (default) — opt-in debounced (250ms, SHA-1 loop-guarded) file watcher for live external editing.
- **Excluded Content Prefixes**: `["/Game/Tests"]` (default).
- **Auto Start Embedded MCP Server (UE 5.3–5.8)**: `true` (default) — starts the plugin's built-in Streamable HTTP `/mcp` server automatically in Editor sessions on UE 5.3–5.8 (`EmbeddedMcpPort`: `8000`, `EmbeddedMcpPath`: `"/mcp"`, overridable via `-ModelContextProtocolPort=<port>`). Ignored on UE 5.9+ where Epic's native `ModelContextProtocol` is used.

---

## Verification

- **Multi-Engine Automation Matrix (`UE 5.8` / `UE 5.9` + `UE 5.3`)**: `Automation RunTests NiagaraDsl.` — **14/14** suites passing per engine across both `NiagaraDslBackend_Compat` (UE 5.8) and `NiagaraDslBackend_UE59` (UE 5.9): Vocabulary, Round-Trip & Rollback, Reorder/UserVars/Events/SimStages, ScratchPad & CustomHLSL, Stateless Lightweight Emitters, Persistent Comments / StaticSwitch / Standalone Assets / Git Disk Sync, Complete 100% `UNiagaraNode` 2D Graph Coverage, Full Reflected Settings / Scalability / EffectType / ParameterCollection / NPCI / DataChannel, 4 Phase 8 production-hardening regressions, Phase 9 zero-drift `(set-params ...)` rebuild & canonical 2D node ordering, and Phase 10 fine-grained sub-scopes, `ReadOutline` & silent batch `SaveAssets` / `bSave`.
- **Live HTTP `/mcp` E2E**: Verified full `initialize` / `tools/list` / `CreateSystem` / `Write` / `Read` / `Edit` / broken-HLSL rollback / `Compile` / `ExportToFile` / `DELETE` flow on UE 5.3, UE 5.8 (embedded MCP), and UE 5.9 (native MCP).
- **UE 5.9 Stock Corpus Stress Test**: Verified against 116 built-in UE 5.9 Niagara Systems, Emitters, and Scripts (`Read`: 116/116, `Copy Round-Trip`: 76/76 Systems & Emitters byte-idempotent on 1st pass).
- **Standalone Packaging**: Verified clean via `RunUAT.bat BuildPlugin -TargetPlatforms=Win64` across UE 5.3, UE 5.7, UE 5.8, and UE 5.9 (`-StrictIncludes` verified on UE 5.7, UE 5.8, and UE 5.9).

---

## License

MIT — see [LICENSE](./LICENSE).
