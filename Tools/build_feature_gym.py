import os
import unreal


def build_asset(name, folder, dsl, wait_gpu=True):
    pkg_path = f"{folder}/{name}"
    if unreal.EditorAssetLibrary.does_asset_exist(pkg_path):
        unreal.EditorAssetLibrary.delete_asset(pkg_path)

    asset_path = unreal.NiagaraDslToolset.create_system(name, folder)
    if not asset_path:
        raise RuntimeError(f"Failed to create Niagara system {pkg_path}")

    return finalize_dsl_asset(asset_path, pkg_path, name, dsl, wait_gpu=wait_gpu)


def build_standalone_script(name, folder, usage, dsl):
    pkg_path = f"{folder}/{name}"
    if unreal.EditorAssetLibrary.does_asset_exist(pkg_path):
        unreal.EditorAssetLibrary.delete_asset(pkg_path)

    asset_path = unreal.NiagaraDslToolset.create_script(name, folder, usage)
    if not asset_path:
        raise RuntimeError(f"Failed to create standalone Niagara script {pkg_path}")

    return finalize_dsl_asset(asset_path, pkg_path, name, dsl, wait_gpu=False)


def build_standalone_emitter(name, folder, dsl, parent_path=""):
    pkg_path = f"{folder}/{name}"
    if unreal.EditorAssetLibrary.does_asset_exist(pkg_path):
        unreal.EditorAssetLibrary.delete_asset(pkg_path)

    asset_path = unreal.NiagaraDslToolset.create_emitter(name, folder, parent_path)
    if not asset_path:
        raise RuntimeError(f"Failed to create standalone Niagara emitter {pkg_path}")

    return finalize_dsl_asset(asset_path, pkg_path, name, dsl, wait_gpu=False)


def finalize_dsl_asset(asset_path, pkg_path, name, dsl, wait_gpu=True):
    write_res = unreal.NiagaraDslToolset.write(asset_path, dsl, "")
    if not write_res.revision:
        raise RuntimeError(f"Write failed for {asset_path}")

    read_res = unreal.NiagaraDslToolset.read(asset_path, "")
    # Verify byte-idempotent round-trip
    re_write = unreal.NiagaraDslToolset.write(asset_path, read_res.dsl, "")
    if not re_write.dsl_omitted:
        unreal.log_warning(f"Round-trip not byte-identical for {asset_path}")

    compile_res = unreal.NiagaraDslToolset.compile(asset_path, wait_gpu, False)
    if not compile_res.success:
        raise RuntimeError(f"Compile failed for {asset_path}: {list(compile_res.errors)}")

    # Saving also automatically updates the Git-ready mirror under <ProjectDir>/NiagaraDsl/.../*.ndsl!
    unreal.EditorAssetLibrary.save_asset(pkg_path, only_if_is_dirty=False)

    # Also keep Examples/<name>.ndsl synced for quick browsing
    examples_dir = os.path.join(unreal.Paths.project_dir(), "Examples")
    os.makedirs(examples_dir, exist_ok=True)
    with open(os.path.join(examples_dir, f"{name}.ndsl"), "w", encoding="utf-8", newline="\n") as f:
        f.write(read_res.dsl + "\n")

    unreal.log(f"[FeatureGym] Built & compiled {asset_path} (scripts={compile_res.compiled_scripts}, status={compile_res.status})")
    return asset_path


SPARKS_DSL = r'''
(system `$system`
  (settings :`WarmupTime` 0.5)
  (user-vars
    (var `User.Speed` :type "Float" :default 220.0)
    (var `User.CoreColor` :type "LinearColor" :default [1.0 0.55 0.15 1.0]))
)
(emitter `Sparks`
  (settings :`bDeterminism` true :`RandomSeed` 42)
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 60.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle`
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` (dynamic `UniformRangedFloat` :`Minimum` 0.8 :`Maximum` 2.0)
      :`Color Mode` "Direct Set"
      :`Color` (link `User.CoreColor`)
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 14.0)
    (module `AddVelocityInCone`
      :`Cone Angle` 28.0
      :`Velocity Strength` (link `User.Speed`)))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `GravityForce` :`Gravity` [0.0 0.0 -320.0])
    (module `Drag` :`Drag` (hlsl "lerp(0.15, 1.8, Particles.NormalizedAge)"))
    (module `ScaleSpriteSize`
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.3) (0.2 1.2) (1.0 0.0)))
    (module `Color`
      :script "/Niagara/Modules/Update/Color/Color.Color"
      :`Color` (dynamic `ColorFromCurve`
        :`ColorCurve` (color-curve :interp "Linear"
          (0.0 [4.0 3.2 1.2 1.0])
          (0.45 [3.5 1.1 0.15 1.0])
          (1.0 [1.2 0.1 0.02 0.0]))))
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"
    :`FacingMode` "FaceCamera"))
'''

FOUNTAIN_DSL = r'''
(system `$system`
  (settings :`WarmupTime` 1.0)
  (user-vars
    (var `User.JetPower` :type "Float" :default 360.0))
)
(emitter `CoreStream`
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 90.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle`
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` (dynamic `UniformRangedFloat` :`Minimum` 1.0 :`Maximum` 1.6)
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 16.0)
    (module `AddVelocityInCone`
      :`Cone Angle` 14.0
      :`Velocity Strength` (link `User.JetPower`))
    (set-params
      (set `Particles.CustomTag` :type "Float" :value 1.0)))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `GravityForce` :`Gravity` [0.0 0.0 -520.0])
    (module `ScaleSpriteSize`
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.4) (0.5 1.1) (1.0 0.15)))
    (module `Color`
      :script "/Niagara/Modules/Update/Color/Color.Color"
      :`Color` (dynamic `ColorFromCurve`
        :`ColorCurve` (color-curve :interp "Linear"
          (0.0 [2.2 3.0 3.8 1.0])
          (0.6 [0.4 1.6 3.2 0.9])
          (1.0 [0.1 0.4 1.8 0.0]))))
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"))

(emitter `MistHalo`
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 28.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle`
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` (dynamic `UniformRangedFloat` :`Minimum` 1.2 :`Maximum` 2.4)
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 42.0)
    (module `AddVelocityInCone`
      :`Cone Angle` 55.0
      :`Velocity Strength` 90.0))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `Drag` :`Drag` 1.2)
    (module `ScaleSpriteSize`
      :`Uniform Curve Sprite Scale` (curve :interp "Linear" (0.0 0.5) (1.0 1.8)))
    (module `Color`
      :script "/Niagara/Modules/Update/Color/Color.Color"
      :`Color` (dynamic `ColorFromCurve`
        :`ColorCurve` (color-curve :interp "Linear"
          (0.0 [0.6 1.4 2.2 0.0])
          (0.25 [0.5 1.2 2.0 0.45])
          (1.0 [0.2 0.6 1.4 0.0]))))
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
'''

