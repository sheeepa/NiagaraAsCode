<p align="center">
  <img src="Plugins/NiagaraDslToolset/Resources/Icon128.png" width="84" height="84" alt="NiagaraAsCode" />
</p>

<h1 align="center">NiagaraAsCode</h1>

<p align="center">
  <strong>Bidirectional text compiler for Unreal Engine Niagara.</strong><br/>
  Write Niagara like code. Diff VFX like software.
</p>

<p align="center">
  <a href="https://github.com/sheeepa/NiagaraAsCode/releases"><img src="https://img.shields.io/badge/version-v1.4.0-2ea44f?style=flat-square" alt="v1.4.0" /></a>
  <img src="https://img.shields.io/badge/UE-5.3%20--%205.9%2B-111827?style=flat-square" alt="UE 5.3 - 5.9+" />
  <img src="https://img.shields.io/badge/Niagara_Runtime_Authoring-100%25_Covered-f59e0b?style=flat-square" alt="100% Covered" />
  <a href="./LICENSE"><img src="https://img.shields.io/badge/license-MIT-3b82f6?style=flat-square" alt="MIT" /></a>
</p>

<p align="center">
  <strong>English</strong> &nbsp;·&nbsp; <a href="./README.zh-CN.md">简体中文</a>
</p>

---

> Binary `.uasset` files trap VFX inside point-and-click editors — invisible to Git, unreadable to AI.
>
> **NiagaraAsCode breaks Niagara out of the black box.** One plugin compiles live **Unreal Engine 5.3 – 5.9+** Niagara assets into clean, deterministic `.ndsl` text and writes changes straight back 1:1. From 2D node graphs, module stacks, renderers, and GPU simulation stages to scalability budgets, parameter collections, and data channels — everything that defines how a Niagara effect simulates, renders, interacts, and scales is now writable as code, refactorable by AI at full speed, and reviewable line by line in Git.

## Why Not Just Use UE Python or Raw MCP Tools?

AI models are built to **read and edit code**, not poke dozens of imperative Unreal APIs one blind call at a time. That is the exact reason Epic built `BlueprintDslToolset` for Blueprints — NiagaraAsCode brings that same code-first breakthrough to Niagara across **UE 5.3 – 5.9+**.

| | Raw UE Python / Imperative MCP | **NiagaraAsCode (`.ndsl`)** |
|---|---|---|
| **Reading existing VFX** | Piecemeal property getters; cannot cleanly dump curves, 2D graphs, events, or overrides into one view | Compiles the entire Niagara asset into dozens of clean text lines — AI sees everything in **one read** |
| **Authoring & refactoring** | Dozens of brittle tool calls or fragile scripts to build one emitter | Write or surgically `Edit` an entire system, Scratch Pad, or event chain in **one pass** |
| **Error safety** | A script failing halfway leaves corrupted half-built assets behind | Every write validates VM + GPU shaders; one bad HLSL line triggers **atomic rollback** |
| **Git & code review** | Binary `.uasset` diffs are unreadable; throwaway Python scripts drift from reality | Saving `.uasset` auto-mirrors deterministic `.ndsl` files for **line-by-line PR review** |
| **Feature ceiling** | Usually covers basic modules only; misses Scratch Pads, Stateless, Scalability, Data Channels | **Full coverage of 7 Niagara runtime asset types, all 25 UE `UNiagaraNode` classes, and full reflected settings** |

- **Complete runtime authoring, zero toy subsets** — 7 core & supporting Niagara asset types created from scratch, all 25 UE `UNiagaraNode` 2D graph classes, multi-line `CustomHlsl`, `StaticSwitch`, Event Handlers, GPU Simulation Stages, Stateless emitters, full `EditAnywhere` reflected System/Emitter/Renderer settings, EffectTypes, Parameter Collections & Instances, and Niagara Data Channels — all bidirectionally authored in `.ndsl`.
- **One plugin across UE 5.3 – 5.9+, zero manual switches** — Auto-detects your engine at build time: runs on Epic's native `GraphDsl` + built-in MCP on **UE 5.9+**, and seamlessly switches to our standalone MIT DSL core + embedded Streamable HTTP `/mcp` server on **UE 5.3 – 5.8** (same `.ndsl` syntax, same `http://127.0.0.1:8000/mcp` endpoint).
- **Artists keep the Editor. AI runs at code speed.** — `.uasset` stays the live source of truth; edits refresh open Niagara windows immediately with native `Ctrl+Z` Undo, and `;` comments persist in UE editor metadata with zero runtime cost.

