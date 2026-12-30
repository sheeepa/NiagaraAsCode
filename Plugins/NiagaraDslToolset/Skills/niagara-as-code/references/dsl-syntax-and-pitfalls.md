# Niagara DSL (`.ndsl`) Syntax Reference & Technical Pitfalls

Complete dialect reference verified across UE 5.3–5.9+ `NiagaraDslToolset`.

---

## 1. Dual-Track Keyword Rules (Critical)

`NiagaraDsl` separates grammar keywords from Niagara data keys:
- **Bare keywords** (`:script`, `:version`, `:di-func`, `:specifiers`, `:class`, `:enabled`, `:mode`, `:name`, `:type`, `:value`, `:default`, `:interp`, `:asset`, `:inherited`, `:title`, `:code`, `:virtual-includes`, `:absolute-includes`, `:dir`, `:in`, `:usage`, `:library-visibility`, `:category`, `:description`, `:keywords`, `:source-emitter`, `:source-event`, `:execution-mode`, `:spawn-number`, `:max-events`, `:random-spawn`, `:min-spawn-number`, `:update-initial-values`, `:values`, `:curve`, `:color-curve`, `:curves`, `:binding`, `:options`, `:selector`, `:enum`, `:constant`, `:expose-as-pin`, `:editor-only`, `:emit-message`, `:severity`, `:iterations`, `:continue`, `:dataset`, `:dataset-type`, `:event`, `:struct`, `:condition`, `:significance-handler`, `:namespace`, `:material-collection`, `:collection`) are **fixed DSL grammar keys**.
- **Backticked keywords** (`:`Lifetime``, `:`Color``, `:`Material``, `:`ColorBinding``, `:`SimTarget``, `:`IterationSource``) are **Niagara module inputs, UProperties, or renderer attribute bindings**.
- **Meta keywords (`:!`)**: Never invent custom `:!` keys. The **only** supported `:!` form is top-level deletion tombstones:
  - `(emitter `OldEmitter` :!delete)`
  - `(scratch-pad `OldScript` :!delete)`
- **Scope strings** (all support `Read`, `ReadOutline`, `Write`, and `Edit`):
  - `""` — whole asset (`$system` + all `scratch-pad`s + all `emitter`s; or whole standalone emitter/script)
  - `"system"` / `"system/settings"` / `"system/user-vars"` / `"system/stage/<SystemSpawn|SystemUpdate>"`
  - `"scratch-pad/<Name>"` — single embedded scratch-pad script
  - `"emitter/<Name>"` — whole emitter (backtick-quote any segment containing spaces or `/`)
  - `"emitter/<Name>/settings"` — emitter settings only (non-destructive)
  - `"emitter/<Name>/stage/<StageOrSimStage>"` — single standard stage (`EmitterSpawn`/`EmitterUpdate`/`ParticleSpawn`/`ParticleUpdate`) **or smart fallback to a matching Simulation Stage / Event Handler**
  - `"emitter/<Name>/sim-stage/<SimStageName>"` — single GPU Simulation Stage (non-destructive)
  - `"emitter/<Name>/event-handler/<EventHandler_N>"` — single Event Handler (non-destructive)
  - `"emitter/<Name>/renderer/<RendererName>"` — single Renderer, e.g. `NiagaraSpriteRendererProperties_0` (non-destructive)

---

## 2. All 12 Input Value Forms

