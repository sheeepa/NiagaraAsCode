#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Templates/UnrealTemplate.h"

#include "GraphDsl/GraphDslService.h"
#include "GraphDsl/GraphDslVocabulary.h"
#include "NiagaraDslCompat.h"
#include "NiagaraDslDomain.h"
#include "NiagaraDslNiagaraBridge.h"
#include "NiagaraDslToolset.h"
#include "NiagaraDataInterfaceExport.h"
#include "NiagaraDataInterfaceRenderTarget2D.h"
#include "NiagaraDataInterfaceTexture.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterHandle.h"
#include "NiagaraGraph.h"
#include "NiagaraMeshRendererProperties.h"
#include "NiagaraNodeFunctionCall.h"
#include "NiagaraScratchPadContainer.h"
#include "NiagaraScript.h"
#include "NiagaraScriptSource.h"
#include "NiagaraSimulationStageBase.h"
#include "NiagaraSystem.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "Engine/TextureRenderTarget2D.h"
#include "HAL/FileManager.h"
#include "Materials/MaterialInterface.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "ViewModels/Stack/NiagaraStackModuleItem.h"
#include "ViewModels/Stack/NiagaraStackScriptItemGroup.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace UE::GraphDsl::NiagaraDsl::Tests
{
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(
		FNiagaraDslVocabularyTest,
		"NiagaraDsl.VocabularyAndDocs",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool FNiagaraDslVocabularyTest::RunTest(const FString& Parameters)
	{
		FString VocabError;
		const bool bValid = ValidateDomainVocabulary(FNiagaraDslDomain::Get().GetInfo(), VocabError);
		TestTrue(FString::Printf(TEXT("Domain vocabulary must be valid: %s"), *VocabError), bValid);

		const FString Docs = UNiagaraDslToolset::Docs();
		TestTrue(TEXT("Docs must include common grammar"), Docs.Contains(TEXT("# Graph DSL: common grammar")));
		TestTrue(TEXT("Docs must include Niagara dialect"), Docs.Contains(TEXT("NIAGARA DIALECT")));
		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(
		FNiagaraDslRoundTripAndRollbackTest,
		"NiagaraDsl.RoundTripAndRollback",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool FNiagaraDslRoundTripAndRollbackTest::RunTest(const FString& Parameters)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Short);
		const FString AssetName = FString::Printf(TEXT("NS_AutoTest_%s"), *Suffix);
		const FString AssetPath = UNiagaraDslToolset::CreateSystem(AssetName, TEXT("/Game/Tests"));
		TestFalse(TEXT("CreateSystem must return a non-empty asset path"), AssetPath.IsEmpty());
		if (AssetPath.IsEmpty())
		{
			return false;
		}

		// 1. Author a complete Niagara system from scratch (user-vars, dynamic input, link, HLSL, curve, color-curve, renderer binding).
		const FString InitialDsl = TEXT(R"NDSL(
(system `$system`
  (settings :`WarmupTime` 0.25)
  (user-vars
    (var `User.Speed` :type "Float" :default 180.0)
    (var `User.CoreColor` :type "LinearColor" :default [1.0 0.45 0.1 1.0]))
)
(emitter `Motes`
  (settings :`bDeterminism` true :`RandomSeed` 7)
  (stage `EmitterUpdate`
    (module `EmitterState`
      :`Life Cycle Mode` "Self"
      :`Loop Behavior` "Infinite")
    (module `SpawnRate`
      :`SpawnRate` 35.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle`
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` (dynamic `UniformRangedFloat` :`Minimum` 0.8 :`Maximum` 1.8)
      :`Color Mode` "Direct Set"
      :`Color` (link `User.CoreColor`)
      :`Sprite Size Mode` "Non-Uniform"
      :`Sprite Size` [10.0 10.0])
    (module `AddVelocityInCone`
      :`Cone Angle` 25.0
      :`Velocity Strength` (link `User.Speed`)))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `GravityForce` :`Gravity` [0.0 0.0 -350.0])
    (module `Drag` :`Drag` (hlsl "lerp(0.1, 1.5, Particles.NormalizedAge)"))
    (module `ScaleSpriteSize`
      :`Uniform Curve Sprite Scale` (curve :interp "Cubic" (0.0 0.2) (0.3 1.0) (1.0 0.0)))
    (module `Color`
      :script "/Niagara/Modules/Update/Color/Color.Color"
      :`Color` (dynamic `ColorFromCurve`
        :`ColorCurve` (color-curve :interp "Linear" (0.0 [1.0 0.9 0.4 1.0]) (1.0 [1.0 0.1 0.0 0.0]))))
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Alignment` "VelocityAligned"
    :`FacingMode` "FaceCamera"
    :`ColorBinding` `Particles.Color`))
)NDSL");

		TValueOrError<FGraphDslResult, FGraphDslError> InitialWrite =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, InitialDsl, TEXT(""));
		if (InitialWrite.HasError())
		{
			AddError(FString::Printf(TEXT("Initial Write failed:\n%s"), *InitialWrite.GetError().FormatForModel()));
			// Print schemas of the modules used so exact UE 5.9 pin names are visible in log.
			for (const TCHAR* ModName : { TEXT("EmitterState"), TEXT("SpawnRate"), TEXT("InitializeParticle"), TEXT("AddVelocityInCone"), TEXT("GravityForce"), TEXT("Drag"), TEXT("ScaleSpriteSize"), TEXT("ScaleColor"), TEXT("FloatFromCurve"), TEXT("ColorFromCurve") })
			{
				TValueOrError<FString, FGraphDslError> S = FGraphDslService::Get().NodeSchema(FNiagaraDslDomain::Get(), AssetPath, ModName);
				UE_LOG(LogNiagaraDsl, Display, TEXT("SCHEMA [%s]:\n%s"), ModName, S.HasValue() ? *S.GetValue() : *S.GetError().FormatForModel());
			}
			return false;
		}

		// 2. Canonical Read -> Re-Write byte-idempotent round-trip check.
		FGraphDslReadResult Read1 = UNiagaraDslToolset::Read(AssetPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("CANONICAL READ1:\n%s"), *Read1.Dsl);
		TestFalse(TEXT("Read1 DSL must be non-empty"), Read1.Dsl.IsEmpty());
		TestTrue(TEXT("Read1 must contain User.Speed"), Read1.Dsl.Contains(TEXT("`User.Speed`")));
		TestTrue(TEXT("Read1 must contain (curve"), Read1.Dsl.Contains(TEXT("(curve")));
		TestTrue(TEXT("Read1 must contain (color-curve"), Read1.Dsl.Contains(TEXT("(color-curve")));
		TestTrue(TEXT("Read1 must contain (hlsl"), Read1.Dsl.Contains(TEXT("(hlsl")));

		TValueOrError<FGraphDslResult, FGraphDslError> IdempotentRes =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, Read1.Dsl, TEXT(""));
		if (IdempotentRes.HasError())
		{
			AddError(FString::Printf(TEXT("Idempotent Write failed:\n%s"), *IdempotentRes.GetError().FormatForModel()));
			return false;
		}
		if (!IdempotentRes.GetValue().bDslMatchesInput)
		{
			UE_LOG(LogNiagaraDsl, Warning, TEXT("IDEMPOTENCY DIFF:\n--- READ1 ---\n%s\n--- READ2 ---\n%s"),
				*Read1.Dsl, *IdempotentRes.GetValue().Dsl);
		}
		TestTrue(TEXT("Re-writing canonical Read1 DSL must be byte-idempotent (bDslMatchesInput == true)"), IdempotentRes.GetValue().bDslMatchesInput);

		// 3. Targeted Edit using Revision token.
		FGraphDslTextReplacement Rep;
		Rep.OldString = TEXT(":`SpawnRate` 35.0");
		Rep.NewString = TEXT(":`SpawnRate` 80.0");
		FGraphDslWriteResult EditRes = UNiagaraDslToolset::Edit(AssetPath, { Rep }, IdempotentRes.GetValue().Revision, TEXT(""));
		TestFalse(TEXT("Targeted Edit must return a fresh revision"), EditRes.Revision.IsEmpty());

		FGraphDslReadResult ReadAfterEdit = UNiagaraDslToolset::Read(AssetPath, TEXT(""));
		TestTrue(TEXT("Read after Edit must reflect SpawnRate 80.0"), ReadAfterEdit.Dsl.Contains(TEXT(":`SpawnRate` 80.0")));

		// 4. Explicit synchronous Compile check.
		FNiagaraDslCompileResult CompileRes = UNiagaraDslToolset::Compile(AssetPath, /*bWaitForGPUShaders=*/true, /*bForce=*/false);
		TestTrue(TEXT("Compiled system must succeed with zero errors"), CompileRes.bSuccess);

		// 5. Rollback test: submit an invalid Edit (unknown module name) and verify byte-identical restoration.
		FGraphDslTextReplacement BadRep;
		BadRep.OldString = TEXT("(module `ParticleState`)");
		BadRep.NewString = TEXT("(module `TotallyNonExistentModuleXYZ`)");
		TValueOrError<FGraphDslResult, FGraphDslError> BadEdit =
			FGraphDslService::Get().Edit(FNiagaraDslDomain::Get(), AssetPath, { { BadRep.OldString, BadRep.NewString, false } }, ReadAfterEdit.Revision, TEXT(""));
		TestTrue(TEXT("Invalid module Edit must fail"), BadEdit.HasError());

		FGraphDslReadResult ReadAfterRollback = UNiagaraDslToolset::Read(AssetPath, TEXT(""));
		TestEqual(TEXT("Rollback must restore asset byte-for-byte"), ReadAfterRollback.Dsl, ReadAfterEdit.Dsl);

		// 6. Reserved emitter name test ("System" must be rejected for new emitters).
		const FString BadEmitterDsl = ReadAfterRollback.Dsl + TEXT("\n(emitter `System`)");
		TValueOrError<FGraphDslResult, FGraphDslError> ReservedRes =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, BadEmitterDsl, TEXT(""));
		TestTrue(TEXT("Creating new emitter named reserved 'System' must fail"), ReservedRes.HasError());

		// 7. Schema & Diff verification.
		const FString SpriteSchema = UNiagaraDslToolset::Schema(AssetPath, TEXT("NiagaraSpriteRendererProperties"));
		TestTrue(TEXT("Renderer Schema must return (node ...) form"), SpriteSchema.Contains(TEXT("(node `NiagaraSpriteRendererProperties`")));

		const FString ModSchema = UNiagaraDslToolset::Schema(AssetPath, TEXT("SpawnRate"));
		TestTrue(TEXT("Module Schema must return (node ...) form"), ModSchema.Contains(TEXT("(node ")));

		const FString SelfDiff = UNiagaraDslToolset::Diff(AssetPath, AssetPath);
		TestTrue(TEXT("Diff of asset against itself must be empty"), SelfDiff.IsEmpty());

		// 8. Scoped Read/Edit, SetParameters module, Emitter addition & :!delete tombstone, and cross-asset Diff.
		FGraphDslReadResult ScopedRead = UNiagaraDslToolset::Read(AssetPath, TEXT("emitter/Motes"));
		TestTrue(TEXT("Scoped Read must start with (emitter `Motes`"), ScopedRead.Dsl.StartsWith(TEXT("(emitter `Motes`")));

		const FString SecondEmitterDsl = TEXT(R"NDSL(
(emitter `ExtraSparks`
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 12.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :`Sprite Size Mode` "Uniform" :`Uniform Sprite Size` 16.0)
    (set-params
      (set `Particles.CustomHeat` :type "Float" :value 2.5)))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties"))
)NDSL");

		TValueOrError<FGraphDslResult, FGraphDslError> AddEmitterRes =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, SecondEmitterDsl, TEXT(""));
		if (AddEmitterRes.HasError())
		{
			AddError(FString::Printf(TEXT("Adding second emitter with set-params failed:\n%s"), *AddEmitterRes.GetError().FormatForModel()));
			return false;
		}
		TestTrue(TEXT("Upsert must keep Motes while adding ExtraSparks"), AddEmitterRes.GetValue().Dsl.Contains(TEXT("(emitter `Motes`")) && AddEmitterRes.GetValue().Dsl.Contains(TEXT("(emitter `ExtraSparks`")));
		TestTrue(TEXT("ExtraSparks must preserve set-params Particles.CustomHeat"), AddEmitterRes.GetValue().Dsl.Contains(TEXT("`Particles.CustomHeat`")));

		// Delete ExtraSparks via explicit :!delete tombstone.
		TValueOrError<FGraphDslResult, FGraphDslError> DeleteEmitterRes =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, TEXT("(emitter `ExtraSparks` :!delete)"), TEXT(""));
		if (DeleteEmitterRes.HasError())
		{
			AddError(FString::Printf(TEXT("Deleting emitter via tombstone failed:\n%s"), *DeleteEmitterRes.GetError().FormatForModel()));
			return false;
		}
		TestFalse(TEXT("Deleted ExtraSparks must no longer appear"), DeleteEmitterRes.GetValue().Dsl.Contains(TEXT("(emitter `ExtraSparks`")));
		TestTrue(TEXT("Surviving Motes emitter must remain intact"), DeleteEmitterRes.GetValue().Dsl.Contains(TEXT("(emitter `Motes`")));

		// Diff between two distinct systems must produce non-empty unified +/- output.
		const FString EmptyAssetPath = UNiagaraDslToolset::CreateSystem(FString::Printf(TEXT("NS_AutoEmpty_%s"), *Suffix), TEXT("/Game/Tests"));
		const FString CrossDiff = UNiagaraDslToolset::Diff(EmptyAssetPath, AssetPath);
		TestTrue(TEXT("Cross-asset Diff must contain added '+' lines"), CrossDiff.Contains(TEXT("+ (emitter `Motes`")));

		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(
		FNiagaraDslPhase2Test,
		"NiagaraDsl.Phase2_ReorderUserVarsEventsSimStages",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool FNiagaraDslPhase2Test::RunTest(const FString& Parameters)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Base36Encoded).Left(8);
		const FString AssetPath = UNiagaraDslToolset::CreateSystem(FString::Printf(TEXT("NS_Phase2_%s"), *Suffix), TEXT("/Game/Tests"));
		if (!TestFalse(TEXT("CreateSystem must return non-empty path"), AssetPath.IsEmpty()))
		{
			return false;
		}

		// 1. Author full-type UserVars (Material, StaticMesh, Position, Curve DI, NDC DI),
		//    cross-emitter forward-referenced EventHandler (Burst listens to Rocket's DeathEvent),
		//    and a GPU emitter with 2 SimulationStages.
		const FString Phase2Dsl = TEXT(R"NDSL(
(system `$system`
  (user-vars
    (var `User.Mat` :type "MaterialInterface" :default (object "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
    (var `User.Mesh` :type "StaticMesh" :default (object "/Engine/BasicShapes/Cube.Cube"))
    (var `User.Anchor` :type "Position" :default [10.0 20.0 30.0])
    (var `User.CurveDI` :type "NiagaraDataInterfaceCurve" :default (curve :interp "Cubic" (0.0 0.5) (1.0 2.0)))
    (var `User.DataChannel` :type "NiagaraDataInterfaceDataChannelRead" :default (di)))
)
(emitter `Burst`
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self"))
  (stage `ParticleSpawn`
    (module `InitializeParticle`
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` 1.0
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 12.0))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `GravityForce` :`Gravity` [0.0 0.0 -300.0])
    (module `Drag` :`Drag` 1.5)
    (module `SolveForcesAndVelocity`))
  (event-handler `EventHandler_0`
    :source-emitter `Rocket`
    :source-event `DeathEvent`
    :execution-mode "SpawnedParticles"
    :spawn-number 12
    :max-events 64
    (module `ReceiveDeathEvent` :script "/Niagara/Modules/Events/ReceiveDeathEvent.ReceiveDeathEvent")
    (module `AddVelocityInCone` :`Cone Angle` 180.0 :`Velocity Strength` 150.0))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))

