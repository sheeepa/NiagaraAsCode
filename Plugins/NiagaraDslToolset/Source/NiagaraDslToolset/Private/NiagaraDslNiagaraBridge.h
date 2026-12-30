#pragma once

#include "CoreMinimal.h"
#include "NiagaraCommon.h"
#include "NiagaraTypes.h"
#include "UObject/StrongObjectPtr.h"

class UNiagaraSystem;
class UNiagaraEmitter;
class UNiagaraScript;
class UNiagaraNodeOutput;
class UNiagaraNodeFunctionCall;
class UNiagaraNodeAssignment;
class UNiagaraRendererProperties;
class UNiagaraDataInterface;
class UNiagaraSimulationStageBase;
class UNiagaraSimulationStageGeneric;
class UNiagaraStackEntry;
class UNiagaraStackScriptItemGroup;
class UNiagaraStackModuleItem;
class UNiagaraStackFunctionInput;
class FNiagaraSystemViewModel;
class FNiagaraEmitterHandleViewModel;
struct FNiagaraEmitterHandle;
struct FNiagaraEventScriptProperties;
struct FNiagaraDslCompileResult;
struct FVersionedNiagaraEmitterData;

DECLARE_LOG_CATEGORY_EXTERN(LogNiagaraDsl, Log, All);

namespace UE::GraphDsl::NiagaraDsl::Bridge
{
	/**
	 * RAII view-model scope for reading or mutating a UNiagaraSystem safely.
	 * Creates a short-lived data-processing-only FNiagaraSystemViewModel that is strictly
	 * destroyed before returning from Lower/Raise so it can NEVER outlive an Undo rollback.
	 */
	class FScopedNiagaraEditSession
	{
	public:
		explicit FScopedNiagaraEditSession(UNiagaraSystem& InSystem);
		explicit FScopedNiagaraEditSession(UNiagaraEmitter& InStandaloneEmitter);
		~FScopedNiagaraEditSession();

		FScopedNiagaraEditSession(const FScopedNiagaraEditSession&) = delete;
		FScopedNiagaraEditSession& operator=(const FScopedNiagaraEditSession&) = delete;

		bool IsValid() const { return System != nullptr && SystemViewModel.IsValid(); }
		bool IsStandaloneEmitter() const { return OwnedPlaceholderSystem.IsValid(); }
		UNiagaraSystem& GetSystem() const { return *System; }
		TSharedRef<FNiagaraSystemViewModel> GetSystemViewModel() const { return SystemViewModel.ToSharedRef(); }

		/** Finds an emitter handle view model by exact emitter handle name. */
		TSharedPtr<FNiagaraEmitterHandleViewModel> FindEmitterHandleViewModel(FName EmitterName) const;

		/** Finds a script item group for System (EmitterHandleVM == nullptr) or Emitter (supports Event/SimStage UsageId). */
		UNiagaraStackScriptItemGroup* FindScriptGroup(
			const TSharedPtr<FNiagaraEmitterHandleViewModel>& EmitterHandleVM,
			ENiagaraScriptUsage Usage,
			const FGuid& UsageId = FGuid()) const;

	private:
		UNiagaraSystem* System = nullptr;
		TStrongObjectPtr<UNiagaraSystem> OwnedPlaceholderSystem;
		TSharedPtr<FNiagaraSystemViewModel> SystemViewModel;
	};

	/** Refreshes any live Niagara Editor ViewModel opened on System to prevent dangling FNiagaraEmitterHandle* UAF. */
	void SyncOpenEditorViewModel(UNiagaraSystem* System, bool bEmitterListChanged);

	/** Marks System and its core sub-objects (emitter, scripts, graphs, renderers) modified for UTransBuffer undo. */
	void ModifySystemAndSubObjects(UNiagaraSystem& System);
	void ModifyEmitterAndSubObjects(UNiagaraSystem& System, FNiagaraEmitterHandle& Handle);

	/** Validates a new emitter name against UE 5.9's 19 reserved parameter namespaces and basic identifier rules. */
	bool ValidateNewEmitterName(const FString& Name, FString& OutError);

	/** Returns true if an emitter handle is using UE 5.9 Stateless / Lightweight mode. */
	bool IsStatelessEmitter(const FNiagaraEmitterHandle& Handle);

	/** Adds a truly empty editable emitter to System via exported FNiagaraSystemViewModel::AddEmptyEmitter(). */
	TSharedPtr<FNiagaraEmitterHandleViewModel> AddEmptyEmitter(
		FScopedNiagaraEditSession& Session,
		FName DesiredName,
		FString& OutError);

	/** Adds a new Stateless / Lightweight emitter via exported FNiagaraSystemViewModel::AddStatelessEmitter(). */
	TSharedPtr<FNiagaraEmitterHandleViewModel> AddStatelessEmitter(
		FScopedNiagaraEditSession& Session,
		FName DesiredName,
		FString& OutError);

