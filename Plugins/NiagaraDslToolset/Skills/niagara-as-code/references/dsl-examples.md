# Verified Canonical `.ndsl` Examples (All Plugin Features)

Every `.ndsl` example below is verified across UE 5.3–5.9+ `NiagaraDslToolset` (Stateless emitter example applies to UE 5.7+; all examples compile cleanly with zero errors and round-trip byte-identically). Use these as structural syntax templates.

---

## 1. Standard CPU System (UserVars + Dynamic Input + Inline HLSL + Float/Color Curves)
```lisp
(system `$system`
  (settings :`WarmupTime` 0.5)
  (user-vars
    (var `User.Speed` :type "Float" :default 220.0)
    (var `User.CoreColor` :type "LinearColor" :default [1.0 0.55 0.15 1.0])))

(emitter `Sparks`
  (settings :`bDeterminism` true :`RandomSeed` 42)
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :`Life Cycle Mode` "Self")
    (module `SpawnRate` :script "/Niagara/Modules/Emitter/SpawnRate.SpawnRate" :`SpawnRate` 60.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle"
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` (dynamic `UniformRangedFloat` :script "/Niagara/DynamicInputs/UniformRange/UniformRangedFloat.UniformRangedFloat" :`Minimum` 0.8 :`Maximum` 2.0)
      :`Color Mode` "Direct Set"
      :`Color` (link `User.CoreColor`)
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 14.0)
    (module `AddVelocityInCone` :script "/Niagara/Modules/Spawn/Velocity/AddVelocityInCone.AddVelocityInCone"
      :`Cone Angle` 28.0
      :`Velocity Strength` (link `User.Speed`)))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState")
    (module `GravityForce` :script "/Niagara/Modules/Update/Forces/GravityForce.GravityForce" :`Gravity` [0.0 0.0 -320.0])
    (module `Drag` :script "/Niagara/Modules/Update/Forces/Drag.Drag" :`Drag` (hlsl "lerp(0.15, 1.8, Particles.NormalizedAge)"))
    (module `ScaleSpriteSize` :script "/Niagara/Modules/Update/Size/ScaleSpriteSize.ScaleSpriteSize"
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.3) (0.2 1.2) (1.0 0.0)))
    (module `Color` :script "/Niagara/Modules/Update/Color/Color.Color"
      :`Color` (dynamic `ColorFromCurve` :script "/Niagara/DynamicInputs/ValueFromCurve/ColorFromCurve.ColorFromCurve"
        :`ColorCurve` (color-curve :interp "Linear"
          (0.0 [4.0 3.2 1.2 1.0])
          (0.45 [3.5 1.1 0.15 1.0])
          (1.0 [1.2 0.1 0.02 0.0]))))
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity"))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"))
```

---

## 2. GPU Compute Emitter (`GPUComputeSim` + `Fixed` Bounds)
```lisp
(system `$system`
  (settings :`WarmupTime` 0.5))

(emitter `GpuEmitter`
  (settings :`SimTarget` "GPUComputeSim" :`CalculateBoundsMode` "Fixed")
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :`Life Cycle Mode` "Self")
    (module `SpawnRate` :script "/Niagara/Modules/Emitter/SpawnRate.SpawnRate" :`SpawnRate` 180.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle"
      :`Lifetime` (dynamic `UniformRangedFloat` :script "/Niagara/DynamicInputs/UniformRange/UniformRangedFloat.UniformRangedFloat" :`Minimum` 1.2 :`Maximum` 2.2)
      :`Sprite Size Mode` "Uniform" :`Uniform Sprite Size` 10.0)
    (module `AddVelocityInCone` :script "/Niagara/Modules/Spawn/Velocity/AddVelocityInCone.AddVelocityInCone"
      :`Velocity Strength` 180.0 :`Cone Angle` 40.0))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState")
    (module `GravityForce` :script "/Niagara/Modules/Update/Forces/GravityForce.GravityForce" :`Gravity` [0.0 0.0 -140.0])
    (module `Drag` :script "/Niagara/Modules/Update/Forces/Drag.Drag" :`Use Linear Drag` true :`Drag` (hlsl "0.4 + 1.2 * Particles.NormalizedAge"))
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity"))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"))
```

---

## 3. Event Handler Chain (`GenerateDeathEvent` → `event-handler`)
```lisp
(system `$system`
  (settings :`WarmupTime` 1.2)
  (user-vars
    (var `User.LaunchSpeed` :type "Float" :default 400.0)))

