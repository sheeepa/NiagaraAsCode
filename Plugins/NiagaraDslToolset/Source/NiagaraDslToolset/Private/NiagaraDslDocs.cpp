#include "NiagaraDslDocs.h"

namespace UE::GraphDsl::NiagaraDsl
{
	const FString& UsageDocs()
	{
		static const FString Docs = FString(TEXT(R"NDSL(NIAGARA DIALECT

A Niagara System is represented as top-level containers: one `(system `$system` ...)` entry,
optional `(scratch-pad `Name` ...)` entries, and zero or more `(emitter `EmitterName` ...)` entries.
Standalone `UNiagaraEmitter` assets use a single `(emitter `Name` ...)` container; standalone
`UNiagaraScript` assets (Module / DynamicInput / Function) use a single `(script `Name` ...)`
container. Default property and module input values are omitted on Read; omitting a property or
module input on Write resets it to its default.

PERSISTENT NON-COMPILED COMMENTS

    ; Leading or trailing ';' comments placed on (system ...), (emitter ...), (stage ...),
    ; (module ...), (set-params ...), (event-handler ...), (sim-stage ...), (spawn-info ...),
    ; (renderer ...), (scratch-pad ...), (script ...), and (bind ...) nodes are stored in
    ; non-compiled editor metadata (NodeComment / StackNote / ScriptMetaData). They NEVER affect
    ; HLSL/VM compilation and survive Read -> Write -> Edit -> Save byte-identically.

SCOPES

    ""                                            Whole system (`$system`, all scratch-pads, and every emitter)
    "system"                                      Only `(system `$system` ...)`
    "system/settings"                             Only `(system `$system` (settings ...))`
    "system/user-vars"                            Only `(system `$system` (user-vars ...))`
    "system/stage/<SystemSpawn|SystemUpdate>"     Only one system stage
    "scratch-pad/<Name>"                          Only `(scratch-pad `<Name>` ...)`
    "emitter/<Name>"                              Whole emitter `(emitter `<Name>` ...)`
    "emitter/<Name>/settings"                     Only emitter settings (non-destructive)
    "emitter/<Name>/stage/<StageOrSimStage>"      Only one standard stage (or matching sim-stage / event-handler!)
    "emitter/<Name>/sim-stage/<SimStageName>"     Only one GPU Simulation Stage (non-destructive)
    "emitter/<Name>/event-handler/<Name>"         Only one Event Handler, e.g. EventHandler_0
    "emitter/<Name>/renderer/<RendererName>"      Only one Renderer, e.g. NiagaraSpriteRendererProperties_0

    For huge assets with long inline `(hlsl "...")` or `:code "..."` blocks, call
    `ReadOutline(AssetPath, Scope="", MaxStringChars=160)` (or `MaxStringChars=0` for a pure structural
    skeleton). `ReadOutline` returns the exact canonical `Revision` token for the full Scope, so you can
    either call `Edit()` directly on any non-truncated line or drill into a specific sub-scope with `Read()`.

KEYWORDS CONVENTION

    Bare keywords (:script, :version, :di-func, :specifiers, :class, :enabled, :name, :type,
                   :value, :default, :interp, :asset, :inherited) are fixed Niagara DSL grammar keys.
    Backticked keywords (:`Lifetime`, :`Color`, :`Material`, :`ColorBinding`) are Niagara
                   module inputs, UProperties, or renderer attribute bindings.
    Never use :! metadata keys except top-level tombstones `(emitter `Old` :!delete)`.

TOP-LEVEL SYSTEM CONTAINER

    (system `$system`
      (settings :`WarmupTime` 1.0 :`bFixedBounds` true)
      (user-vars
        (var `User.Speed` :type "Float" :default 150.0)
        (var `User.CoreColor` :type "LinearColor" :default [1.0 0.4 0.1 1.0]))
      (stage `SystemSpawn` ...)
      (stage `SystemUpdate` ...))

Supported `var` types: Float, Int32, Bool, Vector2D, Vector, Vector4, Quat, LinearColor, Position,
Matrix4, Object, MaterialInterface, StaticMesh, SkeletalMesh, Texture, Texture2D, TextureRenderTarget,
SimCache, DataChannelAsset, any UNiagaraDataInterface class name (e.g. "NiagaraDataInterfaceCurve",
"NiagaraDataInterfaceGrid2DCollection", "NiagaraDataInterfaceDataChannelRead"), or a full /Script/...
Enum, Struct, or Class path.

    (user-vars
      (var `User.Speed` :type "Float" :default 150.0)
      (var `User.Mesh` :type "StaticMesh" :default (object "/Engine/BasicShapes/Sphere.Sphere"))
      (var `User.ScaleCurve` :type "NiagaraDataInterfaceCurve" :default (curve (0.0 0.2) (1.0 1.5))))

SCRATCH PAD SCRIPTS (CUSTOM MODULES, DYNAMIC INPUTS & MULTI-LINE HLSL)

Define custom embedded modules, dynamic inputs, or functions as top-level `(scratch-pad ...)`
containers using GraphDsl `bind` statements, then mount them in any emitter via `:script "scratch-pad/<Name>"`:

    (scratch-pad `SpiralForce`
      (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
      (bind `get_1` (`MapGet` :in `in_1`
        (pin `Particles.Position` :type "Position")
        (pin `Particles.Velocity` :type "Vector")
        (pin `Module.SwirlStrength` :type "Float" :default 140.0)))
      (bind `hlsl_1` (`CustomHlsl` :title "ComputeSpiral"
        :virtual-includes ["/Plugin/MyPlugin/Private/MyHelpers.ush"] ; optional virtual/absolute HLSL includes
        :code "float3 r = float3(-Pos.y, Pos.x, 0.0);\nOutVel = Vel + normalize(r + 1e-5) * Strength;"
        (pin `Pos` :dir "in" :type "Position" :value `get_1.Particles.Position`)
        (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
        (pin `Strength` :dir "in" :type "Float" :value `get_1.Module.SwirlStrength`)
        (pin `OutVel` :dir "out" :type "Vector")))
      (bind `set_1` (`MapSet` :in `in_1`
        (pin `Particles.Velocity` :type "Vector" :value `hlsl_1.OutVel`)))
      (bind `out_1` (`Output` (pin `Out` :type "ParameterMap" :value `set_1`))))

Supported scratch-pad and standalone `(script ...)` nodes (100% of all UNiagaraNode classes):
    `Input`, `MapGet`, `MapSet`, `MapFor`, `MapForContinue`, `MapForIndex`, `CustomHlsl`, `Op`,
    `FunctionCall`, `If`, `StaticSwitch`, `Select`, `UsageSelector`, `SimTargetSelector`,
    `Convert`, `OutputTag`, `ReadDataSet`, `WriteDataSet`, `Output`.

    (bind `sw_1` (`StaticSwitch` :name `UseSpiral` :type "Bool" :default true
      (pin `OutVel` :type "Vector" :`true` `hlsl_1.OutVel` :`false` `get_1.Particles.Velocity`)))
    (bind `conv_1` (`Convert`
      (pin `Vec` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
      (pin `Z` :dir "out" :type "Float")
      (connect `Vec.Z` `Z`)))
    (bind `sel_1` (`Select` :type "Int32" :options 2 :selector 0
      (pin `Val` :type "Float" :`0` 1.0 :`1` 2.0)))
    (bind `sim_1` (`SimTargetSelector`
      (pin `Scale` :type "Float" :`CPU VM` 1.0 :`GPU Shader` 2.0)))

Standalone script assets (`CreateScript(Name, Folder, "Module"|"DynamicInput"|"Function")`):

    (script `NM_SpiralForce` :usage "Module" :library-visibility "Library" :category "Custom"
      :description "Applies tangential spiral acceleration."
      (bind `in_1` ...)
      ...)

Delete a scratch-pad script explicitly with `(scratch-pad `Name` :!delete)`.

TOP-LEVEL EMITTER CONTAINER

    (emitter `Sparks`
      (inherits "/Game/VFX/NE_BaseSparks.NE_BaseSparks") ; creates inherited emitter on new emitters!
      (settings :`SimTarget` "CPUSim" :`bLocalSpace` false :`bDeterminism` true :`RandomSeed` 1)
      (stage `EmitterSpawn` ...)
      (stage `EmitterUpdate` ...)
      (stage `ParticleSpawn` ...)
      (stage `ParticleUpdate` ...)
      (event-handler `EventHandler_0`
        :source-emitter `Rocket`
        :source-event `DeathEvent`
        :execution-mode "SpawnedParticles"
        :spawn-number 24
        :max-events 64
        (module `ReceiveDeathEvent` ...))
      (sim-stage `AdvectGrid`
        :`IterationSource` "Particles"
        :`NumIterations` 2
        (module ...))
      (renderer `Sprite_0` :class "NiagaraSpriteRendererProperties"
        :`Material` "/NiagaraToolsets/Templates/Materials/M_Flames.M_Flames"
        :`Alignment` "VelocityAligned"
        :`ColorBinding` `Particles.Color`))

Omitted emitters are kept (upsert semantics) with a warning. To delete an emitter:

    (emitter `Sparks` :!delete)

New emitters cannot use UE's 19 reserved parameter namespaces (System, Emitter, Particles, User,
Engine, Module, Transient, StackContext, ParameterCollection, Output, Input, Initial, Previous,
DataInstance, Attribute, ExecCount, Local, Static, Read).
)NDSL")) + FString(TEXT(R"NDSL(
STAGES, MODULES, REORDERING, AND SET-PARAMETERS

Valid stage names: `SystemSpawn`, `SystemUpdate`, `EmitterSpawn`, `EmitterUpdate`,
`ParticleSpawn`, `ParticleUpdate`. Modules execute strictly in top-to-bottom order; changing
the order of non-inherited modules in DSL moves them in-place while preserving node identity and
rapid-iteration parameters.

    (module `InitializeParticle`
      :script "/Niagara/Modules/Spawn/Initialize Particle.Initialize Particle"
      :enabled true
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` (dynamic `UniformRangedFloat`
        :script "/Niagara/DynamicInputs/Random/UniformRangedFloat.UniformRangedFloat"
        :`Minimum` 0.8
        :`Maximum` 2.0)
      :`Color` (link `User.CoreColor`))

On Write/Edit, `:script` may be omitted if the module short name resolves uniquely under
/Niagara/ or /Game/. Read always emits the canonical full asset path (and `:version "Major.Minor"`
whenever a versioned module or dynamic input uses a non-exposed script version).
Modules with `:inherited true` come from a parent emitter and cannot be deleted or reordered,
but their `:enabled` state and input overrides can be edited in place.

Dynamic parameter assignment (`UNiagaraNodeAssignment`):

    (set-params
      (set `Particles.CustomHeat` :type "Float" :value 1.0)
      (set `Particles.Color` :type "LinearColor" :value [1.0 0.5 0.1 1.0]))

INPUT VALUE FORMS

    42 / 3.14 / true / false                 Scalar literals
    [x y] / [x y z] / [x y z w]              Vector2f / Vector3f / Position / Vector4f / Quat / Color
    "EnumEntryName"                          Enum selection
    (link `Particles.NormalizedAge`)         Linked Parameter Map variable
    (dynamic `Name` :script "..." :`In` v)   Recursive Dynamic Input call tree
    (hlsl "lerp(0.2, 2.0, Particles.NormalizedAge)")  Single-rvalue inline HLSL expression
    (object "/Game/Textures/T_Glow.T_Glow")  UObject asset input (Texture, Material, Mesh)
    (curve :interp "Cubic" (0.0 0.0) (0.3 1.0) (1.0 0.0))
                                             Float curve DI (keys: (time value [interp arrive leave]))
                                             Optional :asset "/Path.CurveFloat" binds a UCurveBase asset
    (color-curve :interp "Linear" (0.0 [1.0 0.9 0.3 1.0]) (1.0 [1.0 0.1 0.0 0.0]))
                                             Color curve DI (keys: (time [r g b a]))
    (di :`PropertyName` value ...)           Generic Data Interface properties (preserves omitted fields)
    (dist :mode "UniformRange" :values [0.5 1.5])
                                             Stateless distribution (UniformConstant, NonUniformConstant,
                                             UniformRange, NonUniformRange, UniformCurve :curve (...),
                                             ColorGradient :color-curve (...), NonUniformCurve :curves [...],
                                             Binding :binding `Param`, Array :values [...])

STATELESS / LIGHTWEIGHT EMITTERS

    (emitter `FastMotes` :mode "Stateless"
      (settings :`bDeterministic` true :`RandomSeed` 7)
      (spawn-info `Spawn_0` :`Type` "Rate" :`Rate` (dist :mode "UniformConstant" :values [80.0]))
      (module `NiagaraStatelessModule_InitializeParticle`
        :`LifetimeDistribution` (dist :mode "UniformRange" :values [0.8 1.6])
        :`SpriteSizeDistribution` (dist :mode "UniformConstant" :values [12.0]))
      (module `NiagaraStatelessModule_GravityForce`
        :`GravityDistribution` (dist :mode "NonUniformConstant" :values [0.0 0.0 -350.0]))
      (module `NiagaraStatelessModule_SolveVelocitiesAndForces`)
      (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties"
        :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))

EFFECT TYPE, PARAMETER COLLECTION, NPCI & DATA CHANNEL ASSETS

Standalone `UNiagaraEffectType` (`CreateEffectType(Name, Folder)`):

    (effect-type `ET_CombatVFX`
      :significance-handler "NiagaraSignificanceHandlerDistance"
      :`UpdateFrequency` "SpawnOnly"
      :`CullReaction` "DeactivateImmediate"
      :`bAllowCullingForLocalPlayers` false
      :`SystemScalabilitySettings` ...)

Standalone `UNiagaraParameterCollection` (`CreateParameterCollection(Name, Folder, Namespace)`):

    (param-collection `NPC_Weather`
      :namespace `Weather`
      (var `NPC.Weather.WindStrength` :type "Float" :default 12.5)
      (var `NPC.Weather.WindDir` :type "Vector" :default [1.0 0.0 0.0]))

Standalone `UNiagaraParameterCollectionInstance` (`CreateParameterCollectionInstance(Name, Folder, CollectionPath)`):

    (param-collection-instance `NPCI_DesertWeather`
      :collection "/Game/VFX/NPC_Weather.NPC_Weather"
      (var `NPC.Weather.WindStrength` :type "Float" :default 45.0))

Standalone `UNiagaraDataChannelAsset` (`CreateDataChannel(Name, Folder, ChannelClass)`, UE 5.4+):

    (data-channel `NDC_Impacts`
      :class "NiagaraDataChannel_Global"
      :`bKeepPreviousFrameData` true
      (var `Position` :type "Position")
      (var `Normal` :type "Vector")
      (var `Impulse` :type "Float"))

System, Standard Emitter, and Stateless Emitter `(settings ...)` use full `EditAnywhere` property
reflection — automatically covering EffectType, ScalabilityOverrides, Platforms, Render overrides
(`bOverrideCastShadow`/`bCastShadow`, `TranslucencySortPriority`, CustomDepth), `ParameterCollectionOverrides`,
`AttributesToPreserve`, `EmitterDependencies`, `InterpolatedSpawnMode`, Stateless `EmitterState`, and cook toggles.

READ-ONLY PRESERVATION FORMS

    (inherits "/Path/To/ParentEmitter.ParentEmitter")
    (opaque "Kind" ...)                      Read-only placeholder for unsupported future engine
                                             node kinds. Preserve unchanged; editing an opaque form
                                             fails safely.

)NDSL")) + FString(TEXT(R"NDSL(
SILENT SAVING & GIT DISK SYNC (.ndsl MIRRORING)

    Write / Edit / ImportFromFile(..., bSave=true) Silently saves the .uasset right after committing (no SlowTask UI)
    SaveAssets(AssetPaths=[], bExportDsl=true)     Batch-saves specified Niagara assets (or ALL dirty loaded Niagara
                                                   assets when AssetPaths is empty) silently without SlowTask dialogs
                                                   and optionally writes their mirrored .ndsl files for Git sync.
    ExportToFile(AssetPath, FilePath="")           Exports System/Emitter/Script to UTF-8 .ndsl
    ImportFromFile(FilePath, AssetPath="", true)   Imports .ndsl into UE (auto-creates if missing)
    SyncFolderToDisk("/Game", "")                  Batch-exports all Niagara assets for Git review
    SetDiskSyncOptions(AutoExportOnSave, AutoImportOnDiskChange, MirrorRootDir="NiagaraDsl")
                                                   Configures auto-export on UE save and optional
                                                   live reverse file watcher for VS Code / Git pulls.

COMPILATION WORKFLOW

    Write/Edit validates VM & Niagara-HLSL translation synchronously inside the transaction and
    rolls back automatically if new compile errors are introduced. For GPU emitters or custom
    HLSL expressions, call `Compile(AssetPath, bWaitForGPUShaders=true)` to finish and verify GPU
    compute shader compilation (shader map validity and HLSL compiler diagnostics) before testing
    visually. Standalone GPU-only scripts (e.g. SimulationStage-only `:supported-usage 128`) are
    validated for Niagara graph, include-path, and HLSL translation without false CPU Vector VM
    rejections; compile a host GPU system with `bWaitForGPUShaders=true` for full GPU shader checks.
)NDSL"));
		return Docs;
	}
}
