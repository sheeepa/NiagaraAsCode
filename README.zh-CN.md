<p align="center">
  <img src="Plugins/NiagaraDslToolset/Resources/Icon128.png" width="84" height="84" alt="NiagaraAsCode" />
</p>

<h1 align="center">NiagaraAsCode</h1>

<p align="center">
  <strong>Unreal Engine Niagara 双向文本编译工具。</strong><br/>
  像写代码一样写 Niagara。让 AI 真正接管特效工程。
</p>

<p align="center">
  <a href="https://github.com/sheeepa/NiagaraAsCode/releases"><img src="https://img.shields.io/badge/version-v1.4.0-2ea44f?style=flat-square" alt="v1.4.0" /></a>
  <img src="https://img.shields.io/badge/UE-5.3%20--%205.9%2B-111827?style=flat-square" alt="UE 5.3 - 5.9+" />
  <img src="https://img.shields.io/badge/Niagara_运行期能力-100%25_覆盖-f59e0b?style=flat-square" alt="100% 覆盖" />
  <a href="./LICENSE"><img src="https://img.shields.io/badge/license-MIT-3b82f6?style=flat-square" alt="MIT" /></a>
</p>

<p align="center">
  <a href="./README.md">English</a> &nbsp;·&nbsp; <strong>简体中文</strong>
</p>

---

> 二进制 `.uasset` 把特效锁死在点击式编辑器里——AI 读不懂、改不动，Git 也看不见。
>
> **NiagaraAsCode 直接拆掉这堵墙。** 一份插件通吃 **Unreal Engine 5.3 – 5.9+**，将 Niagara 无损双向编译为干净的 `.ndsl` 纯文本：从 2D 节点图、模块堆栈、渲染器、模拟阶段到分级预算、参数集与数据通道，凡是决定特效怎么算、怎么画、怎么交互、怎么分级的人类编排能力，全部可以一行行写出来、交给 AI 秒级重构、在 Git PR 里逐行 Review。

## 为什么不用 UE Python 或普通 MCP 直接改 Niagara？

AI 最擅长的是**像程序员一样通读并修改代码**，而不是盲人摸象般一步步调几十个零散 API。这正是 Epic 官方在 UE 5.9 专门为蓝图推出 `BlueprintDslToolset` 的原因——**NiagaraAsCode 把这套代码级工作流完整带到了 Niagara，并下放到 UE 5.3 – 5.9+ 全版本。**

| 对比维度 | 原生 UE Python / 命令式 MCP | **NiagaraAsCode（`.ndsl` 双向编译）** |
|---|---|---|
| **读懂现有特效** | 只能零散查属性，极难把曲线、2D 节点图、事件链、继承覆盖完整还原给 AI | 一键编译成几十行干净纯文本，AI **一次读取就能看穿整个系统** |
| **开发与重构效率** | 建一个发射器往往要调十几轮接口或写脆弱的长脚本，慢且极易出错 | 像写代码一样**一笔写入或局部 `Edit`**，复杂重构秒级完成 |
| **改错兜底能力** | 脚本跑到一半报错，容易把 `.uasset` 改烂成残缺状态 | 每次写入实时过 VM + GPU Shader 编译校验，错一行 HLSL **整笔原子回滚** |
| **Git 协作审查** | `.uasset` 二进制没法 Review；一次性 Python 脚本跑完就和资产脱节 | 保存资产自动同步确定性 `.ndsl` 镜像，团队在 PR 里**像审代码一样逐行 Diff** |
| **能力上限** | 多数工具只封装基础模块，遇到 Scratch Pad、Stateless、分级预算、数据通道就抓瞎 | **全量覆盖 7 类 Niagara 运行期资产、全部 25 个 `UNiagaraNode` 类与全反射面板参数** |

- **真正完整的运行期覆盖，不做阉割版**：不只是改改发射率或基础模块——7 类核心与配套资产从零创建、全部 25 个引擎 `UNiagaraNode` 2D 节点、多行 `CustomHlsl`、`StaticSwitch`、跨发射器事件链、GPU 模拟阶段、Stateless 轻量发射器、全反射 System/Emitter/Renderer 面板参数、EffectType 分级预算、参数集与实例覆写、DataChannel 数据通道，全部通过 `.ndsl` 双向掌控。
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