| Kind | Exact `.ndsl` Syntax | Notes |
|---|---|---|
| **Scalar** | `42`, `3.14`, `true`, `false` | Int, Float, Bool |
| **Vector / Color / Quat** | `[x y]`, `[x y z]`, `[r g b a]` | Vector2f, Vector3f/Position, Vector4f/Quat/LinearColor |
| **Enum** | `"VelocityAligned"` or bare symbol emitted by `Read` | Matches DisplayName or C++ entry name |
| **Parameter Link** | `(link `User.Speed`)` / `(link `Particles.NormalizedAge`)` | Links to any Parameter Map variable |
| **Dynamic Input** | `(dynamic `UniformRangedFloat` :script "/Niagara/..." :`Minimum` 0.8 :`Maximum` 2.0)` | Arbitrarily recursive; `:script` optional if short name is unique |
| **Inline HLSL (rvalue)** | `(hlsl "lerp(0.15, 1.8, Particles.NormalizedAge)")` | Single-expression HLSL; for multi-line HLSL use `scratch-pad` or `script` |
| **UObject Asset** | `(object "/Game/Materials/M_Example.M_Example")` | Texture, MaterialInterface, StaticMesh, SkeletalMesh, DataChannelAsset |
| **Float Curve DI** | `(curve :interp "Cubic" (0.0 0.2) (0.3 1.2) (1.0 0.0))` | Key tuple: `(time value [interp arrive leave])`; optional `:asset "/Path.Curve"` |
| **Color Curve DI** | `(color-curve :interp "Linear" (0.0 [1.0 0.9 0.3 1.0]) (1.0 [1.0 0.1 0.0 0.0]))` | Key tuple: `(time [r g b a])` |
| **Generic Data Interface** | `(di :`PropName` value ...)` | Copies existing DI before writing so omitted fields are preserved |
| **Stateless Distribution** | `(dist :mode "UniformRange" :values [0.8 1.6])` | See Section 5 for all 10 distribution modes |
| **Read-Only Preservation** | `(inherits "/Path/NE_Base.NE_Base")` / `(opaque "Kind" ...)` | Never edit `(opaque ...)` forms; preserve unchanged |

---

## 3. System, UserVars, Stages, Events & SimStages

### Top-Level `(system `$system` ...)`
```lisp
; Non-compiled persistent comment
(system `$system`
  (settings :`WarmupTime` 1.0 :`bFixedBounds` true)
  (user-vars
    (var `User.Speed` :type "Float" :default 220.0)
    (var `User.CoreColor` :type "LinearColor" :default [1.0 0.5 0.1 1.0])
    (var `User.Mat` :type "MaterialInterface" :default (object "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
    (var `User.Mesh` :type "StaticMesh" :default (object "/Engine/BasicShapes/Sphere.Sphere"))
    (var `User.ScaleCurve` :type "NiagaraDataInterfaceCurve" :default (curve :interp "Cubic" (0.0 0.2) (1.0 1.4))))
  (stage `SystemSpawn` ...)
  (stage `SystemUpdate` ...))
```
Supported `var` `:type` strings: `Float`, `Double` (LWC NDC), `Int32`, `Bool`, `Vector2D`, `Vector2d`, `Vector`, `Vector3d`, `Vector4`, `Vector4d`, `Quat`, `Quat4d`, `LinearColor`, `Position`, `Matrix4`, `Object`, `MaterialInterface`, `StaticMesh`, `SkeletalMesh`, `Texture`, `Texture2D`, `TextureRenderTarget`, `SimCache`, `DataChannelAsset`, any `UNiagaraDataInterface` class name (e.g. `NiagaraDataInterfaceCurve`, `NiagaraDataInterfaceGrid2DCollection`, `NiagaraDataInterfaceDataChannelRead`), or any full `/Script/...` Enum/Struct/Class path.

System, Standard Emitter, and Stateless Emitter `(settings ...)` use full `EditAnywhere` property reflection — covering all runtime panel settings (`EffectType`, `bOverrideScalabilitySettings`, `SystemScalabilityOverrides`, `ScalabilityOverrides`, `Platforms`, render overrides like `bOverrideCastShadow`/`bCastShadow`/`TranslucencySortPriority`/CustomDepth, `ParameterCollectionOverrides`, `AttributesToPreserve`, `EmitterDependencies`, `InterpolatedSpawnMode` / `bInterpolatedSpawning`, Stateless `EmitterState`, and cook toggles).