GPU_SWIRL_DSL = r'''
(system `$system`
  (settings :`WarmupTime` 0.5)
)
(emitter `GpuRibbons`
  (settings
    :`SimTarget` "GPUComputeSim"
    :`CalculateBoundsMode` "Fixed")
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 180.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle`
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` (dynamic `UniformRangedFloat` :`Minimum` 1.2 :`Maximum` 2.2)
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 10.0)
    (module `AddVelocityInCone`
      :`Cone Angle` 40.0
      :`Velocity Strength` 180.0))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `GravityForce` :`Gravity` [0.0 0.0 -140.0])
    (module `Drag` :`Drag` (hlsl "0.4 + 1.2 * Particles.NormalizedAge"))
    (module `ScaleSpriteSize`
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.2) (0.35 1.3) (1.0 0.0)))
    (module `Color`
      :script "/Niagara/Modules/Update/Color/Color.Color"
      :`Color` (dynamic `ColorFromCurve`
        :`ColorCurve` (color-curve :interp "Linear"
          (0.0 [0.2 3.8 3.2 1.0])
          (0.5 [1.8 0.5 3.8 0.95])
          (1.0 [3.5 0.2 1.6 0.0]))))
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"))
'''

STANDALONE_MODULE_DSL = r'''
; 全项目可复用的独立 Niagara Module 资产：内置 StaticSwitch 编译期切换“螺旋轨道 / 纯上升”两种运动模式
(script `NM_Gym_OrbitPulse` :usage "Module" :library-visibility "Library" :category "NiagaraAsCode"
  :description "Applies optional helical orbital swirl controlled by a compile-time StaticSwitch."
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `get_1` (`MapGet` :in `in_1`
    (pin `Particles.Position` :type "Position")
    (pin `Particles.Velocity` :type "Vector")
    (pin `Engine.DeltaTime` :type "Float")
    (pin `Module.OrbitSpeed` :type "Float" :default 380.0)
    (pin `Module.RiseSpeed` :type "Float" :default 140.0)))
  ; 模式 A（开启轨道）：切向旋转 + 向心牵引 + 垂直爬升
  (bind `hlsl_1` (`CustomHlsl`
    :title "ComputeOrbit"
    :code "float3 r = float3(Pos.x, Pos.y, 0.0);\nfloat d = max(length(r), 1.0);\nfloat3 tanDir = float3(-r.y, r.x, 0.0) / d;\nfloat3 pull = -(r / d) * (d * 1.4);\nOutVel = Vel + (tanDir * OrbitSpeed + pull + float3(0.0, 0.0, RiseSpeed)) * Dt;"
    (pin `Pos` :dir "in" :type "Position" :value `get_1.Particles.Position`)
    (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
    (pin `Dt` :dir "in" :type "Float" :value `get_1.Engine.DeltaTime`)
    (pin `OrbitSpeed` :dir "in" :type "Float" :value `get_1.Module.OrbitSpeed`)
    (pin `RiseSpeed` :dir "in" :type "Float" :value `get_1.Module.RiseSpeed`)
    (pin `OutVel` :dir "out" :type "Vector")))
  ; 模式 B（关闭轨道）：仅施加稳定垂直浮力
  (bind `hlsl_2` (`CustomHlsl`
    :title "ComputeStraightRise"
    :code "OutVel = Vel + float3(0.0, 0.0, RiseSpeed) * Dt;"
    (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
    (pin `Dt` :dir "in" :type "Float" :value `get_1.Engine.DeltaTime`)
    (pin `RiseSpeed` :dir "in" :type "Float" :value `get_1.Module.RiseSpeed`)
    (pin `OutVel` :dir "out" :type "Vector")))
  ; StaticSwitch 静态开关：编译期按需裁剪分支，零运行时开销
  (bind `sw_1` (`StaticSwitch`
    :name `UseOrbitMode`
    :type "Bool"
    :default true
    (pin `ChosenVel` :type "Vector" :`true` `hlsl_1.OutVel` :`false` `hlsl_2.OutVel`)))
  (bind `set_1` (`MapSet` :in `in_1`
    (pin `Particles.Velocity` :type "Vector" :value `sw_1.ChosenVel`)))
  (bind `out_1` (`Output`
    (pin `Out` :type "ParameterMap" :value `set_1`))))
'''

STANDALONE_EMITTER_DSL_TMPL = r'''
; 全项目可继承的独立发射器母版：默认挂载独立模块 NM_Gym_OrbitPulse
(emitter `NE_Gym_BaseOrbiter`
  (settings :`bLocalSpace` true :`bDeterminism` true :`RandomSeed` 23)
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 55.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle`
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` (dynamic `UniformRangedFloat` :`Minimum` 1.5 :`Maximum` 2.3)
      :`Color Mode` "Direct Set"
      :`Color` [4.0 2.6 0.4 1.0]
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 12.0)
    (module `AddVelocityInCone` :`Cone Angle` 65.0 :`Velocity Strength` 95.0))
  ; 主更新循环：调用独立 StaticSwitch 模块
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `NM_Gym_OrbitPulse` :script "{module_path}" :`UseOrbitMode` true :`OrbitSpeed` 420.0 :`RiseSpeed` 150.0)
    (module `Drag` :`Drag` 1.1)
    (module `ScaleSpriteSize`
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.25) (0.35 1.15) (1.0 0.0)))
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"))
'''

