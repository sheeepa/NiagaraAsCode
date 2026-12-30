<p align="center">
  <img src="Plugins/NiagaraDslToolset/Resources/Icon128.png" width="96" height="96" alt="NiagaraAsCode Icon" />
</p>

<h1 align="center">NiagaraAsCode (<code>NiagaraDslToolset</code>)</h1>

<p align="center">
  <strong>English</strong> | <a href="./README.zh-CN.md"><strong>简体中文</strong></a>
</p>

<p align="center">
  <a href="https://github.com/sheeepa/NiagaraAsCode/releases/tag/v1.0.0"><img src="https://img.shields.io/badge/release-v1.0.0-2ea44f?style=flat-square" alt="Release v1.0.0" /></a>
  <img src="https://img.shields.io/badge/Unreal%20Engine-5.9%2B-0e1128?style=flat-square&logo=unrealengine" alt="Unreal Engine 5.9+" />
  <img src="https://img.shields.io/badge/Architecture-Native%20GraphDsl%20%2B%20MCP-5c4ee5?style=flat-square" alt="Native GraphDsl + MCP" />
  <img src="https://img.shields.io/badge/Stock%20Corpus-116%2F116%20Verified-007ec6?style=flat-square" alt="116/116 Stock Corpus Verified" />
  <a href="./LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue?style=flat-square" alt="MIT License" /></a>
</p>

<p align="center">
  <strong>Native Unreal Engine 5.9 <code>GraphDsl</code> + <code>MCP</code> plugin for 1:1 bidirectional Niagara VFX ↔ Text DSL authoring, surgical editing, compiling, and Git <code>.ndsl</code> code review.</strong>
</p>

<p align="center">
  <em>UE 5.9 原生 Niagara 文本化双向编译器与 MCP 工具集——完整覆盖人类在 Niagara 编辑器中的全流程编写能力，让 AI 像写代码一样创建、读取、局部修改、编译验收与 Git 审查特效。</em>
</p>

---

## Why NiagaraAsCode?

Unreal Engine's Niagara VFX assets live inside opaque binary `.uasset` files:
- **AI agents cannot read, diff, or surgically edit them** — driving Niagara one node at a time over ad-hoc Python/MCP wrappers takes dozens of brittle API calls and still loses round-trip fidelity.
- **Teams cannot code-review VFX in Git** — binary diffs hide what changed inside stacks, curves, HLSL nodes, or emitter inheritance.

**NiagaraAsCode solves this at the root** by translating UE 5.9 Niagara assets into clean, deterministic, human- and AI-readable **`.ndsl` text code** with **1:1 lossless bidirectional round-tripping**:
- **AI works at full code speed** — reading, authoring, refactoring, and debugging Niagara directly in text.
- **VFX artists stay in Unreal Editor** — `.uasset` remains the live truth source, open Niagara Editor windows refresh immediately, standard `Ctrl+Z` Undo works out of the box, and saving automatically updates the `.ndsl` mirror on disk for Git PR review.

---

## 5 Core Highlights

1. **Built on UE 5.9's Official Native Foundation (`GraphDsl` + `ToolsetRegistry` + Built-In `MCP`)**
   Not an external fragile wrapper — built directly on Epic's native UE 5.9 `GraphDsl` and built-in `ModelContextProtocol` architecture (sharing the same grammar, optimistic `Revision` concurrency locks, surgical `Edit`, and transactional Undo pipeline as Epic's `BlueprintDslToolset`).
2. **Full Niagara Editor Authoring Parity — Everything a Human Authors in Niagara, Covered in Text**
   Not just simple emitter shells: full coverage across `UNiagaraSystem`, standalone `UNiagaraEmitter` templates & inheritance, standalone `UNiagaraScript` modules/functions/dynamic inputs, **UE 5.9 Stateless/Lightweight Emitters**, **2D Scratch Pad & Script graphs with multi-line `CustomHlsl`**, **compile-time `StaticSwitch`**, **Event Handlers**, **GPU Simulation Stages**, **in-place module/stage reordering**, **all parameter/curve/DI/Data Channel types**, and **script version preservation**.