### Standard 6 Execution Stages & Module Reordering
- System stages: `SystemSpawn`, `SystemUpdate`
- Emitter stages: `EmitterSpawn`, `EmitterUpdate`, `ParticleSpawn`, `ParticleUpdate`
- Modules execute **strictly top-to-bottom**. Reordering non-inherited `(module ...)` or `(set-params ...)` entries in `.ndsl` moves them **in-place** while preserving node GUIDs and rapid-iteration parameters.
- Dynamic parameter assignment (`UNiagaraNodeAssignment`):
  ```lisp
  (set-params
    (set `Particles.CustomHeat` :type "Float" :value 1.0)
    (set `Particles.Color` :type "LinearColor" :value [1.0 0.5 0.1 1.0]))
  ```

### Event Handlers
```lisp
(event-handler `EventHandler_0`
  :source-emitter `Rocket`
  :source-event `DeathEvent`
  :execution-mode "SpawnedParticles"
  :spawn-number 28
  :max-events 64
  (module `ReceiveDeathEvent` :script "/Niagara/Modules/Events/ReceiveDeathEvent.ReceiveDeathEvent")
  (module `AddVelocityInCone` :`Velocity Strength` 220.0 :`Cone Angle` 180.0))
```
- Valid `:execution-mode`: `"EveryParticle"`, `"SpawnedParticles"`, `"SingleParticle"`.
- Cross-emitter forward references work regardless of emitter order in `.ndsl`; self-references are also supported.
- Source emitter generating `DeathEvent` / `LocationEvent` **must** set `(settings :`bRequiresPersistentIDs` true)`.

### GPU Simulation Stages
```lisp
(sim-stage `StageAlpha`
  :`IterationSource` "Particles"
  :`NumIterations` 2
  (module `Drag` :`Drag` 0.5))
(sim-stage `StageBeta`
  :`IterationSource` "DirectSet"
  :`DirectDispatchType` "OneD"
  :`ElementCountX` 32
  (set-params
    (set `Transient.ScratchVal` :type "Float" :value 1.0)))
```
- Reordering `(sim-stage ...)` blocks in `.ndsl` reorders them in-place.
- Requires `(settings :`SimTarget` "GPUComputeSim" :`CalculateBoundsMode` "Fixed")`.

---

## 4. Scratch Pad & Standalone Scripts (100% of All UE `UNiagaraNode` Classes)

All 19 concrete 2D graph node types inside `(scratch-pad `Name` ...)` and standalone `(script `Name` ...)` are bidirectionally supported:
`Input`, `MapGet`, `MapSet`, `MapFor`, `MapForContinue`, `MapForIndex`, `CustomHlsl`, `Op`, `FunctionCall`, `If`, `StaticSwitch`, `Select`, `UsageSelector`, `SimTargetSelector`, `Convert`, `OutputTag`, `ReadDataSet`, `WriteDataSet`, `Output`.

### Additional 2D Node Syntax (`Convert`, Selectors, Loops, Tags, DataSets)
```lisp
; Break / Make / Swizzle via (connect `Src[.Field]` `Dst[.Field]`)
(bind `conv_1` (`Convert`
  (pin `InVec` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
  (pin `OutZ` :dir "out" :type "Float")
  (connect `InVec.Z` `OutZ`)))

; Dynamic runtime Select (Bool / Int32 / Enum), UsageSelector, SimTargetSelector
(bind `sel_1` (`Select` :type "Int32" :options 3 :selector `get_1.Module.Mode`
  (pin `Result` :type "Float" :`0` 1.0 :`1` 2.0 :`2` 3.0)))
(bind `us_1` (`UsageSelector` (pin `Scale` :type "Float" :`Particle` 1.0 :`Emitter` 2.0 :`System` 3.0)))
(bind `sim_1` (`SimTargetSelector` (pin `Scale` :type "Float" :`CPU VM` 1.0 :`GPU Shader` 2.0)))

; ParameterMap For loops & loop index, Compile-time OutputTag, Event DataSet Read/Write
(bind `idx_1` (`MapForIndex`))
(bind `for_1` (`MapFor` :in `in_1` :iterations 4 (pin `Particles.LastIter` :type "Int32" :value `idx_1`)))
(bind `for_2` (`MapForContinue` :in `for_1` :iterations 4 :continue true (pin `Particles.Val` :type "Float" :value 1.0)))
(bind `tag_1` (`OutputTag` :in `for_2` :editor-only true :emit-message false :severity "Warning" (pin `Tag` :type "Float" :value 1.0)))
(bind `wr_1` (`WriteDataSet` :in `tag_1` :dataset `NiagaraCollisionEventPayload` :event `CustomCol` :struct "/Script/Niagara.NiagaraCollisionEventPayload" :condition false
  (pin `CollisionPos` :type "Vector" :value `get_1.Particles.Position`)))
(bind `rd_1` (`ReadDataSet` :in `in_1` :dataset `NiagaraCollisionEventPayload` :struct "/Script/Niagara.NiagaraCollisionEventPayload"
  (pin `CollisionPos` :type "Vector")))
```