## A Complete Niagara System in 31 Lines

Real output exported directly from Unreal Engine ([`NS_Gym_Sparks.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Sparks.ndsl)) — User parameters, nested Dynamic Inputs, inline HLSL drag, cubic float curves, HDR color curves, and a velocity-aligned Sprite Renderer:

```lisp
; CPU sparks with User parameters, inline HLSL drag, and HDR color curve
(system `$system`
  (settings :`WarmupTime` 0.5)
  (user-vars
    (var `User.CoreColor` :type "LinearColor" :default [1.0 0.55 0.15 1.0])
    (var `User.Speed` :type "Float" :default 220.0)))

(emitter `Sparks`
  (settings :`bDeterminism` true :`RandomSeed` 42)
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :`Life Cycle Mode` "Self")
    (module `SpawnRate` :script "/Niagara/Modules/Emitter/SpawnRate.SpawnRate" :`SpawnRate` 60.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle"
      :`Lifetime` (dynamic `UniformRangedFloat` :script "/Niagara/DynamicInputs/UniformRange/UniformRangedFloat.UniformRangedFloat" :`Minimum` 0.8 :`Maximum` 2.0)
      :`Color` (link `User.CoreColor`) :`Sprite Size Mode` "Uniform" :`Uniform Sprite Size` 14.0)
    (module `AddVelocityInCone` :script "/Niagara/Modules/Spawn/Velocity/AddVelocityInCone.AddVelocityInCone" :`Velocity Strength` (link `User.Speed`) :`Cone Angle` 28.0))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState")
    (module `GravityForce` :script "/Niagara/Modules/Update/Forces/GravityForce.GravityForce" :`Gravity` [0.0 0.0 -320.0])
    (module `Drag` :script "/Niagara/Modules/Update/Forces/Drag.Drag" :`Use Linear Drag` true :`Drag` (hlsl "lerp(0.15, 1.8, Particles.NormalizedAge)"))
    (module `ScaleSpriteSize` :script "/Niagara/Modules/Update/Size/ScaleSpriteSize.ScaleSpriteSize" :`Uniform Curve Sprite Scale`
      (curve :interp "Cubic" (0.0 0.3) (0.2 1.2) (1.0 0.0)))
    (module `Color` :script "/Niagara/Modules/Update/Color/Color.Color" :`Color`
      (dynamic `ColorFromCurve` :script "/Niagara/DynamicInputs/ValueFromCurve/ColorFromCurve.ColorFromCurve" :`ColorCurve`
        (color-curve (0.0 [4.0 3.2 1.2 1.0]) (0.45 [3.5 1.1 0.15 1.0]) (1.0 [1.2 0.1 0.02 0.0]))))
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity"))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties"
    :`Material` /Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial :`Alignment` VelocityAligned :`FacingMode` FaceCamera))
```

<details>
<summary><strong>Expand:</strong> 2D Scratch Pad graph with multi-line <code>CustomHlsl</code> (<code>NS_Gym_ScratchPad_Vortex.ndsl</code>)</summary>

```lisp
(scratch-pad `SpiralForce`
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `get_1` (`MapGet` :in `in_1`
    (pin `Particles.Position` :type "Position")
    (pin `Particles.Velocity` :type "Vector")
    (pin `Engine.DeltaTime` :type "Float")
    (pin `Module.SwirlStrength` :type "Float" :default 460.0)
    (pin `Module.LiftForce` :type "Float" :default 160.0)))
  (bind `hlsl_1` (`CustomHlsl` :title "ComputeHelixVortex" :code "float3 radial = float3(Pos.x, Pos.y, 0.0);
float dist = max(length(radial), 1.0);
float3 tangent = float3(-radial.y, radial.x, 0.0) / dist;
float3 inward = -(radial / dist) * (dist * 1.8);
OutVel = Vel + (tangent * Strength + inward + float3(0.0, 0.0, Lift)) * Dt;"
    (pin `Pos` :dir "in" :type "Position" :value `get_1.Particles.Position`)
    (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
    (pin `Dt` :dir "in" :type "Float" :value `get_1.Engine.DeltaTime`)
    (pin `Strength` :dir "in" :type "Float" :value `get_1.Module.SwirlStrength`)
    (pin `Lift` :dir "in" :type "Float" :value `get_1.Module.LiftForce`)
    (pin `OutVel` :dir "out" :type "Vector")))
  (bind `set_1` (`MapSet` :in `in_1` (pin `Particles.Velocity` :type "Vector" :value `hlsl_1.OutVel`)))
  (bind `out_1` (`Output` (pin `Out` :type "ParameterMap" :value `set_1`))))
