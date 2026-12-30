# Niagara DSL Toolset (`NiagaraAsCode`)

> Native **Unreal Engine 5.9** Editor plugin (`GraphDsl` + `ToolsetRegistry` + `ModelContextProtocol`) for **1:1 bidirectional text authoring, reading, surgical editing, compilation, diffing, and Git `.ndsl` mirroring** of Niagara VFX assets.

---

## Why NiagaraAsCode?

- **Built on UE 5.9's Official Native Architecture**: Uses Epic's native `GraphDsl` + `ToolsetRegistry` + built-in `ModelContextProtocol` — sharing the same S-expression grammar conventions, optimistic `Revision` locking, and transactional undo pipeline as UE 5.9's `BlueprintDslToolset`.
- **Artists & AI Coexist Without Overwriting Each Other**: `.uasset` stays the live Unreal Engine truth source. Edits applied via MCP/Python refresh open Niagara Editor windows immediately, support standard `Ctrl+Z` Undo, and automatically roll back on any parse, semantic, or compile regression. Saving an asset in UE automatically updates its deterministic `.ndsl` mirror on disk for Git PR review.
- **Complete UE 5.9 Niagara Feature Coverage**:
  - `UNiagaraSystem`, standalone `UNiagaraEmitter` templates (with `(inherits ...)` inheritance), and standalone `UNiagaraScript` (`Module` / `DynamicInput` / `Function`).
  - **UE 5.9 Stateless / Lightweight Emitters** (`:mode "Stateless"`, `spawn-info`, all 12 `FNiagaraDistribution*` types).
  - **Scratch Pad & Standalone 2D Graphs** (`Input`, `MapGet`, `MapSet`, multi-line `CustomHlsl`, `Op`, `FunctionCall` including Data Interface member functions, `If`, `StaticSwitch`, `Output`).
  - **Event Handlers**, **GPU Simulation Stages**, **in-place non-inherited module/stage reordering**, **full-type UserVars / SetParams / Niagara Data Channels**, and **script version preservation** (`:version "Major.Minor"`).
  - **Persistent Non-Compiled `;` Comments**: Stored in UE editor metadata (`NodeComment` / `StackNote` / `ScriptMetaData`) — zero HLSL/VM impact, survives every `Read` / `Write` / `Edit` / Save cycle byte-identically.
  - **Git-Ready `.ndsl` Disk Mirroring**: Auto-export on `.uasset` save (`<ProjectDir>/NiagaraDsl/.../*.ndsl`) plus optional debounced `IDirectoryWatcher` live reverse import.

---

## Requirements

- **Unreal Engine 5.9+** (Editor plugin — Win64 verified with strict `-StrictIncludes` standalone packaging)
- Built-in UE 5.9 plugins enabled: `Niagara`, `GraphDsl`, `ToolsetRegistry`, `ModelContextProtocol`

---

## Quick Start (3 Minutes)

### 1. Install the Plugin
Copy the `NiagaraDslToolset` folder into your UE 5.9 project's `Plugins/` directory:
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

### 2. Connect Your AI Agent via UE 5.9 MCP
Launch Unreal Editor with UE 5.9's built-in MCP server enabled:
```powershell
UnrealEditor.exe "Path/To/YourProject.uproject" -ModelContextProtocolPort=8000
```
Point your MCP-compatible AI client (Antigravity, Claude Code, Cursor, etc.) at `http://127.0.0.1:8000/mcp` (or your stdio bridge). Discover the toolset via `list_toolsets` → **`NiagaraDslToolset.NiagaraDslToolset`** (all MCP JSON arguments use `camelCase`, e.g. `assetPath`, `nodeType`, `bWaitForGPUShaders`).

### 3. Install the Bundled AI Agent Skill
Copy `Plugins/NiagaraDslToolset/Skills/niagara-as-code/` into your agent's skill directory:
- **Workspace-scoped** (shared via Git with your team): `<YourProject>/.agents/skills/niagara-as-code/`
- **Global** (available across all UE 5.9 projects on your machine): `~/.gemini/config/skills/niagara-as-code/`