INHERITED_SYSTEM_DSL_TMPL = r'''
; 继承复用演示系统：两个子发射器同时继承独立母版 NE_Gym_BaseOrbiter，通过 StaticSwitch 切换出“金色螺旋”和“冰蓝直冲”两种截然不同的效果
(system `$system`
  (settings :`WarmupTime` 1.0))

; 子发射器 A：保持母版螺旋模式，仅微调速率
(emitter `GoldOrbits`
  (inherits "{emitter_path}")
  (settings :`bLocalSpace` true :`bDeterminism` true :`RandomSeed` 23)
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :inherited true :`Life Cycle Mode` "Self")
    (module `SpawnRate` :script "/Niagara/Modules/Emitter/SpawnRate.SpawnRate" :inherited true :`SpawnRate` 65.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle" :inherited true
      :`Lifetime` (dynamic `UniformRangedFloat` :script "/Niagara/DynamicInputs/UniformRange/UniformRangedFloat.UniformRangedFloat" :`Minimum` 1.5 :`Maximum` 2.3)
      :`Color` [4.2 2.8 0.4 1.0]
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 12.0)
    (module `AddVelocityInCone` :script "/Niagara/Modules/Spawn/Velocity/AddVelocityInCone.AddVelocityInCone" :inherited true :`Velocity Strength` 95.0 :`Cone Angle` 65.0))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState" :inherited true)
    (module `NM_Gym_OrbitPulse` :script "{module_path}" :inherited true :`OrbitSpeed` 460.0 :`RiseSpeed` 155.0)
    (module `Drag` :script "/Niagara/Modules/Update/Forces/Drag.Drag" :inherited true :`Use Linear Drag` true :`Drag` 1.1)
    (module `ScaleSpriteSize` :script "/Niagara/Modules/Update/Size/ScaleSpriteSize.ScaleSpriteSize" :inherited true
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.25) (0.35 1.15) (1.0 0.0)))
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity" :inherited true))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties" :inherited true
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial" :`Alignment` "VelocityAligned"))

; 子发射器 B：继承同一母版，但关闭 StaticSwitch 开关（UseOrbitMode=false）并改冰蓝色，呈现中央笔直升腾流
(emitter `IcePlume`
  (inherits "{emitter_path}")
  (settings :`bLocalSpace` true :`bDeterminism` true :`RandomSeed` 29)
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :inherited true :`Life Cycle Mode` "Self")
    (module `SpawnRate` :script "/Niagara/Modules/Emitter/SpawnRate.SpawnRate" :inherited true :`SpawnRate` 40.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle" :inherited true
      :`Lifetime` (dynamic `UniformRangedFloat` :script "/Niagara/DynamicInputs/UniformRange/UniformRangedFloat.UniformRangedFloat" :`Minimum` 1.2 :`Maximum` 1.9)
      :`Color` [0.4 3.4 4.5 1.0]
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 10.0)
    (module `AddVelocityInCone` :script "/Niagara/Modules/Spawn/Velocity/AddVelocityInCone.AddVelocityInCone" :inherited true :`Velocity Strength` 40.0 :`Cone Angle` 15.0))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState" :inherited true)
    (module `NM_Gym_OrbitPulse` :script "{module_path}" :inherited true :`UseOrbitMode` false :`RiseSpeed` 240.0)
    (module `Drag` :script "/Niagara/Modules/Update/Forces/Drag.Drag" :inherited true :`Use Linear Drag` true :`Drag` 0.8)
    (module `ScaleSpriteSize` :script "/Niagara/Modules/Update/Size/ScaleSpriteSize.ScaleSpriteSize" :inherited true
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.25) (0.35 1.15) (1.0 0.0)))
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity" :inherited true))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties" :inherited true
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial" :`Alignment` "VelocityAligned"))
'''

FIREWORKS_EVENT_DSL = r'''
; 烟花事件联动演示：Rocket 粒子死亡时发出 DeathEvent，触发 Burst 炸开二级粉金火花
(system `$system`
  (settings :`WarmupTime` 1.2)
  (user-vars
    (var `User.LaunchSpeed` :type "Float" :default 400.0)
    (var `User.FireworkMat` :type "MaterialInterface"
      :default (object "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
    (var `User.BurstSizeCurve` :type "NiagaraDataInterfaceCurve"
      :default (curve :interp "Cubic" (0.0 0.25) (0.25 1.3) (1.0 0.0))))
)

; 二级爆炸发射器：不主动发射，仅监听 Rocket 的 DeathEvent 生成 28 颗礼花弹
(emitter `Burst`
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self"))
  (stage `ParticleSpawn`
    (module `InitializeParticle`
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` (dynamic `UniformRangedFloat` :`Minimum` 0.9 :`Maximum` 1.5)
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 14.0))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `GravityForce` :`Gravity` [0.0 0.0 -260.0])
    (module `Drag` :`Drag` 1.6)
    (module `ScaleSpriteSize`
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.3) (0.25 1.25) (1.0 0.0)))
    (module `Color`
      :script "/Niagara/Modules/Update/Color/Color.Color"
      :`Color` (dynamic `ColorFromCurve`
        :`ColorCurve` (color-curve :interp "Linear"
          (0.0 [4.5 3.8 1.5 1.0])
          (0.35 [4.2 0.7 2.6 1.0])
          (1.0 [1.6 0.15 0.6 0.0]))))
    (module `SolveForcesAndVelocity`))
  (event-handler `EventHandler_0`
    :source-emitter `Rocket`
    :source-event `DeathEvent`
    :execution-mode "SpawnedParticles"
    :spawn-number 28
    :max-events 64
    (module `ReceiveDeathEvent` :script "/Niagara/Modules/Events/ReceiveDeathEvent.ReceiveDeathEvent")
    (module `AddVelocityInCone`
      :`Cone Angle` 180.0
      :`Velocity Strength` (dynamic `UniformRangedFloat` :`Minimum` 160.0 :`Maximum` 260.0)))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"))

(emitter `Rocket`
  (settings :`bRequiresPersistentIDs` true)
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 1.2))
  (stage `ParticleSpawn`
    (module `InitializeParticle`
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` (dynamic `UniformRangedFloat` :`Minimum` 0.95 :`Maximum` 1.25)
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 18.0)
    (module `AddVelocityInCone`
      :`Cone Angle` 12.0
      :`Velocity Strength` (link `User.LaunchSpeed`)))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `GenerateDeathEvent` :script "/Niagara/Modules/Events/GenerateDeathEvent.GenerateDeathEvent")
    (module `GravityForce` :`Gravity` [0.0 0.0 -180.0])
    (module `Color`
      :script "/Niagara/Modules/Update/Color/Color.Color"
      :`Color` (dynamic `ColorFromCurve`
        :`ColorCurve` (color-curve :interp "Linear"
          (0.0 [4.0 3.6 2.2 1.0])
          (1.0 [4.5 2.0 0.4 1.0]))))
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"))
'''

