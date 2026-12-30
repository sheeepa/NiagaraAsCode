<p align="center">
  <img src="Plugins/NiagaraDslToolset/Resources/Icon128.png" width="96" height="96" alt="NiagaraAsCode Icon" />
</p>

<h1 align="center">NiagaraAsCode (<code>NiagaraDslToolset</code>)</h1>

<p align="center">
  <a href="./README.md"><strong>English</strong></a> | <strong>简体中文</strong>
</p>

<p align="center">
  <a href="https://github.com/sheeepa/NiagaraAsCode/releases/tag/v1.0.0"><img src="https://img.shields.io/badge/release-v1.0.0-2ea44f?style=flat-square" alt="Release v1.0.0" /></a>
  <img src="https://img.shields.io/badge/Unreal%20Engine-5.9%2B-0e1128?style=flat-square&logo=unrealengine" alt="Unreal Engine 5.9+" />
  <img src="https://img.shields.io/badge/Architecture-Native%20GraphDsl%20%2B%20MCP-5c4ee5?style=flat-square" alt="Native GraphDsl + MCP" />
  <img src="https://img.shields.io/badge/官方内置资产压测-116%2F116%20通过-007ec6?style=flat-square" alt="116/116 官方内置资产通过" />
  <a href="./LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue?style=flat-square" alt="MIT License" /></a>
</p>

<p align="center">
  <strong>UE 5.9 原生 <code>GraphDsl</code> + <code>MCP</code> 插件——实现 Niagara 特效与 <code>.ndsl</code> 纯文本代码的 1:1 无损双向编译、局部编辑、编译验收与 Git 代码审查。</strong>
</p>

<p align="center">
  <em>完美覆盖人类在 Niagara 编辑器中的全流程编写操作，让 AI 拥有与特效师对等的完整控制力，用纯文本高效驱动 Unreal Engine 5.9 Niagara。</em>
</p>

---

## 为什么需要 NiagaraAsCode？

在 Unreal Engine 中，Niagara 特效以二进制 `.uasset` 形式保存：
- **AI 看不懂、改不动**：纯靠 Python/MCP 逐节点调用接口，搭一个稍复杂的特效动辄几十次零散调用，既慢又极易出错，还很难做局部精确维护。
- **团队没法在 Git 里审查特效**：二进制 diff 看不出到底改了哪条曲线、哪段 HLSL 或哪个继承覆盖参数。

**NiagaraAsCode 从底层彻底打通了文本与 Niagara 资产的边界**：
- 把 UE 5.9 的 Niagara 完整编译成清晰、确定性的 **`.ndsl` 纯文本代码**，并支持 **1:1 双向无损回写**。
- **AI 像写普通代码一样直接读、写、重构和排查 Niagara**；**特效师继续在熟悉的 UE 编辑器里调节效果**——`.uasset` 始终是实时真源，改完编辑器窗口秒级刷新，支持原生 `Ctrl+Z` 撤销，保存时自动同步硬盘 `.ndsl` 供 Git PR 逐行 Review。

---

## 五大核心亮点

1. **站立在 UE 5.9 官方原生底座之上（`GraphDsl` + `ToolsetRegistry` + 内置 `MCP`）**
   不是脆弱的外部脚本拼接，而是直接基于 Epic 官方 5.9 的 `GraphDsl` 与内置 `ModelContextProtocol` 架构打造（与 UE 5.9 官方蓝图文本化插件 `BlueprintDslToolset` 同源架构），原生具备局部精准 `Edit`、并发防冲突 `Revision` 版本锁、事务性 `Ctrl+Z` 撤销与实时视口刷新。
2. **完美覆盖人类在 Niagara 编辑器中的全部编写能力**
   绝不是只能搭简单壳子的玩具——无论是 `UNiagaraSystem`、独立发射器模板 `UNiagaraEmitter` 与父子继承、独立脚本 `UNiagaraScript`，还是 **UE 5.9 Stateless 轻量发射器**、**Scratch Pad / 独立脚本 2D 节点图与多行 `CustomHlsl`**、**编译期静态开关 `StaticSwitch`**、**事件处理器（Event Handlers）**、**GPU Simulation Stages**、**模块与阶段自由重排**、**全类型参数/曲线/Data Interface/Data Channel**，**人类能在 Niagara 编辑器里编排的一切，AI 全部可以通过 `.ndsl` 文本直接控制**。
