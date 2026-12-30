<p align="center">
  <img src="Plugins/NiagaraDslToolset/Resources/Icon128.png" width="84" height="84" alt="NiagaraAsCode" />
</p>

<h1 align="center">NiagaraAsCode</h1>

<p align="center">
  <strong>Unreal Engine Niagara 双向文本编译工具。</strong><br/>
  像写代码一样写 Niagara。让 AI 真正接管特效工程。
</p>

<p align="center">
  <a href="https://github.com/sheeepa/NiagaraAsCode/releases"><img src="https://img.shields.io/badge/version-v1.2.0-2ea44f?style=flat-square" alt="v1.2.0" /></a>
  <img src="https://img.shields.io/badge/UE-5.3%20--%205.9%2B-111827?style=flat-square" alt="UE 5.3 - 5.9+" />
  <img src="https://img.shields.io/badge/Niagara_能力覆盖-100%25-f59e0b?style=flat-square" alt="100% 覆盖" />
  <a href="./LICENSE"><img src="https://img.shields.io/badge/license-MIT-3b82f6?style=flat-square" alt="MIT" /></a>
</p>

<p align="center">
  <a href="./README.md">English</a> &nbsp;·&nbsp; <strong>简体中文</strong>
</p>

---

> 二进制 `.uasset` 把特效锁死在点击式编辑器里——AI 读不懂、改不动，Git 也看不见。
>
> **NiagaraAsCode 直接拆掉这堵墙。** 一份插件通吃 **Unreal Engine 5.3 – 5.9+**，将 Niagara 无损双向编译为干净的 `.ndsl` 纯文本：人类在 Niagara 编辑器里能编排的一切，现在都能一行行写出来、交给 AI 秒级重构、在 Git PR 里逐行 Review。

## 为什么不用 UE Python 或普通 MCP 直接改 Niagara？

AI 最擅长的是**像程序员一样通读并修改代码**，而不是盲人摸象般一步步调几十个零散 API。这正是 Epic 官方在 UE 5.9 专门为蓝图推出 `BlueprintDslToolset` 的原因——**NiagaraAsCode 把这套代码级工作流完整带到了 Niagara，并下放到 UE 5.3 – 5.9+ 全版本。**

| 对比维度 | 原生 UE Python / 命令式 MCP | **NiagaraAsCode（`.ndsl` 双向编译）** |
|---|---|---|
| **读懂现有特效** | 只能零散查属性，极难把曲线、2D 节点图、事件链、继承覆盖完整还原给 AI | 一键编译成几十行干净纯文本，AI **一次读取就能看穿整个系统** |
| **开发与重构效率** | 建一个发射器往往要调十几轮接口或写脆弱的长脚本，慢且极易出错 | 像写代码一样**一笔写入或局部 `Edit`**，复杂重构秒级完成 |
| **改错兜底能力** | 脚本跑到一半报错，容易把 `.uasset` 改烂成残缺状态 | 每次写入实时过 VM + GPU Shader 编译校验，错一行 HLSL **整笔原子回滚** |
| **Git 协作审查** | `.uasset` 二进制没法 Review；一次性 Python 脚本跑完就和资产脱节 | 保存资产自动同步确定性 `.ndsl` 镜像，团队在 PR 里**像审代码一样逐行 Diff** |
| **能力上限** | 多数工具只封装基础模块，遇到 Scratch Pad、Stateless、继承、静态开关就抓瞎 | **100% 覆盖人类在 Niagara 编辑器里的全部能力**——人能编出来的，AI 用文本都能写出来 |

- **100% 覆盖人类全部编排能力，不做阉割版**：不只是改改发射率或基础模块——三大资产从零创建、2D Scratch Pad 节点图、多行 `CustomHlsl`、`StaticSwitch` 编译期开关、跨发射器事件链、GPU 模拟阶段、Stateless 轻量发射器、曲线、父子继承、模块原地重排，人类在 Niagara 编辑器里能做的一切，AI 全部可以通过 `.ndsl` 100% 掌控。
- **一份插件横跨 UE 5.3 – 5.9+，零配置切换**：编译期自动识别引擎——**UE 5.9+** 直连 Epic 原生 `GraphDsl` 与内置 MCP；**UE 5.3 – 5.8** 自动启用自研 MIT DSL 内核与内置 HTTP `/mcp` 服务（语法与 `http://127.0.0.1:8000/mcp` 协议完全一致）。
- **美术照旧，AI 狂飙**：`.uasset` 始终是实时真源，AI 改完 Niagara 编辑器立刻刷新、支持 `Ctrl+Z` 撤销；`;` 注释存于 UE 编辑器元数据，不进编译、永不丢失。

## 31 行纯文本，一个完整的 Niagara 系统