---

## Tool Surface (`UNiagaraDslToolset` — MCP, Python & Blueprint)

| Tool | Description |
|---|---|
| `CreateSystem(AssetName, FolderPath)` | Creates a blank `UNiagaraSystem` (zero template required) |
| `CreateEmitter(AssetName, FolderPath, ParentEmitterPath="")` | Creates a standalone `UNiagaraEmitter` (blank or inheriting from parent) |
| `CreateScript(AssetName, FolderPath, Usage="Module")` | Creates a standalone `UNiagaraScript` (`Module`, `DynamicInput`, or `Function`) |
| `Read(AssetPath, Scope="")` | Reads canonical `.ndsl` + `Revision` token (`""`, `"system"`, `"emitter/<Name>"`, `"scratch-pad/<Name>"`) |
| `Write(AssetPath, Dsl, Scope="")` | Transactionally applies `.ndsl` with upsert semantics & automatic compile-error rollback |
| `Edit(AssetPath, Edits[], Revision, Scope="")` | Ordered exact string replacements guarded by `Revision` concurrency lock |
| `Compile(AssetPath, bWaitForGPUShaders=true, bForce=false)` | Synchronous compile & GPU compute shader wait with structured errors/warnings |
| `Docs()` | Returns the complete live GraphDsl + NiagaraDsl dialect specification |
| `Schema(AssetPath, NodeType)` | Inspects exact inputs, types, enums, StaticSwitches, and bindings for any Module/DynamicInput/Renderer/DI |
| `Diff(OldAssetPath, NewAssetPath)` | Canonical unified line diff between any two Systems, Emitters, or Scripts |
| `ExportToFile(AssetPath, FilePath="")` | Exports asset to UTF-8 `.ndsl` (defaults to `<ProjectDir>/NiagaraDsl/...`) |
| `ImportFromFile(FilePath, AssetPath="", bCreateIfMissing=true)` | Transactionally imports `.ndsl` from disk (auto-creates missing System/Emitter/Script) |
| `SyncFolderToDisk(ContentFolder="/Game", DiskFolder="")` | Batch-exports all Niagara assets under a folder for Git review |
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

## Project Settings (Git Disk Sync)

Configure under **Project Settings → Plugins → Niagara DSL** (`UNiagaraDslSettings`):
- **Mirror Root Dir**: `"NiagaraDsl"` (default) — maps `/Game/VFX/NS_Fire` ↔ `<ProjectDir>/NiagaraDsl/VFX/NS_Fire.ndsl`.
- **Auto Export On Asset Save**: `true` (default) — keeps Git `.ndsl` mirrors in sync automatically whenever artists or AI save in UE.
- **Auto Import On Disk Change**: `false` (default) — opt-in debounced (250ms, SHA-1 loop-guarded) file watcher for live external editing.
- **Excluded Content Prefixes**: `["/Game/Tests"]` (default).

---

## Verification

- **Automation Tests**: `Automation RunTests NiagaraDsl.` — 6/6 suites passing (Vocabulary, Round-Trip & Rollback, Reorder/UserVars/Events/SimStages, ScratchPad & CustomHLSL, Stateless Lightweight Emitters, Persistent Comments / StaticSwitch / Standalone Assets / Git Disk Sync).
- **UE 5.9 Stock Corpus Stress Test**: Verified against 116 built-in UE 5.9 Niagara Systems, Emitters, and Scripts (`Read`: 116/116, `Copy Round-Trip`: 76/76 Systems & Emitters byte-idempotent on 1st pass).
- **Standalone Packaging**: Verified clean via `RunUAT.bat BuildPlugin -TargetPlatforms=Win64 -StrictIncludes`.

---

## License

MIT — see [LICENSE](./LICENSE).
