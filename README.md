<p align="center">
  <img src="Plugins/NiagaraDslToolset/Resources/Icon128.png" width="84" height="84" alt="NiagaraAsCode" />
</p>

<h1 align="center">NiagaraAsCode</h1>

<p align="center">
  <strong>Bidirectional text compiler for Unreal Engine Niagara.</strong><br/>
  Write Niagara like code. Diff VFX like software.
</p>

<p align="center">
  <a href="https://github.com/sheeepa/NiagaraAsCode/releases"><img src="https://img.shields.io/badge/version-v1.1.0-2ea44f?style=flat-square" alt="v1.1.0" /></a>
  <img src="https://img.shields.io/badge/UE-5.3%20--%205.9%2B-111827?style=flat-square" alt="UE 5.3 - 5.9+" />
  <a href="./LICENSE"><img src="https://img.shields.io/badge/license-MIT-3b82f6?style=flat-square" alt="MIT" /></a>
</p>

<p align="center">
  <strong>English</strong> &nbsp;·&nbsp; <a href="./README.zh-CN.md">简体中文</a>
</p>

---

> Binary `.uasset` files trap VFX inside point-and-click editors — invisible to Git, unreadable to AI.
>
> **NiagaraAsCode breaks Niagara out of the black box.** One plugin compiles live **Unreal Engine 5.3 – 5.9+** Niagara assets into clean, deterministic `.ndsl` text and writes changes straight back 1:1. Everything a VFX artist authors in the Niagara Editor is now writable as code, refactorable by AI at full speed, and reviewable line by line in Git.

- **One plugin across UE 5.3 – 5.9+, zero friction** — Auto-detects your engine at build time: runs on Epic's native `GraphDsl` + built-in MCP on **UE 5.9+**, and seamlessly switches to our standalone MIT DSL core + embedded Streamable HTTP `/mcp` server on **UE 5.3 – 5.8**. Same `.ndsl` grammar, same `http://127.0.0.1:8000/mcp` endpoint, zero manual switches.
- **Native editor integration, zero brittle hacks** — Instant Niagara Editor ViewModel refresh and full `Ctrl+Z` Undo across every supported engine version.
- **Atomic rollback, zero broken assets** — Every write validates VM + GPU shaders; one bad line of HLSL rolls back cleanly so AI fixes it on the spot.
- **Artists keep the Editor. AI runs at code speed.** — `.uasset` stays the live source of truth; saving auto-mirrors deterministic UTF-8 `.ndsl` files to disk for clean PR diffs (plus an optional live disk watcher).
- **Persistent `;` comments, zero runtime cost** — Stored in UE editor metadata (`NodeComment` / `StackNote` / `ScriptMetaData`), stripped from compiled bytecode, preserved across every round-trip.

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

## Full Niagara Editor Coverage

No half-measures. Every authoring operation available in the Unreal Engine Niagara Editor maps 1:1 to `.ndsl`:

| Layer | Full Coverage |
|---|---|
| **Assets** | Blank-to-complete `UNiagaraSystem`, standalone `UNiagaraEmitter`, and standalone `UNiagaraScript` (`Module` / `DynamicInput` / `Function`) |
| **Inheritance & Versioning** | `(inherits ...)` emitter inheritance, parent input/switch/setting overrides, reset-to-default, non-exposed `:version "Major.Minor"` |
| **Stacks & Ordering** | `SystemSpawn`, `SystemUpdate`, `EmitterSpawn`, `EmitterUpdate`, `ParticleSpawn`, `ParticleUpdate` — add, edit, toggle, remove, in-place reorder |
| **Values & Expressions** | Scalars, vectors, HDR colors, enums, asset/material paths, cubic float & HDR `color-curve`s, `link`, nested `dynamic`, inline `hlsl`, Data Interfaces, Data Channels |
| **2D Node Graphs** | System & Emitter **Scratch Pads** and standalone **Scripts**: `Input`, `MapGet`, `MapSet`, multi-line `CustomHlsl`, `Op`, `FunctionCall` (`:di-func`), `If`, `StaticSwitch`, `Output` |
| **Stateless Emitters (UE 5.7+)** | `:mode "Stateless"` lightweight emitters, `spawn-info`, module stacks, all 12 `FNiagaraDistribution*` subclasses (zero Engine `Internal/` headers; gracefully gated on UE 5.3–5.6) |
| **Advanced FX** | Cross-emitter **Event Handlers**, **GPU Simulation Stages**, `user-vars`, `SetParams`, all Renderer types (Sprite, Ribbon, Mesh, Light, Component, Decal, etc.) |
| **Editor & Git** | Persistent non-compiled `;` comments, live editor refresh, `Ctrl+Z` Undo, optimistic `Revision` locks, atomic rollback, automatic `.ndsl` Git mirroring |

<sub>Materials stay in UE's Material Editor and are referenced by asset path; rare legacy opaque nodes are preserved safely on round-trip.</sub>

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

## Proof in Numbers (`v1.1.0`)

- **4 Real UE Versions Verified (`UE 5.3` / `UE 5.7` / `UE 5.8` / `UE 5.9`)** — **24 / 24** UE Automation Test suites passing (`6/6` on every version, `0` errors).
- **Standalone Packaging Green** — `RunUAT BuildPlugin` passing on all 4 engines (`-StrictIncludes` verified on UE 5.7, UE 5.8, and UE 5.9).
- **Live HTTP `/mcp` E2E Verified** — Full `initialize` → `tools/list` → `CreateSystem` → `Write` → `Read` → `Edit` → broken-HLSL rollback (`isError: true`) → GPU `Compile` → `ExportToFile` verified live on **UE 5.3**, **UE 5.8** (embedded MCP), and **UE 5.9** (native MCP).
- **116 / 116 Stock Corpus** — All 116 built-in UE 5.9 Niagara assets read cleanly; **76 / 76** Systems & Emitters byte-idempotent on first round-trip.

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