```

</details>

Explore all 9 live Feature Gym examples in [`NiagaraDsl/FeatureGym/`](./NiagaraDsl/FeatureGym/) — events, Stateless emitters, `StaticSwitch` modules, and parent-child emitter inheritance.

## Beyond Text Conversion: Built for Real-World AI Workflows

Turning `.uasset` into text is only half the battle — NiagaraAsCode ships practical engineering guardrails purpose-built for autonomous AI editing on large production VFX projects:

| Capability | What It Does | Real-World Problem Solved |
|---|---|---|
| **Large-Asset Outline & Sub-Scopes** | `ReadOutline(maxStringChars=160 \| 0)` truncates oversized inline `(hlsl "...")` / `:code` blocks while returning the **real canonical `Revision`** usable directly by `Edit`; fine-grained scopes target individual `stage`, `sim-stage`, `event-handler`, `renderer`, `settings`, or `user-vars` (and `stage/<SimStageName>` smart-matches GPU Simulation Stages) | Prevents 100 KB+ HLSL-heavy systems from blowing up MCP output limits, cuts extra read round-trips, and edits one stage without loading or touching siblings |
| **Silent Slow-Task-Free Saving** | Optional `bSave=true` on `Write` / `Edit` / `ImportFromFile`, plus batch `SaveAssets(assetPaths=[], bExportDsl=true)` (empty array auto-discovers and saves **all dirty loaded Niagara assets** and updates `.ndsl` mirrors) | Saves via `UPackage::Save(bSlowTask=false)` — zero modal progress bars and zero SlowTask concurrency blocking during batched AI refactors |
| **True GPU Shader Compile Gate** | `Compile(bWaitForGPUShaders=true)` drains and verifies every GPU emitter's `FNiagaraShader` map with line/column HLSL compiler diagnostics; standalone GPU-only modules validate `:virtual-includes` / `:absolute-includes` headers without false CPU Vector VM rejections | Eliminates "green translation, broken GPU compute shader" false positives on heavy GPU simulation pipelines |
| **Live `Schema` Introspection** | `Schema(assetPath, nodeType)` inspects exact inputs, types, enum entries, and `StaticSwitch` dependencies for any Module, Dynamic Input, Renderer, Data Interface, Stateless module, EffectType, or Data Channel | Stops AI agents from guessing or hallucinating UE parameter and enum names |
| **Built-In `Diff` & Live Two-Way `.ndsl` Sync** | `Diff(old, new)` renders unified canonical text diffs directly between two binary `.uasset` files; optional `IDirectoryWatcher` (250ms debounced, SHA-1 loop-guarded) live-imports external `.ndsl` edits from VS Code back into UE | Enables code-grade PR review and optional external-editor live coding while keeping `.uasset` as UE's live source of truth |
| **Production Safety Guardrails & Bundled AI Skill** | Cross-session canonical type handles (no volatile `RegisteredTypeIndex` crashes), automatic emitter-private `ScratchPads` / `ParentScratchPads` remapping, multi-pass `StaticSwitch` convergence, canvas-independent canonical 2D node sorting, and ready-to-drop [`Skills/niagara-as-code/`](./Plugins/NiagaraDslToolset/Skills/niagara-as-code/) | Keeps multi-asset AI refactors rock-solid, eliminates spurious canvas-drag Git diffs, and gives Claude Code / Cursor / Antigravity full grammar mastery out of the box |

## Strict Coverage Boundaries: What Is Covered vs. Explicitly Out of Scope

Audited directly against Unreal Engine 5.3 – 5.9 Niagara headers and all `NiagaraEditor` `UFactory` classes — no guesswork, no hidden caveats:

### ✅ 100% Covered (Create, Read, Edit, Compile Validation & Git `.ndsl` Mirroring)

| Layer | Full Coverage |
|---|---|
| **7 Core & Supporting Niagara Assets** | `UNiagaraSystem`, standalone `UNiagaraEmitter`, standalone `UNiagaraScript` (`Module` / `DynamicInput` / `Function`), `UNiagaraEffectType`, `UNiagaraParameterCollection`, `UNiagaraParameterCollectionInstance`, and `UNiagaraDataChannelAsset` (UE 5.4+) |
| **Full `EditAnywhere` Reflected Settings** | Automatic reflection across System, Standard Emitter, and Stateless Emitter `(settings ...)` — covering `EffectType`, `ScalabilityOverrides`, `Platforms`, render overrides (`bCastShadow`, `bReceivesDecals`, `bRenderCustomDepth`, `CustomDepthStencilValue`, `TranslucencySortPriority`), `ParameterCollectionOverrides`, `bRequireCurrentFrameData`, `bFixedBounds`, Warmup, Cook toggles, `InterpolatedSpawnMode` (5.5+) / `bInterpolatedSpawning` (5.3–5.4), `AttributesToPreserve`, `EmitterDependencies`, `Importance`, `SimStageExecutionLoopEditorData`, and Stateless `EmitterState` |
| **Inheritance & Versioning** | `(inherits ...)` emitter inheritance, parent input/switch/setting overrides, emitter `:enabled` toggle, reset-to-default, non-exposed `:version "Major.Minor"` |
| **Stacks & In-Place Ordering** | `SystemSpawn`, `SystemUpdate`, `EmitterSpawn`, `EmitterUpdate`, `ParticleSpawn`, `ParticleUpdate` — add, edit, toggle, remove, in-place reorder preserving node GUIDs & RI params |
| **Values & Expressions** | Scalars, LWC `Double`/`Vector3d`, vectors, HDR colors, enums, asset/material paths, cubic float & HDR `color-curve`s, `link`, nested `dynamic`, inline `hlsl`, generic Data Interfaces `(di ...)`, Data Channels |
| **100% of All 25 UE `UNiagaraNode` Classes** | All 3 abstract bases + 22 concrete 2D graph nodes in UE 5.3–5.9 with zero omissions: `Input`, `MapGet`, `MapSet`, `MapFor`, `MapForContinue`, `MapForIndex`, multi-line `CustomHlsl`, `Op`, `FunctionCall` (`:di-func`), `If`, `StaticSwitch`, `Select`, `UsageSelector`, `SimTargetSelector`, `Convert` (break/make wiring), `OutputTag`, `ReadDataSet`, `WriteDataSet`, `Output` (`(opaque ...)` exists solely as a forward-compatibility safety net for future engine or custom C++ nodes) |
| **Advanced FX** | Cross-emitter & self **Event Handlers** (all 8 properties), **GPU Simulation Stages** (all 19 properties + in-place reorder), full-type `user-vars`, `SetParams`, all **Renderer** subclasses via full reflection (Sprite, Ribbon, Mesh, Light, Component, Decal, Volume, etc., including material bindings & `Platforms`) |
| **Stateless Emitters (UE 5.7+)** | `:mode "Stateless"` lightweight emitters, `EmitterState`, `Platforms`, `ScalabilityOverrides`, `spawn-info`, module stacks, and all 12 `FNiagaraDistribution*` subclasses |
| **Editor & Git** | Persistent non-compiled `;` comments, live editor refresh, `Ctrl+Z` Undo, optimistic `Revision` locks, atomic rollback, automatic `.ndsl` Git mirroring |

### ⛔ Explicitly Out of Scope

| Category | Exact Items | Why & How to Work With Them |
|---|---|---|
| **Non-Niagara External Assets** | Materials / Material Instances, Textures, Static/Skeletal Meshes, Audio, Animations, standalone Curve assets | Authored in UE's native editors; `.ndsl` **references their asset paths** and binds material parameters, static switches, and DI inputs |
| **Baked Binary Simulation Caches** | `UNiagaraSimCache`, `UVolumeCache` | Recorded binary particle/volume frame snapshots rather than authored code; still referenceable by path as object parameters in `.ndsl` |
| **QA Linter, Autocomplete & Template List Assets** | `UNiagaraValidationRuleSet`, `UNiagaraParameterDefinitions`, `UNiagaraStatelessEmitterTemplate`, plus instanced `ValidationRules` / `PerformanceBaselineController` on `UNiagaraEffectType` | Studio QA linters, shared editor autocomplete dictionaries, or C++ Stateless module class lists — they do not define runtime VFX simulation or rendering |
| **Editor-Only Preview / Hint Metadata** | `PreviewMoviePath`, `TemplateAssetDescription`, transient `bDumpDebug*` flags, and `ProvidedDependencies` / `RequiredDependencies` stack UI hint metadata on standalone scripts | Purely editor preview/warning hints with zero runtime or compilation effect |
| **Engine-Version Feature Gates** | Stateless emitters (`UE 5.7+`); `UNiagaraDataChannelAsset` (`UE 5.4+`) | Engine modules do not exist in older UE versions; authoring them on unsupported versions returns a clean diagnostic error with zero crashes |

## Quick Start

1. **Install plugin (UE 5.3 – 5.9+)** — Grab the [latest release](https://github.com/sheeepa/NiagaraAsCode/releases/latest) (or copy [`Plugins/NiagaraDslToolset/`](./Plugins/NiagaraDslToolset/)) into `<Project>/Plugins/`, enable **Niagara DSL Toolset**, and build Editor. The build system automatically picks the right backend for your UE version.
2. **Connect your AI client** — Launch Unreal Editor (same command across **UE 5.3 – 5.9+**):
   ```powershell
   UnrealEditor.exe "Path/To/YourProject.uproject" -ModelContextProtocolPort=8000
   ```
   - **UE 5.9+** uses Epic's built-in `ModelContextProtocol`.
   - **UE 5.3 – 5.8** runs the plugin's embedded Streamable HTTP `/mcp` server automatically (also configurable under **Project Settings → Plugins → Niagara DSL**).
   - Connect your AI client to `http://127.0.0.1:8000/mcp` → toolset **`NiagaraDslToolset.NiagaraDslToolset`** (all MCP arguments use `camelCase`).