## 不止文本转换：专为 AI 实战打磨的工程级能力

把 `.uasset` 转成纯文本只是第一步——NiagaraAsCode 围绕真实大型项目的 AI 批量开发痛点，内置了一整套开箱即用的工程护栏与提效工具：

| 实战能力 | 具体怎么工作 | 解决什么生产痛点 |
|---|---|---|
| **超大系统防爆上下文** | **`ReadOutline(maxStringChars=160 \| 0)`** 截断超长行内 `(hlsl "...")` / `:code`（`0` 为纯骨架），同时返回**完整 `Scope` 的真实 `Revision`**，未截断行可直接 `Edit`；细粒度子作用域直达单个 `stage` / `sim-stage` / `event-handler` / `renderer` / `settings` / `user-vars`（`stage/<SimStageName>` 智能命中 GPU 模拟阶段） | 上百 KB 带超长单行 HLSL 的大系统不再撑爆 MCP 输出，省去多轮读文件，精准改单个阶段不碰同级代码 |
| **无弹窗静默落盘 & 批量保存** | `Write` / `Edit` / `ImportFromFile` 支持可选 **`bSave=true`**；批量接口 **`SaveAssets(assetPaths=[], bExportDsl=true)`** 传空即可自动扫出全部脏 Niagara 资产一次性保存并同步 `.ndsl` | 底层直走 `UPackage::Save(bSlowTask=false)`，彻底避开 UE 原生 `SaveAsset` 的 SlowTask 进度条并发拦截，批量改几十个模块一键落盘 |
| **真 GPU Shader 编译门禁** | `Compile(bWaitForGPUShaders=true)` 真实排空并校验每个 GPU Emitter 的 `FNiagaraShader` 并透传带行/列号的 HLSL 报错；独立 GPU-only 模块校验 `:virtual-includes` / `:absolute-includes` 外部 `.ush` 头文件，不被 CPU Vector VM 误杀 | 根除“翻译通过但 GPU Shader 实际编挂”的假绿灯，真正扛住重度 GPU 网格/流体模拟工程 |
| **实时 `Schema` 内省防幻觉** | `Schema(assetPath, nodeType)` 按短名或路径实时查任意 Module / DynamicInput / Renderer / DataInterface / Stateless 模块 / EffectType / DataChannel 的精确参数、类型、枚举与 `StaticSwitch` 依赖键 | AI 改参前先查后写，从源头杜绝瞎编 UE 参数名和枚举名 |
| **资产 `Diff` + 双向热同步镜像** | `Diff(old, new)` 直接对两个二进制 `.uasset` 生成标准统一文本 Diff；保存自动更新 `.ndsl`，开启可选 `IDirectoryWatcher`（250ms 防抖 + SHA-1 防死循环）后在 VS Code 改 `.ndsl` 可实时热导入回 UE | 兼顾 Git PR 逐行 Review 与外部代码编辑器热改，同时始终保留 `.uasset` 为 UE 实时真源 |
| **生产级防炸护栏 + 内置 AI Skill** | 跨会话稳定规范类型名（根绝 `RegisteredTypeIndex` 崩溃）、Emitter 私有 `ScratchPads` / `ParentScratchPads` 自动重映射防存盘报错、`StaticSwitch` 多轮自动收敛、画布无关规范 2D 节点排序，以及随插件附带的 [`Skills/niagara-as-code/`](./Plugins/NiagaraDslToolset/Skills/niagara-as-code/) | 保障 AI 长链路重构稳如磐石、拖节点不产生无意义 Git diff，并让 Claude Code / Cursor / Antigravity 装上即精通全套语法 |

## 严格的能力边界：哪些 100% 支持，哪些明确不包含

我们对 UE 5.3 – 5.9 全部 Niagara 源码与 `UFactory` 资产清单做了逐项核对，把**能做什么、不做什么**透明写死，绝不夸大、绝不藏坑：