(emitter `Rocket`
  (settings :`bRequiresPersistentIDs` true)
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 2.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle`
      :`Lifetime Mode` "Direct Set"
      :`Lifetime` 1.2
      :`Sprite Size Mode` "Uniform"
      :`Uniform Sprite Size` 18.0)
    (module `AddVelocityInCone` :`Cone Angle` 10.0 :`Velocity Strength` 400.0))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `GenerateDeathEvent` :script "/Niagara/Modules/Events/GenerateDeathEvent.GenerateDeathEvent")
    (module `GravityForce` :`Gravity` [0.0 0.0 -180.0])
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))

(emitter `GpuSimStages`
  (settings
    :`SimTarget` "GPUComputeSim"
    :`CalculateBoundsMode` "Fixed")
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 40.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :`Lifetime Mode` "Direct Set" :`Lifetime` 1.5))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `SolveForcesAndVelocity`))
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
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
)NDSL");

		TValueOrError<FGraphDslResult, FGraphDslError> Write1 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, Phase2Dsl, TEXT(""));
		if (Write1.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 2 Write1 failed:\n%s"), *Write1.GetError().FormatForModel()));
			return false;
		}

		// 2. Verify canonical byte-idempotent round-trip for UserVars + Events + SimStages!
		FGraphDslReadResult Read1 = UNiagaraDslToolset::Read(AssetPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE2 CANONICAL READ:\n%s"), *Read1.Dsl);

		TestTrue(TEXT("Read1 must preserve MaterialInterface user var"), Read1.Dsl.Contains(TEXT("User.Mat")) && Read1.Dsl.Contains(TEXT("DefaultSpriteMaterial")));
		TestTrue(TEXT("Read1 must preserve StaticMesh user var"), Read1.Dsl.Contains(TEXT("User.Mesh")) && Read1.Dsl.Contains(TEXT("BasicShapes/Cube")));
		TestTrue(TEXT("Read1 must preserve Curve DI user var"), Read1.Dsl.Contains(TEXT("User.CurveDI")) && Read1.Dsl.Contains(TEXT("(curve :interp \"Cubic\"")));
		TestTrue(TEXT("Read1 must preserve DataChannelRead DI user var"), Read1.Dsl.Contains(TEXT("User.DataChannel")) && Read1.Dsl.Contains(TEXT("NiagaraDataInterfaceDataChannelRead")));
		TestTrue(TEXT("Read1 must preserve EventHandler with source-emitter Rocket"), Read1.Dsl.Contains(TEXT("(event-handler `EventHandler_0`")) && Read1.Dsl.Contains(TEXT(":source-emitter `Rocket`")));
		TestTrue(TEXT("Read1 must preserve SimStages StageAlpha and StageBeta"), Read1.Dsl.Contains(TEXT("(sim-stage `StageAlpha`")) && Read1.Dsl.Contains(TEXT("(sim-stage `StageBeta`")));

		TValueOrError<FGraphDslResult, FGraphDslError> Write2 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, Read1.Dsl, TEXT(""));
		if (Write2.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 2 round-trip Write2 failed:\n%s"), *Write2.GetError().FormatForModel()));
			return false;
		}
		TestTrue(TEXT("Phase 2 canonical Read->Write must be byte-idempotent"), Write2.GetValue().bDslMatchesInput);

		// 3. Test IN-PLACE module reordering (preserving exact NodeGuids of GravityForce & Drag)!
		UNiagaraSystem* System = LoadObject<UNiagaraSystem>(nullptr, *AssetPath);
		if (!TestNotNull(TEXT("System must load"), System)) return false;

		FGuid GravityGuidBefore, DragGuidBefore;
		{
			Bridge::FScopedNiagaraEditSession Session(*System);
			TSharedPtr<FNiagaraEmitterHandleViewModel> BurstVM = Session.FindEmitterHandleViewModel(FName(TEXT("Burst")));
			UNiagaraStackScriptItemGroup* UpdateGroup = Session.FindScriptGroup(BurstVM, ENiagaraScriptUsage::ParticleUpdateScript);
			if (!TestNotNull(TEXT("Burst ParticleUpdate group must exist"), UpdateGroup)) return false;
			TArray<UNiagaraStackModuleItem*> Mods;
			Bridge::GetOrderedModuleItems(*UpdateGroup, Mods);
			for (UNiagaraStackModuleItem* M : Mods)
			{
				const FString N = M->GetModuleNode().GetFunctionName();
				if (N == TEXT("GravityForce")) GravityGuidBefore = M->GetModuleNode().NodeGuid;
				if (N == TEXT("Drag")) DragGuidBefore = M->GetModuleNode().NodeGuid;
			}
		}
		TestTrue(TEXT("Captured pre-reorder GUIDs"), GravityGuidBefore.IsValid() && DragGuidBefore.IsValid());

		// Swap GravityForce and Drag in Burst's ParticleUpdate via Edit.
		// Extract the exact canonical lines from Write2 so engine-version differences in stock module defaults
		// (e.g., UE 5.3 Drag exposing `Use Rotational Drag`) don't break the OldString match.
		FString GravityLine, DragLine;
		{
			TArray<FString> Lines;
			Write2.GetValue().Dsl.ParseIntoArrayLines(Lines, false);
			bool bInBurst = false;
			for (const FString& Line : Lines)
			{
				if (Line.StartsWith(TEXT("(emitter `Burst`")))
				{
					bInBurst = true;
				}
				else if (Line.StartsWith(TEXT("(emitter ")))
				{
					bInBurst = false;
				}
				if (bInBurst)
				{
					if (Line.Contains(TEXT("(module `GravityForce`")))
					{
						GravityLine = Line;
					}
					else if (Line.Contains(TEXT("(module `Drag`")))
					{
						DragLine = Line;
					}
				}
			}
		}
		if (!TestTrue(TEXT("Found canonical GravityForce and Drag lines in Burst"), !GravityLine.IsEmpty() && !DragLine.IsEmpty()))
		{
			return false;
		}
		FDslTextEdit SwapModules;
		SwapModules.OldString = GravityLine + TEXT("\n") + DragLine;
		SwapModules.NewString = DragLine + TEXT("\n") + GravityLine;

		TValueOrError<FGraphDslResult, FGraphDslError> SwapRes = FGraphDslService::Get().Edit(
			FNiagaraDslDomain::Get(), AssetPath, { SwapModules }, Write2.GetValue().Revision, TEXT(""));
		if (SwapRes.HasError())
		{
			AddError(FString::Printf(TEXT("Module reorder Edit failed:\n%s"), *SwapRes.GetError().FormatForModel()));
			return false;
		}

		FGuid GravityGuidAfter, DragGuidAfter;
		int32 DragIdxAfter = INDEX_NONE, GravityIdxAfter = INDEX_NONE;
		{
			Bridge::FScopedNiagaraEditSession Session(*System);
			TSharedPtr<FNiagaraEmitterHandleViewModel> BurstVM = Session.FindEmitterHandleViewModel(FName(TEXT("Burst")));
			UNiagaraStackScriptItemGroup* UpdateGroup = Session.FindScriptGroup(BurstVM, ENiagaraScriptUsage::ParticleUpdateScript);
			TArray<UNiagaraStackModuleItem*> Mods;
			Bridge::GetOrderedModuleItems(*UpdateGroup, Mods);
			for (int32 i = 0; i < Mods.Num(); ++i)
			{
				const FString N = Mods[i]->GetModuleNode().GetFunctionName();
				if (N == TEXT("GravityForce")) { GravityGuidAfter = Mods[i]->GetModuleNode().NodeGuid; GravityIdxAfter = i; }
				if (N == TEXT("Drag")) { DragGuidAfter = Mods[i]->GetModuleNode().NodeGuid; DragIdxAfter = i; }
			}
		}
		TestTrue(TEXT("Drag must now precede GravityForce"), DragIdxAfter != INDEX_NONE && GravityIdxAfter != INDEX_NONE && DragIdxAfter < GravityIdxAfter);
		TestEqual(TEXT("In-place reorder must preserve GravityForce NodeGuid"), GravityGuidAfter, GravityGuidBefore);
		TestEqual(TEXT("In-place reorder must preserve Drag NodeGuid"), DragGuidAfter, DragGuidBefore);

		// 4. Test SimulationStage reordering (StageBeta before StageAlpha) on GpuSimStages!
		FGraphDslReadResult GpuRead = UNiagaraDslToolset::Read(AssetPath, TEXT("emitter/GpuSimStages"));
		const int32 AlphaPos = GpuRead.Dsl.Find(TEXT("(sim-stage `StageAlpha`"));
		const int32 BetaPos = GpuRead.Dsl.Find(TEXT("(sim-stage `StageBeta`"));
		TestTrue(TEXT("StageAlpha initially precedes StageBeta"), AlphaPos != INDEX_NONE && BetaPos != INDEX_NONE && AlphaPos < BetaPos);

		const FString SwappedGpuDsl = TEXT(R"NDSL(
(emitter `GpuSimStages`
  (settings :`SimTarget` "GPUComputeSim" :`CalculateBoundsMode` "Fixed")
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 40.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :`Lifetime Mode` "Direct Set" :`Lifetime` 1.5))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `SolveForcesAndVelocity`))
  (sim-stage `StageBeta`
    :`IterationSource` "DirectSet"
    :`DirectDispatchType` "OneD"
    :`ElementCountX` 32
    (set-params
      (set `Transient.ScratchVal` :type "Float" :value 1.0)))
  (sim-stage `StageAlpha`
    :`IterationSource` "Particles"
    :`NumIterations` 2
    (module `Drag` :`Drag` 0.5))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
)NDSL");

		TValueOrError<FGraphDslResult, FGraphDslError> SwapSimRes =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, SwappedGpuDsl, TEXT("emitter/GpuSimStages"));
		if (SwapSimRes.HasError())
		{
			AddError(FString::Printf(TEXT("SimStage reorder Write failed:\n%s"), *SwapSimRes.GetError().FormatForModel()));
			return false;
		}
		const int32 BetaPosAfter = SwapSimRes.GetValue().Dsl.Find(TEXT("(sim-stage `StageBeta`"));
		const int32 AlphaPosAfter = SwapSimRes.GetValue().Dsl.Find(TEXT("(sim-stage `StageAlpha`"));
		TestTrue(TEXT("StageBeta must now precede StageAlpha"), BetaPosAfter != INDEX_NONE && AlphaPosAfter != INDEX_NONE && BetaPosAfter < AlphaPosAfter);

		// 5. Full compile check (VM + GPU shaders)!
		FNiagaraDslCompileResult CompRes = UNiagaraDslToolset::Compile(AssetPath, /*bWaitForGPUShaders=*/false, /*bForce=*/true);
		if (!CompRes.bSuccess)
		{
			AddError(FString::Printf(TEXT("Phase 2 system compile failed: %s"), *FString::Join(CompRes.Errors, TEXT("; "))));
			return false;
		}

		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(
		FNiagaraDslPhase3Test,
		"NiagaraDsl.Phase3_ScratchPadAndCustomHlsl",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool FNiagaraDslPhase3Test::RunTest(const FString& Parameters)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Base36Encoded).Left(8);
		const FString AssetPath = UNiagaraDslToolset::CreateSystem(FString::Printf(TEXT("NS_Phase3_%s"), *Suffix), TEXT("/Game/Tests"));
		if (!TestFalse(TEXT("CreateSystem must return non-empty path"), AssetPath.IsEmpty()))
		{
			return false;
		}

		// 1. Author a custom Scratch Pad Module with multi-line CustomHlsl + a second helper Scratch Pad,
		//    and mount SpiralForce directly in an emitter in the very same Write!
		const FString ScratchPadDsl = TEXT(R"NDSL(
(system `$system`)

(scratch-pad `SpiralForce`
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `get_1` (`MapGet` :in `in_1`
    (pin `Particles.Position` :type "Position")
    (pin `Particles.Velocity` :type "Vector")
    (pin `Module.SwirlStrength` :type "Float" :default 140.0)
    (pin `Module.LiftForce` :type "Float" :default 80.0)))
  (bind `hlsl_1` (`CustomHlsl`
    :title "ComputeSpiral"
    :code "float3 radial = float3(-Pos.y, Pos.x, 0.0);\nfloat len = max(length(radial), 0.001);\nOutVel = Vel + (radial / len) * Strength + float3(0.0, 0.0, Lift);"
    (pin `Pos` :dir "in" :type "Position" :value `get_1.Particles.Position`)
    (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
    (pin `Strength` :dir "in" :type "Float" :value `get_1.Module.SwirlStrength`)
    (pin `Lift` :dir "in" :type "Float" :value `get_1.Module.LiftForce`)
    (pin `OutVel` :dir "out" :type "Vector")))
  (bind `set_1` (`MapSet` :in `in_1`
    (pin `Particles.Velocity` :type "Vector" :value `hlsl_1.OutVel`)))
  (bind `out_1` (`Output`
    (pin `Out` :type "ParameterMap" :value `set_1`))))

(scratch-pad `TempHelper`
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `out_1` (`Output`
    (pin `Out` :type "ParameterMap" :value `in_1`))))

(emitter `Vortex`
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 45.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :`Lifetime Mode` "Direct Set" :`Lifetime` 2.0 :`Sprite Size Mode` "Uniform" :`Uniform Sprite Size` 12.0))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `SpiralForce` :script "scratch-pad/SpiralForce" :`SwirlStrength` 220.0)
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
)NDSL");

		TValueOrError<FGraphDslResult, FGraphDslError> Write1 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, ScratchPadDsl, TEXT(""));
		if (Write1.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 3 ScratchPad Write1 failed:\n%s"), *Write1.GetError().FormatForModel()));
			return false;
		}

		// 2. Verify canonical read & byte-idempotent round-trip!
		FGraphDslReadResult Read1 = UNiagaraDslToolset::Read(AssetPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE3 CANONICAL READ:\n%s"), *Read1.Dsl);

		TestTrue(TEXT("Read1 must include scratch-pad SpiralForce"), Read1.Dsl.Contains(TEXT("(scratch-pad `SpiralForce`")));
		TestTrue(TEXT("Read1 must preserve CustomHlsl code"), Read1.Dsl.Contains(TEXT("float3 radial = float3(-Pos.y, Pos.x, 0.0);")));
		TestTrue(TEXT("Emitter module must reference scratch-pad/SpiralForce"), Read1.Dsl.Contains(TEXT(":script \"scratch-pad/SpiralForce\"")));
		TestTrue(TEXT("Emitter module must keep SwirlStrength override 220.0"), Read1.Dsl.Contains(TEXT(":`SwirlStrength` 220.0")));

		TValueOrError<FGraphDslResult, FGraphDslError> Write2 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, Read1.Dsl, TEXT(""));
		if (Write2.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 3 round-trip Write2 failed:\n%s"), *Write2.GetError().FormatForModel()));
			return false;
		}
		TestTrue(TEXT("Phase 3 ScratchPad Read->Write must be byte-idempotent"), Write2.GetValue().bDslMatchesInput);

		// 3. Scoped Read & Edit of ScratchPad + atomic rollback on broken HLSL syntax!
		FGraphDslReadResult ScopedSP = UNiagaraDslToolset::Read(AssetPath, TEXT("scratch-pad/SpiralForce"));
		TestTrue(TEXT("Scoped Read must start with (scratch-pad `SpiralForce`"), ScopedSP.Dsl.StartsWith(TEXT("(scratch-pad `SpiralForce`")));

		FDslTextEdit BrokenHlslEdit;
		BrokenHlslEdit.OldString = TEXT("OutVel = Vel + (radial / len) * Strength + float3(0.0, 0.0, Lift);");
		BrokenHlslEdit.NewString = FString::Printf(TEXT("OutVel = UNDEFINED_BROKEN_%s + ;"), *Suffix);

		// Suppress intentional HLSL compiler error logs during the broken-HLSL rollback check.
		// (UE 5.3/5.8/5.9 emit LogNiagaraCompiler errors, while UE 5.7 records the failure only in compile output.)
		TValueOrError<FGraphDslResult, FGraphDslError> BrokenRes = [&]()
		{
			TGuardValue<bool> SuppressLogErrorsGuard(bSuppressLogErrors, true);
			TGuardValue<bool> SuppressLogWarningsGuard(bSuppressLogWarnings, true);
			return FGraphDslService::Get().Edit(
				FNiagaraDslDomain::Get(), AssetPath, { BrokenHlslEdit }, ScopedSP.Revision, TEXT("scratch-pad/SpiralForce"));
		}();
		TestTrue(TEXT("Broken HLSL inside CustomHlsl must fail compile gate and roll back"), BrokenRes.HasError());

		FGraphDslReadResult AfterRollback = UNiagaraDslToolset::Read(AssetPath, TEXT("scratch-pad/SpiralForce"));
		TestEqual(TEXT("ScratchPad rollback must restore exact code byte-for-byte"), AfterRollback.Dsl, ScopedSP.Dsl);

		// 4. Delete TempHelper via tombstone `(scratch-pad `TempHelper` :!delete)`.
		TValueOrError<FGraphDslResult, FGraphDslError> DelRes =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, TEXT("(scratch-pad `TempHelper` :!delete)"), TEXT(""));
		if (DelRes.HasError())
		{
			AddError(FString::Printf(TEXT("ScratchPad tombstone delete failed:\n%s"), *DelRes.GetError().FormatForModel()));
			return false;
		}
		TestFalse(TEXT("Deleted TempHelper must disappear"), DelRes.GetValue().Dsl.Contains(TEXT("(scratch-pad `TempHelper`")));
		TestTrue(TEXT("SpiralForce must remain intact"), DelRes.GetValue().Dsl.Contains(TEXT("(scratch-pad `SpiralForce`")));

		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(
		FNiagaraDslPhase4StatelessTest,
		"NiagaraDsl.Phase4_StatelessLightweightEmitter",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool FNiagaraDslPhase4StatelessTest::RunTest(const FString& Parameters)
	{
#if !WITH_NIAGARA_STATELESS
		// On UE 5.3-5.6 without Stateless emitters, verify graceful error instead of crash.
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Base36Encoded).Left(8);
		const FString AssetPath = UNiagaraDslToolset::CreateSystem(FString::Printf(TEXT("NS_Phase4_%s"), *Suffix), TEXT("/Game/Tests"));
		TestFalse(TEXT("CreateSystem must return non-empty path"), AssetPath.IsEmpty());
		TValueOrError<FGraphDslResult, FGraphDslError> WriteRes =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, TEXT("(emitter `FastMotes` :mode \"Stateless\")"), TEXT(""));
		TestTrue(TEXT("Stateless emitter write must return clean error on UE versions without Stateless support"), WriteRes.HasError());
		return true;
#else
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Base36Encoded).Left(8);
		const FString AssetPath = UNiagaraDslToolset::CreateSystem(FString::Printf(TEXT("NS_Phase4_%s"), *Suffix), TEXT("/Game/Tests"));
		if (!TestFalse(TEXT("CreateSystem must return non-empty path"), AssetPath.IsEmpty()))
		{
			return false;
		}

		const FString StatelessDsl = TEXT(R"NDSL(
(system `$system`)

(emitter `FastMotes` :mode "Stateless"
  (settings :`bDeterministic` true :`RandomSeed` 77)
  (spawn-info `Spawn_0`
    :`Type` "Rate"
    :`Rate` (dist :mode "UniformConstant" :values [90.0]))
  (module `NiagaraStatelessModule_InitializeParticle`
    :`LifetimeDistribution` (dist :mode "UniformRange" :values [0.8 1.6])
    :`ColorDistribution` (dist :mode "NonUniformConstant" :values [3.0 2.0 0.4 1.0])
    :`SpriteSizeDistribution` (dist :mode "UniformConstant" :values [14.0]))
  (module `NiagaraStatelessModule_GravityForce`
    :`GravityDistribution` (dist :mode "NonUniformConstant" :values [0.0 0.0 -350.0]))
  (module `NiagaraStatelessModule_ScaleSpriteSize`
    :`ScaleDistribution` (dist :mode "UniformCurve"
      :curve (curve :interp "Cubic" (0.0 0.3) (0.3 1.2) (1.0 0.0))))
  (module `NiagaraStatelessModule_ScaleColor`
    :`ScaleDistribution` (dist :mode "ColorGradient"
      :color-curve (color-curve (0.0 [1.0 1.0 1.0 1.0]) (1.0 [1.0 0.2 0.0 0.0]))))
  (module `NiagaraStatelessModule_SolveVelocitiesAndForces`)
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"
    :`Alignment` "VelocityAligned"))
)NDSL");

		TValueOrError<FGraphDslResult, FGraphDslError> Write1 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, StatelessDsl, TEXT(""));
		if (Write1.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 4 Stateless Write1 failed:\n%s"), *Write1.GetError().FormatForModel()));
			return false;
		}

		FGraphDslReadResult Read1 = UNiagaraDslToolset::Read(AssetPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE4 STATELESS CANONICAL READ:\n%s"), *Read1.Dsl);

		TestTrue(TEXT("Stateless Read must emit :mode \"Stateless\""), Read1.Dsl.Contains(TEXT(":mode \"Stateless\"")));
		TestTrue(TEXT("Stateless Read must include spawn-info"), Read1.Dsl.Contains(TEXT("(spawn-info `Spawn_0`")));
		TestTrue(TEXT("Stateless Read must include ScaleSpriteSize curve"), Read1.Dsl.Contains(TEXT("NiagaraStatelessModule_ScaleSpriteSize")));
		TestTrue(TEXT("Stateless Read must include ScaleColor ColorGradient"), Read1.Dsl.Contains(TEXT(":mode \"ColorGradient\"")));

		// Verify Schema() resolves UNiagaraStatelessModule_* subclasses without Internal headers!
		const FString StatelessSchema = UNiagaraDslToolset::Schema(AssetPath, TEXT("NiagaraStatelessModule_InitializeParticle"));
		TestTrue(TEXT("Schema must resolve NiagaraStatelessModule_InitializeParticle"), StatelessSchema.Contains(TEXT("LifetimeDistribution")));

		// Byte-idempotent canonical round-trip!
		TValueOrError<FGraphDslResult, FGraphDslError> Write2 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, Read1.Dsl, TEXT(""));
		if (Write2.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 4 round-trip Write2 failed:\n%s"), *Write2.GetError().FormatForModel()));
			return false;
		}
		TestTrue(TEXT("Phase 4 Stateless Read->Write must be byte-idempotent"), Write2.GetValue().bDslMatchesInput);

		// Scoped Edit changing Rate 90 -> 150!
		FGraphDslReadResult ScopedStateless = UNiagaraDslToolset::Read(AssetPath, TEXT("emitter/FastMotes"));
		FDslTextEdit EditRate;
		EditRate.OldString = TEXT(":values [90.0]");
		EditRate.NewString = TEXT(":values [150.0]");
		TValueOrError<FGraphDslResult, FGraphDslError> EditRes = FGraphDslService::Get().Edit(
			FNiagaraDslDomain::Get(), AssetPath, { EditRate }, ScopedStateless.Revision, TEXT("emitter/FastMotes"));
		if (EditRes.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 4 Stateless Edit failed:\n%s"), *EditRes.GetError().FormatForModel()));
			return false;
		}
		FGraphDslReadResult ReadAfterEdit = UNiagaraDslToolset::Read(AssetPath, TEXT("emitter/FastMotes"));
		TestTrue(TEXT("Stateless Edit must update Rate to 150.0"), ReadAfterEdit.Dsl.Contains(TEXT(":values [150.0]")));

		return true;
#endif
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(
		FNiagaraDslPhase5Test,
		"NiagaraDsl.Phase5_CommentsStaticSwitchStandaloneAndDiskSync",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool FNiagaraDslPhase5Test::RunTest(const FString& Parameters)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Base36Encoded).Left(8);

		// 1. Standalone UNiagaraScript (Module) with StaticSwitch (Bool) + multi-line CustomHlsl + persistent ';' comments!
		const FString ScriptName = FString::Printf(TEXT("NM_Boost_%s"), *Suffix);
		const FString ScriptPath = UNiagaraDslToolset::CreateScript(ScriptName, TEXT("/Game/Tests"), TEXT("Module"));
		if (!TestFalse(TEXT("CreateScript must return valid asset path"), ScriptPath.IsEmpty()))
		{
			return false;
		}

		const FString ScriptDsl = FString::Printf(TEXT(R"NDSL(
; Standalone reusable velocity boost module with StaticSwitch
(script `%s` :usage "Module" :library-visibility "Library" :category "Custom" :description "Applies optional upward boost."
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `get_1` (`MapGet` :in `in_1`
    (pin `Particles.Velocity` :type "Vector")
    (pin `Module.BoostZ` :type "Float" :default 120.0)))
  ; Compute boosted velocity vector in HLSL
  (bind `hlsl_1` (`CustomHlsl`
    :title "ApplyBoost"
    :code "OutVel = Vel + float3(0.0, 0.0, Boost);"
    (pin `Vel` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
    (pin `Boost` :dir "in" :type "Float" :value `get_1.Module.BoostZ`)
    (pin `OutVel` :dir "out" :type "Vector")))
  ; Compile-time toggle between boosted velocity and original velocity
  (bind `sw_1` (`StaticSwitch`
    :name `EnableBoost`
    :type "Bool"
    :default true
    (pin `SelectedVel` :type "Vector" :`true` `hlsl_1.OutVel` :`false` `get_1.Particles.Velocity`)))
  (bind `set_1` (`MapSet` :in `in_1`
    (pin `Particles.Velocity` :type "Vector" :value `sw_1.SelectedVel`)))
  (bind `out_1` (`Output`
    (pin `Out` :type "ParameterMap" :value `set_1`))))
)NDSL"), *ScriptName);

		TValueOrError<FGraphDslResult, FGraphDslError> ScriptW1 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), ScriptPath, ScriptDsl, TEXT(""));
		if (ScriptW1.HasError())
		{
			AddError(FString::Printf(TEXT("Standalone script Write1 failed:\n%s"), *ScriptW1.GetError().FormatForModel()));
			return false;
		}
		FGraphDslReadResult ScriptR1 = UNiagaraDslToolset::Read(ScriptPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE5 STANDALONE SCRIPT READ:\n%s"), *ScriptR1.Dsl);

		TestTrue(TEXT("Standalone script must preserve top-level comment"), ScriptR1.Dsl.Contains(TEXT("; Standalone reusable velocity boost module with StaticSwitch")));
		TestTrue(TEXT("Standalone script must preserve node comment"), ScriptR1.Dsl.Contains(TEXT("; Compile-time toggle between boosted velocity and original velocity")));
		TestTrue(TEXT("Standalone script must preserve StaticSwitch"), ScriptR1.Dsl.Contains(TEXT("`StaticSwitch`")) && ScriptR1.Dsl.Contains(TEXT(":name `EnableBoost`")));
		TestTrue(TEXT("Standalone script must preserve :library-visibility"), ScriptR1.Dsl.Contains(TEXT(":library-visibility \"Library\"")));

		TValueOrError<FGraphDslResult, FGraphDslError> ScriptW2 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), ScriptPath, ScriptR1.Dsl, TEXT(""));
		if (ScriptW2.HasError())
		{
			AddError(FString::Printf(TEXT("Standalone script round-trip Write2 failed:\n%s"), *ScriptW2.GetError().FormatForModel()));
			return false;
		}
		TestTrue(TEXT("Standalone script Read->Write must be byte-idempotent"), ScriptW2.GetValue().bDslMatchesInput);

		// 2. Standalone UNiagaraEmitter mounting the standalone UNiagaraScript + persistent comments!
		const FString EmitterName = FString::Printf(TEXT("NE_Base_%s"), *Suffix);
		const FString EmitterPath = UNiagaraDslToolset::CreateEmitter(EmitterName, TEXT("/Game/Tests"));
		if (!TestFalse(TEXT("CreateEmitter must return valid asset path"), EmitterPath.IsEmpty()))
		{
			return false;
		}

		const FString EmitterDsl = FString::Printf(TEXT(R"NDSL(
; Reusable standalone base emitter template
(emitter `%s`
  (settings :`bDeterminism` true :`RandomSeed` 11)
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 30.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :`Lifetime Mode` "Direct Set" :`Lifetime` 1.5 :`Sprite Size Mode` "Uniform" :`Uniform Sprite Size` 14.0))
  ; Main physics & boost update loop
  (stage `ParticleUpdate`
    (module `ParticleState`)
    ; Mount our standalone StaticSwitch module
    (module `%s` :script "%s" :`EnableBoost` true :`BoostZ` 200.0)
    (module `SolveForcesAndVelocity`))
  ; Default glowing sprite renderer
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
)NDSL"), *EmitterName, *ScriptName, *ScriptPath);

		TValueOrError<FGraphDslResult, FGraphDslError> EmitW1 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), EmitterPath, EmitterDsl, TEXT(""));
		if (EmitW1.HasError())
		{
			AddError(FString::Printf(TEXT("Standalone emitter Write1 failed:\n%s"), *EmitW1.GetError().FormatForModel()));
			return false;
		}
		FGraphDslReadResult EmitR1 = UNiagaraDslToolset::Read(EmitterPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE5 STANDALONE EMITTER READ:\n%s"), *EmitR1.Dsl);

		TestTrue(TEXT("Standalone emitter must preserve emitter comment"), EmitR1.Dsl.Contains(TEXT("; Reusable standalone base emitter template")));
		TestTrue(TEXT("Standalone emitter must preserve stage comment"), EmitR1.Dsl.Contains(TEXT("; Main physics & boost update loop")));
		TestTrue(TEXT("Standalone emitter must preserve module comment"), EmitR1.Dsl.Contains(TEXT("; Mount our standalone StaticSwitch module")));
		TestTrue(TEXT("Standalone emitter must preserve renderer comment"), EmitR1.Dsl.Contains(TEXT("; Default glowing sprite renderer")));

		TValueOrError<FGraphDslResult, FGraphDslError> EmitW2 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), EmitterPath, EmitR1.Dsl, TEXT(""));
		if (EmitW2.HasError())
		{
			AddError(FString::Printf(TEXT("Standalone emitter round-trip Write2 failed:\n%s"), *EmitW2.GetError().FormatForModel()));
			return false;
		}
		TestTrue(TEXT("Standalone emitter Read->Write must be byte-idempotent"), EmitW2.GetValue().bDslMatchesInput);

		// 3. System inheriting the standalone UNiagaraEmitter via (inherits "...") + overriding SpawnRate + system comment!
		const FString SysName = FString::Printf(TEXT("NS_Inherit_%s"), *Suffix);
		const FString SysPath = UNiagaraDslToolset::CreateSystem(SysName, TEXT("/Game/Tests"));
		if (!TestFalse(TEXT("CreateSystem must return valid asset path"), SysPath.IsEmpty()))
		{
			return false;
		}

		// First create child emitter inheriting EmitterPath (initial pass creates inherited modules).
		const FString ChildSysDsl = FString::Printf(TEXT(R"NDSL(
; System composed from reusable standalone emitter template
(system `$system`
  (settings :`WarmupTime` 0.5))

(emitter `BoostedChild`
  (inherits "%s")
  (settings :`bDeterminism` true :`RandomSeed` 11)
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :inherited true :`Life Cycle Mode` "Self")
    (module `SpawnRate` :script "/Niagara/Modules/Emitter/SpawnRate.SpawnRate" :inherited true :`SpawnRate` 75.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :script "/Niagara/Modules/Spawn/Initialization/V2/InitializeParticle.InitializeParticle" :inherited true :`Lifetime` 1.5 :`Sprite Size Mode` "Uniform" :`Uniform Sprite Size` 14.0))
  (stage `ParticleUpdate`
    (module `ParticleState` :script "/Niagara/Modules/Update/Lifetime/ParticleState.ParticleState" :inherited true)
    (module `%s` :script "%s" :inherited true :`BoostZ` 320.0)
    (module `SolveForcesAndVelocity` :script "/Niagara/Modules/Solvers/SolveForcesAndVelocity.SolveForcesAndVelocity" :inherited true))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties" :inherited true :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
)NDSL"), *EmitterPath, *ScriptName, *ScriptPath);

		TValueOrError<FGraphDslResult, FGraphDslError> SysW1 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), SysPath, ChildSysDsl, TEXT(""));
		if (SysW1.HasError())
		{
			AddError(FString::Printf(TEXT("Inherited child system Write1 failed:\n%s"), *SysW1.GetError().FormatForModel()));
			return false;
		}
		FGraphDslReadResult SysR1 = UNiagaraDslToolset::Read(SysPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE5 INHERITED SYSTEM READ:\n%s"), *SysR1.Dsl);

		TestTrue(TEXT("Inherited system must preserve system comment"), SysR1.Dsl.Contains(TEXT("; System composed from reusable standalone emitter template")));
		TestTrue(TEXT("Inherited child must preserve (inherits ...)"), SysR1.Dsl.Contains(TEXT("(inherits \"")) && SysR1.Dsl.Contains(*EmitterName));
		TestTrue(TEXT("Inherited child must keep SpawnRate override 75.0"), SysR1.Dsl.Contains(TEXT(":`SpawnRate` 75.0")));
		TestTrue(TEXT("Inherited child must mark modules :inherited true"), SysR1.Dsl.Contains(TEXT(":inherited true")));

		// Comment-only Edit must NOT be skipped by baseline comparison or DiffPlanner!
		FGraphDslTextReplacement CommentEdit;
		CommentEdit.OldString = TEXT("; System composed from reusable standalone emitter template");
		CommentEdit.NewString = TEXT("; Updated Git review comment on system");
		FGraphDslWriteResult CommentEditRes = UNiagaraDslToolset::Edit(SysPath, { CommentEdit }, SysR1.Revision, TEXT(""));
		TestFalse(TEXT("Comment-only Edit must return valid Revision"), CommentEditRes.Revision.IsEmpty());
		FGraphDslReadResult SysAfterComment = UNiagaraDslToolset::Read(SysPath, TEXT(""));
		TestTrue(TEXT("Comment-only Edit must persist updated comment"), SysAfterComment.Dsl.Contains(TEXT("; Updated Git review comment on system")));

		// 4. Git .ndsl disk ExportToFile -> edit text on disk -> ImportFromFile(bCreateIfMissing=true)!
		const FString ExportDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("TestDiskSync"), Suffix);
		const FString ExportedScriptFile = UNiagaraDslToolset::ExportToFile(ScriptPath, FPaths::Combine(ExportDir, TEXT("Script.ndsl")));
		const FString ExportedEmitterFile = UNiagaraDslToolset::ExportToFile(EmitterPath, FPaths::Combine(ExportDir, TEXT("Emitter.ndsl")));
		TestFalse(TEXT("ExportToFile for script must succeed"), ExportedScriptFile.IsEmpty());
		TestFalse(TEXT("ExportToFile for emitter must succeed"), ExportedEmitterFile.IsEmpty());

		FString DiskEmitterText;
		TestTrue(TEXT("Exported emitter .ndsl must be readable from disk"), FFileHelper::LoadFileToString(DiskEmitterText, *ExportedEmitterFile));
		TestTrue(TEXT("Exported .ndsl must retain persistent comments"), DiskEmitterText.Contains(TEXT("; Reusable standalone base emitter template")));

		// Modify disk .ndsl directly (simulating a Git review edit in VS Code) and import into a brand-new asset!
		DiskEmitterText.ReplaceInline(TEXT(":`SpawnRate` 30.0"), TEXT(":`SpawnRate` 88.0"));
		DiskEmitterText.ReplaceInline(TEXT("; Reusable standalone base emitter template"), TEXT("; Reviewed and tuned in Git PR #42"));
		TestTrue(TEXT("Saving edited .ndsl to disk must succeed"), FFileHelper::SaveStringToFile(DiskEmitterText, *ExportedEmitterFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM));

		const FString ImportedEmitterPath = FString::Printf(TEXT("/Game/Tests/NE_Imported_%s.NE_Imported_%s"), *Suffix, *Suffix);
		FGraphDslWriteResult ImportRes = UNiagaraDslToolset::ImportFromFile(ExportedEmitterFile, ImportedEmitterPath, /*bCreateIfMissing=*/true);
		TestFalse(TEXT("ImportFromFile(bCreateIfMissing=true) must return valid Revision"), ImportRes.Revision.IsEmpty());

		FGraphDslReadResult ImportedRead = UNiagaraDslToolset::Read(ImportedEmitterPath, TEXT(""));
		TestTrue(TEXT("Imported emitter must have SpawnRate 88.0"), ImportedRead.Dsl.Contains(TEXT(":`SpawnRate` 88.0")));
		TestTrue(TEXT("Imported emitter must preserve Git PR comment"), ImportedRead.Dsl.Contains(TEXT("; Reviewed and tuned in Git PR #42")));

		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(
		FNiagaraDslPhase6Complete2DNodesTest,
		"NiagaraDsl.Phase6_Complete2DNodeCoverage",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool FNiagaraDslPhase6Complete2DNodesTest::RunTest(const FString& Parameters)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Base36Encoded).Left(8);
		const FString AssetPath = UNiagaraDslToolset::CreateSystem(FString::Printf(TEXT("NS_Phase6_%s"), *Suffix), TEXT("/Game/Tests"));
		if (!TestFalse(TEXT("CreateSystem must return non-empty path"), AssetPath.IsEmpty()))
		{
			return false;
		}

		// Exercises ALL 10 additional UNiagaraNode classes (bringing total coverage to 100% of all UE UNiagaraNode subclasses):
		// Convert, Select, UsageSelector, SimTargetSelector, OutputTag, MapFor, MapForContinue, MapForIndex, WriteDataSet, ReadDataSet.
		const FString All2DNodesDsl = TEXT(R"NDSL(
(system `$system`)

(scratch-pad `AllNodesMod`
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `get_1` (`MapGet` :in `in_1`
    (pin `Particles.Velocity` :type "Vector")
    (pin `Module.Mode` :type "Int32" :default 1)))
  (bind `us_1` (`UsageSelector`
    (pin `UsageVal` :type "Float" :`Particle` 10.0 :`Emitter` 5.0 :`System` 1.0)))
  (bind `sim_1` (`SimTargetSelector`
    (pin `TargetScale` :type "Float" :`CPU VM` 1.5 :`GPU Shader` 3.0)))
  (bind `sel_1` (`Select` :type "Int32" :options 3 :selector `get_1.Module.Mode`
    (pin `ChosenZ` :type "Float" :`0` `us_1.UsageVal` :`1` `sim_1.TargetScale` :`2` 42.0)))
  (bind `conv_1` (`Convert`
    (pin `InVec` :dir "in" :type "Vector" :value `get_1.Particles.Velocity`)
    (pin `OutX` :dir "out" :type "Float")
    (pin `OutY` :dir "out" :type "Float")
    (pin `OutZ` :dir "out" :type "Float")
    (connect `InVec.X` `OutX`)
    (connect `InVec.Y` `OutY`)
    (connect `InVec.Z` `OutZ`)))
  (bind `conv_2` (`Convert`
    (pin `InX` :dir "in" :type "Float" :value `conv_1.OutX`)
    (pin `InY` :dir "in" :type "Float" :value `conv_1.OutY`)
    (pin `InZ` :dir "in" :type "Float" :value `sel_1.ChosenZ`)
    (pin `OutVec` :dir "out" :type "Vector")
    (connect `InX` `OutVec.X`)
    (connect `InY` `OutVec.Y`)
    (connect `InZ` `OutVec.Z`)))
  (bind `tag_1` (`OutputTag` :in `in_1` :editor-only true :emit-message false :severity "Warning"
    (pin `TestTag` :type "Float" :value 1.0)))
  (bind `idx_1` (`MapForIndex`))
  (bind `for_1` (`MapFor` :in `tag_1` :iterations 3
    (pin `Particles.LastIter` :type "Int32" :value `idx_1`)))
  (bind `for_2` (`MapForContinue` :in `for_1` :iterations 2 :continue true
    (pin `Particles.ContVal` :type "Float" :value `sim_1.TargetScale`)))
  (bind `wr_1` (`WriteDataSet` :in `for_2` :dataset `NiagaraCollisionEventPayload` :event `CustomCol` :struct "/Script/Niagara.NiagaraCollisionEventPayload" :condition false
    (pin `CollisionPos` :type "Vector" :value `conv_2.OutVec`)
    (pin `CollisionNormal` :type "Vector" :value [0.0 0.0 1.0])
    (pin `CollisionVelocity` :type "Vector" :value `conv_2.OutVec`)
    (pin `ParticleIndex` :type "Int32" :value 0)
    (pin `PhysicalMaterialIndex` :type "Int32" :value 0)))
  (bind `set_1` (`MapSet` :in `wr_1`
    (pin `Particles.Velocity` :type "Vector" :value `conv_2.OutVec`)))
  (bind `out_1` (`Output`
    (pin `Out` :type "ParameterMap" :value `set_1`))))

(scratch-pad `ReadColEvent`
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `rd_1` (`ReadDataSet` :in `in_1` :dataset `NiagaraCollisionEventPayload` :struct "/Script/Niagara.NiagaraCollisionEventPayload"
    (pin `CollisionPos` :type "Vector")
    (pin `CollisionNormal` :type "Vector")
    (pin `CollisionVelocity` :type "Vector")
    (pin `ParticleIndex` :type "Int32")
    (pin `PhysicalMaterialIndex` :type "Int32")))
  (bind `set_1` (`MapSet` :in `rd_1.__ParamMapOut`
    (pin `Particles.Velocity` :type "Vector" :value `rd_1.CollisionVelocity`)))
  (bind `out_1` (`Output`
    (pin `Out` :type "ParameterMap" :value `set_1`))))

(emitter `NodeHost`
  (settings :`bRequiresPersistentIDs` true)
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 10.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :`Lifetime Mode` "Direct Set" :`Lifetime` 1.5))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `AllNodesMod` :script "scratch-pad/AllNodesMod")
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))

(emitter `EventListener`
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self"))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :`Lifetime Mode` "Direct Set" :`Lifetime` 1.0))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `SolveForcesAndVelocity`))
  (event-handler `EventHandler_0`
    :source-emitter `NodeHost`
    :source-event `CustomCol`
    :execution-mode "SpawnedParticles"
    :spawn-number 4
    :max-events 16
    (module `ReadColEvent` :script "scratch-pad/ReadColEvent"))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
)NDSL");

		TValueOrError<FGraphDslResult, FGraphDslError> Write1 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, All2DNodesDsl, TEXT(""));
		if (Write1.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 6 Complete2DNodes Write1 failed:\n%s"), *Write1.GetError().FormatForModel()));
			return false;
		}

		FGraphDslReadResult Read1 = UNiagaraDslToolset::Read(AssetPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE6 COMPLETE 2D NODES READ:\n%s"), *Read1.Dsl);

		TestTrue(TEXT("Read1 must contain Convert"), Read1.Dsl.Contains(TEXT("(`Convert`")));
		TestTrue(TEXT("Read1 must contain connect"), Read1.Dsl.Contains(TEXT("(connect `InVec.X` `OutX`)")));
		TestTrue(TEXT("Read1 must contain Select with literal 42.0"), Read1.Dsl.Contains(TEXT("(`Select`")) && Read1.Dsl.Contains(TEXT(":`2` 42.0")));
		TestTrue(TEXT("Read1 must contain UsageSelector with exact literals"), Read1.Dsl.Contains(TEXT("(`UsageSelector`")) && Read1.Dsl.Contains(TEXT(":`Particle` 10.0")) && Read1.Dsl.Contains(TEXT(":`Emitter` 5.0")));
		TestTrue(TEXT("Read1 must contain SimTargetSelector with exact literals"), Read1.Dsl.Contains(TEXT("(`SimTargetSelector`")) && Read1.Dsl.Contains(TEXT(":`CPU VM` 1.5")) && Read1.Dsl.Contains(TEXT(":`GPU Shader` 3.0")));
		TestTrue(TEXT("Read1 must contain OutputTag with exact literal"), Read1.Dsl.Contains(TEXT("(`OutputTag`")) && Read1.Dsl.Contains(TEXT("(pin `TestTag` :type \"Float\" :value 1.0)")));
		TestTrue(TEXT("Read1 must contain MapFor with iterations 3"), Read1.Dsl.Contains(TEXT("(`MapFor`")) && Read1.Dsl.Contains(TEXT(":iterations 3")));
		TestTrue(TEXT("Read1 must contain MapForContinue with iterations 2 and continue true"), Read1.Dsl.Contains(TEXT("(`MapForContinue`")) && Read1.Dsl.Contains(TEXT(":iterations 2 :continue true")));
		TestTrue(TEXT("Read1 must contain MapForIndex"), Read1.Dsl.Contains(TEXT("(`MapForIndex`)")));
		TestTrue(TEXT("Read1 must contain WriteDataSet"), Read1.Dsl.Contains(TEXT("(`WriteDataSet`")));
		TestTrue(TEXT("Read1 must contain ReadDataSet"), Read1.Dsl.Contains(TEXT("(`ReadDataSet`")));
		TestFalse(TEXT("Read1 must contain ZERO opaque fallback nodes"), Read1.Dsl.Contains(TEXT("(opaque ")));

		TValueOrError<FGraphDslResult, FGraphDslError> Write2 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), AssetPath, Read1.Dsl, TEXT(""));
		if (Write2.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 6 round-trip Write2 failed:\n%s"), *Write2.GetError().FormatForModel()));
			return false;
		}
		if (!Write2.GetValue().bDslMatchesInput)
		{
			UE_LOG(LogNiagaraDsl, Warning, TEXT("PHASE6 IDEMPOTENCY DIFF:\n--- READ1 ---\n%s\n--- READ2 ---\n%s"),
				*Read1.Dsl, *Write2.GetValue().Dsl);
		}
		TestTrue(TEXT("Phase 6 Complete2DNodes Read->Write must be byte-idempotent"), Write2.GetValue().bDslMatchesInput);

		FNiagaraDslCompileResult CompRes = UNiagaraDslToolset::Compile(AssetPath, /*bWaitForGPUShaders=*/false, /*bForce=*/true);
		if (!CompRes.bSuccess)
		{
			AddError(FString::Printf(TEXT("Phase 6 system compile failed: %s"), *FString::Join(CompRes.Errors, TEXT("; "))));
			return false;
		}

		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(
		FNiagaraDslPhase7ScalabilityAndSupportAssetsTest,
		"NiagaraDsl.Phase7_ScalabilityEffectTypeAndParamCollection",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool FNiagaraDslPhase7ScalabilityAndSupportAssetsTest::RunTest(const FString& Parameters)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Base36Encoded).Left(8);

		// 1. Standalone UNiagaraEffectType: Create -> Write -> Read -> byte-idempotent re-Write -> Export/Import!
		const FString EtName = FString::Printf(TEXT("ET_Phase7_%s"), *Suffix);
		const FString EtPath = UNiagaraDslToolset::CreateEffectType(EtName, TEXT("/Game/Tests"));
		if (!TestFalse(TEXT("CreateEffectType must return non-empty path"), EtPath.IsEmpty()))
		{
			return false;
		}

		const FString EtDsl = FString::Printf(TEXT(R"NDSL(
; Combat VFX scalability & culling budget profile
(effect-type `%s`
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
)NDSL"), *EtName);

		TValueOrError<FGraphDslResult, FGraphDslError> EtW1 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), EtPath, EtDsl, TEXT(""));
		if (EtW1.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 7 EffectType Write1 failed:\n%s"), *EtW1.GetError().FormatForModel()));
			return false;
		}
		FGraphDslReadResult EtR1 = UNiagaraDslToolset::Read(EtPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE7 EFFECT TYPE READ:\n%s"), *EtR1.Dsl);
		TestTrue(TEXT("EffectType must preserve comment"), EtR1.Dsl.Contains(TEXT("; Combat VFX scalability & culling budget profile")));
		TestTrue(TEXT("EffectType must preserve significance-handler"), EtR1.Dsl.Contains(TEXT(":significance-handler \"NiagaraSignificanceHandlerDistance\"")));
		TestTrue(TEXT("EffectType must preserve MaxDistance 4500.0"), EtR1.Dsl.Contains(TEXT("4500.0")));
		TestTrue(TEXT("EffectType must preserve SpawnCountScale 0.5"), EtR1.Dsl.Contains(TEXT("0.5")));

		TValueOrError<FGraphDslResult, FGraphDslError> EtW2 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), EtPath, EtR1.Dsl, TEXT(""));
		if (EtW2.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 7 EffectType round-trip Write2 failed:\n%s"), *EtW2.GetError().FormatForModel()));
			return false;
		}
		TestTrue(TEXT("EffectType Read->Write must be byte-idempotent"), EtW2.GetValue().bDslMatchesInput);

		// 2. Standalone UNiagaraParameterCollection (NPC): Create -> Write -> Read -> byte-idempotent -> Edit -> Disk Sync!
		const FString NpcName = FString::Printf(TEXT("NPC_Phase7_%s"), *Suffix);
		const FString NpcPath = UNiagaraDslToolset::CreateParameterCollection(NpcName, TEXT("/Game/Tests"), TEXT("Weather"));
		if (!TestFalse(TEXT("CreateParameterCollection must return non-empty path"), NpcPath.IsEmpty()))
		{
			return false;
		}

		const FString NpcDsl = FString::Printf(TEXT(R"NDSL(
; Global weather parameter collection shared across VFX
(param-collection `%s`
  :namespace `Weather`
  (var `WindStrength` :type "Float" :default 12.5)
  (var `WindDir` :type "Vector" :default [1.0 0.0 0.0])
  (var `RainTint` :type "LinearColor" :default [0.6 0.8 1.0 1.0])
  (var `StormLevel` :type "Int32" :default 3)
  (var `bIsRaining` :type "Bool" :default true))
)NDSL"), *NpcName);

		TValueOrError<FGraphDslResult, FGraphDslError> NpcW1 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), NpcPath, NpcDsl, TEXT(""));
		if (NpcW1.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 7 ParameterCollection Write1 failed:\n%s"), *NpcW1.GetError().FormatForModel()));
			return false;
		}
		FGraphDslReadResult NpcR1 = UNiagaraDslToolset::Read(NpcPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE7 PARAM COLLECTION READ:\n%s"), *NpcR1.Dsl);
		TestTrue(TEXT("NPC must preserve comment"), NpcR1.Dsl.Contains(TEXT("; Global weather parameter collection shared across VFX")));
		TestTrue(TEXT("NPC must preserve namespace Weather"), NpcR1.Dsl.Contains(TEXT(":namespace `Weather`")));
		TestTrue(TEXT("NPC must normalize WindStrength under NPC.Weather"), NpcR1.Dsl.Contains(TEXT("`NPC.Weather.WindStrength`")) && NpcR1.Dsl.Contains(TEXT("12.5")));
		TestTrue(TEXT("NPC must preserve Vector default"), NpcR1.Dsl.Contains(TEXT("[1.0 0.0 0.0]")));
		TestTrue(TEXT("NPC must preserve StormLevel 3"), NpcR1.Dsl.Contains(TEXT(":default 3")));

		TValueOrError<FGraphDslResult, FGraphDslError> NpcW2 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), NpcPath, NpcR1.Dsl, TEXT(""));
		if (NpcW2.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 7 ParameterCollection round-trip Write2 failed:\n%s"), *NpcW2.GetError().FormatForModel()));
			return false;
		}
		TestTrue(TEXT("ParameterCollection Read->Write must be byte-idempotent"), NpcW2.GetValue().bDslMatchesInput);

		// 2B. Standalone UNiagaraParameterCollectionInstance (NPCI): Create -> Write overrides -> Read -> byte-idempotent -> Disk Sync!
		const FString NpciName = FString::Printf(TEXT("NPCI_Phase7_%s"), *Suffix);
		const FString NpciPath = UNiagaraDslToolset::CreateParameterCollectionInstance(NpciName, TEXT("/Game/Tests"), NpcPath);
		if (!TestFalse(TEXT("CreateParameterCollectionInstance must return non-empty path"), NpciPath.IsEmpty()))
		{
			return false;
		}
		const FString NpciDsl = FString::Printf(TEXT(R"NDSL(
; Desert biome weather override instance
(param-collection-instance `%s`
  :collection "%s"
  (var `NPC.Weather.WindStrength` :type "Float" :default 45.0)
  (var `NPC.Weather.StormLevel` :type "Int32" :default 7))
)NDSL"), *NpciName, *NpcPath);

		TValueOrError<FGraphDslResult, FGraphDslError> NpciW1 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), NpciPath, NpciDsl, TEXT(""));
		if (NpciW1.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 7 NPCI Write1 failed:\n%s"), *NpciW1.GetError().FormatForModel()));
			return false;
		}
		FGraphDslReadResult NpciR1 = UNiagaraDslToolset::Read(NpciPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE7 NPCI READ:\n%s"), *NpciR1.Dsl);
		TestTrue(TEXT("NPCI must preserve comment"), NpciR1.Dsl.Contains(TEXT("; Desert biome weather override instance")));
		TestTrue(TEXT("NPCI must preserve WindStrength 45.0"), NpciR1.Dsl.Contains(TEXT("45.0")));
		TestTrue(TEXT("NPCI must preserve StormLevel 7"), NpciR1.Dsl.Contains(TEXT(":default 7")));
		TestFalse(TEXT("NPCI must NOT emit non-overridden RainTint"), NpciR1.Dsl.Contains(TEXT("RainTint")));

		TValueOrError<FGraphDslResult, FGraphDslError> NpciW2 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), NpciPath, NpciR1.Dsl, TEXT(""));
		if (NpciW2.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 7 NPCI round-trip Write2 failed:\n%s"), *NpciW2.GetError().FormatForModel()));
			return false;
		}
		TestTrue(TEXT("NPCI Read->Write must be byte-idempotent"), NpciW2.GetValue().bDslMatchesInput);

#if WITH_NIAGARA_DATA_CHANNEL_ASSET
		// 2C. Standalone UNiagaraDataChannelAsset (NDC, UE 5.4+): Create -> Write -> Read -> byte-idempotent -> Disk Sync!
		const FString NdcName = FString::Printf(TEXT("NDC_Phase7_%s"), *Suffix);
		const FString NdcPath = UNiagaraDslToolset::CreateDataChannel(NdcName, TEXT("/Game/Tests"), TEXT("NiagaraDataChannel_Global"));
		if (!TestFalse(TEXT("CreateDataChannel must return non-empty path"), NdcPath.IsEmpty()))
		{
			return false;
		}
		const FString NdcDsl = FString::Printf(TEXT(R"NDSL(
; Gameplay impact burst channel schema
(data-channel `%s`
  :class "NiagaraDataChannel_Global"
  :`bKeepPreviousFrameData` false
  :`bEnforceTickGroupReadWriteOrder` true
  (var `Position` :type "Position")
  (var `Normal` :type "Vector")
  (var `Impulse` :type "Float"))
)NDSL"), *NdcName);

		TValueOrError<FGraphDslResult, FGraphDslError> NdcW1 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), NdcPath, NdcDsl, TEXT(""));
		if (NdcW1.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 7 DataChannel Write1 failed:\n%s"), *NdcW1.GetError().FormatForModel()));
			return false;
		}
		FGraphDslReadResult NdcR1 = UNiagaraDslToolset::Read(NdcPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE7 NDC READ:\n%s"), *NdcR1.Dsl);
		TestTrue(TEXT("NDC must preserve comment"), NdcR1.Dsl.Contains(TEXT("; Gameplay impact burst channel schema")));
		TestTrue(TEXT("NDC must preserve bKeepPreviousFrameData false"), NdcR1.Dsl.Contains(TEXT(":`bKeepPreviousFrameData` false")));
		TestTrue(TEXT("NDC must preserve bEnforceTickGroupReadWriteOrder true"), NdcR1.Dsl.Contains(TEXT(":`bEnforceTickGroupReadWriteOrder` true")));
		TestTrue(TEXT("NDC must preserve Position variable"), NdcR1.Dsl.Contains(TEXT("(var `Position` :type \"Position\")")));
		TestTrue(TEXT("NDC must preserve Normal LWC Vector3d variable"), NdcR1.Dsl.Contains(TEXT("(var `Normal` :type \"Vector3d\")")));
		TestTrue(TEXT("NDC must preserve Impulse LWC Double variable"), NdcR1.Dsl.Contains(TEXT("(var `Impulse` :type \"Double\")")));

		TValueOrError<FGraphDslResult, FGraphDslError> NdcW2 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), NdcPath, NdcR1.Dsl, TEXT(""));
		if (NdcW2.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 7 DataChannel round-trip Write2 failed:\n%s"), *NdcW2.GetError().FormatForModel()));
			return false;
		}
		TestTrue(TEXT("DataChannel Read->Write must be byte-idempotent"), NdcW2.GetValue().bDslMatchesInput);
#endif

		// Export EffectType, NPC, NPCI (and NDC on UE 5.4+) to disk and re-import via ImportFromFile(bCreateIfMissing=true).
		const FString ExportDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("TestPhase7Sync"), Suffix);
		const FString EtFile = UNiagaraDslToolset::ExportToFile(EtPath, FPaths::Combine(ExportDir, TEXT("ET.ndsl")));
		const FString NpcFile = UNiagaraDslToolset::ExportToFile(NpcPath, FPaths::Combine(ExportDir, TEXT("NPC.ndsl")));
		const FString NpciFile = UNiagaraDslToolset::ExportToFile(NpciPath, FPaths::Combine(ExportDir, TEXT("NPCI.ndsl")));
		TestFalse(TEXT("ExportToFile for EffectType must succeed"), EtFile.IsEmpty());
		TestFalse(TEXT("ExportToFile for NPC must succeed"), NpcFile.IsEmpty());
		TestFalse(TEXT("ExportToFile for NPCI must succeed"), NpciFile.IsEmpty());

		const FString ImportedEtPath = FString::Printf(TEXT("/Game/Tests/ET_Imported_%s.ET_Imported_%s"), *Suffix, *Suffix);
		const FString ImportedNpcPath = FString::Printf(TEXT("/Game/Tests/NPC_Imported_%s.NPC_Imported_%s"), *Suffix, *Suffix);
		const FString ImportedNpciPath = FString::Printf(TEXT("/Game/Tests/NPCI_Imported_%s.NPCI_Imported_%s"), *Suffix, *Suffix);
		FGraphDslWriteResult EtImp = UNiagaraDslToolset::ImportFromFile(EtFile, ImportedEtPath, true);
		FGraphDslWriteResult NpcImp = UNiagaraDslToolset::ImportFromFile(NpcFile, ImportedNpcPath, true);
		FGraphDslWriteResult NpciImp = UNiagaraDslToolset::ImportFromFile(NpciFile, ImportedNpciPath, true);
		TestFalse(TEXT("ImportFromFile for EffectType must succeed"), EtImp.Revision.IsEmpty());
		TestFalse(TEXT("ImportFromFile for NPC must succeed"), NpcImp.Revision.IsEmpty());
		TestFalse(TEXT("ImportFromFile for NPCI must succeed"), NpciImp.Revision.IsEmpty());

#if WITH_NIAGARA_DATA_CHANNEL_ASSET
		const FString NdcFile = UNiagaraDslToolset::ExportToFile(NdcPath, FPaths::Combine(ExportDir, TEXT("NDC.ndsl")));
		TestFalse(TEXT("ExportToFile for NDC must succeed"), NdcFile.IsEmpty());
		const FString ImportedNdcPath = FString::Printf(TEXT("/Game/Tests/NDC_Imported_%s.NDC_Imported_%s"), *Suffix, *Suffix);
		FGraphDslWriteResult NdcImp = UNiagaraDslToolset::ImportFromFile(NdcFile, ImportedNdcPath, true);
		TestFalse(TEXT("ImportFromFile for NDC must succeed"), NdcImp.Revision.IsEmpty());
#endif

		// 3. UNiagaraSystem + Emitter full EditAnywhere reflection (Rendering overrides, NPCI overrides, ScalabilityOverrides,
		//    EffectType binding, AttributesToPreserve, and Stateless EmitterState on UE 5.7+)!
		const FString SysPath = UNiagaraDslToolset::CreateSystem(FString::Printf(TEXT("NS_Phase7_%s"), *Suffix), TEXT("/Game/Tests"));
		if (!TestFalse(TEXT("CreateSystem must return non-empty path"), SysPath.IsEmpty()))
		{
			return false;
		}

		const FString SysDsl = FString::Printf(TEXT(R"NDSL(
(system `$system`
  (settings
    :`EffectType` "%s"
    :`bOverrideCastShadow` true
    :`bCastShadow` true
    :`bOverrideTranslucencySortPriority` true
    :`TranslucencySortPriority` 42
    :`bRequireCurrentFrameData` false
    :`ParameterCollectionOverrides` ["%s"]
    :`bOverrideScalabilitySettings` true
    :`bOverrideAllowCullingForLocalPlayers` true
    :`bAllowCullingForLocalPlayersOverride` true
    :`SystemScalabilityOverrides` (struct :`Overrides` [
      (struct :`bOverrideDistanceSettings` true :`bCullByDistance` true :`MaxDistance` 2500.0)
    ])))

(emitter `ScaledMotes`
  (settings
    :`bDeterminism` true
    :`RandomSeed` 9
    :`AttributesToPreserve` ["Particles.CustomHeat"]
    :`ScalabilityOverrides` (struct :`Overrides` [
      (struct :`bOverrideSpawnCountScale` true :`bScaleSpawnCount` true :`SpawnCountScale` 0.25)
    ]))
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 50.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :`Lifetime Mode` "Direct Set" :`Lifetime` 1.5))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
)NDSL"), *EtPath, *NpciPath);

		TValueOrError<FGraphDslResult, FGraphDslError> SysW1 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), SysPath, SysDsl, TEXT(""));
		if (SysW1.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 7 System Scalability Write1 failed:\n%s"), *SysW1.GetError().FormatForModel()));
			return false;
		}
		FGraphDslReadResult SysR1 = UNiagaraDslToolset::Read(SysPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE7 SYSTEM SCALABILITY READ:\n%s"), *SysR1.Dsl);
		TestTrue(TEXT("System must preserve EffectType ref"), SysR1.Dsl.Contains(*EtName));
		TestTrue(TEXT("System must preserve bCastShadow true"), SysR1.Dsl.Contains(TEXT(":`bCastShadow` true")));
		TestTrue(TEXT("System must preserve TranslucencySortPriority 42"), SysR1.Dsl.Contains(TEXT(":`TranslucencySortPriority` 42")));
		TestTrue(TEXT("System must preserve bRequireCurrentFrameData false"), SysR1.Dsl.Contains(TEXT(":`bRequireCurrentFrameData` false")));
		TestTrue(TEXT("System must preserve ParameterCollectionOverrides NPCI ref"), SysR1.Dsl.Contains(*NpciName));
		TestTrue(TEXT("System must preserve bOverrideScalabilitySettings"), SysR1.Dsl.Contains(TEXT(":`bOverrideScalabilitySettings` true")));
		TestTrue(TEXT("System must preserve MaxDistance 2500.0 override"), SysR1.Dsl.Contains(TEXT("2500.0")));
		TestTrue(TEXT("Emitter must preserve AttributesToPreserve"), SysR1.Dsl.Contains(TEXT("Particles.CustomHeat")));
		TestTrue(TEXT("Emitter must preserve SpawnCountScale 0.25 override"), SysR1.Dsl.Contains(TEXT("0.25")));

		TValueOrError<FGraphDslResult, FGraphDslError> SysW2 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), SysPath, SysR1.Dsl, TEXT(""));
		if (SysW2.HasError())
		{
			AddError(FString::Printf(TEXT("Phase 7 System round-trip Write2 failed:\n%s"), *SysW2.GetError().FormatForModel()));
			return false;
		}
		if (!SysW2.GetValue().bDslMatchesInput)
		{
			UE_LOG(LogNiagaraDsl, Warning, TEXT("PHASE7 SYSTEM IDEMPOTENCY DIFF:\n--- READ1 ---\n%s\n--- READ2 ---\n%s"),
				*SysR1.Dsl, *SysW2.GetValue().Dsl);
		}
		TestTrue(TEXT("Phase 7 System Scalability Read->Write must be byte-idempotent"), SysW2.GetValue().bDslMatchesInput);

		FNiagaraDslCompileResult CompRes = UNiagaraDslToolset::Compile(SysPath, /*bWaitForGPUShaders=*/false, /*bForce=*/true);
		if (!CompRes.bSuccess)
		{
			AddError(FString::Printf(TEXT("Phase 7 system compile failed: %s"), *FString::Join(CompRes.Errors, TEXT("; "))));
			return false;
		}

#if WITH_NIAGARA_STATELESS
		// 4. Verify Stateless emitter full EditAnywhere reflection (EmitterState LoopDuration & LoopBehavior).
		const FString SlSysPath = UNiagaraDslToolset::CreateSystem(FString::Printf(TEXT("NS_Phase7SL_%s"), *Suffix), TEXT("/Game/Tests"));
		if (!SlSysPath.IsEmpty())
		{
			const FString SlDsl = TEXT(R"NDSL(
(system `$system`)

(emitter `ReflectedStateless` :mode "Stateless"
  (settings
    :`bDeterministic` true
    :`RandomSeed` 13
    :`EmitterState` (struct :`LoopBehavior` "Multiple" :`LoopCount` 4 :`LoopDuration` (dist :mode "UniformRange" :values [2.0 3.0])))
  (spawn-info `Spawn_0` :`Type` "Rate" :`Rate` (dist :mode "UniformConstant" :values [40.0]))
  (module `NiagaraStatelessModule_InitializeParticle`
    :`LifetimeDistribution` (dist :mode "UniformConstant" :values [1.0]))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
)NDSL");
			TValueOrError<FGraphDslResult, FGraphDslError> SlW1 =
				FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), SlSysPath, SlDsl, TEXT(""));
			if (SlW1.HasError())
			{
				AddError(FString::Printf(TEXT("Phase 7 Stateless EmitterState Write1 failed:\n%s"), *SlW1.GetError().FormatForModel()));
				return false;
			}
			FGraphDslReadResult SlR1 = UNiagaraDslToolset::Read(SlSysPath, TEXT(""));
			UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE7 STATELESS SETTINGS READ:\n%s"), *SlR1.Dsl);
			TestTrue(TEXT("Stateless must preserve EmitterState LoopBehavior Multiple"), SlR1.Dsl.Contains(TEXT("Multiple")));
			TestTrue(TEXT("Stateless must preserve EmitterState LoopCount 4"), SlR1.Dsl.Contains(TEXT("4")));
			TValueOrError<FGraphDslResult, FGraphDslError> SlW2 =
				FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), SlSysPath, SlR1.Dsl, TEXT(""));
			if (SlW2.HasError())
			{
				AddError(FString::Printf(TEXT("Phase 7 Stateless EmitterState Write2 failed:\n%s"), *SlW2.GetError().FormatForModel()));
				return false;
			}
			TestTrue(TEXT("Stateless EmitterState Read->Write must be byte-idempotent"), SlW2.GetValue().bDslMatchesInput);
		}
#endif

		return true;
	}

	// =========================================================================
	// Phase 8 Regression 1 (P0_type): Stable canonical FNiagaraTypeDefinitionHandle
	// serialization across restarts (never emit or accept process-local RegisteredTypeIndex).
	// =========================================================================
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(
		FNiagaraDslPhase8TypeHandleTest,
		"NiagaraDsl.Phase8_TypeDefHandleCanonicalBindings",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool FNiagaraDslPhase8TypeHandleTest::RunTest(const FString& Parameters)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Short);
		const FString SrcPath = UNiagaraDslToolset::CreateSystem(FString::Printf(TEXT("NS_P8TypeSrc_%s"), *Suffix), TEXT("/Game/Tests"));
		const FString DstPath = UNiagaraDslToolset::CreateSystem(FString::Printf(TEXT("NS_P8TypeDst_%s"), *Suffix), TEXT("/Game/Tests"));
		if (!TestFalse(TEXT("CreateSystem Src must succeed"), SrcPath.IsEmpty())
			|| !TestFalse(TEXT("CreateSystem Dst must succeed"), DstPath.IsEmpty()))
		{
			return false;
		}

		// Author a system with RT2D, Texture, Export user parameter bindings + MeshRenderer MeshParameterBinding & OverrideMaterials UserParamBinding.
		const FString SrcDsl = TEXT(R"NDSL(
(system `$system`
  (user-vars
    (var `User.TargetRT` :type "/Script/Engine.TextureRenderTarget2D")
    (var `User.SourceTex` :type "/Script/Engine.Texture")
    (var `User.CallbackObj` :type "/Script/CoreUObject.Object")
    (var `User.SurfaceMesh` :type "/Script/Engine.StaticMesh")
    (var `User.SurfaceMat` :type "/Script/Engine.MaterialInterface")
    (var `User.RT` :type "/Script/Niagara.NiagaraDataInterfaceRenderTarget2D"
      :default (di
        :`Size` [64 32]
        :`bInheritUserParameterSettings` true
        :`RenderTargetUserParameter` (struct :`Parameter` (struct :`Name` `User.TargetRT` :`TypeDefHandle` "/Script/Engine.TextureRenderTarget2D"))))
    (var `User.TexDI` :type "/Script/Niagara.NiagaraDataInterfaceTexture"
      :default (di
        :`TextureUserParameter` (struct :`Parameter` (struct :`Name` `User.SourceTex` :`TypeDefHandle` "/Script/Engine.Texture"))))
    (var `User.ExportDI` :type "/Script/Niagara.NiagaraDataInterfaceExport"
      :default (di
        :`CallbackHandlerParameter` (struct :`Parameter` (struct :`Name` `User.CallbackObj` :`TypeDefHandle` "/Script/CoreUObject.Object"))))))

(emitter `SurfaceMesh`
  (settings :`bDeterminism` true :`RandomSeed` 3)
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 5.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :`Lifetime Mode` "Direct Set" :`Lifetime` 1.0))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraMeshRendererProperties_0`
    :class "NiagaraMeshRendererProperties"
    :`bOverrideMaterials` true
    :`Meshes` [
      (struct
        :`MeshParameterBinding` (struct
          :`ResolvedParameter` (struct :`Name` `User.SurfaceMesh` :`TypeDefHandle` "/Script/Engine.StaticMesh")
          :`AliasedParameter` (struct :`Name` `User.SurfaceMesh` :`TypeDefHandle` "/Script/Engine.StaticMesh")))
    ]
    :`OverrideMaterials` [
      (struct
        :`UserParamBinding` (struct :`Parameter` (struct :`Name` `User.SurfaceMat` :`TypeDefHandle` "/Script/Engine.MaterialInterface")))
    ]))
)NDSL");

		TValueOrError<FGraphDslResult, FGraphDslError> SrcW =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), SrcPath, SrcDsl, TEXT(""));
		if (SrcW.HasError())
		{
			AddError(FString::Printf(TEXT("Phase8 TypeHandle Write Src failed:\n%s"), *SrcW.GetError().FormatForModel()));
			return false;
		}

		FGraphDslReadResult SrcRead = UNiagaraDslToolset::Read(SrcPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE8 TYPE HANDLE READ:\n%s"), *SrcRead.Dsl);

		TestFalse(TEXT("Canonical DSL must NEVER contain process-local RegisteredTypeIndex"), SrcRead.Dsl.Contains(TEXT("RegisteredTypeIndex")));
		TestTrue(TEXT("Canonical DSL must contain TextureRenderTarget2D type name"), SrcRead.Dsl.Contains(TEXT("/Script/Engine.TextureRenderTarget2D")));
		TestTrue(TEXT("Canonical DSL must contain Texture type name"), SrcRead.Dsl.Contains(TEXT("/Script/Engine.Texture")));
		TestTrue(TEXT("Canonical DSL must contain UObject type name"), SrcRead.Dsl.Contains(TEXT("/Script/CoreUObject.Object")));
		TestTrue(TEXT("Canonical DSL must contain StaticMesh type name"), SrcRead.Dsl.Contains(TEXT("/Script/Engine.StaticMesh")));
		TestTrue(TEXT("Canonical DSL must contain MaterialInterface type name"), SrcRead.Dsl.Contains(TEXT("/Script/Engine.MaterialInterface")));

		// Byte-idempotent Write on Src.
		TValueOrError<FGraphDslResult, FGraphDslError> SrcW2 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), SrcPath, SrcRead.Dsl, TEXT(""));
		if (SrcW2.HasError())
		{
			AddError(FString::Printf(TEXT("Phase8 TypeHandle Src idempotency Write2 failed:\n%s"), *SrcW2.GetError().FormatForModel()));
			return false;
		}
		TestTrue(TEXT("TypeHandle Read->Write must be byte-idempotent"), SrcW2.GetValue().bDslMatchesInput);

		// Rebuild into a brand-new UNiagaraSystem from the canonical DSL text and inspect live UObject bindings.
		TValueOrError<FGraphDslResult, FGraphDslError> DstW =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), DstPath, SrcRead.Dsl, TEXT(""));
		if (DstW.HasError())
		{
			AddError(FString::Printf(TEXT("Phase8 TypeHandle rebuild into Dst failed:\n%s"), *DstW.GetError().FormatForModel()));
			return false;
		}

		FGraphDslReadResult DstRead = UNiagaraDslToolset::Read(DstPath, TEXT(""));
		TestEqual(TEXT("Rebuilt Dst system DSL must match Src byte-for-byte"), DstRead.Dsl, SrcRead.Dsl);

		UNiagaraSystem* DstSystem = LoadObject<UNiagaraSystem>(nullptr, *DstPath);
		if (!TestNotNull(TEXT("DstSystem must load"), DstSystem))
		{
			return false;
		}

		const FNiagaraUserRedirectionParameterStore& Exposed = DstSystem->GetExposedParameters();
		bool bCheckedRT = false;
		bool bCheckedTex = false;
		bool bCheckedExport = false;
		for (UNiagaraDataInterface* DI : Exposed.GetDataInterfaces())
		{
			if (UNiagaraDataInterfaceRenderTarget2D* RTDI = Cast<UNiagaraDataInterfaceRenderTarget2D>(DI))
			{
				bCheckedRT = true;
				TestEqual(TEXT("RT2D binding name"), RTDI->RenderTargetUserParameter.Parameter.GetName(), FName(TEXT("User.TargetRT")));
				TestTrue(TEXT("RT2D BoundVariable.GetType().IsUObject() must be true"), RTDI->RenderTargetUserParameter.Parameter.GetType().IsUObject());
				TestEqual(TEXT("RT2D binding class must be UTextureRenderTarget2D"), RTDI->RenderTargetUserParameter.Parameter.GetType().GetClass(), UTextureRenderTarget2D::StaticClass());
			}
			else if (UNiagaraDataInterfaceTexture* TexDI = Cast<UNiagaraDataInterfaceTexture>(DI))
			{
				bCheckedTex = true;
				TestEqual(TEXT("Texture DI binding name"), TexDI->TextureUserParameter.Parameter.GetName(), FName(TEXT("User.SourceTex")));
				TestTrue(TEXT("Texture DI BoundVariable.GetType().IsUObject() must be true"), TexDI->TextureUserParameter.Parameter.GetType().IsUObject());
				TestEqual(TEXT("Texture DI binding class must be UTexture"), TexDI->TextureUserParameter.Parameter.GetType().GetClass(), UTexture::StaticClass());
			}
			else if (UNiagaraDataInterfaceExport* ExpDI = Cast<UNiagaraDataInterfaceExport>(DI))
			{
				bCheckedExport = true;
				TestEqual(TEXT("Export DI binding name"), ExpDI->CallbackHandlerParameter.Parameter.GetName(), FName(TEXT("User.CallbackObj")));
				TestTrue(TEXT("Export DI BoundVariable.GetType().IsUObject() must be true"), ExpDI->CallbackHandlerParameter.Parameter.GetType().IsUObject());
				TestEqual(TEXT("Export DI binding class must be UObject"), ExpDI->CallbackHandlerParameter.Parameter.GetType().GetClass(), UObject::StaticClass());
			}
		}
		TestTrue(TEXT("Must have verified RenderTarget2D DI"), bCheckedRT);
		TestTrue(TEXT("Must have verified Texture DI"), bCheckedTex);
		TestTrue(TEXT("Must have verified Export DI"), bCheckedExport);

		bool bCheckedMeshRend = false;
		for (const FNiagaraEmitterHandle& Handle : DstSystem->GetEmitterHandles())
		{
			if (const FVersionedNiagaraEmitterData* Data = Handle.GetEmitterData())
			{
				for (UNiagaraRendererProperties* Rend : Data->GetRenderers())
				{
					if (UNiagaraMeshRendererProperties* MeshRend = Cast<UNiagaraMeshRendererProperties>(Rend))
					{
						bCheckedMeshRend = true;
						if (TestTrue(TEXT("MeshRenderer must have at least 1 mesh entry"), MeshRend->Meshes.Num() >= 1))
						{
							const FNiagaraTypeDefinition MeshType = MeshRend->Meshes[0].MeshParameterBinding.ResolvedParameter.GetType();
							TestTrue(TEXT("MeshParameterBinding ResolvedParameter must be UObject"), MeshType.IsUObject());
							TestEqual(TEXT("MeshParameterBinding class must be UStaticMesh"), MeshType.GetClass(), UStaticMesh::StaticClass());
						}
						if (TestTrue(TEXT("MeshRenderer must have at least 1 override material"), MeshRend->OverrideMaterials.Num() >= 1))
						{
							const FNiagaraTypeDefinition MatType = MeshRend->OverrideMaterials[0].UserParamBinding.Parameter.GetType();
							TestTrue(TEXT("OverrideMaterials UserParamBinding must be UObject"), MatType.IsUObject());
							TestEqual(TEXT("OverrideMaterials binding class must be UMaterialInterface"), MatType.GetClass(), UMaterialInterface::StaticClass());
						}
					}
				}
			}
		}
		TestTrue(TEXT("Must have verified MeshRenderer bindings"), bCheckedMeshRend);

		// Negative test: legacy process-local :RegisteredTypeIndex form must be rejected cleanly.
		const FString BadTypeIdxDsl = TEXT(R"NDSL(
(system `$system`
  (user-vars
    (var `User.RT` :type "/Script/Niagara.NiagaraDataInterfaceRenderTarget2D"
      :default (di :`RenderTargetUserParameter` (struct :`Parameter` (struct :`Name` `User.TargetRT` :`TypeDefHandle` (struct :`RegisteredTypeIndex` 148)))))))
)NDSL");
		TValueOrError<FGraphDslResult, FGraphDslError> BadW =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), DstPath, BadTypeIdxDsl, TEXT("system"));
		TestTrue(TEXT("Legacy (struct :RegisteredTypeIndex N) input must be rejected"), BadW.HasError());
		if (BadW.HasError())
		{
			TestTrue(TEXT("Rejection error must mention RegisteredTypeIndex"), BadW.GetError().FormatForModel().Contains(TEXT("RegisteredTypeIndex")));
		}

		return true;
	}

	// =========================================================================
	// Phase 8 Regression 2 (P0_gpu): GPU Compute Shader compile failures MUST
	// fail Compile(AssetPath, bWaitForGPUShaders=true) with HLSL errors on every call.
	// =========================================================================
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(
		FNiagaraDslPhase8GpuShaderCompileTest,
		"NiagaraDsl.Phase8_GpuComputeShaderCompileVerification",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool FNiagaraDslPhase8GpuShaderCompileTest::RunTest(const FString& Parameters)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Short);
		const FString SysPath = UNiagaraDslToolset::CreateSystem(FString::Printf(TEXT("NS_P8Gpu_%s"), *Suffix), TEXT("/Game/Tests"));
		if (!TestFalse(TEXT("CreateSystem GPU must succeed"), SysPath.IsEmpty()))
		{
			return false;
		}

		const FString ValidGpuDsl = TEXT(R"NDSL(
(system `$system`)

(scratch-pad `GpuHlslMod`
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `get_1` (`MapGet` :in `in_1`
    (pin `Particles.NormalizedAge` :type "Float")))
  (bind `hlsl_1` (`CustomHlsl` :title "TestGpuKernel"
    :code "OutScale = max(0.1f, 1.0f - InAge);"
    (pin `InAge` :dir "in" :type "Float" :value `get_1.Particles.NormalizedAge`)
    (pin `OutScale` :dir "out" :type "Float")))
  (bind `set_1` (`MapSet` :in `in_1`
    (pin `Particles.CustomScale` :type "Float" :value `hlsl_1.OutScale`)))
  (bind `out_1` (`Output` (pin `Out` :type "ParameterMap" :value `set_1`))))

