<p align="center">
  <img src="Plugins/NiagaraDslToolset/Resources/Icon128.png" width="80" height="80" alt="NiagaraAsCode" />
</p>

<h1 align="center">NiagaraAsCode</h1>

<p align="center">
  Lossless bidirectional Niagara ↔ text DSL compiler and native MCP toolset for Unreal Engine 5.9.
</p>

<p align="center">
  <a href="https://github.com/sheeepa/NiagaraAsCode/releases/tag/v1.0.0"><img src="https://img.shields.io/badge/release-v1.0.0-2ea44f?style=flat-square" alt="v1.0.0" /></a>
  <img src="https://img.shields.io/badge/UE-5.9%2B-111827?style=flat-square" alt="UE 5.9+" />
  <a href="./LICENSE"><img src="https://img.shields.io/badge/license-MIT-3b82f6?style=flat-square" alt="MIT" /></a>
</p>

<p align="center">
  <strong>English</strong> &nbsp;·&nbsp; <a href="./README.zh-CN.md">简体中文</a>
</p>

---

**NiagaraAsCode** (`NiagaraDslToolset`) compiles UE 5.9 Niagara assets into deterministic `.ndsl` text and writes edits straight back into live `.uasset` files.

Built directly on Epic's UE 5.9 `GraphDsl`, `ToolsetRegistry`, and built-in `ModelContextProtocol` (the same native foundation as `BlueprintDslToolset`), it gives AI agents full text-level control over Niagara while artists keep working normally in Unreal Editor:

- **Live truth source** — `.uasset` stays authoritative; edits refresh open Niagara Editor windows immediately and support `Ctrl+Z` Undo.
- **Transactional safety** — every write compiles and validates VM + GPU shaders; any parse or compile error rolls back atomically.
- **Git-ready `.ndsl` mirrors** — saving in UE automatically updates a deterministic UTF-8 `.ndsl` file on disk for line-by-line PR review (optional live disk watcher included).
- **Persistent `;` comments** — stored in UE editor metadata (`NodeComment` / `StackNote` / `ScriptMetaData`) with zero compiled bytecode impact.

> [!NOTE]
> **Engine Compatibility:** `v1.0.0` targets **Unreal Engine 5.9+** via Epic's native `GraphDsl` and built-in MCP. Support for **earlier UE 5 versions** is actively in development and coming soon.

## Example