3. **Drop in the bundled AI skill (optional)** — Copy [`Plugins/NiagaraDslToolset/Skills/niagara-as-code/`](./Plugins/NiagaraDslToolset/Skills/niagara-as-code/) into your agent's skills directory so it knows the exact grammar, `Schema` lookup, and verification loop out of the box.

## Toolset API (20 Functions)

Exposed identically to **MCP**, **Python**, and **Blueprint** (full reference in [`Plugins/NiagaraDslToolset/README.md`](./Plugins/NiagaraDslToolset/README.md)):

| Group | Functions |
|---|---|
| **Create (7 Asset Types)** | `CreateSystem`, `CreateEmitter`, `CreateScript`, `CreateEffectType`, `CreateParameterCollection`, `CreateParameterCollectionInstance`, `CreateDataChannel` (UE 5.4+) |
| **Read & Edit** | `Read` (full or fine-grained sub-scopes), `ReadOutline` (truncated HLSL/code view with live `Revision`), `Write` (optional `bSave`), `Edit` (`Revision`-locked, optional `bSave`), `Docs`, `Schema` |
| **Verify, Save & Diff** | `Compile` (`bWaitForGPUShaders`), `SaveAssets` (silent batch save with zero SlowTask dialog), `Diff` |
| **Git Mirror** | `ExportToFile`, `ImportFromFile` (optional `bSave`), `SyncFolderToDisk`, `SetDiskSyncOptions` |