STANDALONE_MODULE_DSL = r'''
; 全项目可复用的独立 Niagara Module 资产：内置 StaticSwitch 编译期切换“螺旋轨道 / 纯上升”两种运动模式
(script `NM_Gym_OrbitPulse` :usage "Module" :library-visibility "Library" :category "NiagaraAsCode"
  :description "Applies optional helical orbital swirl controlled by a compile-time StaticSwitch."
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `get_1` (`MapGet` :in `in_1`
    (pin `Particles.Position` :type "Position")
    (pin `Particles.Velocity` :type "Vector")
    (pin `Engine.DeltaTime` :type "Float")
    (pin `Module.OrbitSpeed` :type "Float" :default 380.0)
    (pin `Module.RiseSpeed` :type "Float" :default 140.0)))
  ; 模式 A（开启轨道）：切向旋转 + 向心牵引 + 垂直爬升
  (bind `hlsl_1` (`CustomHlsl`
    :title "ComputeOrbit"
    :code "float3 r = float3(Pos.x, Pos.y, 0.0);\nfloat d = max(length(r), 1.0);\nfloat3 tanDir = float3(-r.y, r.x, 0.0) / d;\nfloat3 pull = -(r / d) * (d * 1.4);\nOutVel = Vel + (tanDir * OrbitSpeed + pull + float3(0.0, 0.0, RiseSpeed)) * Dt;"
    (pin `Pos` :dir "in" :type "Position" :value `get_1.Particles.Position`)
    (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
    (pin `Dt` :dir "in" :type "Float" :value `get_1.Engine.DeltaTime`)
    (pin `OrbitSpeed` :dir "in" :type "Float" :value `get_1.Module.OrbitSpeed`)
    (pin `RiseSpeed` :dir "in" :type "Float" :value `get_1.Module.RiseSpeed`)
    (pin `OutVel` :dir "out" :type "Vector")))
  ; 模式 B（关闭轨道）：仅施加稳定垂直浮力
  (bind `hlsl_2` (`CustomHlsl`
    :title "ComputeStraightRise"
    :code "OutVel = Vel + float3(0.0, 0.0, RiseSpeed) * Dt;"
    (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
    (pin `Dt` :dir "in" :type "Float" :value `get_1.Engine.DeltaTime`)
    (pin `RiseSpeed` :dir "in" :type "Float" :value `get_1.Module.RiseSpeed`)
    (pin `OutVel` :dir "out" :type "Vector")))
  ; StaticSwitch 静态开关：编译期按需裁剪分支，零运行时开销
  (bind `sw_1` (`StaticSwitch`
    :name `UseOrbitMode`
    :type "Bool"
    :default true
    (pin `ChosenVel` :type "Vector" :`true` `hlsl_1.OutVel` :`false` `hlsl_2.OutVel`)))
  (bind `set_1` (`MapSet` :in `in_1`
    (pin `Particles.Velocity` :type "Vector" :value `sw_1.ChosenVel`)))
  (bind `out_1` (`Output`
    (pin `Out` :type "ParameterMap" :value `set_1`))))
'''

STANDALONE_EMITTER_DSL_TMPL = r'''
; 全项目可继承的独立发射器母版：默认挂载独立模块 NM_Gym_OrbitPulse
(emitter `NE_Gym_BaseOrbiter`
  (settings :`bLocalSpace` true :`bDeterminism` true :`RandomSeed` 23)
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 55.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle`
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` (dynamic `UniformRangedFloat` :`Minimum` 1.5 :`Maximum` 2.3)
      :`Color Mode` "Direct Set"
      :`Color` [4.0 2.6 0.4 1.0]
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 12.0)
    (module `AddVelocityInCone` :`Cone Angle` 65.0 :`Velocity Strength` 95.0))
  ; 主更新循环：调用独立 StaticSwitch 模块
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `NM_Gym_OrbitPulse` :script "{module_path}" :`UseOrbitMode` true :`OrbitSpeed` 420.0 :`RiseSpeed` 150.0)
    (module `Drag` :`Drag` 1.1)
    (module `ScaleSpriteSize`
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.25) (0.35 1.15) (1.0 0.0)))
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"))
'''

INHERITED_SYSTEM_DSL_TMPL = r'''
; 继承复用演示系统：两个子发射器同时继承独立母版 NE_Gym_BaseOrbiter，通过 StaticSwitch 切换出“金色螺旋”和“冰蓝直冲”两种截然不同的效果
(system `$system`
  (settings :`WarmupTime` 1.0))

; 子发射器 A：保持母版螺旋模式，仅微调速率
(emitter `GoldOrbits`
  (inherits "{emitter_path}")
  (settings :`bLocalSpace` true :`bDeterminism` true :`RandomSeed` 23)
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :inherited true :`Life Cycle Mode` "Self")
    (module `SpawnRate` :script "/Niagara/Modules/Emitter/SpawnRate.SpawnRate" :inherited true :`SpawnRate` 65.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle" :inherited true
      :`Lifetime` (dynamic `UniformRangedFloat` :script "/Niagara/DynamicInputs/UniformRange/UniformRangedFloat.UniformRangedFloat" :`Minimum` 1.5 :`Maximum` 2.3)
      :`Color` [4.2 2.8 0.4 1.0]
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 12.0)
    (module `AddVelocityInCone` :script "/Niagara/Modules/Spawn/Velocity/AddVelocityInCone.AddVelocityInCone" :inherited true :`Velocity Strength` 95.0 :`Cone Angle` 65.0))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState" :inherited true)
    (module `NM_Gym_OrbitPulse` :script "{module_path}" :inherited true :`OrbitSpeed` 460.0 :`RiseSpeed` 155.0)
    (module `Drag` :script "/Niagara/Modules/Update/Forces/Drag.Drag" :inherited true :`Use Linear Drag` true :`Drag` 1.1)
    (module `ScaleSpriteSize` :script "/Niagara/Modules/Update/Size/ScaleSpriteSize.ScaleSpriteSize" :inherited true
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.25) (0.35 1.15) (1.0 0.0)))
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity" :inherited true))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties" :inherited true
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial" :`Alignment` "VelocityAligned"))

; 子发射器 B：继承同一母版，但关闭 StaticSwitch 开关（UseOrbitMode=false）并改冰蓝色，呈现中央笔直升腾流
(emitter `IcePlume`
  (inherits "{emitter_path}")
  (settings :`bLocalSpace` true :`bDeterminism` true :`RandomSeed` 29)
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :inherited true :`Life Cycle Mode` "Self")
    (module `SpawnRate` :script "/Niagara/Modules/Emitter/SpawnRate.SpawnRate" :inherited true :`SpawnRate` 40.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle" :inherited true
      :`Lifetime` (dynamic `UniformRangedFloat` :script "/Niagara/DynamicInputs/UniformRange/UniformRangedFloat.UniformRangedFloat" :`Minimum` 1.2 :`Maximum` 1.9)
      :`Color` [0.4 3.4 4.5 1.0]
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 10.0)
    (module `AddVelocityInCone` :script "/Niagara/Modules/Spawn/Velocity/AddVelocityInCone.AddVelocityInCone" :inherited true :`Velocity Strength` 40.0 :`Cone Angle` 15.0))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState" :inherited true)
    (module `NM_Gym_OrbitPulse` :script "{module_path}" :inherited true :`UseOrbitMode` false :`RiseSpeed` 240.0)
    (module `Drag` :script "/Niagara/Modules/Update/Forces/Drag.Drag" :inherited true :`Use Linear Drag` true :`Drag` 0.8)
    (module `ScaleSpriteSize` :script "/Niagara/Modules/Update/Size/ScaleSpriteSize.ScaleSpriteSize" :inherited true
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.25) (0.35 1.15) (1.0 0.0)))
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity" :inherited true))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties" :inherited true
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial" :`Alignment` "VelocityAligned"))
'''