3. **Zero-Corruption Transactional Safety Net (Auto-Rollback + GPU Compile Check)**
   Every `Write` and `Edit` runs inside a guarded transaction: if an AI writes invalid HLSL, misspells a pin, or triggers any VM/GPU compile regression, NiagaraAsCode **atomically rolls the asset back to its exact clean state** and returns structured diagnostics so the AI can self-correct immediately.
4. **Persistent Non-Compiled `;` Comments + Native Git PR Code Review**
   Write normal `;` comments directly in `.ndsl` — persisted inside UE editor metadata (`NodeComment` / `StackNote` / `ScriptMetaData`) with **zero HLSL/VM runtime overhead**, surviving every read/write/save cycle byte-identically. Every `.uasset` save auto-exports a deterministic UTF-8 `.ndsl` file for clean Git diffs (plus optional live disk-to-UE reverse file watching).
5. **Turnkey Setup + Bundled AI Agent Skill**
   Ships with a portable, battle-tested [`niagara-as-code`](./Plugins/NiagaraDslToolset/Skills/niagara-as-code/SKILL.md) skill (drop straight into Antigravity, Claude Code, Cursor, etc.) so your AI knows exact MCP `camelCase` signatures, `Schema` discovery, `.ndsl` syntax, pitfalls, and verification loops from minute one.

---

## Full Niagara Editor Authoring Coverage

> **Design Goal:** Everything a human VFX engineer authors inside the UE 5.9 Niagara Editor is directly expressible, readable, and editable in `.ndsl` text — **no hidden "UI-only" wall**.

| Authoring Layer | What You & AI Can Author in `.ndsl` | Status |
|---|---|:-:|
| **All 3 Core Asset Types** | Blank-to-complete `UNiagaraSystem`, standalone `UNiagaraEmitter` templates, and standalone `UNiagaraScript` (`Module` / `DynamicInput` / `Function`) — zero starter templates required | ✅ |
| **Inheritance & Modular Reuse** | Parent-child `(inherits ...)` emitter inheritance, overriding parent module inputs/switches/settings, resetting overrides, and preserving non-exposed script versions (`:version "Major.Minor"`) | ✅ |
| **Full Stack & Execution Order** | `SystemSpawn`, `SystemUpdate`, `EmitterSpawn`, `EmitterUpdate`, `ParticleSpawn`, `ParticleUpdate` — add, configure, enable/disable, delete, and **in-place reorder** modules & simulation stages | ✅ |
| **All Value & Expression Modes** | Scalars, vectors, HDR colors, booleans, enums, asset/material paths, cubic/auto-tangent float & HDR `color-curve`s, parameter bindings (`link`), nested `dynamic` inputs, inline `hlsl` expressions, Data Interfaces, and Niagara Data Channels | ✅ |
| **Full 2D Node Graph Authoring** | Embedded **Scratch Pads** (on Systems & standalone Emitters) + standalone `UNiagaraScript` 2D graphs: `Input`, `MapGet`, `MapSet`, **multi-line `CustomHlsl`**, `Op`, `FunctionCall` (including Data Interface member functions `:di-func`), `If`, **compile-time `StaticSwitch`**, and `Output` | ✅ |
| **UE 5.9 Stateless Emitters** | Native `:mode "Stateless"` lightweight emitters, `spawn-info`, module stacks, and all 12 `FNiagaraDistribution*` subclasses (zero Engine `Internal/` header hacks) | ✅ |
| **Advanced Production FX** | Cross-emitter **Event Handlers** (`DeathEvent`, `CollisionEvent`, `LocationEvent`, etc.), **GPU Simulation Stages** (`SimStage` iteration sources & stacks), **User Parameters** (`user-vars`), `SetParams`, and all Renderer types (Sprite, Ribbon, Mesh, Light, Component, Decal, etc.) | ✅ |
| **Human Workflow & Metadata** | Persistent non-compiled `;` comments (system / emitter / stage / module / Scratch Pad node), real-time Niagara Editor refresh, `Ctrl+Z` Undo, optimistic `Revision` locking, atomic rollback, and automatic Git `.ndsl` mirroring | ✅ |