(emitter `GpuParticles`
  (settings :`SimTarget` "GPUComputeSim" :`CalculateBoundsMode` "Fixed")
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 20.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :`Lifetime Mode` "Direct Set" :`Lifetime` 1.5))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `GpuHlslMod` :script "scratch-pad/GpuHlslMod")
    (module `SolveForcesAndVelocity`))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
)NDSL");

		TValueOrError<FGraphDslResult, FGraphDslError> W1 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), SysPath, ValidGpuDsl, TEXT(""));
		if (W1.HasError())
		{
			AddError(FString::Printf(TEXT("Phase8 GPU valid Write failed:\n%s"), *W1.GetError().FormatForModel()));
			return false;
		}

		// 1. Valid GPU compute shader compiles cleanly with bWaitForGPUShaders=true.
		FNiagaraDslCompileResult GoodCompile = UNiagaraDslToolset::Compile(SysPath, /*bWaitForGPUShaders=*/true, /*bForce=*/true);
		if (!TestTrue(FString::Printf(TEXT("Valid GPU compile must succeed (Errors: %s)"), *FString::Join(GoodCompile.Errors, TEXT("; "))), GoodCompile.bSuccess))
		{
			return false;
		}

		// 2. Inject broken GPU HLSL referencing an undeclared symbol via Edit.
		FGraphDslReadResult BeforeBad = UNiagaraDslToolset::Read(SysPath, TEXT(""));
		TArray<FGraphDslTextReplacement> BreakEdits;
		FGraphDslTextReplacement BreakRep;
		BreakRep.OldString = TEXT("OutScale = max(0.1f, 1.0f - InAge);");
		BreakRep.NewString = TEXT("OutScale = UndeclaredGpuSymbol_Phase8 + InAge;");
		BreakEdits.Add(BreakRep);

		FGraphDslWriteResult BadEditRes = UNiagaraDslToolset::Edit(SysPath, BreakEdits, BeforeBad.Revision, TEXT(""));
		TestFalse(TEXT("Broken GPU HLSL Edit should commit (VM translation passes; GPU shader checked on Compile)"), BadEditRes.Revision.IsEmpty());

		// 3. Call Compile(path, bWaitForGPUShaders=true, bForce=true) TWICE — BOTH must fail with the HLSL error!
		for (int32 Attempt = 1; Attempt <= 2; ++Attempt)
		{
			FNiagaraDslCompileResult BadCompile = UNiagaraDslToolset::Compile(SysPath, /*bWaitForGPUShaders=*/true, /*bForce=*/true);
			UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE8 GPU BAD COMPILE #%d: status=%s success=%d errors=%d [%s]"),
				Attempt, *BadCompile.Status, BadCompile.bSuccess ? 1 : 0, BadCompile.Errors.Num(), *FString::Join(BadCompile.Errors, TEXT(" | ")));
			TestFalse(FString::Printf(TEXT("Broken GPU Compile #%d must report bSuccess == false"), Attempt), BadCompile.bSuccess);
			TestEqual(FString::Printf(TEXT("Broken GPU Compile #%d status must be Error"), Attempt), BadCompile.Status, TEXT("Error"));
			TestTrue(FString::Printf(TEXT("Broken GPU Compile #%d must return non-empty Errors"), Attempt), BadCompile.Errors.Num() > 0);
			const FString JoinedErrs = FString::Join(BadCompile.Errors, TEXT("\n"));
			TestTrue(FString::Printf(TEXT("Broken GPU Compile #%d Errors must mention UndeclaredGpuSymbol_Phase8 (got: %s)"), Attempt, *JoinedErrs),
				JoinedErrs.Contains(TEXT("UndeclaredGpuSymbol_Phase8")));
		}

		// 4. Recover back to valid HLSL and verify Compile succeeds again!
		TArray<FGraphDslTextReplacement> FixEdits;
		FGraphDslTextReplacement FixRep;
		FixRep.OldString = TEXT("OutScale = UndeclaredGpuSymbol_Phase8 + InAge;");
		FixRep.NewString = TEXT("OutScale = max(0.1f, 1.0f - InAge);");
		FixEdits.Add(FixRep);

		FGraphDslWriteResult FixEditRes = UNiagaraDslToolset::Edit(SysPath, FixEdits, BadEditRes.Revision, TEXT(""));
		TestFalse(TEXT("Recovery GPU HLSL Edit must succeed"), FixEditRes.Revision.IsEmpty());

		FNiagaraDslCompileResult RecoveredCompile = UNiagaraDslToolset::Compile(SysPath, /*bWaitForGPUShaders=*/true, /*bForce=*/true);
		TestTrue(FString::Printf(TEXT("Recovered GPU compile must succeed (Errors: %s)"), *FString::Join(RecoveredCompile.Errors, TEXT("; "))), RecoveredCompile.bSuccess);
		TestTrue(TEXT("Recovered GPU compile must have 0 errors"), RecoveredCompile.Errors.IsEmpty());

		return true;
	}

	// =========================================================================
	// Phase 8 Regression 3 (P1_script): Standalone GPU-only UNiagaraScript compile,
	// CustomHLSL virtual/absolute include paths, and NDC DI FunctionCall :in exec + variadic pins.
	// =========================================================================
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(
		FNiagaraDslPhase8StandaloneGpuScriptTest,
		"NiagaraDsl.Phase8_StandaloneGpuModuleIncludesAndNdcExecPins",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool FNiagaraDslPhase8StandaloneGpuScriptTest::RunTest(const FString& Parameters)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Short);

		// --- 3A: CustomHLSL Virtual & Absolute Include Paths ---
		const FString IncludeDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("TestPhase8Includes"), Suffix));
		const FString AbsHeaderPath = FPaths::Combine(IncludeDir, TEXT("Phase8Helper.ush"));
		IFileManager::Get().MakeDirectory(*IncludeDir, true);
		TestTrue(TEXT("Must write temporary absolute HLSL include file"),
			FFileHelper::SaveStringToFile(TEXT("float Phase8HelperAdd(float a, float b) { return a + b; }\n"), *AbsHeaderPath));

		const FString EscapedAbsPath = AbsHeaderPath.Replace(TEXT("\\"), TEXT("/"));
		const FString IncScriptPath = UNiagaraDslToolset::CreateScript(FString::Printf(TEXT("NM_P8Inc_%s"), *Suffix), TEXT("/Game/Tests"), TEXT("Module"));
		if (!TestFalse(TEXT("CreateScript Inc must succeed"), IncScriptPath.IsEmpty()))
		{
			return false;
		}

		const FString IncDsl = FString::Printf(TEXT(R"NDSL(
(script `NM_P8Inc_%s` :usage "Module" :supported-usage 128
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `get_1` (`MapGet` :in `in_1`
    (pin `User.Gain` :type "Float" :default 2.0)))
  (bind `hlsl_1` (`CustomHlsl` :title "IncludeHelperKernel" :script-usage "Module"
    :virtual-includes ["/Engine/Private/Random.ush"]
    :absolute-includes ["%s"]
    :code "OutVal = Phase8HelperAdd(InGain, 1.0f);"
    (pin `MapIn` :dir "in" :type "ParameterMap" :value `in_1`)
    (pin `InGain` :dir "in" :type "Float" :value `get_1.User.Gain`)
    (pin `MapOut` :dir "out" :type "ParameterMap")
    (pin `OutVal` :dir "out" :type "Float")))
  (bind `out_1` (`Output` (pin `Out` :type "ParameterMap" :value `hlsl_1.MapOut`))))
)NDSL"), *Suffix, *EscapedAbsPath);

		TValueOrError<FGraphDslResult, FGraphDslError> IncW1 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), IncScriptPath, IncDsl, TEXT(""));
		if (IncW1.HasError())
		{
			AddError(FString::Printf(TEXT("Phase8 Includes Write1 failed:\n%s"), *IncW1.GetError().FormatForModel()));
			return false;
		}

		FGraphDslReadResult IncR1 = UNiagaraDslToolset::Read(IncScriptPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE8 INCLUDES SCRIPT READ:\n%s"), *IncR1.Dsl);
		TestTrue(TEXT("Read must preserve :virtual-includes"), IncR1.Dsl.Contains(TEXT(":virtual-includes [\"/Engine/Private/Random.ush\"]")));
		TestTrue(TEXT("Read must preserve :absolute-includes"), IncR1.Dsl.Contains(TEXT(":absolute-includes")) && IncR1.Dsl.Contains(TEXT("Phase8Helper.ush")));

		TValueOrError<FGraphDslResult, FGraphDslError> IncW2 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), IncScriptPath, IncR1.Dsl, TEXT(""));
		if (IncW2.HasError())
		{
			AddError(FString::Printf(TEXT("Phase8 Includes round-trip Write2 failed:\n%s"), *IncW2.GetError().FormatForModel()));
			return false;
		}
		TestTrue(TEXT("Includes Read->Write must be byte-idempotent"), IncW2.GetValue().bDslMatchesInput);

		// Negative test: missing virtual include file must fail validation and roll back.
		TArray<FGraphDslTextReplacement> BadIncEdits;
		FGraphDslTextReplacement BadIncRep;
		BadIncRep.OldString = TEXT("/Engine/Private/Random.ush");
		BadIncRep.NewString = TEXT("/Engine/Private/NoSuchHeader_Phase8.ush");
		BadIncEdits.Add(BadIncRep);
		TValueOrError<FGraphDslResult, FGraphDslError> BadIncRes =
			FGraphDslService::Get().Edit(FNiagaraDslDomain::Get(), IncScriptPath, { { BadIncRep.OldString, BadIncRep.NewString, false } }, IncR1.Revision, TEXT(""));
		TestTrue(TEXT("Missing virtual include file must fail verification and roll back"), BadIncRes.HasError());

		// --- 3B + 3C: Standalone GPU-only (:supported-usage 128) module with GPU-only HLSL (GLinearThreadId, %, [branch], Grid2D) + NDC Read/Append ---
		const FString GpuModName = FString::Printf(TEXT("NM_P8GpuNdc_%s"), *Suffix);
		const FString GpuModPath = UNiagaraDslToolset::CreateScript(GpuModName, TEXT("/Game/Tests"), TEXT("Module"));
		if (!TestFalse(TEXT("CreateScript GpuNdc must succeed"), GpuModPath.IsEmpty()))
		{
			return false;
		}

		const FString GpuModDsl = FString::Printf(TEXT(R"NDSL(
(script `%s` :usage "Module" :supported-usage 128
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `get_1` (`MapGet` :in `in_1`
    (pin `Emitter.TestGrid` :type "/Script/Niagara.NiagaraDataInterfaceGrid2DCollection")
    (pin `Emitter.ReqRead` :type "/Script/Niagara.NiagaraDataInterfaceDataChannelRead")
    (pin `Emitter.RepWrite` :type "/Script/Niagara.NiagaraDataInterfaceDataChannelWrite")
    (pin `User.Scale` :type "Float" :default 1.0)))
  (bind `hlsl_1` (`CustomHlsl` :title "ThreadSlotIndex" :script-usage "Module"
    :code "SlotIndex = int(GLinearThreadId) %% 64;"
    (pin `SlotIndex` :dir "out" :type "Int32")))
  (bind `fn_1` (`FunctionCall` :di-func "Read"
    (pin `DataChannel interface` :dir "in" :type "/Script/Niagara.NiagaraDataInterfaceDataChannelRead" :value `get_1.Emitter.ReqRead`)
    (pin `Index` :dir "in" :type "Int32" :value `hlsl_1.SlotIndex`)
    (pin `Success` :dir "out" :type "Bool")
    (pin `SampleId` :dir "out" :type "Int32")
    (pin `SampleValue` :dir "out" :type "Float")))
  (bind `hlsl_2` (`CustomHlsl` :title "ProcessGpuRequest" :script-usage "Module"
    :code "Emit = false; OutId = InId; OutValue = 0.0f;
int W = 0, H = 0;
TestGrid.GetNumCells(W, H);
[branch] if (InSuccess && W > 0 && H > 0)
{
    Emit = true;
    OutValue = InValue * Scale + 1.0f;
}"
    (pin `MapIn` :dir "in" :type "ParameterMap" :value `in_1`)
    (pin `TestGrid` :dir "in" :type "/Script/Niagara.NiagaraDataInterfaceGrid2DCollection" :value `get_1.Emitter.TestGrid`)
    (pin `Scale` :dir "in" :type "Float" :value `get_1.User.Scale`)
    (pin `InSuccess` :dir "in" :type "Bool" :value `fn_1.Success`)
    (pin `InId` :dir "in" :type "Int32" :value `fn_1.SampleId`)
    (pin `InValue` :dir "in" :type "Float" :value `fn_1.SampleValue`)
    (pin `MapOut` :dir "out" :type "ParameterMap")
    (pin `Emit` :dir "out" :type "Bool")
    (pin `OutId` :dir "out" :type "Int32")
    (pin `OutValue` :dir "out" :type "Float")))
  (bind `fn_2` (`FunctionCall` :di-func "Append" :in `hlsl_2.MapOut`
    (pin `DataChannel interface` :dir "in" :type "/Script/Niagara.NiagaraDataInterfaceDataChannelWrite" :value `get_1.Emitter.RepWrite`)
    (pin `Emit` :dir "in" :type "Bool" :value `hlsl_2.Emit`)
    (pin `SampleId` :dir "in" :type "Int32" :value `hlsl_2.OutId`)
    (pin `SampleValue` :dir "in" :type "Float" :value `hlsl_2.OutValue`)
    (pin `Success` :dir "out" :type "Bool")))
  (bind `out_1` (`Output` (pin `Out` :type "ParameterMap" :value `fn_2.ParameterMap`))))
)NDSL"), *GpuModName);

		TValueOrError<FGraphDslResult, FGraphDslError> GpuModW1 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), GpuModPath, GpuModDsl, TEXT(""));
		if (GpuModW1.HasError())
		{
			AddError(FString::Printf(TEXT("Phase8 Standalone GPU+NDC Write1 failed:\n%s"), *GpuModW1.GetError().FormatForModel()));
			return false;
		}

		FGraphDslReadResult GpuModR1 = UNiagaraDslToolset::Read(GpuModPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE8 GPU NDC MODULE READ:\n%s"), *GpuModR1.Dsl);
		TestTrue(TEXT("Read must preserve :supported-usage 128"), GpuModR1.Dsl.Contains(TEXT(":supported-usage 128")));
		TestTrue(TEXT("Read must preserve Append :in exec wire"), GpuModR1.Dsl.Contains(TEXT(":di-func \"Append\" :in `hlsl_2.MapOut`")));
		TestTrue(TEXT("Read must emit clean fn_2.ParameterMap exec output"), GpuModR1.Dsl.Contains(TEXT("`fn_2.ParameterMap`")));
		TestTrue(TEXT("Read must preserve variadic Read output SampleValue"), GpuModR1.Dsl.Contains(TEXT("(pin `SampleValue` :dir \"out\" :type \"Float\")")));
		TestTrue(TEXT("Read must preserve variadic Append input SampleValue"), GpuModR1.Dsl.Contains(TEXT("(pin `SampleValue` :dir \"in\" :type \"Float\" :value `hlsl_2.OutValue`)")));

		// Byte-idempotent round-trip.
		TValueOrError<FGraphDslResult, FGraphDslError> GpuModW2 =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), GpuModPath, GpuModR1.Dsl, TEXT(""));
		if (GpuModW2.HasError())
		{
			AddError(FString::Printf(TEXT("Phase8 Standalone GPU+NDC Write2 failed:\n%s"), *GpuModW2.GetError().FormatForModel()));
			return false;
		}
		TestTrue(TEXT("Standalone GPU+NDC Read->Write must be byte-idempotent"), GpuModW2.GetValue().bDslMatchesInput);

		// Targeted Edit on the GPU-only standalone module must commit cleanly without false Vector VM rollback.
		TValueOrError<FGraphDslResult, FGraphDslError> GpuModEdit =
			FGraphDslService::Get().Edit(FNiagaraDslDomain::Get(), GpuModPath,
				{ { TEXT("OutValue = InValue * Scale + 1.0f;"), TEXT("OutValue = InValue * Scale + 2.0f;"), false } },
				GpuModR1.Revision, TEXT(""));
		if (GpuModEdit.HasError())
		{
			AddError(FString::Printf(TEXT("Phase8 Standalone GPU+NDC Edit failed:\n%s"), *GpuModEdit.GetError().FormatForModel()));
			return false;
		}
		TestTrue(TEXT("Edited GPU+NDC module must contain updated constant 2.0f"),
			UNiagaraDslToolset::Read(GpuModPath, TEXT("")).Dsl.Contains(TEXT("2.0f")));

		// Standalone Compile must succeed with advisory GPU-only warning (no false Vector VM error).
		FNiagaraDslCompileResult StandaloneComp = UNiagaraDslToolset::Compile(GpuModPath, /*bWaitForGPUShaders=*/false, /*bForce=*/true);
		TestTrue(FString::Printf(TEXT("Standalone GPU-only Compile must succeed (Errors: %s)"), *FString::Join(StandaloneComp.Errors, TEXT("; "))), StandaloneComp.bSuccess);

		// Negative test: disconnecting Append's :in exec pin MUST fail Niagara translator verification and roll back!
		FGraphDslReadResult BeforeBrokenExec = UNiagaraDslToolset::Read(GpuModPath, TEXT(""));
		TValueOrError<FGraphDslResult, FGraphDslError> BrokenExecEdit =
			FGraphDslService::Get().Edit(FNiagaraDslDomain::Get(), GpuModPath,
				{ { TEXT(":di-func \"Append\" :in `hlsl_2.MapOut`"), TEXT(":di-func \"Append\""), false } },
				BeforeBrokenExec.Revision, TEXT(""));
		TestTrue(TEXT("Disconnecting Append :in exec wire must fail translator verification and roll back"), BrokenExecEdit.HasError());
		TestEqual(TEXT("After rollback, standalone GPU+NDC module must be unchanged"),
			UNiagaraDslToolset::Read(GpuModPath, TEXT("")).Dsl, BeforeBrokenExec.Dsl);

		// End-to-end verification: mount the standalone GPU-only module into a real GPU system's sim-stage and compile GPU shaders!
		// (UE 5.3 did not yet implement GPU shader codegen for NiagaraDataInterfaceDataChannelWrite::Append; on UE 5.3,
		// mount the standalone GPU include module NM_P8Inc instead so GPU sim-stage + external HLSL includes are verified on all versions.)
		const FString HostSysPath = UNiagaraDslToolset::CreateSystem(FString::Printf(TEXT("NS_P8GpuHost_%s"), *Suffix), TEXT("/Game/Tests"));
		if (!HostSysPath.IsEmpty())
		{
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
			const FString MountedModName = GpuModName;
			const FString MountedModPath = GpuModPath;
#else
			const FString MountedModName = FString::Printf(TEXT("NM_P8Inc_%s"), *Suffix);
			const FString MountedModPath = IncScriptPath;
#endif
			const FString HostSysDsl = FString::Printf(TEXT(R"NDSL(
(system `$system`
  (user-vars
    (var `User.Scale` :type "Float" :default 1.5)
    (var `User.Gain` :type "Float" :default 2.0)))

(emitter `GpuRunner`
  (settings :`SimTarget` "GPUComputeSim" :`CalculateBoundsMode` "Fixed")
  (stage `EmitterSpawn`
    (set-params
      (set `Emitter.TestGrid` :type "/Script/Niagara.NiagaraDataInterfaceGrid2DCollection")
      (set `Emitter.ReqRead` :type "/Script/Niagara.NiagaraDataInterfaceDataChannelRead")
      (set `Emitter.RepWrite` :type "/Script/Niagara.NiagaraDataInterfaceDataChannelWrite")))
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 1.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :`Lifetime Mode` "Direct Set" :`Lifetime` 1.0))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `SolveForcesAndVelocity`))
  (sim-stage `RunQuery`
    :`IterationSource` "DirectSet"
    :`ElementCountX` 64
    (module `%s` :script "%s"))
  (renderer `NiagaraSpriteRendererProperties_0`
    :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
)NDSL"), *MountedModName, *MountedModPath);

			TValueOrError<FGraphDslResult, FGraphDslError> HostW =
				FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), HostSysPath, HostSysDsl, TEXT(""));
			if (HostW.HasError())
			{
				AddError(FString::Printf(TEXT("Phase8 Host GPU System Write failed:\n%s"), *HostW.GetError().FormatForModel()));
				return false;
			}
			FNiagaraDslCompileResult HostComp = UNiagaraDslToolset::Compile(HostSysPath, /*bWaitForGPUShaders=*/true, /*bForce=*/true);
			TestTrue(FString::Printf(TEXT("Host GPU system mounting standalone GPU module must compile GPU shaders (Errors: %s)"),
				*FString::Join(HostComp.Errors, TEXT("; "))), HostComp.bSuccess);
		}

		// Clean up temporary include directory.
		IFileManager::Get().DeleteDirectory(*IncludeDir, false, true);
		return true;
	}

	// =========================================================================
	// Phase 8 Regression 4 (P1_private): Emitter-private ScratchPads & ParentScratchPads
	// must be collected, collision-freely remapped to scratch-pad/<Name>, rebuilt into a
	// new package, and saved cleanly without "Illegal reference to private object".
	// =========================================================================
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(
		FNiagaraDslPhase8EmitterPrivateScratchPadTest,
		"NiagaraDsl.Phase8_EmitterPrivateScratchPadRemapAndSave",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool FNiagaraDslPhase8EmitterPrivateScratchPadTest::RunTest(const FString& Parameters)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Short);
		const FString SrcName = FString::Printf(TEXT("NS_P8PrivSrc_%s"), *Suffix);
		const FString DstName = FString::Printf(TEXT("NS_P8PrivDst_%s"), *Suffix);
		const FString RejName = FString::Printf(TEXT("NS_P8PrivRej_%s"), *Suffix);
		const FString SrcPath = UNiagaraDslToolset::CreateSystem(SrcName, TEXT("/Game/Tests"));
		const FString DstPath = UNiagaraDslToolset::CreateSystem(DstName, TEXT("/Game/Tests"));
		const FString RejPath = UNiagaraDslToolset::CreateSystem(RejName, TEXT("/Game/Tests"));
		if (!TestFalse(TEXT("CreateSystem Src must succeed"), SrcPath.IsEmpty())
			|| !TestFalse(TEXT("CreateSystem Dst must succeed"), DstPath.IsEmpty())
			|| !TestFalse(TEXT("CreateSystem Rej must succeed"), RejPath.IsEmpty()))
		{
			return false;
		}

		// 1. Seed Src with two emitters and two distinct scratch pads (we will move them into EmitterA->ScratchPads
		//    and EmitterB->ParentScratchPads with the SAME script name to test both ParentScratchPads & collision remapping!).
		const FString SeedDsl = TEXT(R"NDSL(
(system `$system`)

(scratch-pad `TempRuleA`
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `set_1` (`MapSet` :in `in_1` (pin `Particles.CustomTag` :type "Float" :value 1.0)))
  (bind `out_1` (`Output` (pin `Out` :type "ParameterMap" :value `set_1`))))