Unreal Engine 实机导出的真实案例（[`NS_Gym_Sparks.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Sparks.ndsl)）——User 暴露参数、动态输入、行内 HLSL 阻力、三次浮点曲线、HDR 颜色曲线与速度对齐渲染器，一目了然：

```lisp
; CPU 火花系统：User 参数、行内 HLSL 阻力、三次曲线与 HDR 颜色曲线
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
<summary><strong>展开查看：</strong>2D Scratch Pad 多行 <code>CustomHlsl</code> 节点图（<code>NS_Gym_ScratchPad_Vortex.ndsl</code>）</summary>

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

全部 9 个实机验证案例见 [`NiagaraDsl/FeatureGym/`](./NiagaraDsl/FeatureGym/)——跨发射器事件链、Stateless 轻量发射器、`StaticSwitch` 独立模块、父子继承全覆盖。

## 100% 覆盖人类在 Niagara 编辑器里的全部能力

不做半成品，也不做基础模块阉割版。人类在 Unreal Engine Niagara 编辑器里能编写的全部能力，**100%** 映射到 `.ndsl`：

| 维度 | 完整覆盖 |
|---|---|
| **三大资产从零创建** | `UNiagaraSystem`、独立 `UNiagaraEmitter` 模板、独立 `UNiagaraScript`（`Module` / `DynamicInput` / `Function`） |
| **继承与脚本版本** | `(inherits ...)` 发射器继承、父级参数/开关/设置覆盖与重置、旧版未公开脚本 `:version "Major.Minor"` 保留 |
| **全阶段堆栈与重排** | `SystemSpawn`、`SystemUpdate`、`EmitterSpawn`、`EmitterUpdate`、`ParticleSpawn`、`ParticleUpdate` 模块增删改、启停与原地重排 |
| **全类型数值与表达式** | 标量、向量、HDR 颜色、枚举、资产/材质路径、三次浮点与 HDR `color-curve`、`link`、嵌套 `dynamic`、行内 `hlsl`、Data Interface、Data Channel |
| **完整 2D 节点图** | **100% 覆盖 UE 全部 `UNiagaraNode` 类**（Scratch Pad 与独立 Script）：`Input`、`MapGet`、`MapSet`、`MapFor`、`MapForContinue`、`MapForIndex`、多行 `CustomHlsl`、`Op`、`FunctionCall`（含 `:di-func`）、`If`、`StaticSwitch`、`Select`、`UsageSelector`、`SimTargetSelector`、`Convert`、`OutputTag`、`ReadDataSet`、`WriteDataSet`、`Output` |
| **Stateless 轻量发射器（UE 5.7+）** | `:mode "Stateless"` 轻量发射器、`spawn-info`、模块栈及全部 12 种 `FNiagaraDistribution*` 子类（无引擎私有头文件依赖；UE 5.3–5.6 安全提示不支持） |
| **高级特效机制** | 跨发射器 **Event Handlers**、**GPU Simulation Stages**、`user-vars`、`SetParams`、全类型渲染器（Sprite / Ribbon / Mesh / Light / Component / Decal 等） |
| **编辑器协作与安全** | 不进编译的永久 `;` 注释、编辑器实时刷新、`Ctrl+Z` 撤销、`Revision` 并发锁、编译失败自动回滚、Git `.ndsl` 自动镜像 |

<sub>材质本身仍在 UE 材质编辑器中制作，`.ndsl` 直接引用任意材质资产路径。Unreal Engine 5.3–5.9 内的全部实体 `UNiagaraNode` 节点类均已实现 100% 双向读写编译，无任何遗漏节点；`(opaque ...)` 仅作为未来引擎新节点或第三方自定义 C++ 节点的前向安全兜底。</sub>

## 快速开始

1. **装插件（UE 5.3 – 5.9+ 通用）**：下载 [最新 Release](https://github.com/sheeepa/NiagaraAsCode/releases/latest)（或复制 [`Plugins/NiagaraDslToolset/`](./Plugins/NiagaraDslToolset/)）放进 `<工程目录>/Plugins/`，启用 **Niagara DSL Toolset** 并编译 Editor，构建系统会自动匹配当前引擎版本的后端。
2. **启动编辑器并连上 AI（UE 5.3 – 5.9+ 命令完全一致）**：
   ```powershell
   UnrealEditor.exe "Path/To/YourProject.uproject" -ModelContextProtocolPort=8000
   ```
   - **UE 5.9+** 自动走官方内置 `ModelContextProtocol`。
   - **UE 5.3 – 5.8** 自动拉起插件内置的 Streamable HTTP `/mcp` 服务（也可在 **Project Settings → Plugins → Niagara DSL** 中配置自动启动与端口）。
   - 将 AI 客户端连到 `http://127.0.0.1:8000/mcp`，调用工具集 **`NiagaraDslToolset.NiagaraDslToolset`**（MCP JSON 参数均为 `camelCase`）。
3. **装上内置 AI Skill（可选）**：把 [`Plugins/NiagaraDslToolset/Skills/niagara-as-code/`](./Plugins/NiagaraDslToolset/Skills/niagara-as-code/) 丢进你的 Agent Skills 目录，AI 开箱即会查 `Schema`、写 `.ndsl`、编译验收。

## 工具接口

同一套能力同时开放给 **MCP**、**Python** 与 **蓝图**（完整参数见 [`Plugins/NiagaraDslToolset/README.md`](./Plugins/NiagaraDslToolset/README.md)）：

| 分组 | 接口 |
|---|---|
| **创建** | `CreateSystem`、`CreateEmitter`、`CreateScript` |
| **读写与查询** | `Read`（整资产或按作用域）、`Write`、`Edit`（`Revision` 锁）、`Docs`、`Schema` |
| **编译与对比** | `Compile`（支持 `bWaitForGPUShaders`）、`Diff` |
| **Git 镜像** | `ExportToFile`、`ImportFromFile`、`SyncFolderToDisk`、`SetDiskSyncOptions` |

## 四代引擎真机实测（`v1.2.0`）

以下全部真实场景均在 **UE 5.3、UE 5.7、UE 5.8、UE 5.9** 四代引擎上真机跑通（零报错，四版本 `RunUAT BuildPlugin` 独立插件打包全绿）：

- **完整系统读写一致与异常回滚**：从零生成包含 User 参数、嵌套动态输入、行内 HLSL、三次浮点曲线、HDR 颜色曲线与渲染器的完整特效；验证导出再写回**字节级 100% 相同**，并验证故意写入非法模块时整笔自动回滚、绝不弄脏资产。
- **复杂机制与原地调序**：实测全类型 User 变量（材质、静态网格、曲线、Data Channel）、跨发射器事件链（死亡事件触发二次爆炸）、多阶段 GPU Simulation Stages，以及**原地调换模块顺序且保留原节点 GUID**。
- **2D Scratch Pad 节点图与错 HLSL 熔断**：纯文本编写自定义多行 `CustomHlsl` 节点图并挂载进发射器；故意改坏一行 HLSL 语法，实测编译器当场拦截并把节点图**原样字节级回滚**。
- **100% 全量 2D `UNiagaraNode` 覆盖验证**：从零编写、编译并验证全部剩余 10 类引擎 2D 节点（`Convert` 拆拼连线、`Select`、`UsageSelector`、`SimTargetSelector`、`OutputTag`、`MapFor` / `MapForContinue` / `MapForIndex`、`WriteDataSet` / `ReadDataSet` 事件读写）**往返字节级 100% 一致，零 `(opaque ...)` 退化**。
- **Stateless 轻量发射器（UE 5.7+）**：实测完整 Stateless 发射器、生成配置与全部 12 种 Distribution 读写编译（在无此特性的 UE 5.3–5.6 上安全提示、不崩溃）。
- **永久注释、静态开关、三大独立资产与 Git 同步**：实测 `;` 注释往返不丢、`StaticSwitch` 编译期分支、独立 Emitter 模板继承与独立 Script 从零创建，以及 `.ndsl` 硬盘导出 / 导入 / Diff 全闭环。
- **116 个 UE 官方内置资产压测**：遍历 UE 5.9 官方自带的全部 **116 个** Niagara 资产，**116 / 116** 全部无崩溃读出，其中 **76 / 76** 个 System & Emitter 首遍往返零差异。
- **AI MCP 实机全链路打通**：在 **UE 5.3**、**UE 5.8**（内置 MCP）与 **UE 5.9**（官方 MCP）上完整跑通 HTTP `/mcp` 握手、工具发现、从零创建、写入、局部编辑、错代码自动回滚、GPU Shader 编译与文件导出。

## 仓库结构

| 路径 | 内容 |
|---|---|
| [`Plugins/NiagaraDslToolset/`](./Plugins/NiagaraDslToolset/) | UE 5.3–5.9+ 通用编辑器插件（双后端源码、内置 MCP、图标、文档与 AI Skill） |
| [`NiagaraDsl/FeatureGym/`](./NiagaraDsl/FeatureGym/) | 9 个 Feature Gym 资产对应的 `.ndsl` 镜像文件 |
| [`Content/FeatureGym/`](./Content/FeatureGym/) | 可直接运行的 UE 5.9 示例关卡 `L_NiagaraGym` |
| [`Tools/`](./Tools/) | Feature Gym 生成脚本与 116 资产官方语料压测脚本 |
| [`docs/NiagaraDsl/`](./docs/NiagaraDsl/) | 架构文档、特性矩阵与设计说明 |

---

MIT License — 详见 [LICENSE](./LICENSE)。