SCRATCHPAD_VORTEX_DSL = r'''
(system `$system`
  (settings :`WarmupTime` 1.0)
)

(scratch-pad `SpiralForce`
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `get_1` (`MapGet` :in `in_1`
    (pin `Particles.Position` :type "Position")
    (pin `Particles.Velocity` :type "Vector")
    (pin `Engine.DeltaTime` :type "Float")
    (pin `Module.SwirlStrength` :type "Float" :default 460.0)
    (pin `Module.LiftForce` :type "Float" :default 160.0)))
  (bind `hlsl_1` (`CustomHlsl`
    :title "ComputeHelixVortex"
    :code "float3 radial = float3(Pos.x, Pos.y, 0.0);\nfloat dist = max(length(radial), 1.0);\nfloat3 tangent = float3(-radial.y, radial.x, 0.0) / dist;\nfloat3 inward = -(radial / dist) * (dist * 1.8);\nOutVel = Vel + (tangent * Strength + inward + float3(0.0, 0.0, Lift)) * Dt;"
    (pin `Pos` :dir "in" :type "Position" :value `get_1.Particles.Position`)
    (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
    (pin `Dt` :dir "in" :type "Float" :value `get_1.Engine.DeltaTime`)
    (pin `Strength` :dir "in" :type "Float" :value `get_1.Module.SwirlStrength`)
    (pin `Lift` :dir "in" :type "Float" :value `get_1.Module.LiftForce`)
    (pin `OutVel` :dir "out" :type "Vector")))
  (bind `set_1` (`MapSet` :in `in_1`
    (pin `Particles.Velocity` :type "Vector" :value `hlsl_1.OutVel`)))
  (bind `out_1` (`Output`
    (pin `Out` :type "ParameterMap" :value `set_1`))))

(emitter `HelixVortex`
  (settings :`bLocalSpace` true :`bDeterminism` true :`RandomSeed` 19)
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 95.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle`
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` (dynamic `UniformRangedFloat` :`Minimum` 1.8 :`Maximum` 2.6)
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 11.0)
    (module `AddVelocityInCone`
      :`Cone Angle` 68.0
      :`Velocity Strength` 115.0))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `SpiralForce` :script "scratch-pad/SpiralForce" :`SwirlStrength` 520.0 :`LiftForce` 175.0)
    (module `Drag` :`Drag` 1.25)
    (module `ScaleSpriteSize`
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.25) (0.35 1.15) (1.0 0.0)))
    (module `Color`
      :script "/Niagara/Modules/Update/Color/Color.Color"
      :`Color` (dynamic `ColorFromCurve`
        :`ColorCurve` (color-curve :interp "Linear"
          (0.0 [0.3 3.6 4.2 1.0])
          (0.55 [0.8 1.4 4.2 0.95])
          (1.0 [4.0 2.4 0.5 0.0]))))
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"))
'''

STANDALONE_MODULE_DSL = r'''
; 全项目可复用的独立 Niagara Module 资产：内置 StaticSwitch 编译期切换“螺旋轨道 / 纯上升”两种运动模式
(script `NM_Gym_OrbitPulse` :usage "Module" :library-visibility "Library" :category "NiagaraAsCode"
  :description "Applies optional helical orbital swirl controlled by a compile-time StaticSwitch."
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `get_1` (`MapGet` :in `in_1`
    (pin `Particles.Position` :type "Position")
    (pin `Particles.Velocity` :type "Vector")
    (pin `Engine.DeltaTime` :type "Float")
    (pin `Module.OrbitSpeed` :type "Float" :default 380.0)
    (pin `Module.RiseSpeed` :type "Float" :default 140.0)))
  ; 模式 A（开启轨道）：切向旋转 + 向心牵引 + 垂直爬升
  (bind `hlsl_1` (`CustomHlsl`
    :title "ComputeOrbit"
    :code "float3 r = float3(Pos.x, Pos.y, 0.0);\nfloat d = max(length(r), 1.0);\nfloat3 tanDir = float3(-r.y, r.x, 0.0) / d;\nfloat3 pull = -(r / d) * (d * 1.4);\nOutVel = Vel + (tanDir * OrbitSpeed + pull + float3(0.0, 0.0, RiseSpeed)) * Dt;"
    (pin `Pos` :dir "in" :type "Position" :value `get_1.Particles.Position`)
    (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
    (pin `Dt` :dir "in" :type "Float" :value `get_1.Engine.DeltaTime`)
    (pin `OrbitSpeed` :dir "in" :type "Float" :value `get_1.Module.OrbitSpeed`)
    (pin `RiseSpeed` :dir "in" :type "Float" :value `get_1.Module.RiseSpeed`)
    (pin `OutVel` :dir "out" :type "Vector")))
  ; 模式 B（关闭轨道）：仅施加稳定垂直浮力
  (bind `hlsl_2` (`CustomHlsl`
    :title "ComputeStraightRise"
    :code "OutVel = Vel + float3(0.0, 0.0, RiseSpeed) * Dt;"
    (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
    (pin `Dt` :dir "in" :type "Float" :value `get_1.Engine.DeltaTime`)
    (pin `RiseSpeed` :dir "in" :type "Float" :value `get_1.Module.RiseSpeed`)
    (pin `OutVel` :dir "out" :type "Vector")))
  ; StaticSwitch 静态开关：编译期按需裁剪分支，零运行时开销
  (bind `sw_1` (`StaticSwitch`
    :name `UseOrbitMode`
    :type "Bool"
    :default true
    (pin `ChosenVel` :type "Vector" :`true` `hlsl_1.OutVel` :`false` `hlsl_2.OutVel`)))
  (bind `set_1` (`MapSet` :in `in_1`
    (pin `Particles.Velocity` :type "Vector" :value `sw_1.ChosenVel`)))
  (bind `out_1` (`Output`
    (pin `Out` :type "ParameterMap" :value `set_1`))))
'''

STANDALONE_EMITTER_DSL_TMPL = r'''
; 全项目可继承的独立发射器母版：默认挂载独立模块 NM_Gym_OrbitPulse
(emitter `NE_Gym_BaseOrbiter`
  (settings :`bLocalSpace` true :`bDeterminism` true :`RandomSeed` 23)
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 55.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle`
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` (dynamic `UniformRangedFloat` :`Minimum` 1.5 :`Maximum` 2.3)
      :`Color Mode` "Direct Set"
      :`Color` [4.0 2.6 0.4 1.0]
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 12.0)
    (module `AddVelocityInCone` :`Cone Angle` 65.0 :`Velocity Strength` 95.0))
  ; 主更新循环：调用独立 StaticSwitch 模块
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `NM_Gym_OrbitPulse` :script "{module_path}" :`UseOrbitMode` true :`OrbitSpeed` 420.0 :`RiseSpeed` 150.0)
    (module `Drag` :`Drag` 1.1)
    (module `ScaleSpriteSize`
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.25) (0.35 1.15) (1.0 0.0)))
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"))
'''

