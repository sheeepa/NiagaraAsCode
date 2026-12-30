<p align="center">
  <img src="Plugins/NiagaraDslToolset/Resources/Icon128.png" width="80" height="80" alt="NiagaraAsCode" />
</p>

<h1 align="center">NiagaraAsCode</h1>

<p align="center">
  Unreal Engine 5.9 原生 Niagara 双向文本编译器与 MCP 工具集。
</p>

<p align="center">
  <a href="https://github.com/sheeepa/NiagaraAsCode/releases/tag/v1.0.0"><img src="https://img.shields.io/badge/release-v1.0.0-2ea44f?style=flat-square" alt="v1.0.0" /></a>
  <img src="https://img.shields.io/badge/UE-5.9%2B-111827?style=flat-square" alt="UE 5.9+" />
  <a href="./LICENSE"><img src="https://img.shields.io/badge/license-MIT-3b82f6?style=flat-square" alt="MIT" /></a>
</p>

<p align="center">
  <a href="./README.md">English</a> &nbsp;·&nbsp; <strong>简体中文</strong>
</p>

---

**NiagaraAsCode**（`NiagaraDslToolset`）将 UE 5.9 的 Niagara 资产编译为确定性的 `.ndsl` 纯文本，并将文本改动 1:1 写回实时 `.uasset`。

插件直接构建在 Epic UE 5.9 原生的 `GraphDsl`、`ToolsetRegistry` 与内置 `ModelContextProtocol` 之上（与官方 `BlueprintDslToolset` 同源）。AI 可以像改代码一样完整读写和重构 Niagara，特效师则继续在 UE 编辑器里正常工作：

- **资产实时同步**：`.uasset` 始终是唯一真源；修改立即刷新已打开的 Niagara 编辑器窗口，支持原生 `Ctrl+Z` 撤销。
- **事务级安全保护**：每次写入自动执行 VM 与 GPU Shader 编译校验，遇到语法或编译错误整笔原子回滚。
- **Git 原生审查**：UE 保存资产时自动更新硬盘上的确定性 UTF-8 `.ndsl` 镜像文件，支持 PR 逐行 Diff（另可选开启硬盘反向监听热同步）。
- **永久 `;` 注释**：直接写入 UE 编辑器元数据（`NodeComment` / `StackNote` / `ScriptMetaData`），不进入编译产物，历经读写保存不丢失。

> [!NOTE]
> **引擎版本兼容：** `v1.0.0` 基于 UE 5.9 原生 `GraphDsl` 与内置 MCP 构建，目前支持 **Unreal Engine 5.9+**。**兼容早期 UE 5 版本的开发计划正在推进中，很快上线。**

## 代码示例

以下为 UE 5.9 实机导出的真实系统（[`NS_Gym_Sparks.ndsl`](./NiagaraDsl/FeatureGym/NS_Gym_Sparks.ndsl)）：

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
<summary>2D Scratch Pad 多行 <code>CustomHlsl</code> 节点图示例（<code>NS_Gym_ScratchPad_Vortex.ndsl</code>）</summary>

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

更多完整案例见 [`NiagaraDsl/FeatureGym/`](./NiagaraDsl/FeatureGym/)（跨发射器事件链、Stateless 发射器、`StaticSwitch` 独立模块、父子继承体系）。

## Niagara 编辑器全量编写覆盖

人类在 UE 5.9 Niagara 编辑器中能编写的操作，全部与 `.ndsl` 一一对应、完整覆盖：

| 维度 | 覆盖范围 |
|---|---|
| **三大资产从零创建** | `UNiagaraSystem`、独立 `UNiagaraEmitter` 模板、独立 `UNiagaraScript`（`Module` / `DynamicInput` / `Function`） |
| **继承与脚本版本** | `(inherits ...)` 发射器继承、父级参数/开关/设置覆盖与重置、旧版未公开脚本 `:version "Major.Minor"` 保留 |
| **全阶段堆栈与重排** | `SystemSpawn`、`SystemUpdate`、`EmitterSpawn`、`EmitterUpdate`、`ParticleSpawn`、`ParticleUpdate` 模块增删改、启停与原地重排 |
| **全类型数值与表达式** | 标量、向量、HDR 颜色、枚举、资产/材质路径、三次浮点与 HDR `color-curve`、`link`、嵌套 `dynamic`、行内 `hlsl`、Data Interface、Data Channel |
| **完整 2D 节点图** | 系统与独立发射器 **Scratch Pad** 及独立 **Script**：`Input`、`MapGet`、`MapSet`、多行 `CustomHlsl`、`Op`、`FunctionCall`（含 `:di-func`）、`If`、`StaticSwitch`、`Output` |
| **UE 5.9 Stateless** | `:mode "Stateless"` 轻量发射器、`spawn-info`、模块栈及全部 12 种 `FNiagaraDistribution*` 子类（无引擎私有头文件依赖） |
| **高级特效机制** | 跨发射器 **Event Handlers**、**GPU Simulation Stages**、`user-vars`、`SetParams`、全类型渲染器（Sprite / Ribbon / Mesh / Light / Component / Decal 等） |
| **编辑器协作与安全** | 不进编译的永久 `;` 注释、编辑器实时刷新、`Ctrl+Z` 撤销、`Revision` 并发锁、编译失败自动回滚、Git `.ndsl` 自动镜像 |