(scratch-pad `TempRuleB`
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `set_1` (`MapSet` :in `in_1` (pin `Particles.CustomTag` :type "Float" :value 2.0)))
  (bind `out_1` (`Output` (pin `Out` :type "ParameterMap" :value `set_1`))))

(emitter `EmitterA`
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 10.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :`Lifetime Mode` "Direct Set" :`Lifetime` 1.0))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `TempRuleA` :script "scratch-pad/TempRuleA")
    (module `SolveForcesAndVelocity`)))

(emitter `EmitterB`
  (stage `EmitterUpdate`
    (module `EmitterState` :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 10.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :`Lifetime Mode` "Direct Set" :`Lifetime` 1.0))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `TempRuleB` :script "scratch-pad/TempRuleB")
    (module `SolveForcesAndVelocity`)))
)NDSL");

		TValueOrError<FGraphDslResult, FGraphDslError> SeedW =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), SrcPath, SeedDsl, TEXT(""));
		if (SeedW.HasError())
		{
			AddError(FString::Printf(TEXT("Phase8 PrivateSrc seed Write failed:\n%s"), *SeedW.GetError().FormatForModel()));
			return false;
		}

		// 2. Relocate TempRuleA into EmitterA->ScratchPads (renamed "KillBelowPlane") and TempRuleB into
		//    EmitterB->ParentScratchPads (ALSO named "KillBelowPlane"!), removing both from System.ScratchPadScripts.
		UNiagaraSystem* SrcSystem = LoadObject<UNiagaraSystem>(nullptr, *SrcPath);
		if (!TestNotNull(TEXT("SrcSystem must load"), SrcSystem))
		{
			return false;
		}

		FString PrivateParentScriptPath;