### ✅ 100% 完整支持（双向创建、读写、编辑、编译校验与 Git `.ndsl` 镜像）

| 维度 | 完整覆盖清单 |
|---|---|
| **7 大核心与配套资产从零创建** | `UNiagaraSystem`、独立 `UNiagaraEmitter` 模板、独立 `UNiagaraScript`（`Module` / `DynamicInput` / `Function`）、`UNiagaraEffectType`、`UNiagaraParameterCollection`、`UNiagaraParameterCollectionInstance`、`UNiagaraDataChannelAsset`（UE 5.4+） |
| **System / Emitter / Stateless 全反射运行期设置** | `(settings ...)` 全 `EditAnywhere` 自动反射——完整覆盖 `EffectType`、`ScalabilityOverrides`、`Platforms`、阴影/贴花/CustomDepth/半透明排序优先级覆盖（`bCastShadow`、`TranslucencySortPriority` 等）、`ParameterCollectionOverrides`、`bRequireCurrentFrameData`、`bFixedBounds`、Warmup、Cook 开关、`InterpolatedSpawnMode`（5.5+）/ `bInterpolatedSpawning`（5.3–5.4）、`AttributesToPreserve`、`EmitterDependencies`、`Importance`、`SimStageExecutionLoopEditorData`、Stateless `EmitterState` 等 |
| **继承与脚本版本** | `(inherits ...)` 发射器继承、父级参数/开关/设置覆盖与重置、发射器 `:enabled` 启停、旧版未公开脚本 `:version "Major.Minor"` 保留 |
| **全阶段堆栈与原地重排** | `SystemSpawn`、`SystemUpdate`、`EmitterSpawn`、`EmitterUpdate`、`ParticleSpawn`、`ParticleUpdate` 模块增删改、启停与原地重排（保留原节点 GUID 与 RI 参数） |
| **全类型数值与表达式** | 标量、LWC `Double`/`Vector3d`、向量、HDR 颜色、枚举、资产/材质路径、三次浮点与 HDR `color-curve`、`link`、嵌套 `dynamic`、行内 `hlsl`、通用 Data Interface `(di ...)`、Data Channel |
| **100% 完整 2D 节点图** | **覆盖 UE 5.3–5.9 全部 25 个 `UNiagaraNode` 类**（3 个抽象基类 + 22 个实体类，零遗漏）：`Input`、`MapGet`、`MapSet`、`MapFor`、`MapForContinue`、`MapForIndex`、多行 `CustomHlsl`、`Op`、`FunctionCall`（含 `:di-func` 成员函数）、`If`、`StaticSwitch`、`Select`、`UsageSelector`、`SimTargetSelector`、`Convert`（拆拼连线）、`OutputTag`、`ReadDataSet`、`WriteDataSet`、`Output`（`(opaque ...)` 仅作为未来引擎新节点或第三方 C++ 节点的前向兜底） |
| **高级特效机制** | 跨发射器与自身 **Event Handlers**（全部 8 项属性）、**GPU Simulation Stages**（全部 19 项属性与原地重排）、全类型 `user-vars`、`SetParams`、全类型 **Renderers** 全反射（Sprite / Ribbon / Mesh / Light / Component / Decal / Volume 等，含材质参数绑定与 `Platforms`） |
| **Stateless 轻量发射器（UE 5.7+）** | `:mode "Stateless"` 轻量发射器、`EmitterState`、`Platforms`、`ScalabilityOverrides`、`spawn-info`、全部模块及 12 种 `FNiagaraDistribution*` 子类 |
| **编辑器协作与安全** | 不进编译的永久 `;` 注释、编辑器实时刷新、`Ctrl+Z` 撤销、`Revision` 并发锁、VM + GPU Shader 校验与编译失败整笔回滚、Git `.ndsl` 自动镜像 |

### ⛔ 明确不包含的范围（严格告知边界）