INHERITED_SYSTEM_DSL_TMPL = r'''
; 继承复用演示系统：两个子发射器同时继承独立母版 NE_Gym_BaseOrbiter，通过 StaticSwitch 切换出“金色螺旋”和“冰蓝直冲”两种截然不同的效果
(system `$system`
  (settings :`WarmupTime` 1.0))

; 子发射器 A：保持母版螺旋模式，仅微调速率
(emitter `GoldOrbits`
  (inherits "{emitter_path}")
  (settings :`bLocalSpace` true :`bDeterminism` true :`RandomSeed` 23)
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :inherited true :`Life Cycle Mode` "Self")
    (module `SpawnRate` :script "/Niagara/Modules/Emitter/SpawnRate.SpawnRate" :inherited true :`SpawnRate` 65.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle" :inherited true
      :`Lifetime` (dynamic `UniformRangedFloat` :script "/Niagara/DynamicInputs/UniformRange/UniformRangedFloat.UniformRangedFloat" :`Minimum` 1.5 :`Maximum` 2.3)
      :`Color` [4.2 2.8 0.4 1.0]
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 12.0)
    (module `AddVelocityInCone` :script "/Niagara/Modules/Spawn/Velocity/AddVelocityInCone.AddVelocityInCone" :inherited true :`Velocity Strength` 95.0 :`Cone Angle` 65.0))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState" :inherited true)
    (module `NM_Gym_OrbitPulse` :script "{module_path}" :inherited true :`OrbitSpeed` 460.0 :`RiseSpeed` 155.0)
    (module `Drag` :script "/Niagara/Modules/Update/Forces/Drag.Drag" :inherited true :`Use Linear Drag` true :`Drag` 1.1)
    (module `ScaleSpriteSize` :script "/Niagara/Modules/Update/Size/ScaleSpriteSize.ScaleSpriteSize" :inherited true
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.25) (0.35 1.15) (1.0 0.0)))
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity" :inherited true))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties" :inherited true
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial" :`Alignment` "VelocityAligned"))

; 子发射器 B：继承同一母版，但关闭 StaticSwitch 开关（UseOrbitMode=false）并改冰蓝色，呈现中央笔直升腾流
(emitter `IcePlume`
  (inherits "{emitter_path}")
  (settings :`bLocalSpace` true :`bDeterminism` true :`RandomSeed` 29)
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :inherited true :`Life Cycle Mode` "Self")
    (module `SpawnRate` :script "/Niagara/Modules/Emitter/SpawnRate.SpawnRate" :inherited true :`SpawnRate` 40.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle" :inherited true
      :`Lifetime` (dynamic `UniformRangedFloat` :script "/Niagara/DynamicInputs/UniformRange/UniformRangedFloat.UniformRangedFloat" :`Minimum` 1.2 :`Maximum` 1.9)
      :`Color` [0.4 3.4 4.5 1.0]
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 10.0)
    (module `AddVelocityInCone` :script "/Niagara/Modules/Spawn/Velocity/AddVelocityInCone.AddVelocityInCone" :inherited true :`Velocity Strength` 40.0 :`Cone Angle` 15.0))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState" :inherited true)
    (module `NM_Gym_OrbitPulse` :script "{module_path}" :inherited true :`UseOrbitMode` false :`RiseSpeed` 240.0)
    (module `Drag` :script "/Niagara/Modules/Update/Forces/Drag.Drag" :inherited true :`Use Linear Drag` true :`Drag` 0.8)
    (module `ScaleSpriteSize` :script "/Niagara/Modules/Update/Size/ScaleSpriteSize.ScaleSpriteSize" :inherited true
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.25) (0.35 1.15) (1.0 0.0)))
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity" :inherited true))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties" :inherited true
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial" :`Alignment` "VelocityAligned"))
'''

STATELESS_MOTES_DSL = r'''
; UE 5.9 Stateless 轻量无状态发射器演示：极低开销 + 卷曲噪波扰动 + 尺寸与颜色渐变
(system `$system`)

(emitter `FastMotes` :mode "Stateless"
  (settings :`bDeterministic` true :`RandomSeed` 77)
  (spawn-info `Spawn_0`
    :`Type` "Rate"
    :`Rate` (dist :mode "UniformConstant" :values [120.0]))
  (module `NiagaraStatelessModule_InitializeParticle`
    :`LifetimeDistribution` (dist :mode "UniformRange" :values [1.1 2.1])
    :`ColorDistribution` (dist :mode "NonUniformConstant" :values [0.4 3.8 1.9 1.0])
    :`SpriteSizeDistribution` (dist :mode "UniformRange" :values [8.0 16.0]))
  (module `NiagaraStatelessModule_AddVelocity`
    :`VelocityType` "InCone"
    :`ConeVelocityDistribution` (dist :mode "UniformRange" :values [180.0 340.0])
    :`ConeAngle` 36.0)
  (module `NiagaraStatelessModule_CurlNoiseForce`
    :`NoiseStrength` 65.0
    :`NoiseFrequency` 18.0)
  (module `NiagaraStatelessModule_GravityForce`
    :`GravityDistribution` (dist :mode "NonUniformConstant" :values [0.0 0.0 -180.0]))
  (module `NiagaraStatelessModule_ScaleSpriteSize`
    :`ScaleDistribution` (dist :mode "UniformCurve"
      :curve (curve :interp "Cubic" (0.0 0.25) (0.3 1.25) (1.0 0.0))))
  (module `NiagaraStatelessModule_ScaleColor`
    :`ScaleDistribution` (dist :mode "ColorGradient"
      :color-curve (color-curve
        (0.0 [1.0 1.0 1.0 1.0])
        (0.6 [0.6 1.0 0.8 0.9])
        (1.0 [1.0 0.85 0.2 0.0]))))
  (module `NiagaraStatelessModule_SolveVelocitiesAndForces`)
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"))
'''