#if WITH_EDITORONLY_DATA
		UNiagaraScript* SrcRuleA = nullptr;
		UNiagaraScript* SrcRuleB = nullptr;
		for (UNiagaraScript* SP : SrcSystem->ScratchPadScripts)
		{
			if (SP && SP->GetName() == TEXT("TempRuleA")) SrcRuleA = SP;
			if (SP && SP->GetName() == TEXT("TempRuleB")) SrcRuleB = SP;
		}
		if (!TestNotNull(TEXT("SrcRuleA must exist"), SrcRuleA) || !TestNotNull(TEXT("SrcRuleB must exist"), SrcRuleB))
		{
			return false;
		}

		UNiagaraScript* PrivA = nullptr;
		UNiagaraScript* PrivB = nullptr;
		for (FNiagaraEmitterHandle& Handle : SrcSystem->GetEmitterHandles())
		{
			FVersionedNiagaraEmitterData* Data = Handle.GetEmitterData();
			UNiagaraEmitter* EmitterObj = Handle.GetInstance().Emitter;
			if (!Data || !EmitterObj) continue;

			if (Handle.GetName() == FName(TEXT("EmitterA")))
			{
				if (!Data->ScratchPads) Data->ScratchPads = NewObject<UNiagaraScratchPadContainer>(EmitterObj);
				PrivA = Cast<UNiagaraScript>(StaticDuplicateObject(SrcRuleA, Data->ScratchPads, FName(TEXT("KillBelowPlane"))));
				PrivA->ClearFlags(RF_Public);
				Data->ScratchPads->Scripts.Add(PrivA);
				if (UNiagaraScriptSource* GraphSrc = Cast<UNiagaraScriptSource>(Data->GraphSource))
				{
					for (UEdGraphNode* Node : GraphSrc->NodeGraph->Nodes)
					{
						if (UNiagaraNodeFunctionCall* Call = Cast<UNiagaraNodeFunctionCall>(Node); Call && Call->FunctionScript == SrcRuleA)
						{
							Call->FunctionScript = PrivA;
						}
					}
				}
			}
			else if (Handle.GetName() == FName(TEXT("EmitterB")))
			{
				if (!Data->ParentScratchPads) Data->ParentScratchPads = NewObject<UNiagaraScratchPadContainer>(EmitterObj);
				PrivB = Cast<UNiagaraScript>(StaticDuplicateObject(SrcRuleB, Data->ParentScratchPads, FName(TEXT("KillBelowPlane"))));
				PrivB->ClearFlags(RF_Public);
				Data->ParentScratchPads->Scripts.Add(PrivB);
				PrivateParentScriptPath = PrivB->GetPathName();
				if (UNiagaraScriptSource* GraphSrc = Cast<UNiagaraScriptSource>(Data->GraphSource))
				{
					for (UEdGraphNode* Node : GraphSrc->NodeGraph->Nodes)
					{
						if (UNiagaraNodeFunctionCall* Call = Cast<UNiagaraNodeFunctionCall>(Node); Call && Call->FunctionScript == SrcRuleB)
						{
							Call->FunctionScript = PrivB;
						}
					}
				}
			}
		}
		SrcSystem->ScratchPadScripts.Reset();
		if (!TestNotNull(TEXT("PrivA must be created"), PrivA) || !TestNotNull(TEXT("PrivB must be created"), PrivB))
		{
			return false;
		}