3. **写错自动原子回滚，绝不破坏工程资产**
   所有 `Write` 与 `Edit` 都在事务保护下运行：哪怕 AI 写错一行 HLSL、填错一个引脚或引发任何 VM / GPU 编译报错，插件都会**自动将资产原子回滚到修改前的干净状态**，并把结构化报错精准返回给 AI 立刻自修复；同时支持同步等待 GPU Compute Shader 编译检查。
4. **不进编译的永久 `;` 注释 + 原生 Git 特效代码审查**
   支持在 `.ndsl` 中自由编写 `;` 纯文本注释，持久化在 UE 编辑器元数据（`NodeComment` / `StackNote` / `ScriptMetaData`）中——**完全不进入 HLSL/VM 编译产物、零运行开销，且历经任意次读写保存永不丢失**。每次保存 `.uasset` 自动导出确定性 UTF-8 `.ndsl` 镜像文件，让特效改动像 C++ 代码一样接受 Git PR 审查（还可选开启硬盘修改实时热同步回 UE）。
5. **3 分钟开箱即用 + 附带专属 AI Skill**
   插件包内自带经过实机验证的 [`niagara-as-code`](./Plugins/NiagaraDslToolset/Skills/niagara-as-code/SKILL.md) AI Skill（直接复制给 Antigravity / Claude Code / Cursor 即可使用），AI 无需瞎猜语法，直接查 `Schema`、写 `.ndsl`、编译验收一条龙上手。

---

## 完美覆盖：人类能在 Niagara 编辑器里写的一切，全部文本化支持

> **核心目标：** 打破“基础属性靠文本、高级逻辑还得手动回编辑器点”的割裂，实现**人类在 UE 5.9 Niagara 编辑器中的全栈编写操作 100% 文本覆盖**。

| 编写维度 | 在 `.ndsl` 纯文本中可直接完成的操作 | 支持状态 |
|---|---|:-:|
| **三大核心资产从零创建** | 无需任何模板，直接创建并完整编写 `UNiagaraSystem`、独立发射器模板 `UNiagaraEmitter`、独立脚本 `UNiagaraScript`（`Module` / `DynamicInput` / `Function`） | ✅ |
| **发射器继承与版本管理** | 完整支持父子 `(inherits ...)` 继承体系、覆盖/重置父级模块参数与开关、保留旧版本未公开脚本版本号（`:version "Major.Minor"`） | ✅ |
| **全阶段堆栈与顺序重排** | 完整支持 `SystemSpawn`、`SystemUpdate`、`EmitterSpawn`、`EmitterUpdate`、`ParticleSpawn`、`ParticleUpdate` 的模块增删改、开关启停，以及**非继承模块/阶段的原地自由重排** | ✅ |
| **全类型数值与表达式** | 标量、向量、HDR 颜色、布尔、枚举、资产/材质路径、三次/自动切线浮点曲线与 HDR `color-curve`、参数链接（`link`）、任意多层嵌套动态输入（`dynamic`）、行内 `hlsl` 表达式、Data Interface 与 Niagara Data Channel | ✅ |
| **完整 2D 节点图编写** | 系统/独立发射器内嵌 **Scratch Pad** 与独立 `UNiagaraScript` 完整 2D 节点图：`Input`、`MapGet`、`MapSet`、**多行 `CustomHlsl`**、`Op`、`FunctionCall`（含 Data Interface 成员函数 `:di-func`）、`If`、**编译期静态开关 `StaticSwitch`**、`Output` | ✅ |
| **UE 5.9 Stateless 轻量发射器** | 原生支持 `:mode "Stateless"` 轻量级发射器、`spawn-info`、模块栈及全部 12 种 `FNiagaraDistribution*` 子类（零引擎私有头文件依赖） | ✅ |
| **高级生产级特效机制** | 跨发射器 **Event Handlers**（死亡/碰撞/位置事件链）、**GPU Simulation Stages**（自定义迭代源与堆栈排序）、**User 参数暴露（`user-vars`）**、`SetParams`、全类型渲染器（Sprite / Ribbon / Mesh / Light / Component / Decal 等） | ✅ |
| **工程协作与人机共存** | 不进编译的永久 `;` 注释（系统/发射器/阶段/模块/Scratch Pad 节点全覆盖）、打开中的编辑器实时刷新、`Ctrl+Z` 撤销、乐观并发锁、编译失败自动回滚、Git `.ndsl` 双向磁盘镜像 | ✅ |