### Standalone Script Header Attributes
```lisp
(script `NM_MyCustomForce`
  :usage "Module"                  ; "Module" | "DynamicInput" | "Function"
  :library-visibility "Library"    ; "Unexposed" | "Library" | "Hidden"
  :category "ProjectVFX"
  :description "Module description shown in UE library."
  :keywords "vortex spiral"
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  ...)
```

### Multi-Line `CustomHlsl` Node
```lisp
(bind `hlsl_1` (`CustomHlsl` :title "ComputeSwirl"
  :virtual-includes ["/Project/Shaders/MyCommon.ush"]
  :code "float3 r = float3(Pos.x, Pos.y, 0.0);
float d = max(length(r), 1.0);
OutVel = Vel + (float3(-r.y, r.x, 0.0) / d) * Strength * Dt;"
  (pin `Pos` :dir "in" :type "Position" :value `get_1.Particles.Position`)
  (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
  (pin `Dt` :dir "in" :type "Float" :value `get_1.Engine.DeltaTime`)
  (pin `Strength` :dir "in" :type "Float" :value `get_1.Module.SwirlStrength`)
  (pin `OutVel` :dir "out" :type "Vector")))
```
- Optional shader header lists `:virtual-includes [...]` (UE virtual shader paths such as `"/Plugin/..."` or `"/Project/..."`) and `:absolute-includes [...]` (disk paths) are emitted when non-empty and validated during compile.
- Wire output `PinName` of bound node `id` as `` `id.PinName` `` (or bare `` `id` `` for single-output nodes like `MapSet`).

### `StaticSwitch` Node (Compile-Time Branch)
```lisp
; Bool StaticSwitch (also supports :type "Int32", Enum full path, or :selector `node.pin` for bExposeAsPin)
(bind `sw_1` (`StaticSwitch` :name `UseOrbitMode` :type "Bool" :default true
  (pin `ChosenVel` :type "Vector"
    :`true` `hlsl_1.OutVel`
    :`false` `hlsl_2.OutVel`)))
```
- Mount and toggle like any module input:
  `(module `NM_MyModule` :script "/Game/VFX/NM_MyModule.NM_MyModule" :`UseOrbitMode` false)`

### Data Interface Member `FunctionCall` & Script Versioning
- **Data Interface member calls** inside `(scratch-pad ...)` / `(script ...)` (e.g. `DataChannelRead::Read`, `DataChannelWrite::Append`, `Grid2D::Sample`):
  ```lisp
  (bind `fn_1` (`FunctionCall` :di-func "Append" :in `in_1`
    (pin `DataChannel interface` :dir "in" :type "/Script/Niagara.NiagaraDataInterfaceDataChannelWrite" :value `get_1.Module.Data Channel`)
    (pin `Emit` :dir "in" :type "Bool" :value true)
    (pin `Position` :dir "in" :type "Position" :value `get_1.Particles.Position`)
    (pin `Success` :dir "out" :type "Bool")))
  ```
  - For DI functions with a `ParameterMap` Exec pin (e.g., `DataChannelWrite::Append` / `Write`), wire the incoming Exec chain via `:in <PinRef>` and reference its outgoing Exec pin as `` `fn_1.ParameterMap` `` (or bare `` `fn_1` `` when it is the sole output).