<sub><em>Scope note: Material graph authoring itself stays in UE's Material Editor — NiagaraAsCode references any Material / MaterialInstance asset path directly. Rare legacy opaque graph nodes are preserved safely as read-only opaque forms so assets never lose data on round-trip.</em></sub>

---

## See `.ndsl` in Action

Here is a real UE 5.9-verified Niagara system (`NS_Gym_Sparks.ndsl`) — complete with User parameters, determinism settings, nested Dynamic Inputs, inline HLSL drag, cubic float curves, HDR color curves, and a velocity-aligned Sprite Renderer in **31 lines of clean text**:

```lisp
; CPU Sparks with User parameters, inline HLSL drag, and HDR color curve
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
<summary><strong>Click to view a 2D Scratch Pad with multi-line CustomHlsl (<code>NS_Gym_ScratchPad_Vortex.ndsl</code>)</strong></summary>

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

Browse all 9 live-verified UE 5.9 Feature Gym examples in [`NiagaraDsl/FeatureGym/`](./NiagaraDsl/FeatureGym/):
- [`NS_Gym_Sparks.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Sparks.ndsl) — CPU sparks, UserVars, inline HLSL drag, cubic float & HDR color curves
- [`NS_Gym_Fireworks_Event.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Fireworks_Event.ndsl) — Cross-emitter `DeathEvent` → `Burst` event handler chain
- [`NS_Gym_ScratchPad_Vortex.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_ScratchPad_Vortex.ndsl) — Embedded Scratch Pad with multi-line `CustomHlsl` vortex force
- [`NS_Gym_Stateless_FastMotes.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Stateless_FastMotes.ndsl) — UE 5.9 Stateless / Lightweight emitter
- [`NM_Gym_OrbitPulse.ndsl`](./NiagaraDsl/FeatureGym/Library/NM_Gym_OrbitPulse.ndsl) — Standalone `UNiagaraScript` module with compile-time `StaticSwitch`
- [`NS_Gym_Inherited_Orbits.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Inherited_Orbits.ndsl) — Multi-emitter inheritance overriding parent `StaticSwitch`

---

## Complete Tool Surface (`NiagaraDslToolset.NiagaraDslToolset`)

All 14 tools are exposed simultaneously to **UE 5.9 MCP**, **Python**, and **Blueprint**:

| Category | Tools | Purpose |
|---|---|---|
| **Create from Scratch** | `CreateSystem` · `CreateEmitter` · `CreateScript` | Create blank `UNiagaraSystem`, standalone `UNiagaraEmitter` (blank or inheriting parent), or standalone `UNiagaraScript` (`Module` / `DynamicInput` / `Function`) |
| **Read, Write & Inspect** | `Read` · `Write` · `Edit` · `Docs` · `Schema` | Scoped reading (`""`, `"system"`, `"emitter/<Name>"`, `"scratch-pad/<Name>"`), transactional upsert `Write`, concurrency-locked surgical `Edit`, live `Docs`, and exact parameter/enum/StaticSwitch `Schema` lookup (including Stateless modules) |
| **Compile & Diff** | `Compile` · `Diff` | Synchronous VM + GPU Compute Shader compilation verification (`bWaitForGPUShaders=true`) and canonical semantic line diff between any two Niagara assets |
| **Git `.ndsl` Mirroring** | `ExportToFile` · `ImportFromFile` · `SyncFolderToDisk` · `SetDiskSyncOptions` | Deterministic UTF-8 `.ndsl` disk export, transactional import (auto-creating missing assets), batch folder sync, auto-export on `.uasset` save, and optional debounced live file watcher |

---

## Production Verification (`v1.0.0`)

