<p align="center">
  <img src="Plugins/NiagaraDslToolset/Resources/Icon128.png" width="96" height="96" alt="NiagaraAsCode Icon" />
</p>

<h1 align="center">NiagaraAsCode (<code>NiagaraDslToolset</code>)</h1>

<p align="center">
  <strong>Native Unreal Engine 5.9 GraphDsl + MCP plugin for 1:1 bidirectional Niagara VFX ↔ Text DSL authoring, editing, compiling, and Git <code>.ndsl</code> code review.</strong>
</p>

<p align="center">
  <em>UE 5.9 原生 Niagara 文本化双向编译器与 MCP 工具集——让 AI 像写代码一样完整创建、读取、局部修改、编译回滚与 Git 审查 Niagara 特效。</em>
</p>

---

## Highlights

- **Built on UE 5.9 Official Foundations**: Extends Epic's native `GraphDsl` + `ToolsetRegistry` + built-in `ModelContextProtocol`, matching UE 5.9's `BlueprintDslToolset` / `AnimBlueprintDslToolset` grammar, `Revision` concurrency locking, and transactional undo pipeline.
- **Artists & AI Work Side-by-Side Safely**: `.uasset` stays the live UE truth source—edits refresh open Niagara Editor windows immediately, support `Ctrl+Z` Undo, auto-rollback on any parse/HLSL/VM compile regression, and auto-mirror deterministic UTF-8 `.ndsl` files on `.uasset` save for clean Git PR diffs.
- **Full UE 5.9 Niagara Depth**:
  - `UNiagaraSystem`, standalone `UNiagaraEmitter` templates & `(inherits ...)` inheritance, and standalone `UNiagaraScript` (`Module` / `DynamicInput` / `Function`).
  - **UE 5.9 Stateless / Lightweight Emitters** (`:mode "Stateless"`, `spawn-info`, all 12 `FNiagaraDistribution*` subclasses, zero Engine `Internal/` headers).
  - **Scratch Pad & Standalone 2D Graphs** (`Input`, `MapGet`, `MapSet`, multi-line `CustomHlsl`, `Op`, `FunctionCall` including Data Interface member functions, `If`, `StaticSwitch`, `Output`).
  - **Event Handlers**, **GPU Simulation Stages**, **in-place non-inherited module/stage reordering**, **full-type UserVars / SetParams / Niagara Data Channels**, and **script version preservation** (`:version "Major.Minor"`).
  - **Persistent Non-Compiled `;` Comments**: Stored in UE editor metadata (`NodeComment` / `StackNote` / `ScriptMetaData`) with zero impact on compiled HLSL/VM bytecode.
  - **Bundled AI Agent Skill**: Drop-in [`niagara-as-code`](./Plugins/NiagaraDslToolset/Skills/niagara-as-code/SKILL.md) skill ready for Antigravity, Claude Code, Cursor, etc.

---

## Repository Layout

| Path | Description |
|---|---|
| [`Plugins/NiagaraDslToolset/`](./Plugins/NiagaraDslToolset/README.md) | Standalone UE 5.9 Editor plugin (`v1.0.0`, MIT) — copy directly into any UE 5.9 project's `Plugins/` folder |
| [`Plugins/NiagaraDslToolset/Skills/niagara-as-code/`](./Plugins/NiagaraDslToolset/Skills/niagara-as-code/SKILL.md) | Bundled AI Agent Skill teaching exact MCP calls, `.ndsl` grammar, pitfalls, and Git sync |
| [`NiagaraDsl/FeatureGym/`](./NiagaraDsl/FeatureGym/) | Auto-mirrored Git-reviewable `.ndsl` files for all 9 Feature Gym assets |
| [`Content/FeatureGym/`](./Content/FeatureGym/) | Ready-to-play `L_NiagaraGym` UE 5.9 showcase level (7 Systems + 1 StaticSwitch Module + 1 Inheritable Emitter) |
| [`Tools/`](./Tools/) | Feature Gym builder (`build_feature_gym.py`) & 116-asset UE 5.9 stock corpus stress test (`stress_test_stock_niagara.py`) |
| [`docs/NiagaraDsl/`](./docs/NiagaraDsl/) | Technical architecture, feature matrix, and mental-model documentation |

---

## Quick Start (3 Minutes)

1. **Install the Plugin**: Copy `Plugins/NiagaraDslToolset` into `<YourUE59Project>/Plugins/`, enable **Niagara DSL Toolset**, and build your Editor target.
2. **Launch UE 5.9 with Built-In MCP**:
   ```powershell
   UnrealEditor.exe "Path/To/YourProject.uproject" -ModelContextProtocolPort=8000
   ```
   Connect your MCP client to `http://127.0.0.1:8000/mcp` → discover toolset **`NiagaraDslToolset.NiagaraDslToolset`** (all 14 functions use `camelCase` JSON parameters; full docs in [`Plugins/NiagaraDslToolset/README.md`](./Plugins/NiagaraDslToolset/README.md)).
3. **Install the AI Skill**: Copy `Plugins/NiagaraDslToolset/Skills/niagara-as-code/` into `<YourProject>/.agents/skills/niagara-as-code/` (or your global agent skills folder).

---

## Example `.ndsl` (Inheritance + StaticSwitch + Multi-Line HLSL + Stateless)

See real UE 5.9-verified examples in [`NiagaraDsl/FeatureGym/`](./NiagaraDsl/FeatureGym/):
- [`NS_Gym_Sparks.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Sparks.ndsl) — CPU sparks, UserVars, inline HLSL drag, cubic float & HDR color curves
- [`NS_Gym_Fireworks_Event.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Fireworks_Event.ndsl) — Cross-emitter `DeathEvent` → `Burst` event handler chain
- [`NS_Gym_ScratchPad_Vortex.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_ScratchPad_Vortex.ndsl) — Embedded Scratch Pad with multi-line `CustomHlsl` vortex force
- [`NS_Gym_Stateless_FastMotes.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Stateless_FastMotes.ndsl) — UE 5.9 Stateless / Lightweight emitter
- [`NM_Gym_OrbitPulse.ndsl`](./NiagaraDsl/FeatureGym/Library/NM_Gym_OrbitPulse.ndsl) — Standalone `UNiagaraScript` module with compile-time `StaticSwitch`
- [`NS_Gym_Inherited_Orbits.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Inherited_Orbits.ndsl) — Multi-emitter inheritance overriding parent `StaticSwitch`

---

## Verification Status (`v1.0.0`)

- **UE Automation Tests (`Automation RunTests NiagaraDsl.`)**: `6/6` suites passing, `0` errors, `0` warnings.
- **UE 5.9 Stock Corpus Stress Test**: `116/116` built-in Systems, Emitters, and Scripts read cleanly; `76/76` Systems & Emitters byte-idempotent on 1st copy round-trip.
- **Standalone Packaging (`RunUAT BuildPlugin -TargetPlatforms=Win64 -StrictIncludes`)**: `BUILD SUCCESSFUL` (`-NoPCH -NoSharedPCH -DisableUnity`, `0` errors).
- **Live UE 5.9 MCP E2E**: Verified live `Docs`, `Schema`, `CreateScript`, `CreateEmitter`, `CreateSystem`, `Read`, `Write`, `Edit`, atomic compile-error rollback, GPU `Compile`, `Diff`, `ExportToFile`, and `ImportFromFile`.

---

## License

MIT — see [LICENSE](./LICENSE).