- **Non-exposed script versions** on `(module ...)`, `(dynamic ...)`, or script `(FunctionCall ...)`:
  When a versioned module/dynamic-input uses a version other than UE's default exposed version, `Read` emits `:version "Major.Minor"` (e.g. `:version "2.0"`). Preserve `:version` when copying or rebuilding legacy/versioned modules.
- **System & Emitter-Private Scratch Pads**:
  `Read` automatically collects embedded scratch-pad scripts from `System.ScratchPadScripts`, emitter-private `ScratchPads`, and `ParentScratchPads` as top-level `(scratch-pad ...)` blocks (disambiguating name collisions as `<EmitterName>_<ScriptName>`) and rewrites module `:script` references to `"scratch-pad/<Name>"`. Never point `:script` at an external asset's private subobject path.

---

## 5. Stateless / Lightweight Emitters (UE 5.7+)

Stateless emitters use `(emitter `Name` :mode "Stateless" ...)` with `(spawn-info ...)` and `NiagaraStatelessModule_*` classes instead of `(stage ...)`:
- **All 10 `(dist ...)` modes**:
  - `(dist :mode "UniformConstant" :values [80.0])`
  - `(dist :mode "NonUniformConstant" :values [0.0 0.0 -180.0])`
  - `(dist :mode "UniformRange" :values [0.8 1.6])`
  - `(dist :mode "NonUniformRange" :values [minX minY minZ maxX maxY maxZ])`
  - `(dist :mode "UniformCurve" :curve (curve :interp "Cubic" (0.0 0.2) (0.3 1.2) (1.0 0.0)))`
  - `(dist :mode "ColorGradient" :color-curve (color-curve (0.0 [1 1 1 1]) (1.0 [1 0.5 0 0])))`
  - `(dist :mode "NonUniformCurve" :curves [(curve ...) (curve ...) (curve ...)])`
  - `(dist :mode "Binding" :binding `User.Rate`)`
  - `(dist :mode "Array" :values [1.0 2.0 3.0])`
- **Common Stateless Module Classes** (call `Schema(AssetPath, "NiagaraStatelessModule_...")` to inspect exact properties):
  `NiagaraStatelessModule_InitializeParticle`, `NiagaraStatelessModule_AddVelocity`, `NiagaraStatelessModule_ShapeLocation`, `NiagaraStatelessModule_CurlNoiseForce`, `NiagaraStatelessModule_GravityForce`, `NiagaraStatelessModule_Drag`, `NiagaraStatelessModule_SolveVelocitiesAndForces`, `NiagaraStatelessModule_ScaleColor`, `NiagaraStatelessModule_ScaleSpriteSize`, `NiagaraStatelessModule_ScaleMeshSize`, `NiagaraStatelessModule_RotateAroundPoint`, `NiagaraStatelessModule_CameraOffset`.

---

## 6. EffectType, ParameterCollection, NPCI & DataChannel Assets