	/** Adds an emitter inheriting from an existing standalone UNiagaraEmitter asset (verifying bIsInheritable). */
	TSharedPtr<FNiagaraEmitterHandleViewModel> AddInheritedEmitter(
		FScopedNiagaraEditSession& Session,
		FName DesiredName,
		const FString& ParentEmitterPath,
		FString& OutError);

	/** Removes an emitter handle safely via FNiagaraSystemViewModel::DeleteEmitters(). */
	bool DeleteEmitterByName(
		FScopedNiagaraEditSession& Session,
		FName EmitterName,
		FString& OutError);

	/** Collects ordered UNiagaraStackModuleItem children from a script group. */
	void GetOrderedModuleItems(
		UNiagaraStackScriptItemGroup& ScriptGroup,
		TArray<UNiagaraStackModuleItem*>& OutModules);

	/** Collects flattened parameter + inline inputs for a module in stack display order. */
	void CollectModuleInputs(
		UNiagaraStackModuleItem& ModuleItem,
		TArray<UNiagaraStackFunctionInput*>& OutInputs);

	/** Collects direct child inputs of a dynamic-input UNiagaraStackFunctionInput (including inline edit conditions). */
	void CollectDynamicInputChildren(
		UNiagaraStackFunctionInput& DynamicInput,
		TArray<UNiagaraStackFunctionInput*>& OutChildren);

	/**
	 * Inserts a script module at TargetIndex (0 = top, INDEX_NONE = append), refreshes stack children,
	 * and runs self-implemented InitializeNewModuleInputs (avoiding unexported InitializeStackFunctionInputs
	 * and the ObjectAsset CanReset() inversion bug).
	 */
	UNiagaraStackModuleItem* AddModuleAtIndex(
		UNiagaraStackScriptItemGroup& ScriptGroup,
		UNiagaraScript& ModuleScript,
		int32 TargetIndex,
		const FString& SuggestedName,
		FString& OutError,
		const FGuid& ScriptVersionGuid = FGuid());

	/** Formats a module/dynamic-input script's selected version as "Major.Minor" when it differs from ExposedVersion; empty otherwise. */
	FString FormatNonExposedScriptVersion(const UNiagaraScript& Script, const FGuid& SelectedVersion);

	/** Resolves a "Major.Minor" or GUID string to a version GUID on Script (empty string resolves to ExposedVersion). */
	bool ResolveScriptVersionGuid(const UNiagaraScript& Script, const FString& VersionSpec, FGuid& OutGuid, FString& OutError);

	/**
	 * Inserts a SetParameters (UNiagaraNodeAssignment) module at TargetIndex using exported
	 * FNiagaraStackGraphUtilities::AddParameterModuleToStack — strictly avoiding UNiagaraExternalEditUtilities'
	 * Transaction.Cancel() landmine.
	 */
	UNiagaraStackModuleItem* AddSetParametersModuleAtIndex(
		UNiagaraStackScriptItemGroup& ScriptGroup,
		const TArray<FNiagaraVariable>& Variables,
		const TArray<FString>& DefaultValues,
		int32 TargetIndex,
		FString& OutError);

	/** Collects true inherited module NodeGuids from EmitterData's parent emitter (works in DataProcessingOnly mode). */
	void CollectInheritedModuleGuids(
		const FVersionedNiagaraEmitterData& EmitterData,
		ENiagaraScriptUsage Usage,
		const FGuid& UsageId,
		TSet<FGuid>& OutGuids);

	/** Moves an existing module in-place to DesiredIndex via exported CanDrop/Drop without destroying NodeGuid or RI params. */
	bool MoveModuleToIndex(
		UNiagaraStackScriptItemGroup& ScriptGroup,
		UNiagaraStackModuleItem& ModuleItem,
		int32 DesiredIndex,
		FString& OutError);

	/** Safely deletes a module only if it is not inherited and CanMoveAndDelete() is true. */
	bool DeleteModuleSafe(
		UNiagaraStackModuleItem& ModuleItem,
		const TSet<FGuid>* InheritedGuids,
		FString& OutError);

	/** Adds a new Event Handler via exported FNiagaraEmitterViewModel::AddEventHandler + ViewModel refresh. */
	bool AddEventHandler(
		FNiagaraEmitterHandleViewModel& EmitterHandleVM,
		FNiagaraEventScriptProperties& InOutProps,
		FString& OutError);

	/** Returns true if an Event Handler or Simulation Stage group is inherited from a parent emitter. */
	bool IsEventHandlerInherited(const UNiagaraStackScriptItemGroup& EventGroup);
	bool IsSimulationStageInherited(const UNiagaraStackScriptItemGroup& SimStageGroup);

	/** Safely deletes a non-inherited Event Handler or Simulation Stage. */
	bool DeleteEventHandlerSafe(UNiagaraStackScriptItemGroup& EventGroup, FString& OutError);
	bool DeleteSimulationStageSafe(UNiagaraStackScriptItemGroup& SimStageGroup, FString& OutError);