STANDALONE_MODULE_DSL = r'''
; 全项目可复用的独立 Niagara Module 资产：内置 StaticSwitch 编译期切换“螺旋轨道 / 纯上升”两种运动模式
(script `NM_Gym_OrbitPulse` :usage "Module" :library-visibility "Library" :category "NiagaraAsCode"
  :description "Applies optional helical orbital swirl controlled by a compile-time StaticSwitch."
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `get_1` (`MapGet` :in `in_1`
    (pin `Particles.Position` :type "Position")
    (pin `Particles.Velocity` :type "Vector")
    (pin `Engine.DeltaTime` :type "Float")
    (pin `Module.OrbitSpeed` :type "Float" :default 380.0)
    (pin `Module.RiseSpeed` :type "Float" :default 140.0)))
  ; 模式 A（开启轨道）：切向旋转 + 向心牵引 + 垂直爬升
  (bind `hlsl_1` (`CustomHlsl`
    :title "ComputeOrbit"
    :code "float3 r = float3(Pos.x, Pos.y, 0.0);\nfloat d = max(length(r), 1.0);\nfloat3 tanDir = float3(-r.y, r.x, 0.0) / d;\nfloat3 pull = -(r / d) * (d * 1.4);\nOutVel = Vel + (tanDir * OrbitSpeed + pull + float3(0.0, 0.0, RiseSpeed)) * Dt;"
    (pin `Pos` :dir "in" :type "Position" :value `get_1.Particles.Position`)
    (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
    (pin `Dt` :dir "in" :type "Float" :value `get_1.Engine.DeltaTime`)
    (pin `OrbitSpeed` :dir "in" :type "Float" :value `get_1.Module.OrbitSpeed`)
    (pin `RiseSpeed` :dir "in" :type "Float" :value `get_1.Module.RiseSpeed`)
    (pin `OutVel` :dir "out" :type "Vector")))
  ; 模式 B（关闭轨道）：仅施加稳定垂直浮力
  (bind `hlsl_2` (`CustomHlsl`
    :title "ComputeStraightRise"
    :code "OutVel = Vel + float3(0.0, 0.0, RiseSpeed) * Dt;"
    (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
    (pin `Dt` :dir "in" :type "Float" :value `get_1.Engine.DeltaTime`)
    (pin `RiseSpeed` :dir "in" :type "Float" :value `get_1.Module.RiseSpeed`)
    (pin `OutVel` :dir "out" :type "Vector")))
  ; StaticSwitch 静态开关：编译期按需裁剪分支，零运行时开销
  (bind `sw_1` (`StaticSwitch`
    :name `UseOrbitMode`
    :type "Bool"
    :default true
    (pin `ChosenVel` :type "Vector" :`true` `hlsl_1.OutVel` :`false` `hlsl_2.OutVel`)))
  (bind `set_1` (`MapSet` :in `in_1`
    (pin `Particles.Velocity` :type "Vector" :value `sw_1.ChosenVel`)))
  (bind `out_1` (`Output`
    (pin `Out` :type "ParameterMap" :value `set_1`))))
'''

STANDALONE_EMITTER_DSL_TMPL = r'''
; 全项目可继承的独立发射器母版：默认挂载独立模块 NM_Gym_OrbitPulse
(emitter `NE_Gym_BaseOrbiter`
  (settings :`bLocalSpace` true :`bDeterminism` true :`RandomSeed` 23)
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 55.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle`
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` (dynamic `UniformRangedFloat` :`Minimum` 1.5 :`Maximum` 2.3)
      :`Color Mode` "Direct Set"
      :`Color` [4.0 2.6 0.4 1.0]
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 12.0)
    (module `AddVelocityInCone` :`Cone Angle` 65.0 :`Velocity Strength` 95.0))
  ; 主更新循环：调用独立 StaticSwitch 模块
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `NM_Gym_OrbitPulse` :script "{module_path}" :`UseOrbitMode` true :`OrbitSpeed` 420.0 :`RiseSpeed` 150.0)
    (module `Drag` :`Drag` 1.1)
    (module `ScaleSpriteSize`
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.25) (0.35 1.15) (1.0 0.0)))
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"))
'''

INHERITED_SYSTEM_DSL_TMPL = r'''
; 继承复用演示系统：两个子发射器同时继承独立母版 NE_Gym_BaseOrbiter，通过 StaticSwitch 切换出“金色螺旋”和“冰蓝直冲”两种截然不同的效果
(system `$system`
  (settings :`WarmupTime` 1.0))

; 子发射器 A：保持母版螺旋模式，仅微调速率
(emitter `GoldOrbits`
  (inherits "{emitter_path}")
  (settings :`bLocalSpace` true :`bDeterminism` true :`RandomSeed` 23)
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :inherited true :`Life Cycle Mode` "Self")
    (module `SpawnRate` :script "/Niagara/Modules/Emitter/SpawnRate.SpawnRate" :inherited true :`SpawnRate` 65.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle" :inherited true
      :`Lifetime` (dynamic `UniformRangedFloat` :script "/Niagara/DynamicInputs/UniformRange/UniformRangedFloat.UniformRangedFloat" :`Minimum` 1.5 :`Maximum` 2.3)
      :`Color` [4.2 2.8 0.4 1.0]
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 12.0)
    (module `AddVelocityInCone` :script "/Niagara/Modules/Spawn/Velocity/AddVelocityInCone.AddVelocityInCone" :inherited true :`Velocity Strength` 95.0 :`Cone Angle` 65.0))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState" :inherited true)
    (module `NM_Gym_OrbitPulse` :script "{module_path}" :inherited true :`OrbitSpeed` 460.0 :`RiseSpeed` 155.0)
    (module `Drag` :script "/Niagara/Modules/Update/Forces/Drag.Drag" :inherited true :`Use Linear Drag` true :`Drag` 1.1)
    (module `ScaleSpriteSize` :script "/Niagara/Modules/Update/Size/ScaleSpriteSize.ScaleSpriteSize" :inherited true
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.25) (0.35 1.15) (1.0 0.0)))
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity" :inherited true))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties" :inherited true
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial" :`Alignment` "VelocityAligned"))

; 子发射器 B：继承同一母版，但关闭 StaticSwitch 开关（UseOrbitMode=false）并改冰蓝色，呈现中央笔直升腾流
(emitter `IcePlume`
  (inherits "{emitter_path}")
  (settings :`bLocalSpace` true :`bDeterminism` true :`RandomSeed` 29)
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :inherited true :`Life Cycle Mode` "Self")
    (module `SpawnRate` :script "/Niagara/Modules/Emitter/SpawnRate.SpawnRate" :inherited true :`SpawnRate` 40.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle" :inherited true
      :`Lifetime` (dynamic `UniformRangedFloat` :script "/Niagara/DynamicInputs/UniformRange/UniformRangedFloat.UniformRangedFloat" :`Minimum` 1.2 :`Maximum` 1.9)
      :`Color` [0.4 3.4 4.5 1.0]
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 10.0)
    (module `AddVelocityInCone` :script "/Niagara/Modules/Spawn/Velocity/AddVelocityInCone.AddVelocityInCone" :inherited true :`Velocity Strength` 40.0 :`Cone Angle` 15.0))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState" :inherited true)
    (module `NM_Gym_OrbitPulse` :script "{module_path}" :inherited true :`UseOrbitMode` false :`RiseSpeed` 240.0)
    (module `Drag` :script "/Niagara/Modules/Update/Forces/Drag.Drag" :inherited true :`Use Linear Drag` true :`Drag` 0.8)
    (module `ScaleSpriteSize` :script "/Niagara/Modules/Update/Size/ScaleSpriteSize.ScaleSpriteSize" :inherited true
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.25) (0.35 1.15) (1.0 0.0)))
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity" :inherited true))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties" :inherited true
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial" :`Alignment` "VelocityAligned"))
'''


