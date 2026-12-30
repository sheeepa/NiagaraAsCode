<p align="center">
  <img src="Plugins/NiagaraDslToolset/Resources/Icon128.png" width="84" height="84" alt="NiagaraAsCode" />
</p>

<h1 align="center">NiagaraAsCode</h1>

<p align="center">
  <strong>Bidirectional text compiler for Unreal Engine Niagara.</strong><br/>
  Write Niagara like code. Diff VFX like software.
</p>

<p align="center">
  <a href="https://github.com/sheeepa/NiagaraAsCode/releases"><img src="https://img.shields.io/badge/version-v1.2.0-2ea44f?style=flat-square" alt="v1.2.0" /></a>
  <img src="https://img.shields.io/badge/UE-5.3%20--%205.9%2B-111827?style=flat-square" alt="UE 5.3 - 5.9+" />
  <img src="https://img.shields.io/badge/Niagara_Editor-100%25_Coverage-f59e0b?style=flat-square" alt="100% Coverage" />
  <a href="./LICENSE"><img src="https://img.shields.io/badge/license-MIT-3b82f6?style=flat-square" alt="MIT" /></a>
</p>

<p align="center">
  <strong>English</strong> &nbsp;·&nbsp; <a href="./README.zh-CN.md">简体中文</a>
</p>

---

> Binary `.uasset` files trap VFX inside point-and-click editors — invisible to Git, unreadable to AI.
>
> **NiagaraAsCode breaks Niagara out of the black box.** One plugin compiles live **Unreal Engine 5.3 – 5.9+** Niagara assets into clean, deterministic `.ndsl` text and writes changes straight back 1:1. Everything a VFX artist authors in the Niagara Editor is now writable as code, refactorable by AI at full speed, and reviewable line by line in Git.

## Why Not Just Use UE Python or Raw MCP Tools?

AI models are built to **read and edit code**, not poke dozens of imperative Unreal APIs one blind call at a time. That is the exact reason Epic built `BlueprintDslToolset` for Blueprints — NiagaraAsCode brings that same code-first breakthrough to Niagara across **UE 5.3 – 5.9+**.

| | Raw UE Python / Imperative MCP | **NiagaraAsCode (`.ndsl`)** |
|---|---|---|
| **Reading existing VFX** | Piecemeal property getters; cannot cleanly dump curves, 2D graphs, events, or overrides into one view | Compiles the entire Niagara asset into dozens of clean text lines — AI sees everything in **one read** |
| **Authoring & refactoring** | Dozens of brittle tool calls or fragile scripts to build one emitter | Write or surgically `Edit` an entire system, Scratch Pad, or event chain in **one pass** |
| **Error safety** | A script failing halfway leaves corrupted half-built assets behind | Every write validates VM + GPU shaders; one bad HLSL line triggers **atomic rollback** |
| **Git & code review** | Binary `.uasset` diffs are unreadable; throwaway Python scripts drift from reality | Saving `.uasset` auto-mirrors deterministic `.ndsl` files for **line-by-line PR review** |
| **Feature ceiling** | Usually covers basic modules only; misses Scratch Pads, Stateless, inheritance, StaticSwitch | **100% coverage of human Niagara Editor authoring** — everything an artist can build, AI can write as text |

- **100% human capability parity** — Not a toy subset of basic spawn/update modules. Systems, standalone Emitters & Scripts, 2D Scratch Pad graphs, multi-line `CustomHlsl`, `StaticSwitch`, Event Handlers, GPU Simulation Stages, Stateless emitters, curves, inheritance, and in-place reordering — if a human can author it in Niagara, AI can author it directly in `.ndsl`.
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

## 100% Coverage of Human Niagara Authoring

No watered-down subset. Every authoring capability a VFX artist uses in the Unreal Engine Niagara Editor maps **100%** to `.ndsl`:

| Layer | Full Coverage |
|---|---|
| **Assets** | Blank-to-complete `UNiagaraSystem`, standalone `UNiagaraEmitter`, and standalone `UNiagaraScript` (`Module` / `DynamicInput` / `Function`) |
| **Inheritance & Versioning** | `(inherits ...)` emitter inheritance, parent input/switch/setting overrides, reset-to-default, non-exposed `:version "Major.Minor"` |
| **Stacks & Ordering** | `SystemSpawn`, `SystemUpdate`, `EmitterSpawn`, `EmitterUpdate`, `ParticleSpawn`, `ParticleUpdate` — add, edit, toggle, remove, in-place reorder |
| **Values & Expressions** | Scalars, vectors, HDR colors, enums, asset/material paths, cubic float & HDR `color-curve`s, `link`, nested `dynamic`, inline `hlsl`, Data Interfaces, Data Channels |
| **2D Node Graphs** | **100% of all Unreal Engine `UNiagaraNode` classes** in Scratch Pads & standalone Scripts: `Input`, `MapGet`, `MapSet`, `MapFor`, `MapForContinue`, `MapForIndex`, multi-line `CustomHlsl`, `Op`, `FunctionCall` (`:di-func`), `If`, `StaticSwitch`, `Select`, `UsageSelector`, `SimTargetSelector`, `Convert`, `OutputTag`, `ReadDataSet`, `WriteDataSet`, `Output` |
| **Stateless Emitters (UE 5.7+)** | `:mode "Stateless"` lightweight emitters, `spawn-info`, module stacks, all 12 `FNiagaraDistribution*` subclasses (zero Engine `Internal/` headers; gracefully gated on UE 5.3–5.6) |
| **Advanced FX** | Cross-emitter **Event Handlers**, **GPU Simulation Stages**, `user-vars`, `SetParams`, all Renderer types (Sprite, Ribbon, Mesh, Light, Component, Decal, etc.) |
| **Editor & Git** | Persistent non-compiled `;` comments, live editor refresh, `Ctrl+Z` Undo, optimistic `Revision` locks, atomic rollback, automatic `.ndsl` Git mirroring |

<sub>Materials stay in UE's Material Editor and are referenced by asset path. Every concrete `UNiagaraNode` subclass in Unreal Engine 5.3–5.9 is bidirectionally supported with zero omitted node types; `(opaque ...)` exists solely as a forward-compatibility safety net for third-party C++ or future engine nodes.</sub>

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

## Toolset API

Exposed identically to **MCP**, **Python**, and **Blueprint** (full reference in [`Plugins/NiagaraDslToolset/README.md`](./Plugins/NiagaraDslToolset/README.md)):

| Group | Functions |
|---|---|
| **Create** | `CreateSystem`, `CreateEmitter`, `CreateScript` |
| **Read & Edit** | `Read` (full or scoped), `Write`, `Edit` (`Revision`-locked), `Docs`, `Schema` |
| **Verify & Diff** | `Compile` (`bWaitForGPUShaders`), `Diff` |
| **Git Mirror** | `ExportToFile`, `ImportFromFile`, `SyncFolderToDisk`, `SetDiskSyncOptions` |

## Battle-Tested Across 4 Real UE Versions (`v1.2.0`)

Every core scenario below is verified automatically on real **UE 5.3, UE 5.7, UE 5.8, and UE 5.9** installations (`0` errors, clean standalone `RunUAT BuildPlugin` packaging on all 4 engines):

- **Full System Round-Trip & Safety Rollback** — Creates a complete system from scratch (User variables, nested Dynamic Inputs, inline HLSL, cubic float curves, HDR color curves, renderers), verifies **byte-for-byte identical Read → Write round-trip**, applies surgical edits, and confirms invalid nodes roll back cleanly without dirtying the asset.
- **Complex Mechanics & In-Place Reordering** — Verifies full-type User variables (Material, StaticMesh, Curve, Data Channel), cross-emitter Event Handlers (`DeathEvent` triggering secondary bursts), multi-stage GPU Simulation Stages, and **in-place module reordering without breaking node GUIDs**.
- **2D Scratch Pads & Broken-HLSL Rollback** — Authors a custom multi-line `CustomHlsl` 2D node graph from text and mounts it into an emitter; injects a syntax error into HLSL and confirms the compile gate rejects it and restores the exact original graph byte-for-byte.
- **100% `UNiagaraNode` 2D Graph Coverage** — Authors, compiles, and byte-identically round-trips all remaining UE 2D node types (`Convert` break/make wiring, `Select`, `UsageSelector`, `SimTargetSelector`, `OutputTag`, `MapFor` / `MapForContinue` / `MapForIndex`, and `WriteDataSet` / `ReadDataSet` event payloads) with **zero `(opaque ...)` fallback nodes**.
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