```lisp
; 1. UNiagaraEffectType (CreateEffectType)
(effect-type `ET_CombatVFX`
  :significance-handler "NiagaraSignificanceHandlerDistance"
  :`UpdateFrequency` "High"
  :`CullReaction` "DeactivateImmediate"
  :`bAllowCullingForLocalPlayers` true
  :`SystemScalabilitySettings` (struct :`Settings` [
    (struct :`bCullByDistance` true :`MaxDistance` 4500.0 :`bCullMaxInstanceCount` true :`MaxInstances` 24)
  ])
  :`EmitterScalabilitySettings` (struct :`Settings` [
    (struct :`bScaleSpawnCount` true :`SpawnCountScale` 0.5)
  ]))

; 2. UNiagaraParameterCollection (CreateParameterCollection)
(param-collection `NPC_Weather`
  :namespace `Weather`
  (var `NPC.Weather.WindStrength` :type "Float" :default 12.5)
  (var `NPC.Weather.WindDir` :type "Vector" :default [1.0 0.0 0.0]))

; 3. UNiagaraParameterCollectionInstance (CreateParameterCollectionInstance)
(param-collection-instance `NPCI_DesertWeather`
  :collection "/Game/VFX/NPC_Weather.NPC_Weather"
  (var `NPC.Weather.WindStrength` :type "Float" :default 45.0))

; 4. UNiagaraDataChannelAsset (CreateDataChannel, UE 5.4+)
(data-channel `NDC_Impacts`
  :class "NiagaraDataChannel_Global"
  :`bKeepPreviousFrameData` false
  :`bEnforceTickGroupReadWriteOrder` true
  (var `Position` :type "Position")
  (var `Normal` :type "Vector3d")
  (var `Impulse` :type "Double"))
```

---

## 7. Top 11 Technical Pitfalls & Fixes

1. **19 Reserved Emitter Names**: Never name an emitter any of: `System`, `Emitter`, `Particles`, `User`, `Engine`, `Module`, `Transient`, `StackContext`, `ParameterCollection`, `Output`, `Input`, `Initial`, `Previous`, `DataInstance`, `Attribute`, `ExecCount`, `Local`, `Static`, `Read`.
2. **GPU Emitter Culling / Bounds Warning**: Pair `:`SimTarget` "GPUComputeSim"` with `:`CalculateBoundsMode` "Fixed"`.
3. **Force Integration Order**: In standard `ParticleUpdate`, `SolveForcesAndVelocity` MUST be placed **after** all force/drag/velocity modules. In Stateless emitters, place `NiagaraStatelessModule_SolveVelocitiesAndForces` after force modules.
4. **Lifecycle Modules Required**: Standard emitters require `(module `EmitterState` :`Life Cycle Mode` "Self")` in `EmitterUpdate` and `(module `ParticleState`)` at the top of `ParticleUpdate`.
5. **Event Source Prerequisite**: Any emitter emitting `DeathEvent` or `LocationEvent` MUST have `(settings :`bRequiresPersistentIDs` true)`.
6. **Mode-Gated Inputs (StaticSwitch Dependencies)**: On modules like `InitializeParticle`, inputs gated by a mode switch (e.g. `:`Uniform Sprite Size`` requires `:`Sprite Size Mode` "Uniform"`) must be accompanied by the enabling mode. `NiagaraDsl` converges multi-pass StaticSwitches automatically when both are written in the same module.
7. **Short Module Name Ambiguity**: If `:script` is omitted and multiple assets share a short name (e.g. `Color`), pass the full path `"/Niagara/Modules/Update/Color/Color.Color"`.
8. **Omitted Inputs Reset to Default on `Write`**: `Write` treats omitted module inputs as default resets. Use scoped `Edit` when changing only a few lines of an existing module.
9. **Inherited Module Protection**: Deleting or reordering `:inherited true` modules/renderers fails safely. Toggle `:enabled false` or override inputs instead.
10. **CustomHlsl Pin Name Matching**: Every `(pin `VarName` :dir "in"|"out" ...)` name must match the exact HLSL identifier inside `:code "..."`. Literal newlines inside quotes are valid and preferred.
11. **Stale `Revision` on `Edit`**: If the asset changed in UE since your last `Read`, `Edit` rejects with a revision mismatch. Call `Read(AssetPath, Scope)` again and reapply your `Edit`.
12. **Canonical Type Names (Never `RegisteredTypeIndex`)**: Type definition handles inside reflected structs (e.g. `FNiagaraParameterBinding::AliasedParameter`, `FNiagaraVariableBase::TypeDefHandle`) always serialize as canonical Niagara type strings (`"Float"`, `"Vector"`, `"/Script/..."`), never process-local integer `RegisteredTypeIndex` values. Legacy `(struct :RegisteredTypeIndex N)` forms are explicitly rejected to prevent cross-session crashes.