Real UE 5.9 output from [`NS_Gym_Sparks.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Sparks.ndsl):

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
<summary>2D Scratch Pad with multi-line <code>CustomHlsl</code> (<code>NS_Gym_ScratchPad_Vortex.ndsl</code>)</summary>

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

More live examples in [`NiagaraDsl/FeatureGym/`](./NiagaraDsl/FeatureGym/) (events, Stateless emitters, `StaticSwitch` modules, emitter inheritance).

## Full Niagara Editor Coverage

Every authoring capability available in the UE 5.9 Niagara Editor maps 1:1 to `.ndsl`:

| Layer | Coverage |
|---|---|
| **Assets** | Blank-to-complete `UNiagaraSystem`, standalone `UNiagaraEmitter`, and standalone `UNiagaraScript` (`Module` / `DynamicInput` / `Function`) |
| **Inheritance & Versioning** | `(inherits ...)` emitter inheritance, parent input/switch/setting overrides, reset-to-default, non-exposed `:version "Major.Minor"` |
| **Stacks & Ordering** | `SystemSpawn`, `SystemUpdate`, `EmitterSpawn`, `EmitterUpdate`, `ParticleSpawn`, `ParticleUpdate` — add, configure, toggle, delete, in-place reorder |
| **Values & Expressions** | Scalars, vectors, HDR colors, enums, asset/material paths, cubic float & HDR `color-curve`s, `link`, nested `dynamic`, inline `hlsl`, Data Interfaces, Data Channels |
| **2D Node Graphs** | System & Emitter **Scratch Pads** and standalone **Scripts**: `Input`, `MapGet`, `MapSet`, multi-line `CustomHlsl`, `Op`, `FunctionCall` (`:di-func`), `If`, `StaticSwitch`, `Output` |
| **UE 5.9 Stateless** | `:mode "Stateless"` lightweight emitters, `spawn-info`, module stacks, all 12 `FNiagaraDistribution*` subclasses (zero Engine `Internal/` headers) |
| **Advanced FX** | Cross-emitter **Event Handlers**, **GPU Simulation Stages**, `user-vars`, `SetParams`, all Renderer types (Sprite, Ribbon, Mesh, Light, Component, Decal, etc.) |
| **Collaboration** | Persistent non-compiled `;` comments, live editor refresh, `Ctrl+Z` Undo, optimistic `Revision` locks, atomic rollback, automatic `.ndsl` Git mirroring |

<sub>Materials remain authored in UE's Material Editor and are referenced by asset path; rare legacy opaque graph nodes are preserved safely on round-trip.</sub>

## Quick Start

1. **Install plugin** — Download [`NiagaraDslToolset-UE5.9-v1.0.0.zip`](https://github.com/sheeepa/NiagaraAsCode/releases/download/v1.0.0/NiagaraDslToolset-UE5.9-v1.0.0.zip) (or copy [`Plugins/NiagaraDslToolset/`](./Plugins/NiagaraDslToolset/)) into `<Project>/Plugins/`, enable **Niagara DSL Toolset**, and build your Editor target.
2. **Start UE 5.9 MCP** — Launch Unreal Editor with built-in MCP enabled:
   ```powershell
   UnrealEditor.exe "Path/To/YourProject.uproject" -ModelContextProtocolPort=8000
   ```
   Connect your MCP client to `http://127.0.0.1:8000/mcp` and use toolset **`NiagaraDslToolset.NiagaraDslToolset`** (all MCP arguments use `camelCase`).
3. **Add the AI skill (optional)** — Copy [`Plugins/NiagaraDslToolset/Skills/niagara-as-code/`](./Plugins/NiagaraDslToolset/Skills/niagara-as-code/) into your agent's skills folder so it has the exact grammar, `Schema` workflow, and verification steps.

## Toolset Surface

Exposed identically to **UE 5.9 MCP**, **Python**, and **Blueprint** (details in [`Plugins/NiagaraDslToolset/README.md`](./Plugins/NiagaraDslToolset/README.md)):

| Group | Functions |
|---|---|
| **Create** | `CreateSystem`, `CreateEmitter`, `CreateScript` |
| **Read & Edit** | `Read` (full or scoped), `Write`, `Edit` (`Revision`-locked), `Docs`, `Schema` |
| **Verify & Diff** | `Compile` (`bWaitForGPUShaders`), `Diff` |
| **Git Mirror** | `ExportToFile`, `ImportFromFile`, `SyncFolderToDisk`, `SetDiskSyncOptions` |

## Verification (`v1.0.0`)

- **Automation tests** (`Automation RunTests NiagaraDsl.`): `6/6` suites passing, `0` errors, `0` warnings.
- **UE 5.9 stock corpus** (116 built-in Niagara assets): `116/116` read cleanly; `76/76` Systems & Emitters byte-idempotent on first round-trip.
- **Standalone packaging** (`RunUAT BuildPlugin -TargetPlatforms=Win64 -StrictIncludes`): clean build with `-NoPCH -NoSharedPCH -DisableUnity`.
- **Live MCP E2E**: verified full create → read → edit → broken-HLSL atomic rollback → GPU compile → diff → disk export/import cycle.

## Repository Layout

| Path | Contents |
|---|---|
| [`Plugins/NiagaraDslToolset/`](./Plugins/NiagaraDslToolset/) | Standalone UE 5.9 Editor plugin (source, icon, docs, bundled AI skill) |
| [`NiagaraDsl/FeatureGym/`](./NiagaraDsl/FeatureGym/) | Mirrored `.ndsl` files for 9 Feature Gym assets |
| [`Content/FeatureGym/`](./Content/FeatureGym/) | Playable `L_NiagaraGym` UE 5.9 showcase level |
| [`Tools/`](./Tools/) | Feature Gym builder & 116-asset stock corpus stress test |
| [`docs/NiagaraDsl/`](./docs/NiagaraDsl/) | Architecture notes, feature matrix, and design docs |

---

MIT License — see [LICENSE](./LICENSE).