def build_feature_gym_level(system_paths):
    level_path = "/Game/FeatureGym/L_NiagaraGym"
    level_sub = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    actor_sub = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)

    if unreal.EditorAssetLibrary.does_asset_exist(level_path):
        level_sub.load_level(level_path)
        for existing in list(actor_sub.get_all_level_actors()):
            cls_name = existing.get_class().get_name()
            if cls_name in ("StaticMeshActor", "DirectionalLight", "SkyLight", "NiagaraActor"):
                actor_sub.destroy_actor(existing)
    else:
        level_sub.new_level(level_path)

    # Neutral dark floor so glowing particles stand out cleanly
    cube_mesh = unreal.EditorAssetLibrary.load_asset("/Engine/BasicShapes/Cube.Cube")
    floor = actor_sub.spawn_actor_from_class(unreal.StaticMeshActor, unreal.Vector(0.0, 0.0, -50.0))
    floor.set_actor_label("GymFloor")
    floor.static_mesh_component.set_static_mesh(cube_mesh)
    floor.set_actor_scale3d(unreal.Vector(45.0, 45.0, 1.0))

    # 2-meter scale reference pillar (200 cm tall) neatly off to the side
    pillar = actor_sub.spawn_actor_from_class(unreal.StaticMeshActor, unreal.Vector(0.0, -480.0, 100.0))
    pillar.set_actor_label("ScaleReference_2m")
    pillar.static_mesh_component.set_static_mesh(cube_mesh)
    pillar.set_actor_scale3d(unreal.Vector(0.3, 0.3, 2.0))

    # Directional light + soft SkyLight for readable floor/scale reference
    sun = actor_sub.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0.0, 0.0, 500.0), unreal.Rotator(-45.0, -30.0, 0.0))
    sun.set_actor_label("GymDirectionalLight")
    sun.light_component.set_intensity(2.0)

    sky = actor_sub.spawn_actor_from_class(unreal.SkyLight, unreal.Vector(0.0, 0.0, 500.0))
    sky.set_actor_label("GymSkyLight")
    sky.light_component.set_intensity(0.5)

    # Place all 7 DSL-authored Niagara Systems in a clean gallery grid:
    # Back row (X=-160): L0 baseline systems | Front row (X=+160): Phase 2/3/4/5 advanced systems
    placements = [
        ("FX_01_Sparks_CPU_Curves", system_paths[0], unreal.Vector(-160.0, -300.0, 20.0)),
        ("FX_02_Fountain_MultiEmitter", system_paths[1], unreal.Vector(-160.0, 0.0, 20.0)),
        ("FX_03_Swirl_GPU_HLSL", system_paths[2], unreal.Vector(-160.0, 300.0, 20.0)),
        ("FX_04_Fireworks_EventHandler", system_paths[3], unreal.Vector(160.0, -420.0, 20.0)),
        ("FX_05_Vortex_ScratchPad_HLSL", system_paths[4], unreal.Vector(160.0, -140.0, 20.0)),
        ("FX_06_FastMotes_Stateless", system_paths[5], unreal.Vector(160.0, 140.0, 20.0)),
        ("FX_07_Inherited_StaticSwitch", system_paths[6], unreal.Vector(160.0, 420.0, 20.0)),
    ]
    for label, sys_path, loc in placements:
        ns_asset = unreal.EditorAssetLibrary.load_asset(sys_path)
        actor = actor_sub.spawn_actor_from_class(unreal.NiagaraActor, loc)
        actor.set_actor_label(label)
        actor.niagara_component.set_asset(ns_asset)
        actor.niagara_component.set_auto_activate(True)

    level_sub.save_current_level()
    unreal.log(f"[FeatureGym] Saved ready-to-play test level: {level_path}")


def main():
    folder = "/Game/FeatureGym"
    lib_folder = "/Game/FeatureGym/Library"

    # Build reusable standalone Module (with StaticSwitch) and standalone Emitter template first
    mod_path = build_standalone_script("NM_Gym_OrbitPulse", lib_folder, "Module", STANDALONE_MODULE_DSL)
    emit_path = build_standalone_emitter(
        "NE_Gym_BaseOrbiter",
        lib_folder,
        STANDALONE_EMITTER_DSL_TMPL.format(module_path=mod_path),
    )

    p1 = build_asset("NS_Gym_Sparks", folder, SPARKS_DSL, wait_gpu=False)
    p2 = build_asset("NS_Gym_Fountain", folder, FOUNTAIN_DSL, wait_gpu=False)
    p3 = build_asset("NS_Gym_GpuSwirl", folder, GPU_SWIRL_DSL, wait_gpu=True)
    p4 = build_asset("NS_Gym_Fireworks_Event", folder, FIREWORKS_EVENT_DSL, wait_gpu=False)
    p5 = build_asset("NS_Gym_ScratchPad_Vortex", folder, SCRATCHPAD_VORTEX_DSL, wait_gpu=False)
    p6 = build_asset("NS_Gym_Stateless_FastMotes", folder, STATELESS_MOTES_DSL, wait_gpu=False)
    p7 = build_asset(
        "NS_Gym_Inherited_Orbits",
        folder,
        INHERITED_SYSTEM_DSL_TMPL.format(emitter_path=emit_path, module_path=mod_path),
        wait_gpu=False,
    )
    build_feature_gym_level([p1, p2, p3, p4, p5, p6, p7])

    # Batch-sync all FeatureGym assets (7 Systems + 1 Standalone Emitter + 1 Standalone Module) to Git mirror <ProjectDir>/NiagaraDsl/
    sync_res = unreal.NiagaraDslToolset.sync_folder_to_disk("/Game/FeatureGym", "")
    unreal.log(f"[FeatureGym] Git disk mirror synced {sync_res.exported_count} .ndsl files (success={sync_res.success}, errors={list(sync_res.errors)})")
    unreal.log("[FeatureGym] ALL 9 ASSETS (7 SYSTEMS + 1 EMITTER + 1 MODULE) AND LEVEL BUILT SUCCESSFULLY.")


import traceback

try:
    main()
except Exception:
    unreal.log_error("[FeatureGym] FAILED:\n" + traceback.format_exc())
finally:
    unreal.SystemLibrary.quit_editor()