| Verification Gate | Result |
|---|---|
| **UE Automation Tests (`Automation RunTests NiagaraDsl.`)** | **6/6 suites PASS**, 0 errors, 0 warnings |
| **UE 5.9 Stock Niagara Corpus Stress Test (116 built-in assets)** | **116/116 Read (100% zero crashes)**; **76/76 Systems & Emitters** byte-idempotent on 1st copy round-trip |
| **Standalone Packaging (`RunUAT BuildPlugin -TargetPlatforms=Win64 -StrictIncludes`)** | **BUILD SUCCESSFUL** (`-NoPCH -NoSharedPCH -DisableUnity`, 0 errors) |
| **Live UE 5.9 MCP End-to-End Test** | Verified `Docs`, `Schema`, `CreateScript`, `CreateEmitter`, `CreateSystem`, `Read`, `Write`, `Edit`, intentional broken-HLSL **atomic rollback**, GPU `Compile`, `Diff`, `ExportToFile`, and `ImportFromFile` |

---

## Quick Start (3 Minutes)

1. **Install the Plugin**
   Download [`NiagaraDslToolset-UE5.9-v1.0.0.zip`](https://github.com/sheeepa/NiagaraAsCode/releases/download/v1.0.0/NiagaraDslToolset-UE5.9-v1.0.0.zip) (or copy [`Plugins/NiagaraDslToolset/`](./Plugins/NiagaraDslToolset/)) into `<YourUE59Project>/Plugins/`, enable **Niagara DSL Toolset**, and build your UE 5.9 Editor target.
2. **Launch UE 5.9 with Built-In MCP**
   ```powershell
   UnrealEditor.exe "Path/To/YourProject.uproject" -ModelContextProtocolPort=8000
   ```
   Connect your MCP client to `http://127.0.0.1:8000/mcp` → discover toolset **`NiagaraDslToolset.NiagaraDslToolset`** (all MCP JSON arguments use `camelCase`; full reference in [`Plugins/NiagaraDslToolset/README.md`](./Plugins/NiagaraDslToolset/README.md)).
3. **Install the Bundled AI Skill**
   Copy [`Plugins/NiagaraDslToolset/Skills/niagara-as-code/`](./Plugins/NiagaraDslToolset/Skills/niagara-as-code/) into `<YourProject>/.agents/skills/niagara-as-code/` (or your global agent skills folder).

---

## Repository Layout

| Path | Description |
|---|---|
| [`Plugins/NiagaraDslToolset/`](./Plugins/NiagaraDslToolset/README.md) | Standalone UE 5.9 Editor plugin (`v1.0.0`, MIT) — drop directly into any UE 5.9 project's `Plugins/` folder |
| [`Plugins/NiagaraDslToolset/Skills/niagara-as-code/`](./Plugins/NiagaraDslToolset/Skills/niagara-as-code/SKILL.md) | Portable AI Agent Skill teaching exact MCP calls, `.ndsl` grammar, pitfalls, and Git sync |
| [`NiagaraDsl/FeatureGym/`](./NiagaraDsl/FeatureGym/) | Auto-mirrored Git-reviewable `.ndsl` files for all 9 Feature Gym assets |
| [`Content/FeatureGym/`](./Content/FeatureGym/) | Ready-to-play `L_NiagaraGym` UE 5.9 showcase level (7 Systems + 1 StaticSwitch Module + 1 Inheritable Emitter) |
| [`Tools/`](./Tools/) | Feature Gym builder (`build_feature_gym.py`) & 116-asset UE 5.9 stock corpus stress test (`stress_test_stock_niagara.py`) |
| [`docs/NiagaraDsl/`](./docs/NiagaraDsl/) | Technical architecture, feature matrix, and mental-model documentation |

---

## Requirements & License

- **Unreal Engine 5.9+** (Editor plugin using built-in `Niagara`, `GraphDsl`, `ToolsetRegistry`, and `ModelContextProtocol`)
- **License**: MIT — see [LICENSE](./LICENSE).