(emitter `Rocket`
  (settings :`bRequiresPersistentIDs` true)
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :`Life Cycle Mode` "Self")
    (module `SpawnRate` :script "/Niagara/Modules/Emitter/SpawnRate.SpawnRate" :`SpawnRate` 1.2))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle"
      :`Lifetime` (dynamic `UniformRangedFloat` :script "/Niagara/DynamicInputs/UniformRange/UniformRangedFloat.UniformRangedFloat" :`Minimum` 0.95 :`Maximum` 1.25)
      :`Sprite Size Mode` "Uniform" :`Uniform Sprite Size` 18.0)
    (module `AddVelocityInCone` :script "/Niagara/Modules/Spawn/Velocity/AddVelocityInCone.AddVelocityInCone"
      :`Velocity Strength` (link `User.LaunchSpeed`) :`Cone Angle` 12.0))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState")
    (module `GenerateDeathEvent` :script "/Niagara/Modules/Events/GenerateDeathEvent.GenerateDeathEvent")
    (module `GravityForce` :script "/Niagara/Modules/Update/Forces/GravityForce.GravityForce" :`Gravity` [0.0 0.0 -180.0])
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity"))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))

(emitter `Burst`
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :`Life Cycle Mode` "Self"))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle"
      :`Lifetime` (dynamic `UniformRangedFloat` :script "/Niagara/DynamicInputs/UniformRange/UniformRangedFloat.UniformRangedFloat" :`Minimum` 0.9 :`Maximum` 1.5)
      :`Sprite Size Mode` "Uniform" :`Uniform Sprite Size` 14.0))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState")
    (module `GravityForce` :script "/Niagara/Modules/Update/Forces/GravityForce.GravityForce" :`Gravity` [0.0 0.0 -260.0])
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity"))
  (event-handler `EventHandler_0`
    :source-emitter `Rocket` :source-event `DeathEvent`
    :execution-mode "SpawnedParticles" :spawn-number 28 :max-events 64
    (module `ReceiveDeathEvent` :script "/Niagara/Modules/Events/ReceiveDeathEvent.ReceiveDeathEvent")
    (module `AddVelocityInCone` :script "/Niagara/Modules/Spawn/Velocity/AddVelocityInCone.AddVelocityInCone"
      :`Velocity Strength` (dynamic `UniformRangedFloat` :script "/Niagara/DynamicInputs/UniformRange/UniformRangedFloat.UniformRangedFloat" :`Minimum` 160.0 :`Maximum` 260.0)
      :`Cone Angle` 180.0))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
```

---

## 4. Embedded Scratch Pad (`scratch-pad` + Multi-Line `CustomHlsl`)
```lisp
(system `$system`
  (settings :`WarmupTime` 1.0))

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

(emitter `HelixVortex`
  (settings :`bLocalSpace` true :`bDeterminism` true :`RandomSeed` 19)
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :`Life Cycle Mode` "Self")
    (module `SpawnRate` :script "/Niagara/Modules/Emitter/SpawnRate.SpawnRate" :`SpawnRate` 95.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle"
      :`Lifetime` 2.0 :`Sprite Size Mode` "Uniform" :`Uniform Sprite Size` 11.0)
    (module `AddVelocityInCone` :script "/Niagara/Modules/Spawn/Velocity/AddVelocityInCone.AddVelocityInCone" :`Velocity Strength` 115.0 :`Cone Angle` 68.0))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState")
    (module `SpiralForce` :script "scratch-pad/SpiralForce" :`SwirlStrength` 520.0 :`LiftForce` 175.0)
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity"))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
```

---

## 5. UE 5.9 Stateless / Lightweight Emitter (`:mode "Stateless"`)
```lisp
(system `$system`)