| 类别 | 具体内容 | 原因与处理方式 |
|---|---|---|
| **非 Niagara 外部资产本体** | 材质（Material / MaterialInstance）、贴图、静态/骨骼网格体、音效、动画、Curve 资产本体等 | 仍在 UE 各自编辑器中制作；`.ndsl` 负责**引用它们的资产路径**并绑定材质参数、静态开关与数据接口输入 |
| **运行时烘焙二进制缓存** | `UNiagaraSimCache`、`UVolumeCache` | 属于模拟录制/烘焙出的二进制帧缓存，不是手工编写的逻辑定义；`.ndsl` 中仍可作为对象参数引用其路径 |
| **团队规范 Linter / 词库 / C++ 模板清单** | `UNiagaraValidationRuleSet`、`UNiagaraParameterDefinitions`、`UNiagaraStatelessEmitterTemplate`，以及 `EffectType` 内的 `ValidationRules` / `PerformanceBaselineController` | 属于团队规范检查器、编辑器自动补全字典或 C++ 模块清单，不决定特效本身的运行时视觉与物理行为 |
| **纯编辑器 UI 提示 / 预览字段** | 预览视频 `PreviewMoviePath`、编辑器说明文案 `TemplateAssetDescription`、临时调试导出开关 `bDumpDebug*`，以及独立模块脚本仅用于堆栈 UI 警告提示的 `ProvidedDependencies` / `RequiredDependencies` | 仅作用于编辑器界面展示或临时调试，不参与特效编译与运行 |
| **跨版本引擎原生能力差异** | Stateless 轻量发射器（需 **UE 5.7+**）；`UNiagaraDataChannelAsset`（需 **UE 5.4+**） | 低版本 UE 引擎本身不含对应模块；在 UE 5.3–5.6 调用 Stateless 或在 UE 5.3 调用 `CreateDataChannel` 会返回清晰报错提示，绝不崩溃 |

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

## 工具接口（共 20 个）

同一套能力同时开放给 **MCP**、**Python** 与 **蓝图**（完整参数见 [`Plugins/NiagaraDslToolset/README.md`](./Plugins/NiagaraDslToolset/README.md)）：

| 分组 | 接口 |
|---|---|
| **创建（7 类资产）** | `CreateSystem`、`CreateEmitter`、`CreateScript`、`CreateEffectType`、`CreateParameterCollection`、`CreateParameterCollectionInstance`、`CreateDataChannel`（UE 5.4+） |
| **读写与大纲** | `Read`（整资产或细粒度子作用域）、`ReadOutline`（截断长 HLSL / 纯骨架视图，附带真实 `Revision`）、`Write`（支持 `bSave`）、`Edit`（`Revision` 锁，支持 `bSave`）、`Docs`、`Schema` |
| **编译、保存与对比** | `Compile`（支持 `bWaitForGPUShaders`）、`SaveAssets`（无 SlowTask 弹窗静默批量落盘）、`Diff` |
| **Git 镜像** | `ExportToFile`、`ImportFromFile`（支持 `bSave`）、`SyncFolderToDisk`、`SetDiskSyncOptions` |

## 多代引擎真机实测（`v1.4.0`）

以下全部真实场景均已在 **UE 5.8、UE 5.9** 真机全量跑通（**每代引擎 14 / 14 项自动化测试全绿、同时覆盖 `NiagaraDslBackend_Compat` 与 `NiagaraDslBackend_UE59` 双后端、零报错**；UE 5.3 兼容套件及 UE 5.3 / 5.7 / 5.8 / 5.9 四代引擎 `RunUAT BuildPlugin` 独立插件打包与 `-StrictIncludes` 均已验证）：

- **大系统细粒度子作用域、`ReadOutline` 大纲与静默批量保存（`v1.4.0` 新增）**：实测 `system/settings`、`system/user-vars`、`system/stage/<Name>`、`emitter/<Name>/settings`、`emitter/<Name>/stage/<StageOrSimStage>`（智能回退命中 GPU Simulation Stage / Event Handler）、`emitter/<Name>/sim-stage/<Name>`、`emitter/<Name>/event-handler/<Name>`、`emitter/<Name>/renderer/<Name>` 全套无损原地读写；实测 `ReadOutline` 截断超长 HLSL 并直接用返回的真实 `Revision` 调用 `Edit`；实测 `bSave=true` 与 `SaveAssets`（显式列表及空数组自动保存全部脏资产）静默落盘并同步 `.ndsl`。