#endif

		// 3. Read SrcSystem — MUST emit both private scratch pads and ZERO external paths to NS_P8PrivSrc!
		FGraphDslReadResult SrcRead = UNiagaraDslToolset::Read(SrcPath, TEXT(""));
		UE_LOG(LogNiagaraDsl, Display, TEXT("PHASE8 PRIVATE SCRATCHPAD READ:\n%s"), *SrcRead.Dsl);
		TestFalse(TEXT("Exported DSL must NEVER leak source system private object path"), SrcRead.Dsl.Contains(SrcName));
		TestTrue(TEXT("Exported DSL must define first KillBelowPlane scratch-pad"), SrcRead.Dsl.Contains(TEXT("(scratch-pad `KillBelowPlane`")));
		TestTrue(TEXT("Exported DSL must define collision-remapped EmitterB_KillBelowPlane scratch-pad"), SrcRead.Dsl.Contains(TEXT("(scratch-pad `EmitterB_KillBelowPlane`")));
		TestTrue(TEXT("Exported DSL must mount scratch-pad/KillBelowPlane"), SrcRead.Dsl.Contains(TEXT(":script \"scratch-pad/KillBelowPlane\"")));
		TestTrue(TEXT("Exported DSL must mount scratch-pad/EmitterB_KillBelowPlane"), SrcRead.Dsl.Contains(TEXT(":script \"scratch-pad/EmitterB_KillBelowPlane\"")));

		// 4. Rebuild into brand-new DstSystem in a separate package, verify byte-identical Read, compile, AND SavePackage!
		TValueOrError<FGraphDslResult, FGraphDslError> DstW =
			FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), DstPath, SrcRead.Dsl, TEXT(""));
		if (DstW.HasError())
		{
			AddError(FString::Printf(TEXT("Phase8 Rebuild into DstSystem failed:\n%s"), *DstW.GetError().FormatForModel()));
			return false;
		}

		FGraphDslReadResult DstRead = UNiagaraDslToolset::Read(DstPath, TEXT(""));
		TestEqual(TEXT("Rebuilt DstSystem DSL must match SrcSystem byte-for-byte"), DstRead.Dsl, SrcRead.Dsl);

		FNiagaraDslCompileResult DstComp = UNiagaraDslToolset::Compile(DstPath, /*bWaitForGPUShaders=*/false, /*bForce=*/true);
		TestTrue(FString::Printf(TEXT("Rebuilt DstSystem must compile cleanly (Errors: %s)"), *FString::Join(DstComp.Errors, TEXT("; "))), DstComp.bSuccess);

		UNiagaraSystem* DstSystem = LoadObject<UNiagaraSystem>(nullptr, *DstPath);
		if (!TestNotNull(TEXT("DstSystem must load for SavePackage test"), DstSystem))
		{
			return false;
		}
		UPackage* DstPkg = DstSystem->GetOutermost();
		const FString SaveDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("TestPhase8Save"), Suffix));
		IFileManager::Get().MakeDirectory(*SaveDir, true);
		const FString SaveFilePath = FPaths::Combine(SaveDir, DstName + TEXT(".uasset"));
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		const FSavePackageResultStruct SaveRes = UPackage::Save(DstPkg, DstSystem, *SaveFilePath, SaveArgs);
		TestTrue(FString::Printf(TEXT("SavePackage on rebuilt DstSystem MUST succeed without Illegal reference to private object (Result=%d)"),
			static_cast<int32>(SaveRes.Result)), SaveRes.Result == ESavePackageResult::Success);
		IFileManager::Get().DeleteDirectory(*SaveDir, false, true);

		// 5. Negative test: attempting to Write a raw cross-package private subobject :script path MUST be rejected cleanly!
		if (!PrivateParentScriptPath.IsEmpty())
		{
			const FString IllegalRefDsl = FString::Printf(TEXT(R"NDSL(
(system `$system`)
(emitter `BadRefEmitter`
  (stage `ParticleUpdate`
    (module `BadRefMod` :script "%s")))
)NDSL"), *PrivateParentScriptPath);
			TValueOrError<FGraphDslResult, FGraphDslError> RejW =
				FGraphDslService::Get().Write(FNiagaraDslDomain::Get(), RejPath, IllegalRefDsl, TEXT(""));
			TestTrue(TEXT("Writing a cross-package private subobject :script path must be rejected"), RejW.HasError());
			if (RejW.HasError())
			{
				TestTrue(TEXT("Rejection error must explain private script restriction"),
					RejW.GetError().FormatForModel().Contains(TEXT("private")));
			}
		}

		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(
		FNiagaraDslPhase9SetParamsDriftAndCanonicalOrderTest,
		"NiagaraDsl.Phase9_SetParamsNoScratchPadDriftAndCanonicalNodeOrder",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool FNiagaraDslPhase9SetParamsDriftAndCanonicalOrderTest::RunTest(const FString& Parameters)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Short);
		const FString Folder = TEXT("/Game/Tests");

		// 1. Multi-generation fresh-System rebuild with multiple (set-params ...) + real (scratch-pad ...) + GPU sim-stages.
		// Synthetic UNiagaraNodeAssignment `SetVariables_<GUID>` scripts must NEVER leak into (scratch-pad ...) or accumulate across rebuilds.
		const FString Gen0Name = FString::Printf(TEXT("NS_P9_Gen0_%s"), *Suffix);
		const FString Gen0Path = UNiagaraDslToolset::CreateSystem(Gen0Name, Folder);
		if (!TestFalse(TEXT("CreateSystem Gen0 must succeed"), Gen0Path.IsEmpty()))
		{
			return false;
		}

		const FString SeedDsl = TEXT(R"NDSL(
(system `$system`
  (stage `SystemUpdate`
    (module `SystemState` :script "/Niagara/Modules/System/SystemState.SystemState")))

(scratch-pad `UserKernel` :supported-usage 128
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `get_1` (`MapGet` :in `in_1` (pin `Emitter.GridVal` :type "Float")))
  (bind `hlsl_1` (`CustomHlsl` :title "UserStep" :script-usage "Module" :code "OutVal = InVal + 1.0;"
    (pin `MapIn` :dir "in" :type "ParameterMap" :value `in_1`)
    (pin `InVal` :dir "in" :type "Float" :value `get_1.Emitter.GridVal`)
    (pin `MapOut` :dir "out" :type "ParameterMap")
    (pin `OutVal` :dir "out" :type "Float")))
  (bind `set_1` (`MapSet` :in `hlsl_1.MapOut`
    (pin `Particles.Accum` :type "Float" :value `hlsl_1.OutVal`)))
  (bind `out_1` (`Output` (pin `Out` :type "ParameterMap" :value `set_1`))))

(emitter `SimEmitter`
  (settings :`SimTarget` "GPUComputeSim" :`CalculateBoundsMode` "Fixed")
  (stage `EmitterSpawn`
    (set-params
      (set `Emitter.GridVal` :type "Float" :value 2.5)))
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` 10.0))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :`Lifetime` 1.0))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (set-params
      (set `Particles.LocalScratch` :type "Float" :value 3.0)))
  (sim-stage `StageAssign` :`IterationSource` "Particles" :`NumIterations` 1
    (set-params
      (set `Transient.StageTemp` :type "Float" :value 4.0)))
  (sim-stage `StageKernel` :`IterationSource` "Particles" :`NumIterations` 1
    (module `UserKernel` :script "scratch-pad/UserKernel"))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial"))
)NDSL");

		FGraphDslWriteResult W0 = UNiagaraDslToolset::Write(Gen0Path, SeedDsl, TEXT(""));
		TestFalse(TEXT("Write Gen0 must succeed"), W0.Revision.IsEmpty());

		FGraphDslReadResult R0 = UNiagaraDslToolset::Read(Gen0Path, TEXT(""));
		TestTrue(TEXT("Gen0 DSL must contain real user scratch-pad UserKernel"), R0.Dsl.Contains(TEXT("(scratch-pad `UserKernel`")));
		TestFalse(TEXT("Gen0 DSL must NOT leak synthetic SetVariables_ scratch-pads"), R0.Dsl.Contains(TEXT("SetVariables_")));

		auto CountSubstrings = [](const FString& Haystack, const FString& Needle) -> int32
		{
			int32 Count = 0;
			int32 Pos = 0;
			while ((Pos = Haystack.Find(Needle, ESearchCase::CaseSensitive, ESearchDir::FromStart, Pos)) != INDEX_NONE)
			{
				++Count;
				Pos += Needle.Len();
			}
			return Count;
		};
		TestEqual(TEXT("Gen0 must emit exactly 1 (scratch-pad ...)"), CountSubstrings(R0.Dsl, TEXT("(scratch-pad ")), 1);
		TestEqual(TEXT("Gen0 must preserve all 3 (set-params ...)"), CountSubstrings(R0.Dsl, TEXT("(set-params")), 3);

		FString PrevDsl = R0.Dsl;
		FString LastPath = Gen0Path;
		for (int32 Gen = 1; Gen <= 3; ++Gen)
		{
			const FString GenName = FString::Printf(TEXT("NS_P9_Gen%d_%s"), Gen, *Suffix);
			const FString GenPath = UNiagaraDslToolset::CreateSystem(GenName, Folder);
			if (!TestFalse(FString::Printf(TEXT("CreateSystem Gen%d must succeed"), Gen), GenPath.IsEmpty()))
			{
				return false;
			}

			FGraphDslWriteResult WGen = UNiagaraDslToolset::Write(GenPath, PrevDsl, TEXT(""));
			TestFalse(FString::Printf(TEXT("Write Gen%d must succeed"), Gen), WGen.Revision.IsEmpty());
			for (const FString& Warn : WGen.Warnings)
			{
				TestFalse(FString::Printf(TEXT("Gen%d Write must not warn about synthetic SetVariables_ scratch-pad: %s"), Gen, *Warn),
					Warn.Contains(TEXT("SetVariables_")));
			}

			FGraphDslReadResult RGen = UNiagaraDslToolset::Read(GenPath, TEXT(""));
			TestFalse(FString::Printf(TEXT("Gen%d Read must NOT contain SetVariables_"), Gen), RGen.Dsl.Contains(TEXT("SetVariables_")));
			TestEqual(FString::Printf(TEXT("Gen%d must stay at exactly 1 (scratch-pad ...)"), Gen), CountSubstrings(RGen.Dsl, TEXT("(scratch-pad ")), 1);
			TestEqual(FString::Printf(TEXT("Gen%d Read must match Gen0 byte-for-byte with zero drift"), Gen), RGen.Dsl, R0.Dsl);

			if (UNiagaraSystem* GenSys = LoadObject<UNiagaraSystem>(nullptr, *GenPath))
			{
#if WITH_EDITORONLY_DATA
				TestEqual(FString::Printf(TEXT("Gen%d System.ScratchPadScripts count must stay 1"), Gen), GenSys->ScratchPadScripts.Num(), 1);
#endif
			}
			PrevDsl = RGen.Dsl;
			LastPath = GenPath;
		}

		FNiagaraDslCompileResult CompLast = UNiagaraDslToolset::Compile(LastPath, /*bWaitForGPUShaders=*/false, /*bForce=*/true);
		TestTrue(FString::Printf(TEXT("Gen3 rebuilt system must compile cleanly (Errors: %s)"), *FString::Join(CompLast.Errors, TEXT("; "))), CompLast.bSuccess);

		// 2. Canvas-layout-independent canonical 2D node ordering:
		// A standalone script containing an Input, MapGet, and a zero-input CustomHlsl must emit identical
		// node order before and after rebuilding from a blank script, even when canvas X/Y positions are scrambled.
		const FString SrcModName = FString::Printf(TEXT("NM_P9_OrderSrc_%s"), *Suffix);
		const FString DstModName = FString::Printf(TEXT("NM_P9_OrderDst_%s"), *Suffix);
		const FString SrcModPath = UNiagaraDslToolset::CreateScript(SrcModName, Folder, TEXT("Module"));
		const FString DstModPath = UNiagaraDslToolset::CreateScript(DstModName, Folder, TEXT("Module"));
		if (!TestFalse(TEXT("CreateScript OrderSrc must succeed"), SrcModPath.IsEmpty())
			|| !TestFalse(TEXT("CreateScript OrderDst must succeed"), DstModPath.IsEmpty()))
		{
			return false;
		}

		const FString ModDsl = FString::Printf(TEXT(R"NDSL(
(script `%s` :usage "Module"
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `get_1` (`MapGet` :in `in_1` (pin `Module.Scale` :type "Float")))
  (bind `hlsl_1` (`CustomHlsl` :title "ZeroInputIndex" :script-usage "Module" :code "OutIdx = 7;"
    (pin `OutIdx` :dir "out" :type "Int32")))
  (bind `hlsl_2` (`CustomHlsl` :title "CombineStep" :script-usage "Module" :code "OutVal = Scale * float(Idx);"
    (pin `MapIn` :dir "in" :type "ParameterMap" :value `in_1`)
    (pin `Scale` :dir "in" :type "Float" :value `get_1.Module.Scale`)
    (pin `Idx` :dir "in" :type "Int32" :value `hlsl_1.OutIdx`)
    (pin `MapOut` :dir "out" :type "ParameterMap")
    (pin `OutVal` :dir "out" :type "Float")))
  (bind `set_1` (`MapSet` :in `hlsl_2.MapOut`
    (pin `Particles.OrderOut` :type "Float" :value `hlsl_2.OutVal`)))
  (bind `out_1` (`Output` (pin `Out` :type "ParameterMap" :value `set_1`))))
)NDSL"), *SrcModName);

		FGraphDslWriteResult WModSrc = UNiagaraDslToolset::Write(SrcModPath, ModDsl, TEXT(""));
		TestFalse(TEXT("Write OrderSrc must succeed"), WModSrc.Revision.IsEmpty());

		// Deliberately scramble canvas coordinates so zero-input CustomHlsl sits far left of InputMap.
		if (UNiagaraScript* SrcScript = LoadObject<UNiagaraScript>(nullptr, *SrcModPath))
		{
			if (UNiagaraScriptSource* SrcSource = Cast<UNiagaraScriptSource>(SrcScript->GetLatestSource()))
			{
				if (UNiagaraGraph* Graph = SrcSource->NodeGraph)
				{
					const int32 NumNodes = Graph->Nodes.Num();
					for (int32 i = 0; i < NumNodes; ++i)
					{
						if (UEdGraphNode* Node = Graph->Nodes[i])
						{
							Node->NodePosX = (NumNodes - i) * 500;
							Node->NodePosY = (NumNodes - i) * 300;
						}
					}
				}
			}
		}

		FGraphDslReadResult ModR1 = UNiagaraDslToolset::Read(SrcModPath, TEXT(""));
		const int32 PosIn = ModR1.Dsl.Find(TEXT("(bind `in_1`"));
		const int32 PosGet = ModR1.Dsl.Find(TEXT("(bind `get_1`"));
		const int32 PosHlsl = ModR1.Dsl.Find(TEXT("(bind `hlsl_1`"));
		TestTrue(TEXT("Canonical order must place Input before MapGet"), PosIn != INDEX_NONE && PosGet != INDEX_NONE && PosIn < PosGet);
		TestTrue(TEXT("Canonical order must place MapGet before zero-input CustomHlsl"), PosHlsl != INDEX_NONE && PosGet < PosHlsl);

		const FString RebuiltModDsl = ModR1.Dsl.Replace(*SrcModName, *DstModName);
		FGraphDslWriteResult WModDst = UNiagaraDslToolset::Write(DstModPath, RebuiltModDsl, TEXT(""));
		TestFalse(TEXT("Write OrderDst from scrambled source must succeed"), WModDst.Revision.IsEmpty());

		FGraphDslReadResult ModR2 = UNiagaraDslToolset::Read(DstModPath, TEXT(""));
		TestEqual(TEXT("Rebuilt standalone script must match scrambled source byte-for-byte"), ModR2.Dsl, RebuiltModDsl);

		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(
		FNiagaraDslPhase10SubScopesOutlineAndSaveTest,
		"NiagaraDsl.Phase10_SubScopesOutlineAndSilentBatchSave",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool FNiagaraDslPhase10SubScopesOutlineAndSaveTest::RunTest(const FString& Parameters)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Short);
		const FString Folder = TEXT("/Game/Tests");
		const FString SysName = FString::Printf(TEXT("NS_P10_Large_%s"), *Suffix);
		const FString ScriptName = FString::Printf(TEXT("NM_P10_Mod_%s"), *Suffix);

		const FString SysPath = UNiagaraDslToolset::CreateSystem(SysName, Folder);
		const FString ScriptPath = UNiagaraDslToolset::CreateScript(ScriptName, Folder, TEXT("Module"));
		if (!TestFalse(TEXT("CreateSystem must succeed"), SysPath.IsEmpty())
			|| !TestFalse(TEXT("CreateScript must succeed"), ScriptPath.IsEmpty()))
		{
			return false;
		}

		// Build a long valid inline HLSL expression (>600 chars) to test outline truncation & sub-scope isolation.
		FString LongHlslExpr = TEXT("clamp(1.0");
		for (int32 k = 1; k <= 24; ++k)
		{
			LongHlslExpr += FString::Printf(TEXT(" + 0.001 * sin(Particles.NormalizedAge * %d.0 + User.Scale)"), k);
		}
		LongHlslExpr += TEXT(", 0.25, 4.0)");
		TestTrue(TEXT("LongHlslExpr must exceed 600 chars"), LongHlslExpr.Len() > 600);

		const FString LargeDsl = FString::Printf(TEXT(R"NDSL(
(system `$system`
  (settings :`WarmupTime` 0.5)
  (user-vars
    (var `User.Scale` :type "Float" :default 1.0)
    (var `User.Rate` :type "Float" :default 20.0))
  (stage `SystemUpdate`
    (module `SystemState` :script "/Niagara/Modules/System/SystemState.SystemState")))

(emitter `Fluid`
  (settings :`SimTarget` "GPUComputeSim" :`CalculateBoundsMode` "Fixed")
  (stage `EmitterUpdate`
    (module `EmitterState` :script "/Niagara/Modules/Emitter/EmitterState.EmitterState" :`Life Cycle Mode` "Self")
    (module `SpawnRate` :`SpawnRate` (link `User.Rate`)))
  (stage `ParticleSpawn`
    (module `InitializeParticle` :`Lifetime` (hlsl "%s")))
  (stage `ParticleUpdate`
    (module `ParticleState`)
    (module `Drag` :`Drag` 0.5)
    (module `SolveForcesAndVelocity`))
  (sim-stage `10_ParticleStep` :`IterationSource` "Particles" :`NumIterations` 4
    (set-params
      (set `Transient.StepA` :type "Float" :value 1.0)))
  (sim-stage `20_PostStep` :`IterationSource` "Particles" :`NumIterations` 2
    (set-params
      (set `Transient.StepB` :type "Float" :value 2.0)))
  (renderer `NiagaraSpriteRendererProperties_0` :class "NiagaraSpriteRendererProperties"
    :`Material` "/Niagara/DefaultAssets/DefaultSpriteMaterial.DefaultSpriteMaterial")
  (renderer `NiagaraLightRendererProperties_1` :class "NiagaraLightRendererProperties"))
)NDSL"), *LongHlslExpr);

		FGraphDslWriteResult InitW = UNiagaraDslToolset::Write(SysPath, LargeDsl, TEXT(""), /*bSave=*/false);
		if (!TestFalse(TEXT("Initial Write must succeed"), InitW.Revision.IsEmpty()))
		{
			return false;
		}

		// 1. ReadOutline: truncates long HLSL while returning the REAL canonical Revision usable directly by Edit().
		FGraphDslReadResult FullEmitterRead = UNiagaraDslToolset::Read(SysPath, TEXT("emitter/Fluid"));
		FGraphDslReadResult OutlineEmitter = UNiagaraDslToolset::ReadOutline(SysPath, TEXT("emitter/Fluid"), /*MaxStringChars=*/80);
		TestEqual(TEXT("ReadOutline Revision must match exact full Read Revision"), OutlineEmitter.Revision, FullEmitterRead.Revision);
		TestTrue(TEXT("ReadOutline must contain [OUTLINE] header"), OutlineEmitter.Dsl.Contains(TEXT("[OUTLINE]")));
		TestTrue(TEXT("ReadOutline must truncate long HLSL string"), OutlineEmitter.Dsl.Contains(TEXT("chars total")));
		TestTrue(TEXT("ReadOutline must be significantly smaller than full Read"), OutlineEmitter.Dsl.Len() < FullEmitterRead.Dsl.Len());

		FGraphDslReadResult SkeletonRead = UNiagaraDslToolset::ReadOutline(SysPath, TEXT(""), /*MaxStringChars=*/0);
		TestTrue(TEXT("Skeleton mode (MaxStringChars=0) must omit HLSL body"), SkeletonRead.Dsl.Contains(TEXT("chars omitted")));

		// Re-establish emitter/Fluid outline session and call Edit() DIRECTLY using Outline's Revision without full Read!
		OutlineEmitter = UNiagaraDslToolset::ReadOutline(SysPath, TEXT("emitter/Fluid"), /*MaxStringChars=*/80);
		FGraphDslTextReplacement DirectOutlineEdit;
		DirectOutlineEdit.OldString = TEXT(":`Drag` 0.5");
		DirectOutlineEdit.NewString = TEXT(":`Drag` 1.25");
		FGraphDslWriteResult DirectEditRes = UNiagaraDslToolset::Edit(SysPath, { DirectOutlineEdit }, OutlineEmitter.Revision, TEXT("emitter/Fluid"), /*bSave=*/false);
		TestFalse(TEXT("Edit using ReadOutline Revision must succeed directly"), DirectEditRes.Revision.IsEmpty());

		FGraphDslReadResult VerifyLongIntact = UNiagaraDslToolset::Read(SysPath, TEXT("emitter/Fluid"));
		TestTrue(TEXT("Direct outline Edit must update Drag to 1.25"), VerifyLongIntact.Dsl.Contains(TEXT(":`Drag` 1.25")));
		TestTrue(TEXT("Direct outline Edit must preserve full untruncated 600+ char HLSL"), VerifyLongIntact.Dsl.Contains(LongHlslExpr));

		// 2. Fine-grained sub-scopes: Read + Edit without loading or touching sibling stages / long HLSL.
		// 2A. Smart fallback: emitter/Fluid/stage/10_ParticleStep resolves GPU Simulation Stage 10_ParticleStep!
		FGraphDslReadResult SimViaStage = UNiagaraDslToolset::Read(SysPath, TEXT("emitter/Fluid/stage/10_ParticleStep"));
		TestFalse(TEXT("Sub-scope emitter/Fluid/stage/10_ParticleStep must return valid Revision"), SimViaStage.Revision.IsEmpty());
		TestTrue(TEXT("Sub-scope must include sim-stage 10_ParticleStep"), SimViaStage.Dsl.Contains(TEXT("(sim-stage `10_ParticleStep`")));
		TestFalse(TEXT("Sub-scope must NOT include sibling 20_PostStep"), SimViaStage.Dsl.Contains(TEXT("20_PostStep")));
		TestFalse(TEXT("Sub-scope must NOT include long HLSL from ParticleSpawn"), SimViaStage.Dsl.Contains(TEXT("sin(Particles.NormalizedAge")));

		FGraphDslTextReplacement EditSim10;
		EditSim10.OldString = TEXT(":`NumIterations` 4");
		EditSim10.NewString = TEXT(":`NumIterations` 3");
		FGraphDslWriteResult WSim10 = UNiagaraDslToolset::Edit(SysPath, { EditSim10 }, SimViaStage.Revision, TEXT("emitter/Fluid/stage/10_ParticleStep"), /*bSave=*/false);
		TestFalse(TEXT("Edit on emitter/Fluid/stage/10_ParticleStep must succeed"), WSim10.Revision.IsEmpty());

		// 2B. Explicit sim-stage scope: emitter/Fluid/sim-stage/20_PostStep
		FGraphDslReadResult Sim20Read = UNiagaraDslToolset::Read(SysPath, TEXT("emitter/Fluid/sim-stage/20_PostStep"));
		TestTrue(TEXT("Explicit sim-stage scope must include 20_PostStep"), Sim20Read.Dsl.Contains(TEXT("(sim-stage `20_PostStep`")));
		FGraphDslTextReplacement EditSim20;
		EditSim20.OldString = TEXT(":`NumIterations` 2");
		EditSim20.NewString = TEXT(":`NumIterations` 5");
		FGraphDslWriteResult WSim20 = UNiagaraDslToolset::Edit(SysPath, { EditSim20 }, Sim20Read.Revision, TEXT("emitter/Fluid/sim-stage/20_PostStep"), /*bSave=*/false);
		TestFalse(TEXT("Edit on emitter/Fluid/sim-stage/20_PostStep must succeed"), WSim20.Revision.IsEmpty());

		// 2C. Standard stage scope: emitter/Fluid/stage/ParticleUpdate
		FGraphDslReadResult PuRead = UNiagaraDslToolset::Read(SysPath, TEXT("emitter/Fluid/stage/ParticleUpdate"));
		TestTrue(TEXT("Stage scope ParticleUpdate must include Drag"), PuRead.Dsl.Contains(TEXT(":`Drag` 1.25")));
		TestFalse(TEXT("Stage scope ParticleUpdate must NOT include ParticleSpawn HLSL"), PuRead.Dsl.Contains(TEXT("sin(Particles.NormalizedAge")));
		FGraphDslTextReplacement EditPu;
		EditPu.OldString = TEXT(":`Drag` 1.25");
		EditPu.NewString = TEXT(":`Drag` 2.0");
		FGraphDslWriteResult WPu = UNiagaraDslToolset::Edit(SysPath, { EditPu }, PuRead.Revision, TEXT("emitter/Fluid/stage/ParticleUpdate"), /*bSave=*/false);
		TestFalse(TEXT("Edit on emitter/Fluid/stage/ParticleUpdate must succeed"), WPu.Revision.IsEmpty());

		// 2D. Renderer sub-scope: emitter/Fluid/renderer/NiagaraSpriteRendererProperties_0
		FGraphDslReadResult RendRead = UNiagaraDslToolset::Read(SysPath, TEXT("emitter/Fluid/renderer/NiagaraSpriteRendererProperties_0"));
		TestTrue(TEXT("Renderer scope must include SpriteRenderer"), RendRead.Dsl.Contains(TEXT("NiagaraSpriteRendererProperties_0")));
		TestFalse(TEXT("Renderer scope must NOT include LightRenderer"), RendRead.Dsl.Contains(TEXT("NiagaraLightRendererProperties_1")));
		FGraphDslTextReplacement EditRend;
		EditRend.OldString = TEXT(":class \"NiagaraSpriteRendererProperties\"");
		EditRend.NewString = TEXT(":class \"NiagaraSpriteRendererProperties\" :enabled false");
		FGraphDslWriteResult WRend = UNiagaraDslToolset::Edit(SysPath, { EditRend }, RendRead.Revision, TEXT("emitter/Fluid/renderer/NiagaraSpriteRendererProperties_0"), /*bSave=*/false);
		TestFalse(TEXT("Edit on renderer sub-scope must succeed"), WRend.Revision.IsEmpty());

		// 2E. Emitter settings sub-scope: emitter/Fluid/settings
		FGraphDslReadResult EmSetRead = UNiagaraDslToolset::Read(SysPath, TEXT("emitter/Fluid/settings"));
		TestTrue(TEXT("Emitter settings scope must contain SimTarget"), EmSetRead.Dsl.Contains(TEXT(":`SimTarget`")));
		FGraphDslTextReplacement EditEmSet;
		EditEmSet.OldString = TEXT(":`SimTarget`");
		EditEmSet.NewString = TEXT(":`bLocalSpace` true :`SimTarget`");
		FGraphDslWriteResult WEmSet = UNiagaraDslToolset::Edit(SysPath, { EditEmSet }, EmSetRead.Revision, TEXT("emitter/Fluid/settings"), /*bSave=*/false);
		TestFalse(TEXT("Edit on emitter/Fluid/settings must succeed"), WEmSet.Revision.IsEmpty());

		// 2F. System sub-scopes: system/user-vars and system/settings
		FGraphDslReadResult UvRead = UNiagaraDslToolset::Read(SysPath, TEXT("system/user-vars"));
		TestTrue(TEXT("system/user-vars must include User.Scale"), UvRead.Dsl.Contains(TEXT("`User.Scale`")));
		TestFalse(TEXT("system/user-vars must NOT include WarmupTime"), UvRead.Dsl.Contains(TEXT("WarmupTime")));
		FGraphDslTextReplacement EditUv;
		EditUv.OldString = TEXT(":default 1.0");
		EditUv.NewString = TEXT(":default 4.5");
		FGraphDslWriteResult WUv = UNiagaraDslToolset::Edit(SysPath, { EditUv }, UvRead.Revision, TEXT("system/user-vars"), /*bSave=*/false);
		TestFalse(TEXT("Edit on system/user-vars must succeed"), WUv.Revision.IsEmpty());

		FGraphDslReadResult SysSetRead = UNiagaraDslToolset::Read(SysPath, TEXT("system/settings"));
		TestTrue(TEXT("system/settings must include WarmupTime"), SysSetRead.Dsl.Contains(TEXT(":`WarmupTime` 0.5")));
		FGraphDslTextReplacement EditSysSet;
		EditSysSet.OldString = TEXT(":`WarmupTime` 0.5");
		EditSysSet.NewString = TEXT(":`WarmupTime` 1.5");
		// Exercise bSave=true directly on Edit!
		FGraphDslWriteResult WSysSet = UNiagaraDslToolset::Edit(SysPath, { EditSysSet }, SysSetRead.Revision, TEXT("system/settings"), /*bSave=*/true);
		TestFalse(TEXT("Edit on system/settings with bSave=true must succeed"), WSysSet.Revision.IsEmpty());
		for (const FString& W : WSysSet.Warnings)
		{
			TestFalse(FString::Printf(TEXT("bSave=true must not report save failure: %s"), *W), W.Contains(TEXT("[save-failed]")));
		}

		// Confirm ALL sub-scope edits stuck AND zero sibling data was lost!
		FGraphDslReadResult FinalFull = UNiagaraDslToolset::Read(SysPath, TEXT(""));
		TestTrue(TEXT("Full check: WarmupTime updated to 1.5"), FinalFull.Dsl.Contains(TEXT(":`WarmupTime` 1.5")));
		TestTrue(TEXT("Full check: User.Scale updated to 4.5"), FinalFull.Dsl.Contains(TEXT(":default 4.5")));
		TestTrue(TEXT("Full check: bLocalSpace updated to true"), FinalFull.Dsl.Contains(TEXT(":`bLocalSpace` true")));
		TestTrue(TEXT("Full check: Drag updated to 2.0"), FinalFull.Dsl.Contains(TEXT(":`Drag` 2.0")));
		TestTrue(TEXT("Full check: 10_ParticleStep NumIterations updated to 3"), FinalFull.Dsl.Contains(TEXT("(sim-stage `10_ParticleStep` :`NumIterations` 3")));
		TestTrue(TEXT("Full check: 20_PostStep NumIterations updated to 5"), FinalFull.Dsl.Contains(TEXT("(sim-stage `20_PostStep` :`NumIterations` 5")));
		TestTrue(TEXT("Full check: SpriteRenderer disabled"), FinalFull.Dsl.Contains(TEXT(":class \"NiagaraSpriteRendererProperties\" :enabled false")));
		TestTrue(TEXT("Full check: LightRenderer preserved untouched"), FinalFull.Dsl.Contains(TEXT("NiagaraLightRendererProperties_1")));
		TestTrue(TEXT("Full check: Long HLSL preserved byte-for-byte"), FinalFull.Dsl.Contains(LongHlslExpr));

		// 3. Verify bSave cleared dirty flag & wrote .uasset to disk, then test batch SaveAssets (explicit + auto-dirty)!
		UNiagaraSystem* SysObj = LoadObject<UNiagaraSystem>(nullptr, *SysPath);
		UNiagaraScript* ScriptObj = LoadObject<UNiagaraScript>(nullptr, *ScriptPath);
		if (!TestNotNull(TEXT("SysObj must load"), SysObj) || !TestNotNull(TEXT("ScriptObj must load"), ScriptObj))
		{
			return false;
		}
		TestFalse(TEXT("SysObj package must be clean after Edit(..., bSave=true)"), SysObj->GetOutermost()->IsDirty());

		const FString ModDsl = FString::Printf(TEXT(R"NDSL(
(script `%s` :usage "Module"
  (bind `in_1` (`Input` :type "ParameterMap" :name `InputMap`))
  (bind `set_1` (`MapSet` :in `in_1` (pin `Particles.P10Val` :type "Float" :value 9.0)))
  (bind `out_1` (`Output` (pin `Out` :type "ParameterMap" :value `set_1`))))
)NDSL"), *ScriptName);
		FGraphDslWriteResult WMod = UNiagaraDslToolset::Write(ScriptPath, ModDsl, TEXT(""), /*bSave=*/false);
		TestFalse(TEXT("Write standalone script must succeed"), WMod.Revision.IsEmpty());
		TestTrue(TEXT("ScriptObj must be dirty before SaveAssets"), ScriptObj->GetOutermost()->IsDirty());

		// Also mark SysObj dirty via a quick Write(bSave=false) and batch-save both with .ndsl export.
		SysObj->GetOutermost()->SetDirtyFlag(true);
		FNiagaraDslSaveResult BatchRes = UNiagaraDslToolset::SaveAssets({ SysPath, ScriptPath }, /*bExportDsl=*/true);
		TestTrue(FString::Printf(TEXT("SaveAssets explicit batch must succeed (Errors: %s)"), *FString::Join(BatchRes.Errors, TEXT("; "))), BatchRes.bSuccess);
		TestEqual(TEXT("SaveAssets must save both assets"), BatchRes.SavedCount, 2);
		TestEqual(TEXT("SaveAssets must export both .ndsl mirrors"), BatchRes.ExportedDslFiles.Num(), 2);
		TestFalse(TEXT("SysObj must be clean after SaveAssets"), SysObj->GetOutermost()->IsDirty());
		TestFalse(TEXT("ScriptObj must be clean after SaveAssets"), ScriptObj->GetOutermost()->IsDirty());

		FString SysUassetFile, ScriptUassetFile;
		FPackageName::TryConvertLongPackageNameToFilename(SysObj->GetOutermost()->GetName(), SysUassetFile, FPackageName::GetAssetPackageExtension());
		FPackageName::TryConvertLongPackageNameToFilename(ScriptObj->GetOutermost()->GetName(), ScriptUassetFile, FPackageName::GetAssetPackageExtension());
		TestTrue(TEXT("Saved system .uasset must exist on disk"), IFileManager::Get().FileExists(*SysUassetFile));
		TestTrue(TEXT("Saved script .uasset must exist on disk"), IFileManager::Get().FileExists(*ScriptUassetFile));
		for (const FString& DslFile : BatchRes.ExportedDslFiles)
		{
			TestTrue(FString::Printf(TEXT("Exported .ndsl file must exist on disk: %s"), *DslFile), IFileManager::Get().FileExists(*DslFile));
		}

		// Test empty AssetPaths = auto-discover & save ALL dirty loaded Niagara assets.
		ScriptObj->GetOutermost()->SetDirtyFlag(true);
		FNiagaraDslSaveResult AutoDirtyRes = UNiagaraDslToolset::SaveAssets({}, /*bExportDsl=*/false);
		TestTrue(FString::Printf(TEXT("SaveAssets({}) auto-dirty must succeed (Errors: %s)"), *FString::Join(AutoDirtyRes.Errors, TEXT("; "))), AutoDirtyRes.bSuccess);
		TestTrue(TEXT("Auto-dirty SaveAssets must include ScriptPath"), AutoDirtyRes.SavedAssets.Contains(ScriptPath));
		TestFalse(TEXT("ScriptObj must be clean after auto-dirty SaveAssets"), ScriptObj->GetOutermost()->IsDirty());

		// Clean up generated test files on disk so project Content/Tests & NiagaraDsl/Tests remain clean.
		IFileManager::Get().Delete(*SysUassetFile, false, true, true);
		IFileManager::Get().Delete(*ScriptUassetFile, false, true, true);
		for (const FString& DslFile : BatchRes.ExportedDslFiles)
		{
			IFileManager::Get().Delete(*DslFile, false, true, true);
		}

		return true;
	}
}

#endif