<sub>材质本身仍在 UE 材质编辑器中制作，`.ndsl` 直接引用任意材质资产路径；极少数冷门历史节点在往返读写中会以只读形式安全保留。</sub>

## 快速开始

1. **安装插件**：下载 [`NiagaraDslToolset-UE5.9-v1.0.0.zip`](https://github.com/sheeepa/NiagaraAsCode/releases/download/v1.0.0/NiagaraDslToolset-UE5.9-v1.0.0.zip)（或复制 [`Plugins/NiagaraDslToolset/`](./Plugins/NiagaraDslToolset/)）放入 `<工程目录>/Plugins/`，启用 **Niagara DSL Toolset** 并编译 Editor 目标。
2. **开启 UE 5.9 内置 MCP**：
   ```powershell
   UnrealEditor.exe "Path/To/YourProject.uproject" -ModelContextProtocolPort=8000
   ```
   将 MCP 客户端连接到 `http://127.0.0.1:8000/mcp`，调用工具集 **`NiagaraDslToolset.NiagaraDslToolset`**（MCP JSON 参数均为 `camelCase`）。
3. **安装 AI Skill（可选）**：将 [`Plugins/NiagaraDslToolset/Skills/niagara-as-code/`](./Plugins/NiagaraDslToolset/Skills/niagara-as-code/) 复制到你的 Agent Skills 目录，AI 即可直接掌握语法、`Schema` 查询与编译验证流程。

## 工具接口

同时暴露给 **UE 5.9 MCP**、**Python** 与 **蓝图**（完整参数文档见 [`Plugins/NiagaraDslToolset/README.md`](./Plugins/NiagaraDslToolset/README.md)）：

| 分组 | 接口 |
|---|---|
| **创建** | `CreateSystem`、`CreateEmitter`、`CreateScript` |
| **读写与查询** | `Read`（整资产或按作用域）、`Write`、`Edit`（`Revision` 锁）、`Docs`、`Schema` |
| **编译与对比** | `Compile`（支持 `bWaitForGPUShaders`）、`Diff` |
| **Git 镜像** | `ExportToFile`、`ImportFromFile`、`SyncFolderToDisk`、`SetDiskSyncOptions` |

## 验证数据（`v1.0.0`）

- **UE 自动化测试**（`Automation RunTests NiagaraDsl.`）：`6/6` 套件通过，`0` 错误，`0` 警告。
- **UE 5.9 官方内置资产压测**（116 个原生 Niagara 资产）：`116/116` 读取通过；`76/76` System & Emitter 首遍往返字节级一致。
- **独立插件打包**（`RunUAT BuildPlugin -TargetPlatforms=Win64 -StrictIncludes`）：`-NoPCH -NoSharedPCH -DisableUnity` 全量严格编译通过。
- **实机 MCP 端到端验证**：覆盖创建、读取、编辑、错误 HLSL 自动回滚、GPU 编译、Diff 与磁盘导入导出全流程。

## 仓库结构

| 路径 | 内容 |
|---|---|
| [`Plugins/NiagaraDslToolset/`](./Plugins/NiagaraDslToolset/) | 独立 UE 5.9 编辑器插件（源码、图标、文档与内置 AI Skill） |
| [`NiagaraDsl/FeatureGym/`](./NiagaraDsl/FeatureGym/) | 9 个 Feature Gym 资产对应的 `.ndsl` 镜像文件 |
| [`Content/FeatureGym/`](./Content/FeatureGym/) | 可直接运行的 UE 5.9 示例关卡 `L_NiagaraGym` |
| [`Tools/`](./Tools/) | Feature Gym 生成脚本与 116 资产官方语料压测脚本 |
| [`docs/NiagaraDsl/`](./docs/NiagaraDsl/) | 架构文档、特性矩阵与设计说明 |

---

MIT License — 详见 [LICENSE](./LICENSE)。