(emitter `FastMotes` :mode "Stateless"
  (settings :`bDeterministic` true :`RandomSeed` 77)
  (spawn-info `Spawn_0` :`Type` "Rate" :`Rate` (dist :mode "UniformConstant" :values [120.0]))
  (module `NiagaraStatelessModule_InitializeParticle`
    :`LifetimeDistribution` (dist :mode "UniformRange" :values [1.1 2.1])
    :`ColorDistribution` (dist :mode "NonUniformConstant" :values [0.4 3.8 1.9 1.0])
    :`SpriteSizeDistribution` (dist :mode "UniformRange" :values [8.0 16.0]))
  (module `NiagaraStatelessModule_AddVelocity`
    :`VelocityType` "InCone"
    :`ConeVelocityDistribution` (dist :mode "UniformRange" :values [180.0 340.0])
    :`ConeAngle` 36.0)
  (module `NiagaraStatelessModule_CurlNoiseForce` :`NoiseStrength` 65.0 :`NoiseFrequency` 18.0)
  (module `NiagaraStatelessModule_GravityForce` :`GravityDistribution` (dist :mode "NonUniformConstant" :values [0.0 0.0 -180.0]))
  (module `NiagaraStatelessModule_SolveVelocitiesAndForces`)
  (module `NiagaraStatelessModule_ScaleColor`
    :`ScaleDistribution` (dist :mode "ColorGradient" :color-curve (color-curve
      (0.0 [1.0 1.0 1.0 1.0])
      (1.0 [1.0 0.85 0.2 0.0]))))
  (module `NiagaraStatelessModule_ScaleSpriteSize`
    :`ScaleDistribution` (dist :mode "UniformCurve" :curve (curve :interp "Cubic" (0.0 0.25) (0.3 1.25) (1.0 0.0))))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"))
```

---

## 6. Standalone Script (`StaticSwitch`) + Standalone Emitter + `(inherits ...)`

### A. Standalone `UNiagaraScript` (`CreateScript("NM_OrbitPulse", "/Game/VFX/Library", "Module")`)
```lisp
(script `NM_OrbitPulse` :usage "Module" :library-visibility "Library" :category "ProjectVFX"
  :description "Compile-time StaticSwitch choosing between orbital swirl and straight rise."
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `get_1` (`MapGet` :in `in_1`
    (pin `Particles.Position` :type "Position")
    (pin `Particles.Velocity` :type "Vector")
    (pin `Engine.DeltaTime` :type "Float")
    (pin `Module.OrbitSpeed` :type "Float" :default 380.0)
    (pin `Module.RiseSpeed` :type "Float" :default 140.0)))
  (bind `hlsl_1` (`CustomHlsl` :title "ComputeOrbit" :code "float3 r = float3(Pos.x, Pos.y, 0.0);
float d = max(length(r), 1.0);
OutVel = Vel + ((float3(-r.y, r.x, 0.0) / d) * OrbitSpeed + float3(0.0, 0.0, RiseSpeed)) * Dt;"
    (pin `Pos` :dir "in" :type "Position" :value `get_1.Particles.Position`)
    (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
    (pin `Dt` :dir "in" :type "Float" :value `get_1.Engine.DeltaTime`)
    (pin `OrbitSpeed` :dir "in" :type "Float" :value `get_1.Module.OrbitSpeed`)
    (pin `RiseSpeed` :dir "in" :type "Float" :value `get_1.Module.RiseSpeed`)
    (pin `OutVel` :dir "out" :type "Vector")))
  (bind `hlsl_2` (`CustomHlsl` :title "ComputeStraightRise" :code "OutVel = Vel + float3(0.0, 0.0, RiseSpeed) * Dt;"
    (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
    (pin `Dt` :dir "in" :type "Float" :value `get_1.Engine.DeltaTime`)
    (pin `RiseSpeed` :dir "in" :type "Float" :value `get_1.Module.RiseSpeed`)
    (pin `OutVel` :dir "out" :type "Vector")))
  (bind `sw_1` (`StaticSwitch` :name `UseOrbitMode` :type "Bool" :default true
    (pin `ChosenVel` :type "Vector" :`true` `hlsl_1.OutVel` :`false` `hlsl_2.OutVel`)))
  (bind `set_1` (`MapSet` :in `in_1` (pin `Particles.Velocity` :type "Vector" :value `sw_1.ChosenVel`)))
  (bind `out_1` (`Output` (pin `Out` :type "ParameterMap" :value `set_1`))))
```

### B. Standalone `UNiagaraEmitter` (`CreateEmitter("NE_BaseOrbiter", "/Game/VFX/Library")`)
Write a single top-level `(emitter `NE_BaseOrbiter` ...)` mounting `:script "/Game/VFX/Library/NM_OrbitPulse.NM_OrbitPulse"`.

### C. Child Emitter Inheriting Standalone Parent in a System
```lisp
(emitter `ChildOverride`
  (inherits "/Game/VFX/Library/NE_BaseOrbiter.NE_BaseOrbiter")
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState" :inherited true)
    (module `NM_OrbitPulse` :script "/Game/VFX/Library/NM_OrbitPulse.NM_OrbitPulse" :inherited true :`RiseSpeed` 240.0 :`UseOrbitMode` false)
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity" :inherited true)))
```

---

## 7. GPU Simulation Stage (`sim-stage`) & Dynamic `set-params`
```lisp
(emitter `GpuSimStageEmitter`
  (settings :`SimTarget` "GPUComputeSim" :`CalculateBoundsMode` "Fixed")
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :`Life Cycle Mode` "Self")
    (module `SpawnRate` :script "/Niagara/Modules/Emitter/SpawnRate.SpawnRate" :`SpawnRate` 60.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle" :`Lifetime Mode` "Direct Set" :`Lifetime` 1.5)
    (set-params
      (set `Particles.CustomHeat` :type "Float" :value 2.5)))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState")
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity"))
  (sim-stage `RelaxStage`
    :`IterationSource` "Particles"
    :`NumIterations` 2
    (module `Drag` :script "/Niagara/Modules/Update/Forces/Drag.Drag" :`Drag` 0.5))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
```