## Battle-Tested Across Real UE Versions (`v1.4.0`)

Every scenario below is verified automatically on real **UE 5.8 and UE 5.9** installations (**14 / 14 Automation Tests passing per engine across both `NiagaraDslBackend_Compat` and `NiagaraDslBackend_UE59`, `0` errors**; UE 5.3 compat suite, standalone `RunUAT BuildPlugin` packaging & `-StrictIncludes` verified across UE 5.3, UE 5.7, UE 5.8, and UE 5.9):

- **Large-Asset Sub-Scopes, `ReadOutline` & Silent Batch Save (`v1.4.0`)** — Verifies non-destructive fine-grained sub-scopes (`system/settings`, `system/user-vars`, `system/stage/<Name>`, `emitter/<Name>/settings`, `emitter/<Name>/stage/<StageOrSimStage>`, `emitter/<Name>/sim-stage/<Name>`, `emitter/<Name>/event-handler/<Name>`, `emitter/<Name>/renderer/<Name>`), `ReadOutline` long-HLSL truncation & skeleton mode returning real canonical `Revision` tokens usable directly by `Edit`, and silent slow-task-free saving via `bSave=true` and `SaveAssets` (both explicit lists and empty-array auto-dirty discovery).

- **Zero-Drift Multi-Generation Rebuild & Canonical 2D Node Ordering (`v1.3.2`)** — Verifies that synthetic `UNiagaraNodeAssignment` (`set-params`) internal `SetVariables_<GUID>` scripts never leak into `(scratch-pad ...)` or accumulate across repeated blank-System rebuild generations (0 leaked scratch pads, 0 spurious warnings, byte-identical output across 4 generations), and verifies canvas-layout-independent canonical 2D node sorting across hand-arranged vs. rebuilt scripts.
- **Production Hardening Regressions (`v1.3.1`)** — Verifies canonical cross-session type names for `FNiagaraTypeDefinitionHandle` / `FNiagaraTypeDefinition` (zero volatile `RegisteredTypeIndex` serialization, aligned across UE 5.3–5.9), real GPU compute shader (`FNiagaraShader`) error detection and HLSL diagnostics surfacing, standalone GPU-only `UNiagaraScript` validation with `:virtual-includes` / `:absolute-includes` shader headers & DI `FunctionCall` Exec/variadic pin fidelity, and automatic remapping of emitter-private `ScratchPads` / `ParentScratchPads` with real `UPackage::Save` verification.