	/** Creates a new UNiagaraSimulationStageGeneric + script + graph output node using strictly exported APIs. */
	UNiagaraSimulationStageGeneric* AddSimulationStage(
		FNiagaraEmitterHandleViewModel& EmitterHandleVM,
		FName StageName,
		FString& OutError);

	/** Reorders a non-inherited Simulation Stage to DesiredFinalIndex (handling pre-removal slot math + Modify). */
	bool MoveSimulationStageToIndex(
		FNiagaraEmitterHandleViewModel& EmitterHandleVM,
		UNiagaraSimulationStageBase& Stage,
		int32 DesiredFinalIndex,
		FString& OutError);

	/** Checks whether an existing module item is a SetParameters (UNiagaraNodeAssignment) module. */
	UNiagaraNodeAssignment* GetAssignmentNode(const UNiagaraStackModuleItem& ModuleItem);

	/** Converts between friendly stage names (ParticleSpawn) and ENiagaraScriptUsage. */
	bool StageNameToUsage(const FString& StageName, ENiagaraScriptUsage& OutUsage);
	FString UsageToStageName(ENiagaraScriptUsage Usage);
	bool IsSystemStage(ENiagaraScriptUsage Usage);

	/** Resolves a module/dynamic-input/function UNiagaraScript (checking System scratch-pads first, then /Niagara and /Game). */
	bool ResolveScriptAsset(
		const FString& PathOrShortName,
		ENiagaraScriptUsage ExpectedUsage,
		UNiagaraScript*& OutScript,
		FString& OutError,
		UNiagaraSystem* ContextSystem = nullptr);

	/** Resolves a UClass subclass (for Renderers or Data Interfaces) from full path or short class name. */
	UClass* ResolveSubclassByName(const FString& ClassPathOrName, UClass* BaseClass);

	/** Reads existing VM compile error count without triggering a new compile (used as OnBeginMutation baseline). */
	int32 CountCurrentCompileErrors(UNiagaraSystem& System);
	int32 CountCurrentEmitterCompileErrors(UNiagaraEmitter& Emitter);
	int32 CountCurrentScriptCompileErrors(UNiagaraScript& Script);

	/** Returns true if System or standalone Emitter contains an enabled GPUComputeSim emitter. */
	bool HasAnyGpuEmitter(const UNiagaraSystem& System);
	bool IsGpuEmitter(const UNiagaraEmitter& Emitter);

	/** Returns true if a standalone UNiagaraScript targets GPU-only execution (e.g. SimulationStage-only bitmask or GPU-only DI). */
	bool IsGpuOnlyStandaloneScript(const UNiagaraScript& Script);

	/**
	 * Synchronously compiles System on GameThread with bShowProgress=false and forced-retry loop guard.
	 * Populates OutResult with aggregate status, script count, errors, and warnings.
	 */
	void CompileSystemSynchronously(
		UNiagaraSystem& System,
		bool bWaitForGPUShaders,
		bool bForce,
		FNiagaraDslCompileResult& OutResult);

	/** Synchronously compiles a standalone UNiagaraEmitter via a non-transactional transient placeholder System. */
	void CompileStandaloneEmitterSynchronously(
		UNiagaraEmitter& Emitter,
		bool bWaitForGPUShaders,
		bool bForce,
		FNiagaraDslCompileResult& OutResult);

	/** Synchronously compiles a standalone UNiagaraScript (Module, DynamicInput, or Function). */
	void CompileStandaloneScriptSynchronously(
		UNiagaraScript& Script,
		bool bForce,
		FNiagaraDslCompileResult& OutResult);

	/** Propagates parent emitter changes to any loaded child emitters/systems via MergeChangesFromParent(). */
	void SyncDependentEmittersFromParent(UNiagaraEmitter& ParentEmitter);

	/** Creates an empty UNiagaraSystem asset at FolderPath/AssetName with zero template dependency. */
	UNiagaraSystem* CreateEmptyNiagaraSystemAsset(
		const FString& AssetName,
		const FString& FolderPath,
		FString& OutError);

	/** Creates a standalone UNiagaraEmitter asset (empty or inheriting ParentEmitterPath). */
	UNiagaraEmitter* CreateStandaloneEmitterAsset(
		const FString& AssetName,
		const FString& FolderPath,
		const FString& ParentEmitterPath,
		FString& OutError);

	/** Creates a standalone UNiagaraScript asset (Module, DynamicInput, or Function). */
	UNiagaraScript* CreateStandaloneScriptAsset(
		const FString& AssetName,
		const FString& FolderPath,
		ENiagaraScriptUsage Usage,
		FString& OutError);

	/** Splits a backtick-aware '/'-delimited GraphDsl Scope string into decoded segments. */
	bool SplitScopeSegments(const FString& Scope, TArray<FString>& OutSegments);
}