- **零漂移多代空白重建与画布无关 2D 节点规范排序（`v1.3.2` 新增）**：实测 `(set-params ...)`（`UNiagaraNodeAssignment`）内部合成的 `SetVariables_<GUID>` 脚本绝不泄漏为 `(scratch-pad ...)`，连续多代从全新空白 System 重建保持 0 泄漏、0 误报警告、4 代文本字节级 100% 一致；同时验证 2D 节点图按语义规范拓扑排序，手摆画布坐标与自动布局重建首遍字节级一致。
- **生产级稳定性回归套件（`v1.3.1`）**：实测 `FNiagaraTypeDefinitionHandle` / `FNiagaraTypeDefinition` 稳定规范类型名往返（彻底根除跨编辑器会话 `RegisteredTypeIndex` 崩溃，并在 UE 5.3–5.9 双后端对齐序列化规则）、GPU Compute Shader（`FNiagaraShader`）真实 HLSL 编译失败拦截与错误透传、独立 GPU-only `UNiagaraScript` 编译校验 + `CustomHlsl` `:virtual-includes` / `:absolute-includes` 外部头文件 + DI `FunctionCall` Exec/变参引脚保真，以及发射器私有 `ScratchPads` / `ParentScratchPads` 自动重映射与真实 `UPackage::Save` 落盘验证。

- **完整系统读写一致与异常回滚**：从零生成包含 User 参数、嵌套动态输入、行内 HLSL、三次浮点曲线、HDR 颜色曲线与渲染器的完整特效；验证导出再写回**字节级 100% 相同**，并验证故意写入非法模块时整笔自动回滚、绝不弄脏资产。
- **复杂机制与原地调序**：实测全类型 User 变量（材质、静态网格、曲线、Data Channel）、跨发射器事件链（死亡事件触发二次爆炸）、多阶段 GPU Simulation Stages，以及**原地调换模块顺序且保留原节点 GUID**。
- **2D Scratch Pad 节点图与错 HLSL 熔断**：纯文本编写自定义多行 `CustomHlsl` 节点图并挂载进发射器；故意改坏一行 HLSL 语法，实测编译器当场拦截并把节点图**原样字节级回滚**。
- **100% 全量 2D `UNiagaraNode` 覆盖验证**：从零编写、编译并验证全部 10 类进阶引擎 2D 节点（`Convert` 拆拼连线、`Select`、`UsageSelector`、`SimTargetSelector`、`OutputTag`、`MapFor` / `MapForContinue` / `MapForIndex`、`WriteDataSet` / `ReadDataSet`）**往返字节级 100% 一致，零 `(opaque ...)` 退化**。
- **全反射运行期设置 & 4 类配套资产闭环（`v1.3.0` 新增）**：实测 `UNiagaraEffectType`、`UNiagaraParameterCollection`、`UNiagaraParameterCollectionInstance`、`UNiagaraDataChannelAsset`（UE 5.4+）从零创建、注释保留、往返字节级一致与 `.ndsl` 磁盘导出/重导入；实测 System 阴影/排序/`ParameterCollectionOverrides`/`EffectType`/ScalabilityOverrides、Emitter `AttributesToPreserve`/ScalabilityOverrides 与 Stateless `EmitterState` 全反射读写编译。
- **Stateless 轻量发射器（UE 5.7+）**：实测完整 Stateless 发射器、生成配置与全部 12 种 Distribution 读写编译（在 UE 5.3–5.6 上安全提示、不崩溃）。
- **永久注释、静态开关、独立模板与 Git 同步**：实测 `;` 注释往返不丢、`StaticSwitch` 编译期分支、独立 Emitter 模板继承与独立 Script 从零创建，以及 `.ndsl` 硬盘导出 / 导入 / Diff 全闭环。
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