<sub><em>边界说明：材质球着色器本身属于 UE 材质编辑器范畴，NiagaraAsCode 直接引用任意材质/材质实例路径即可；遇到极少数历史遗留冷门节点时，会自动安全保留为只读节点而不丢失资产数据。</em></sub>

---

## 一眼看懂 `.ndsl` 代码长什么样

下面是一份经过 UE 5.9 实机验证、字节级往返一致的真实 Niagara 系统（[`NS_Gym_Sparks.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Sparks.ndsl)）——仅用 **31 行清晰文本**，完整定义了 User 暴露参数、确定性随机种子、动态输入、行内 HLSL 阻力、三次浮点曲线、HDR 颜色曲线与速度对齐 Sprite 渲染器：

```lisp
; CPU 火花系统：包含 User 暴露参数、行内 HLSL 阻力与 HDR 颜色曲线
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
<summary><strong>展开查看：2D Scratch Pad 多行 CustomHlsl 节点图示例（<code>NS_Gym_ScratchPad_Vortex.ndsl</code>）</strong></summary>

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

更多实机验证的 Feature Gym 案例见 [`NiagaraDsl/FeatureGym/`](./NiagaraDsl/FeatureGym/)：
- [`NS_Gym_Sparks.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Sparks.ndsl) — CPU 火花、User 参数、行内 HLSL 阻力、三次浮点与 HDR 颜色曲线
- [`NS_Gym_Fireworks_Event.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Fireworks_Event.ndsl) — 跨发射器 `DeathEvent` → `Burst` 事件链
- [`NS_Gym_ScratchPad_Vortex.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_ScratchPad_Vortex.ndsl) — 内嵌 Scratch Pad + 多行 `CustomHlsl` 螺旋涡流力场
- [`NS_Gym_Stateless_FastMotes.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Stateless_FastMotes.ndsl) — UE 5.9 Stateless 轻量发射器
- [`NM_Gym_OrbitPulse.ndsl`](./NiagaraDsl/FeatureGym/Library/NM_Gym_OrbitPulse.ndsl) — 带编译期 `StaticSwitch` 的独立 `UNiagaraScript` 模块
- [`NS_Gym_Inherited_Orbits.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Inherited_Orbits.ndsl) — 多发射器继承体系并覆盖父级 `StaticSwitch`

---

## 完整工具接口（`NiagaraDslToolset.NiagaraDslToolset`）

全部 14 个工具同时暴露给 **UE 5.9 内置 MCP**、**Python** 与 **蓝图**：

| 功能分组 | 工具列表 | 核心能力 |
|---|---|---|
| **零模板创建** | `CreateSystem` · `CreateEmitter` · `CreateScript` | 直接新建空白 `UNiagaraSystem`、独立 `UNiagaraEmitter`（空白或继承父发射器）、独立 `UNiagaraScript`（`Module` / `DynamicInput` / `Function`） |
| **精准读写与查询** | `Read` · `Write` · `Edit` · `Docs` · `Schema` | 支持按作用域读取（整资产 / `system` / 单个 `emitter` / 单个 `scratch-pad`）、事务性回写、带 `Revision` 并发锁的局部精确替换、实时语法文档与任意模块/渲染器/Stateless 节点的精确 `Schema` 查询 |
| **编译验收与对比** | `Compile` · `Diff` | 同步执行 VM 与 GPU Compute Shader 编译检查（`bWaitForGPUShaders=true`），以及任意两个 Niagara 资产间的语义级统一文本 Diff |
| **Git `.ndsl` 磁盘同步** | `ExportToFile` · `ImportFromFile` · `SyncFolderToDisk` · `SetDiskSyncOptions` | 导出确定性 UTF-8 `.ndsl`、事务性反向导入（缺失资产可自动创建）、整目录批量同步、`.uasset` 保存自动导出，以及可选的硬盘改动实时监听回写 |

---

## 实测验证成绩单（`v1.0.0`）

| 验证维度 | 实测结果 |
|---|---|
| **UE 自动化测试（`Automation RunTests NiagaraDsl.`）** | **6/6 套测试全绿**，0 错误，0 警告 |
| **UE 5.9 官方内置 116 个原生 Niagara 资产全量压测** | 读取 **116/116（100% 零崩溃）**；全部 **76/76 个 System & Emitter** 拷贝往返**首遍字节级一致** |
| **独立插件严格打包（`RunUAT BuildPlugin -TargetPlatforms=Win64 -StrictIncludes`）** | **BUILD SUCCESSFUL**（`-NoPCH -NoSharedPCH -DisableUnity`，0 错误） |
| **UE 5.9 实机 MCP 全链路端到端验证** | 实机通过 `Docs`、`Schema`、`CreateScript`、`CreateEmitter`、`CreateSystem`、`Read`、`Write`、`Edit`、故意写错 HLSL 的**原子回滚**、GPU `Compile`、`Diff`、`ExportToFile` 与 `ImportFromFile` |

---

## 3 分钟快速上手

1. **安装插件**
   下载 Release 中的独立插件包 [`NiagaraDslToolset-UE5.9-v1.0.0.zip`](https://github.com/sheeepa/NiagaraAsCode/releases/download/v1.0.0/NiagaraDslToolset-UE5.9-v1.0.0.zip)（或直接复制 [`Plugins/NiagaraDslToolset/`](./Plugins/NiagaraDslToolset/)）放入 `<你的 UE 5.9 工程>/Plugins/`，在插件管理中启用 **Niagara DSL Toolset** 并编译 Editor 目标。
2. **开启 UE 5.9 内置 MCP 启动编辑器**
   ```powershell
   UnrealEditor.exe "Path/To/YourProject.uproject" -ModelContextProtocolPort=8000
   ```
   将 MCP 客户端连接到 `http://127.0.0.1:8000/mcp` → 发现工具集 **`NiagaraDslToolset.NiagaraDslToolset`**（所有 MCP JSON 参数名采用 `camelCase`，完整参数说明见 [`Plugins/NiagaraDslToolset/README.md`](./Plugins/NiagaraDslToolset/README.md)）。
3. **安装随包附带的 AI Skill**
   将 [`Plugins/NiagaraDslToolset/Skills/niagara-as-code/`](./Plugins/NiagaraDslToolset/Skills/niagara-as-code/) 复制到 `<你的工程>/.agents/skills/niagara-as-code/`（或你的全局 Agent Skills 目录），AI 即可立刻熟练使用。

---

## 仓库目录结构

| 路径 | 说明 |
|---|---|
| [`Plugins/NiagaraDslToolset/`](./Plugins/NiagaraDslToolset/README.md) | 独立 UE 5.9 编辑器插件（`v1.0.0`，MIT 协议），可直接拷贝进任意 UE 5.9 工程的 `Plugins/` 目录 |
| [`Plugins/NiagaraDslToolset/Skills/niagara-as-code/`](./Plugins/NiagaraDslToolset/Skills/niagara-as-code/SKILL.md) | 可移植 AI Agent Skill，教会 AI 精确的 MCP 调用、`.ndsl` 语法、避坑指南与 Git 同步流程 |
| [`NiagaraDsl/FeatureGym/`](./NiagaraDsl/FeatureGym/) | 9 个 Feature Gym 资产自动镜像生成的纯文本 `.ndsl` 文件（可直接体验 Git Diff 效果） |
| [`Content/FeatureGym/`](./Content/FeatureGym/) | 开箱即玩的 UE 5.9 展示关卡 `L_NiagaraGym`（7 个系统 + 1 个静态开关独立模块 + 1 个可继承发射器） |
| [`Tools/`](./Tools/) | Feature Gym 构建脚本（`build_feature_gym.py`）与 116 资产官方语料压测脚本（`stress_test_stock_niagara.py`） |
| [`docs/NiagaraDsl/`](./docs/NiagaraDsl/) | 架构设计、特性矩阵与核心心智模型技术文档 |

---

## 环境要求与开源协议

- **Unreal Engine 5.9+**（编辑器插件，依赖 UE 5.9 内置 `Niagara`、`GraphDsl`、`ToolsetRegistry`、`ModelContextProtocol`）
- **开源协议**：MIT — 详见 [LICENSE](./LICENSE)。