- **Full System Round-Trip & Safety Rollback** — Creates a complete system from scratch (User variables, nested Dynamic Inputs, inline HLSL, cubic float curves, HDR color curves, renderers), verifies **byte-for-byte identical Read → Write round-trip**, applies surgical edits, and confirms invalid nodes roll back cleanly without dirtying the asset.
- **Complex Mechanics & In-Place Reordering** — Verifies full-type User variables (Material, StaticMesh, Curve, Data Channel), cross-emitter Event Handlers (`DeathEvent` triggering secondary bursts), multi-stage GPU Simulation Stages, and **in-place module reordering without breaking node GUIDs**.
- **2D Scratch Pads & Broken-HLSL Rollback** — Authors a custom multi-line `CustomHlsl` 2D node graph from text and mounts it into an emitter; injects a syntax error into HLSL and confirms the compile gate rejects it and restores the exact original graph byte-for-byte.
- **100% `UNiagaraNode` 2D Graph Coverage** — Authors, compiles, and byte-identically round-trips all 10 advanced UE 2D node types (`Convert` break/make wiring, `Select`, `UsageSelector`, `SimTargetSelector`, `OutputTag`, `MapFor` / `MapForContinue` / `MapForIndex`, and `WriteDataSet` / `ReadDataSet` event payloads) with **zero `(opaque ...)` fallback nodes**.
- **Full Reflected Settings & 4 Supporting Asset Types (`v1.3.0`)** — Verifies `UNiagaraEffectType`, `UNiagaraParameterCollection`, `UNiagaraParameterCollectionInstance`, and `UNiagaraDataChannelAsset` (UE 5.4+) creation, persistent comments, byte-identical round-trips, and `.ndsl` disk Export/Import; verifies full `EditAnywhere` reflection for System render overrides / `ParameterCollectionOverrides` / `EffectType` / `SystemScalabilityOverrides`, Emitter `AttributesToPreserve` / `ScalabilityOverrides`, and Stateless `EmitterState` (UE 5.7+).
- **Stateless Emitters (UE 5.7+)** — Verifies full Stateless emitters, spawn configs, and all 12 Distribution types on UE 5.7–5.9 (and graceful error handling with zero crashes on UE 5.3–5.6).
- **Comments, `StaticSwitch`, Standalone Assets & Git Mirroring** — Verifies persistent `;` comments surviving round-trips, compile-time `StaticSwitch` branches, standalone Emitter inheritance & standalone Script creation, plus `.ndsl` disk export, import, and diff.
- **116 Built-In UE Assets Stress Test** — Scanned all **116** stock UE 5.9 Niagara assets: **116 / 116** read with zero crashes, and **76 / 76** Systems & Emitters round-trip byte-identically on the first pass.
- **Live AI MCP End-to-End** — Verified live over HTTP `/mcp` on **UE 5.3**, **UE 5.8** (embedded MCP), and **UE 5.9** (native MCP): handshake, tool discovery, create, write, scoped edit, broken-HLSL rollback, GPU shader compile, and `.ndsl` export.

## Repository Layout

| Path | Contents |
|---|---|
| [`Plugins/NiagaraDslToolset/`](./Plugins/NiagaraDslToolset/) | Universal UE 5.3–5.9+ Editor plugin (dual backends, embedded MCP, icon, docs, AI skill) |
| [`NiagaraDsl/FeatureGym/`](./NiagaraDsl/FeatureGym/) | Mirrored `.ndsl` files for 9 Feature Gym assets |
| [`Content/FeatureGym/`](./Content/FeatureGym/) | Playable `L_NiagaraGym` UE 5.9 showcase level |
| [`Tools/`](./Tools/) | Feature Gym builder & 116-asset stock corpus stress test |
| [`docs/NiagaraDsl/`](./docs/NiagaraDsl/) | Architecture notes, feature matrix, and design docs |

---

MIT License — see [LICENSE](./LICENSE).
