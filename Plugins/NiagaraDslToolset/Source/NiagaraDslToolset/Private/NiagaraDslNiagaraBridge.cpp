#include "NiagaraDslNiagaraBridge.h"
#include "NiagaraDslCompat.h"

#include "GraphDsl/DslNames.h"
#include "NiagaraDslScratchPad.h"
#include "NiagaraDslToolset.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "EdGraphSchema_Niagara.h"
#include "Logging/LogScopedVerbosityOverride.h"
#include "Logging/LogSuppressionInterface.h"
#include "Misc/CoreMisc.h"
#include "Misc/OutputDeviceNull.h"
#include "Misc/Paths.h"
#include "NiagaraDataInterface.h"
#include "NiagaraEditorModule.h"
#include "NiagaraEditorUtilities.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterEditorData.h"
#include "NiagaraEmitterFactoryNew.h"
#include "NiagaraEmitterHandle.h"
#if WITH_NIAGARA_EXTERNAL_EDIT
#include "NiagaraExternalSystemEditorUtilities.h"
#endif
#include "NiagaraGraph.h"
#include "NiagaraNodeAssignment.h"
#include "NiagaraNodeCustomHlsl.h"
#include "NiagaraNodeFunctionCall.h"
#include "NiagaraNodeInput.h"
#include "NiagaraNodeOutput.h"
#include "NiagaraRendererProperties.h"
#include "NiagaraScript.h"
#include "NiagaraScriptSource.h"
#include "NiagaraShared.h"
#include "NiagaraSimulationStageBase.h"
#include "NiagaraStackEditorData.h"
#include "NiagaraSystem.h"
#include "NiagaraSystemEditorData.h"
#include "NiagaraSystemFactoryNew.h"
#include "ShaderCore.h"
#include "UObject/Package.h"
#include "UObject/UObjectHash.h"
#include "UObject/UObjectIterator.h"
#include "ViewModels/NiagaraEmitterHandleViewModel.h"
#include "ViewModels/NiagaraEmitterViewModel.h"
#include "ViewModels/NiagaraScratchPadViewModel.h"
#include "ViewModels/NiagaraSystemViewModel.h"
#include "ViewModels/Stack/NiagaraStackEntry.h"
#include "ViewModels/Stack/NiagaraStackEventScriptItemGroup.h"
#include "ViewModels/Stack/NiagaraStackFunctionInput.h"
#include "ViewModels/Stack/NiagaraStackGraphUtilities.h"
#include "ViewModels/Stack/NiagaraStackModuleItem.h"
#include "ViewModels/Stack/NiagaraStackScriptItemGroup.h"
#include "ViewModels/Stack/NiagaraStackSimulationStageGroup.h"
#include "ViewModels/Stack/NiagaraStackViewModel.h"
#include "Widgets/Views/STableRow.h"

DEFINE_LOG_CATEGORY(LogNiagaraDsl);

namespace UE::GraphDsl::NiagaraDsl::Bridge
{
	namespace
	{
		// Mirrors UE 5.9 NiagaraSystemAssetOperations.cpp reserved parameter namespaces.
		const TSet<FString>& GetReservedEmitterNamespaces()
		{
			static const TSet<FString> Reserved = {
				TEXT("System"),
				TEXT("Emitter"),
				TEXT("Particles"),
				TEXT("User"),
				TEXT("Engine"),
				TEXT("Module"),
				TEXT("Transient"),
				TEXT("StackContext"),
				TEXT("ParameterCollection"),
				TEXT("Output"),
				TEXT("Input"),
				TEXT("Initial"),
				TEXT("Previous"),
				TEXT("DataInstance"),
				TEXT("Attribute"),
				TEXT("ExecCount"),
				TEXT("Local"),
				TEXT("Static"),
				TEXT("Read"),
				TEXT("$system"),
			};
			return Reserved;
		}

		// Recursively collects UNiagaraStackScriptItemGroup entries under Root.
		void GatherScriptGroupsRecursive(UNiagaraStackEntry* Entry, TArray<UNiagaraStackScriptItemGroup*>& OutGroups)
		{
			if (!Entry)
			{
				return;
			}
			if (UNiagaraStackScriptItemGroup* Group = Cast<UNiagaraStackScriptItemGroup>(Entry))
			{
				OutGroups.Add(Group);
				return;
			}
			TArray<UNiagaraStackEntry*> Children;
			Entry->GetUnfilteredChildren(Children);
			for (UNiagaraStackEntry* Child : Children)
			{
				GatherScriptGroupsRecursive(Child, OutGroups);
			}
		}

		// Recursively collects UNiagaraStackFunctionInput children while stopping at Dynamic Input boundaries.
		void GatherStackInputsStoppingAtDynamic(
			UNiagaraStackEntry* Entry,
			TArray<UNiagaraStackFunctionInput*>& OutInputs,
			TSet<UNiagaraStackFunctionInput*>& Seen)
		{
			if (!Entry)
			{
				return;
			}
			TArray<UNiagaraStackEntry*> Children;
			Entry->GetUnfilteredChildren(Children);
			for (UNiagaraStackEntry* Child : Children)
			{
				if (UNiagaraStackFunctionInput* FuncInput = Cast<UNiagaraStackFunctionInput>(Child))
				{
					if (!Seen.Contains(FuncInput))
					{
						Seen.Add(FuncInput);
						OutInputs.Add(FuncInput);
					}
					// Do NOT recurse into Dynamic Input sub-trees here; callers handle nested chains explicitly.
					if (FuncInput->GetValueMode() != UNiagaraStackFunctionInput::EValueMode::Dynamic)
					{
						GatherStackInputsStoppingAtDynamic(FuncInput, OutInputs, Seen);
					}
				}
				else
				{
					GatherStackInputsStoppingAtDynamic(Child, OutInputs, Seen);
				}
			}
		}

		// Initializes newly added module inputs (mirrors unexported InitializeStackFunctionInputsInternal).
		void InitializeNewModuleInputs(UNiagaraStackModuleItem& ModuleItem)
		{
			TArray<UNiagaraStackFunctionInput*> Inputs;
			CollectModuleInputs(ModuleItem, Inputs);
			for (UNiagaraStackFunctionInput* Input : Inputs)
			{
				if (!Input)
				{
					continue;
				}
				// Guard against UE 5.9 ObjectAsset CanReset() inversion bug (NiagaraStackFunctionInput.cpp:2493).
				if (Input->GetValueMode() == UNiagaraStackFunctionInput::EValueMode::ObjectAsset)
				{
					continue;
				}
				if (Input->CanReset())
				{
					Input->Reset();
				}
			}
			ModuleItem.RefreshChildren();
		}

		FString CompileStatusToString(ENiagaraScriptCompileStatus Status)
		{
			switch (Status)
			{
			case ENiagaraScriptCompileStatus::NCS_Unknown: return TEXT("Unknown");
			case ENiagaraScriptCompileStatus::NCS_Dirty: return TEXT("Dirty");
			case ENiagaraScriptCompileStatus::NCS_Error: return TEXT("Error");
			case ENiagaraScriptCompileStatus::NCS_UpToDate: return TEXT("UpToDate");
			case ENiagaraScriptCompileStatus::NCS_BeingCreated: return TEXT("BeingCreated");
			case ENiagaraScriptCompileStatus::NCS_UpToDateWithWarnings: return TEXT("UpToDateWithWarnings");
			case ENiagaraScriptCompileStatus::NCS_ComputeUpToDateWithWarnings: return TEXT("ComputeUpToDateWithWarnings");
			default: return TEXT("Unknown");
			}
		}

		bool IsVectorVmBackendFailureEvent(const FNiagaraCompileEvent& Event)
		{
			if (Event.Severity != FNiagaraCompileEventSeverity::Error)
			{
				return false;
			}
			// FHlslNiagaraCompiler::Error() emits node-less, pin-less events wrapping FShaderDiagnosticInfo output.
			if (Event.NodeGuid.IsValid() || Event.PinGuid.IsValid())
			{
				return false;
			}
			// Match UE's exact localized prefix for NiagaraCompiler::VectorVMCompileErrorMessageFormat
			// across all UE 5.3-5.9+ versions and all editor locales (en, zh-Hans, ja, ko, etc.).
			const FString LocalizedVmPrefix = FText::Format(
				NSLOCTEXT("NiagaraCompiler", "VectorVMCompileErrorMessageFormat", "The Vector VM compile failed.  Errors:\n{0}"),
				FText::GetEmpty()).ToString().TrimEnd();
			if (!LocalizedVmPrefix.IsEmpty() && Event.Message.StartsWith(LocalizedVmPrefix, ESearchCase::IgnoreCase))
			{
				return true;
			}
			if (Event.Message.StartsWith(TEXT("The Vector VM compile failed"), ESearchCase::IgnoreCase))
			{
				return true;
			}
			return Event.Message.Contains(TEXT("Shader FNiagaraShader"), ESearchCase::CaseSensitive)
				|| Event.Message.Contains(TEXT("NiagaraEmitterInstanceShader.usf"), ESearchCase::IgnoreCase)
				|| Event.Message.Contains(TEXT("NiagaraEmitterInstance.ush"), ESearchCase::IgnoreCase)
				|| (Event.Message.Contains(TEXT("VM"), ESearchCase::CaseSensitive)
					&& Event.Message.Contains(TEXT("ShaderDebugInfo"), ESearchCase::IgnoreCase));
		}

		void ValidateCustomHlslIncludeFiles(const UNiagaraScript& Script, TArray<FString>& OutErrors)
		{
			const UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(Script.GetLatestSource());
			const UNiagaraGraph* Graph = Source ? Source->NodeGraph : nullptr;
			if (!Graph)
			{
				return;
			}
			for (const UEdGraphNode* Node : Graph->Nodes)
			{
				const UNiagaraNodeCustomHlsl* HlslNode = Cast<UNiagaraNodeCustomHlsl>(Node);
				if (!HlslNode)
				{
					continue;
				}
				if (const FArrayProperty* VirtProp = FindFProperty<FArrayProperty>(UNiagaraNodeCustomHlsl::StaticClass(), TEXT("VirtualIncludeFilePaths")))
				{
					if (const FStrProperty* StrInner = CastField<FStrProperty>(VirtProp->Inner))
					{
						FScriptArrayHelper_InContainer Helper(VirtProp, HlslNode);
						for (int32 i = 0; i < Helper.Num(); ++i)
						{
							const FString VirtPath = StrInner->GetPropertyValue(Helper.GetRawPtr(i));
							if (VirtPath.IsEmpty()) continue;
							const FString RealPath = GetShaderSourceFilePath(VirtPath);
							if (RealPath.IsEmpty() || !FPaths::FileExists(RealPath))
							{
								OutErrors.Add(FString::Printf(
									TEXT("[%s] CustomHLSL virtual include file not found: '%s'."),
									*Script.GetName(), *VirtPath));
							}
						}
					}
				}
				if (const FArrayProperty* AbsProp = FindFProperty<FArrayProperty>(UNiagaraNodeCustomHlsl::StaticClass(), TEXT("AbsoluteIncludeFilePaths")))
				{
					if (const FStructProperty* StructInner = CastField<FStructProperty>(AbsProp->Inner))
					{
						if (const FStrProperty* FilePathProp = FindFProperty<FStrProperty>(StructInner->Struct, TEXT("FilePath")))
						{
							FScriptArrayHelper_InContainer Helper(AbsProp, HlslNode);
							for (int32 i = 0; i < Helper.Num(); ++i)
							{
								const FString AbsPath = FilePathProp->GetPropertyValue_InContainer(Helper.GetRawPtr(i));
								if (AbsPath.IsEmpty()) continue;
								if (!FPaths::FileExists(AbsPath))
								{
									OutErrors.Add(FString::Printf(
										TEXT("[%s] CustomHLSL absolute include file not found: '%s'."),
										*Script.GetName(), *AbsPath));
								}
							}
						}
					}
				}
			}
		}

		void GatherCompilableScripts(UNiagaraSystem& System, TArray<TPair<FString, UNiagaraScript*>>& OutScripts)
		{
			if (UNiagaraScript* SpawnScript = System.GetSystemSpawnScript())
			{
				OutScripts.Emplace(TEXT("SystemSpawn"), SpawnScript);
			}
			if (UNiagaraScript* UpdateScript = System.GetSystemUpdateScript())
			{
				OutScripts.Emplace(TEXT("SystemUpdate"), UpdateScript);
			}

			for (const FNiagaraEmitterHandle& Handle : System.GetEmitterHandles())
			{
				if (!Handle.GetIsEnabled() || IsStatelessEmitter(Handle))
				{
					continue;
				}
				FVersionedNiagaraEmitterData* EmitterData = Handle.GetEmitterData();
				if (!EmitterData)
				{
					continue;
				}
				TArray<UNiagaraScript*> EmitterScripts;
				EmitterData->GetScripts(EmitterScripts, /*bCompilableOnly=*/true, /*bEnabledOnly=*/true);
				for (UNiagaraScript* Script : EmitterScripts)
				{
					if (!Script)
					{
						continue;
					}
					const ENiagaraScriptUsage Usage = Script->GetUsage();
					// EmitterSpawn / EmitterUpdate compile inlined into SystemSpawn / SystemUpdate.
					if (Usage == ENiagaraScriptUsage::EmitterSpawnScript || Usage == ENiagaraScriptUsage::EmitterUpdateScript)
					{
						continue;
					}
					OutScripts.Emplace(
						FString::Printf(TEXT("%s.%s"), *Handle.GetName().ToString(), *UsageToStageName(Usage)),
						Script);
				}
			}
		}
	}

	FScopedNiagaraEditSession::FScopedNiagaraEditSession(UNiagaraSystem& InSystem)
		: System(&InSystem)
	{
		// Drain any active async compilation before initializing a ViewModel over live graphs.
		if (InSystem.HasOutstandingCompilationRequests(/*bIncludingGPUShaders=*/false))
		{
			InSystem.WaitForCompilationComplete(/*bIncludingGPUShaders=*/false, /*bShowProgress=*/false);
		}

		FNiagaraSystemViewModelOptions Options;
		Options.bCanModifyEmittersFromTimeline = false;
		Options.bCanSimulate = false;
		Options.bCanAutoCompile = false;
		Options.bIsForDataProcessingOnly = true;
		Options.MessageLogGuid = FGuid::NewGuid();
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
		Options.bCompileForEdit = false;
#endif

		TSharedRef<FNiagaraSystemViewModel> VM = MakeShared<FNiagaraSystemViewModel>();
		VM->Initialize(*System, Options);
		SystemViewModel = VM;
	}

	FScopedNiagaraEditSession::FScopedNiagaraEditSession(UNiagaraEmitter& InStandaloneEmitter)
	{
		// Wrap the LIVE standalone UNiagaraEmitter inside a non-transactional transient placeholder UNiagaraSystem.
		// Using SetOwningSystemIsPlaceholder(true) + AddEmitterToSystem(..., bCreateCopy=false) + EditMode=EmitterAsset
		// mutates InStandaloneEmitter directly in place while keeping UTransBuffer clean of placeholder objects.
		UNiagaraSystem* Placeholder = NewObject<UNiagaraSystem>(GetTransientPackage(), NAME_None, RF_Transient);
		if (!Placeholder)
		{
			return;
		}
		UNiagaraSystemFactoryNew::InitializeSystem(Placeholder, /*bCreateDefaultNodes=*/true);
		Placeholder->GetStatData().Init();
		InStandaloneEmitter.UpdateEmitterAfterLoad();
		if (FVersionedNiagaraEmitterData* EData = InStandaloneEmitter.GetLatestEmitterData())
		{
			EData->GetStatData().Init();
		}

		// Clear RF_Transactional on the placeholder system and all its transient subobjects so RebuildEmitterNodes
		// never pollutes FGraphDslTransactionScope's undo buffer (InStandaloneEmitter itself remains transactional!).
		Placeholder->ClearFlags(RF_Transactional);
		ForEachObjectWithOuter(Placeholder, [](UObject* SubObj)
		{
			if (SubObj)
			{
				SubObj->ClearFlags(RF_Transactional);
			}
		},
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 8)
		EGetObjectsFlags::IncludeNestedObjects
#else
		/*bIncludeNestedObjects=*/true
#endif
		);

		if (UNiagaraSystemEditorData* SysEd = Cast<UNiagaraSystemEditorData>(Placeholder->GetEditorData()))
		{
			SysEd->SetOwningSystemIsPlaceholder(true, *Placeholder);
		}

		const FGuid VersionGuid = InStandaloneEmitter.GetExposedVersion().VersionGuid;
		FNiagaraEditorUtilities::AddEmitterToSystem(*Placeholder, InStandaloneEmitter, VersionGuid, /*bCreateCopy=*/false);

		FNiagaraSystemViewModelOptions Options;
		Options.bCanModifyEmittersFromTimeline = false;
		Options.bCanSimulate = false;
		Options.bCanAutoCompile = false;
		Options.bIsForDataProcessingOnly = true;
		Options.MessageLogGuid = FGuid::NewGuid();
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
		Options.bCompileForEdit = false;
#endif
		Options.EditMode = ENiagaraSystemViewModelEditMode::EmitterAsset;

		TSharedRef<FNiagaraSystemViewModel> VM = MakeShared<FNiagaraSystemViewModel>();
		VM->Initialize(*Placeholder, Options);

		OwnedPlaceholderSystem.Reset(Placeholder);
		System = Placeholder;
		SystemViewModel = VM;
	}

	FScopedNiagaraEditSession::~FScopedNiagaraEditSession()
	{
		// Destroy ephemeral ViewModel deterministically BEFORE any rollback Undo can invalidate pointers.
		SystemViewModel.Reset();
		if (OwnedPlaceholderSystem.IsValid())
		{
			OwnedPlaceholderSystem->KillAllActiveCompilations();
			OwnedPlaceholderSystem->GetEmitterHandles().Empty();
			OwnedPlaceholderSystem.Reset();
		}
		System = nullptr;
	}

	TSharedPtr<FNiagaraEmitterHandleViewModel> FScopedNiagaraEditSession::FindEmitterHandleViewModel(FName EmitterName) const
	{
		if (!SystemViewModel.IsValid())
		{
			return nullptr;
		}
		for (const TSharedRef<FNiagaraEmitterHandleViewModel>& HandleVM : SystemViewModel->GetEmitterHandleViewModels())
		{
			if (HandleVM->GetName() == EmitterName)
			{
				return HandleVM;
			}
		}
		return nullptr;
	}

	UNiagaraStackScriptItemGroup* FScopedNiagaraEditSession::FindScriptGroup(
		const TSharedPtr<FNiagaraEmitterHandleViewModel>& EmitterHandleVM,
		ENiagaraScriptUsage Usage,
		const FGuid& UsageId) const
	{
		if (!SystemViewModel.IsValid())
		{
			return nullptr;
		}

		UNiagaraStackViewModel* StackVM = EmitterHandleVM.IsValid()
			? EmitterHandleVM->GetEmitterStackViewModel()
			: SystemViewModel->GetSystemStackViewModel();
		if (!StackVM)
		{
			return nullptr;
		}

		UNiagaraStackEntry* Root = StackVM->GetRootEntry();
		if (!Root)
		{
			return nullptr;
		}

		TArray<UNiagaraStackScriptItemGroup*> Groups;
		GatherScriptGroupsRecursive(Root, Groups);
		for (UNiagaraStackScriptItemGroup* Group : Groups)
		{
			if (Group && Group->GetScriptUsage() == Usage && Group->GetScriptUsageId() == UsageId)
			{
				return Group;
			}
		}
		return nullptr;
	}

	void SyncOpenEditorViewModel(UNiagaraSystem* System, bool bEmitterListChanged)
	{
		if (!System || !FModuleManager::Get().IsModuleLoaded(TEXT("NiagaraEditor")))
		{
			return;
		}
		FNiagaraEditorModule& NiagaraEditorModule = FModuleManager::GetModuleChecked<FNiagaraEditorModule>(TEXT("NiagaraEditor"));
		if (TSharedPtr<FNiagaraSystemViewModel> ExistingVM = NiagaraEditorModule.GetExistingViewModelForSystem(System))
		{
			if (bEmitterListChanged)
			{
				// Rebuilds FNiagaraEmitterHandleViewModel array to eliminate dangling FNiagaraEmitterHandle* pointers.
				ExistingVM->ResetStack();
			}
			else
			{
				ExistingVM->RefreshAll();
			}
			if (UNiagaraScratchPadViewModel* ScratchPadVM = ExistingVM->GetScriptScratchPadViewModel())
			{
				ScratchPadVM->RefreshScriptViewModels();
			}
		}
	}

	void ModifySystemAndSubObjects(UNiagaraSystem& System)
	{
		System.Modify();
#if WITH_EDITORONLY_DATA
		if (UNiagaraSystemEditorData* SysEd = Cast<UNiagaraSystemEditorData>(System.GetEditorData()))
		{
			SysEd->GetStackEditorData().Modify();
		}
#endif
		if (UNiagaraScript* SpawnScript = System.GetSystemSpawnScript())
		{
			SpawnScript->Modify();
			if (UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(SpawnScript->GetLatestSource()))
			{
				Source->Modify();
				if (Source->NodeGraph)
				{
					Source->NodeGraph->Modify();
				}
			}
		}
		if (UNiagaraScript* UpdateScript = System.GetSystemUpdateScript())
		{
			UpdateScript->Modify();
			if (UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(UpdateScript->GetLatestSource()))
			{
				Source->Modify();
				if (Source->NodeGraph)
				{
					Source->NodeGraph->Modify();
				}
			}
		}
#if WITH_EDITORONLY_DATA
		for (UNiagaraScript* ScratchScript : System.ScratchPadScripts)
		{
			if (ScratchScript)
			{
				ScratchScript->Modify();
				if (UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(ScratchScript->GetLatestSource()))
				{
					Source->Modify();
					if (Source->NodeGraph)
					{
						Source->NodeGraph->Modify();
					}
				}
			}
		}
#endif
		for (FNiagaraEmitterHandle& Handle : System.GetEmitterHandles())
		{
			ModifyEmitterAndSubObjects(System, Handle);
		}
	}

	void ModifyEmitterAndSubObjects(UNiagaraSystem& System, FNiagaraEmitterHandle& Handle)
	{
		System.Modify();
		if (UNiagaraEmitter* Emitter = Handle.GetInstance().Emitter)
		{
			Emitter->Modify();
			if (FVersionedNiagaraEmitterData* EmitterData = Handle.GetEmitterData())
			{
				if (UNiagaraScriptSource* GraphSource = Cast<UNiagaraScriptSource>(EmitterData->GraphSource))
				{
					GraphSource->Modify();
					if (GraphSource->NodeGraph)
					{
						GraphSource->NodeGraph->Modify();
					}
				}
				TArray<UNiagaraScript*> Scripts;
				EmitterData->GetScripts(Scripts, /*bCompilableOnly=*/false, /*bEnabledOnly=*/false);
				for (UNiagaraScript* Script : Scripts)
				{
					if (Script)
					{
						Script->Modify();
					}
				}
				for (UNiagaraRendererProperties* Renderer : EmitterData->GetRenderers())
				{
					if (Renderer)
					{
						Renderer->Modify();
					}
				}
				for (UNiagaraSimulationStageBase* SimStage : EmitterData->GetSimulationStages())
				{
					if (SimStage)
					{
						SimStage->Modify();
					}
				}
#if WITH_EDITORONLY_DATA
				if (UNiagaraEmitterEditorData* EmitEd = Cast<UNiagaraEmitterEditorData>(EmitterData->GetEditorData()))
				{
					EmitEd->GetStackEditorData().Modify();
				}
#endif
			}
		}
	}

	bool ValidateNewEmitterName(const FString& Name, FString& OutError)
	{
		const FString Trimmed = Name.TrimStartAndEnd();
		if (Trimmed.IsEmpty())
		{
			OutError = TEXT("Emitter name cannot be empty.");
			return false;
		}
		if (Trimmed != Name)
		{
			OutError = FString::Printf(TEXT("Emitter name '%s' must not have leading or trailing whitespace."), *Name);
			return false;
		}
		for (const FString& Reserved : GetReservedEmitterNamespaces())
		{
			if (Name.Equals(Reserved, ESearchCase::IgnoreCase))
			{
				OutError = FString::Printf(
					TEXT("Emitter name '%s' conflicts with a reserved Niagara parameter namespace."),
					*Name);
				return false;
			}
		}
		return true;
	}

	bool IsStatelessEmitter(const FNiagaraEmitterHandle& Handle)
	{
#if WITH_NIAGARA_STATELESS
		return Handle.GetEmitterMode() == ENiagaraEmitterMode::Stateless;
#else
		return false;
#endif
	}

	TSharedPtr<FNiagaraEmitterHandleViewModel> AddEmptyEmitter(
		FScopedNiagaraEditSession& Session,
		FName DesiredName,
		FString& OutError)
	{
		if (!ValidateNewEmitterName(DesiredName.ToString(), OutError))
		{
			return nullptr;
		}

		Session.GetSystem().Modify();
		TSharedPtr<FNiagaraEmitterHandleViewModel> NewHandleVM = Session.GetSystemViewModel()->AddEmptyEmitter();
		if (!NewHandleVM.IsValid())
		{
			OutError = FString::Printf(TEXT("Failed to create empty emitter '%s'."), *DesiredName.ToString());
			return nullptr;
		}

		NewHandleVM->SetName(DesiredName);
		return NewHandleVM;
	}

	TSharedPtr<FNiagaraEmitterHandleViewModel> AddStatelessEmitter(
		FScopedNiagaraEditSession& Session,
		FName DesiredName,
		FString& OutError)
	{
#if WITH_NIAGARA_STATELESS
		if (!ValidateNewEmitterName(DesiredName.ToString(), OutError))
		{
			return nullptr;
		}

		Session.GetSystem().Modify();
		TSharedPtr<FNiagaraEmitterHandleViewModel> NewHandleVM = Session.GetSystemViewModel()->AddStatelessEmitter();
		if (!NewHandleVM.IsValid())
		{
			OutError = FString::Printf(TEXT("Failed to create stateless emitter '%s'."), *DesiredName.ToString());
			return nullptr;
		}

		NewHandleVM->SetName(DesiredName);
		return NewHandleVM;
#else
		OutError = TEXT("Stateless / Lightweight emitters require Unreal Engine 5.7+.");
		return nullptr;
#endif
	}

	TSharedPtr<FNiagaraEmitterHandleViewModel> AddInheritedEmitter(
		FScopedNiagaraEditSession& Session,
		FName DesiredName,
		const FString& ParentEmitterPath,
		FString& OutError)
	{
		if (!ValidateNewEmitterName(DesiredName.ToString(), OutError))
		{
			return nullptr;
		}

		UNiagaraEmitter* ParentEmitter = LoadObject<UNiagaraEmitter>(nullptr, *ParentEmitterPath);
		if (!ParentEmitter)
		{
			OutError = FString::Printf(TEXT("Could not load parent UNiagaraEmitter '%s' for (inherits ...)."), *ParentEmitterPath);
			return nullptr;
		}
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
		if (!ParentEmitter->bIsInheritable)
		{
			OutError = FString::Printf(TEXT("Parent UNiagaraEmitter '%s' has bIsInheritable=false and cannot be inherited."), *ParentEmitterPath);
			return nullptr;
		}
#endif

		Session.GetSystem().Modify();
		const FGuid ParentVersion = ParentEmitter->GetExposedVersion().VersionGuid;
		TSharedPtr<FNiagaraEmitterHandleViewModel> NewHandleVM = Session.GetSystemViewModel()->AddEmitter(*ParentEmitter, ParentVersion);
		if (!NewHandleVM.IsValid())
		{
			OutError = FString::Printf(TEXT("Failed to add inherited emitter '%s' from '%s'."), *DesiredName.ToString(), *ParentEmitterPath);
			return nullptr;
		}

		NewHandleVM->SetName(DesiredName);
		return NewHandleVM;
	}

	bool DeleteEmitterByName(
		FScopedNiagaraEditSession& Session,
		FName EmitterName,
		FString& OutError)
	{
		TSharedPtr<FNiagaraEmitterHandleViewModel> HandleVM = Session.FindEmitterHandleViewModel(EmitterName);
		if (!HandleVM.IsValid())
		{
			OutError = FString::Printf(TEXT("Emitter '%s' was not found."), *EmitterName.ToString());
			return false;
		}

		Session.GetSystem().Modify();
		TSet<FGuid> IdsToDelete;
		IdsToDelete.Add(HandleVM->GetId());
		Session.GetSystemViewModel()->DeleteEmitters(IdsToDelete);
		return true;
	}

	void GetOrderedModuleItems(
		UNiagaraStackScriptItemGroup& ScriptGroup,
		TArray<UNiagaraStackModuleItem*>& OutModules)
	{
		OutModules.Reset();
		TArray<UNiagaraStackEntry*> Children;
		ScriptGroup.GetUnfilteredChildren(Children);
		for (UNiagaraStackEntry* Child : Children)
		{
			if (UNiagaraStackModuleItem* ModuleItem = Cast<UNiagaraStackModuleItem>(Child))
			{
				OutModules.Add(ModuleItem);
			}
		}
	}

	void CollectModuleInputs(
		UNiagaraStackModuleItem& ModuleItem,
		TArray<UNiagaraStackFunctionInput*>& OutInputs)
	{
		OutInputs.Reset();
		TSet<UNiagaraStackFunctionInput*> Seen;

		// Prefer the stack tree order so static switches and inline edit conditions precede gated inputs.
		GatherStackInputsStoppingAtDynamic(&ModuleItem, OutInputs, Seen);

		// Also pick up any inline inputs reported by ModuleItem that weren't in direct children.
		for (UNiagaraStackFunctionInput* InlineInput : ModuleItem.GetInlineParameterInputs())
		{
			if (InlineInput && !Seen.Contains(InlineInput))
			{
				Seen.Add(InlineInput);
				OutInputs.Add(InlineInput);
			}
		}
	}

	void CollectDynamicInputChildren(
		UNiagaraStackFunctionInput& DynamicInput,
		TArray<UNiagaraStackFunctionInput*>& OutChildren)
	{
		OutChildren.Reset();
		TSet<UNiagaraStackFunctionInput*> Seen;
		GatherStackInputsStoppingAtDynamic(&DynamicInput, OutChildren, Seen);
	}

	FString FormatNonExposedScriptVersion(const UNiagaraScript& Script, const FGuid& SelectedVersion)
	{
		if (!Script.IsVersioningEnabled() || !SelectedVersion.IsValid())
		{
			return FString();
		}
		if (SelectedVersion == Script.GetExposedVersion().VersionGuid)
		{
			return FString();
		}
		for (const FNiagaraAssetVersion& Ver : Script.GetAllAvailableVersions())
		{
			if (Ver.VersionGuid == SelectedVersion)
			{
				return FString::Printf(TEXT("%d.%d"), Ver.MajorVersion, Ver.MinorVersion);
			}
		}
		return SelectedVersion.ToString(EGuidFormats::DigitsWithHyphens);
	}

	bool ResolveScriptVersionGuid(const UNiagaraScript& Script, const FString& VersionSpec, FGuid& OutGuid, FString& OutError)
	{
		OutGuid = Script.GetExposedVersion().VersionGuid;
		if (VersionSpec.IsEmpty() || !Script.IsVersioningEnabled())
		{
			return true;
		}
		FGuid ParsedGuid;
		if (FGuid::Parse(VersionSpec, ParsedGuid))
		{
			for (const FNiagaraAssetVersion& Ver : Script.GetAllAvailableVersions())
			{
				if (Ver.VersionGuid == ParsedGuid)
				{
					OutGuid = ParsedGuid;
					return true;
				}
			}
		}
		int32 Major = 0;
		int32 Minor = 0;
		FString Left, Right;
		if (VersionSpec.Split(TEXT("."), &Left, &Right) && Left.IsNumeric() && Right.IsNumeric())
		{
			Major = FCString::Atoi(*Left);
			Minor = FCString::Atoi(*Right);
			for (const FNiagaraAssetVersion& Ver : Script.GetAllAvailableVersions())
			{
				if (Ver.MajorVersion == Major && Ver.MinorVersion == Minor)
				{
					OutGuid = Ver.VersionGuid;
					return true;
				}
			}
		}
		TArray<FString> Avail;
		for (const FNiagaraAssetVersion& Ver : Script.GetAllAvailableVersions())
		{
			Avail.Add(FString::Printf(TEXT("%d.%d"), Ver.MajorVersion, Ver.MinorVersion));
		}
		OutError = FString::Printf(TEXT("Unknown script version '%s' on '%s'. Available: [%s]"),
			*VersionSpec, *Script.GetName(), *FString::Join(Avail, TEXT(", ")));
		return false;
	}

	UNiagaraStackModuleItem* AddModuleAtIndex(
		UNiagaraStackScriptItemGroup& ScriptGroup,
		UNiagaraScript& ModuleScript,
		int32 TargetIndex,
		const FString& SuggestedName,
		FString& OutError,
		const FGuid& ScriptVersionGuid)
	{
		UNiagaraNodeOutput* OutputNode = ScriptGroup.GetScriptOutputNode();
		if (!OutputNode)
		{
			OutError = FString::Printf(TEXT("Script group '%s' has no output node."), *UsageToStageName(ScriptGroup.GetScriptUsage()));
			return nullptr;
		}
		if (UEdGraph* Graph = OutputNode->GetGraph())
		{
			Graph->Modify();
		}

		const FGuid TargetVersion = ScriptVersionGuid.IsValid() ? ScriptVersionGuid : ModuleScript.GetExposedVersion().VersionGuid;
		UNiagaraNodeFunctionCall* NewNode = FNiagaraStackGraphUtilities::AddScriptModuleToStack(
			&ModuleScript,
			*OutputNode,
			TargetIndex,
			SuggestedName,
			TargetVersion);
		if (!NewNode)
		{
			OutError = FString::Printf(TEXT("Failed to insert module '%s' into stage '%s'."),
				*ModuleScript.GetPathName(),
				*UsageToStageName(ScriptGroup.GetScriptUsage()));
			return nullptr;
		}

		// Preserve custom/remapped module display names (AddScriptModuleToStack calls SuggestName with bForceSuggestion=false,
		// which ignores names that differ from ModuleScript.GetName(), and SuggestName itself is unexported).
		if (!SuggestedName.IsEmpty() && !NewNode->GetFunctionName().Equals(SuggestedName, ESearchCase::CaseSensitive))
		{
			if (FStrProperty* NameProp = FindFProperty<FStrProperty>(UNiagaraNodeFunctionCall::StaticClass(), TEXT("FunctionDisplayName")))
			{
				TSet<FName> ExistingNames;
				if (UNiagaraGraph* NodeGraph = NewNode->GetNiagaraGraph())
				{
					TArray<UNiagaraNodeFunctionCall*> SiblingCalls;
					NodeGraph->GetNodesOfClass(SiblingCalls);
					for (const UNiagaraNodeFunctionCall* Sibling : SiblingCalls)
					{
						if (Sibling && Sibling != NewNode)
						{
							ExistingNames.Add(FName(*Sibling->GetFunctionName()));
						}
					}
				}
				const FString UniqueDisplayName = FNiagaraUtilities::GetUniqueName(FName(*SuggestedName), ExistingNames).ToString();
				NewNode->Modify();
				NameProp->SetPropertyValue_InContainer(NewNode, UniqueDisplayName);
			}
		}

		ScriptGroup.RefreshChildren();

		TArray<UNiagaraStackModuleItem*> Modules;
		GetOrderedModuleItems(ScriptGroup, Modules);
		for (UNiagaraStackModuleItem* ModuleItem : Modules)
		{
			if (ModuleItem && &ModuleItem->GetModuleNode() == NewNode)
			{
				InitializeNewModuleInputs(*ModuleItem);
				return ModuleItem;
			}
		}

		OutError = FString::Printf(TEXT("Inserted module '%s' but could not locate its stack item."), *ModuleScript.GetName());
		return nullptr;
	}

	UNiagaraStackModuleItem* AddSetParametersModuleAtIndex(
		UNiagaraStackScriptItemGroup& ScriptGroup,
		const TArray<FNiagaraVariable>& Variables,
		const TArray<FString>& DefaultValues,
		int32 TargetIndex,
		FString& OutError)
	{
		UNiagaraNodeOutput* OutputNode = ScriptGroup.GetScriptOutputNode();
		if (!OutputNode)
		{
			OutError = FString::Printf(TEXT("Script group '%s' has no output node."), *UsageToStageName(ScriptGroup.GetScriptUsage()));
			return nullptr;
		}
		if (UEdGraph* Graph = OutputNode->GetGraph())
		{
			Graph->Modify();
		}

		UNiagaraNodeAssignment* AssignmentNode = FNiagaraStackGraphUtilities::AddParameterModuleToStack(
			Variables,
			*OutputNode,
			TargetIndex,
			DefaultValues);
		if (!AssignmentNode)
		{
			OutError = FString::Printf(TEXT("Failed to insert set-params module into stage '%s'."),
				*UsageToStageName(ScriptGroup.GetScriptUsage()));
			return nullptr;
		}

		ScriptGroup.RefreshChildren();

		TArray<UNiagaraStackModuleItem*> Modules;
		GetOrderedModuleItems(ScriptGroup, Modules);
		for (UNiagaraStackModuleItem* ModuleItem : Modules)
		{
			if (ModuleItem && &ModuleItem->GetModuleNode() == AssignmentNode)
			{
				return ModuleItem;
			}
		}

		OutError = TEXT("Inserted set-params module but could not locate its stack item.");
		return nullptr;
	}

	void CollectInheritedModuleGuids(
		const FVersionedNiagaraEmitterData& EmitterData,
		ENiagaraScriptUsage Usage,
		const FGuid& UsageId,
		TSet<FGuid>& OutGuids)
	{
		OutGuids.Reset();
		const FVersionedNiagaraEmitter Parent = EmitterData.GetParent();
		if (!Parent.Emitter)
		{
			return;
		}
		const FVersionedNiagaraEmitterData* ParentData = Parent.GetEmitterData();
		if (!ParentData)
		{
			return;
		}
		UNiagaraScriptSource* ParentSource = Cast<UNiagaraScriptSource>(ParentData->GraphSource);
		UNiagaraGraph* ParentGraph = ParentSource ? ParentSource->NodeGraph : nullptr;
		if (!ParentGraph)
		{
			return;
		}
		UNiagaraNodeOutput* ParentOutput = ParentGraph->FindEquivalentOutputNode(Usage, UsageId);
		if (!ParentOutput)
		{
			return;
		}

		// Walk upstream along parameter-map pins (exported UNiagaraNode::IsParameterMapPin) to find all parent module GUIDs.
		TSet<const UEdGraphNode*> Visited;
		TArray<const UNiagaraNode*> Stack;
		Stack.Add(ParentOutput);
		while (Stack.Num() > 0)
		{
			const UNiagaraNode* Cur = Compat::PopNoShrink(Stack);
			if (!Cur || Visited.Contains(Cur))
			{
				continue;
			}
			Visited.Add(Cur);

			if (const UNiagaraNodeFunctionCall* FuncNode = Cast<UNiagaraNodeFunctionCall>(Cur))
			{
				OutGuids.Add(FuncNode->NodeGuid);
			}

			for (const UEdGraphPin* Pin : Cur->Pins)
			{
				if (Pin && Pin->Direction == EGPD_Input && Cur->IsParameterMapPin(Pin))
				{
					for (const UEdGraphPin* Linked : Pin->LinkedTo)
					{
						if (Linked)
						{
							if (const UNiagaraNode* Upstream = Cast<UNiagaraNode>(Linked->GetOwningNode()))
							{
								Stack.Add(Upstream);
							}
						}
					}
				}
			}
		}
	}

	bool MoveModuleToIndex(
		UNiagaraStackScriptItemGroup& ScriptGroup,
		UNiagaraStackModuleItem& ModuleItem,
		int32 DesiredIndex,
		FString& OutError)
	{
		TArray<UNiagaraStackModuleItem*> Current;
		GetOrderedModuleItems(ScriptGroup, Current);

		int32 CurrentIdx = INDEX_NONE;
		for (int32 Idx = 0; Idx < Current.Num(); ++Idx)
		{
			if (Current[Idx] == &ModuleItem)
			{
				CurrentIdx = Idx;
				break;
			}
		}
		if (CurrentIdx == INDEX_NONE)
		{
			OutError = FString::Printf(TEXT("Module '%s' was not found in target script group."), *ModuleItem.GetModuleNode().GetFunctionName());
			return false;
		}

		DesiredIndex = FMath::Clamp(DesiredIndex, 0, FMath::Max(0, Current.Num() - 1));
		if (CurrentIdx == DesiredIndex)
		{
			return true;
		}

		// Headless drag-drop op: do NOT call Construct() so no Slate decorator window is created.
		TSharedRef<FNiagaraStackEntryDragDropOp> DragOp = MakeShared<FNiagaraStackEntryDragDropOp>(
			TArray<UNiagaraStackEntry*>{ &ModuleItem });

		UNiagaraStackEntry* TargetEntry = nullptr;
		EItemDropZone DropZone = EItemDropZone::BelowItem;
		if (DesiredIndex == 0)
		{
			TargetEntry = &ScriptGroup;
			DropZone = EItemDropZone::BelowItem;
		}
		else if (DesiredIndex < CurrentIdx)
		{
			TargetEntry = Current[DesiredIndex];
			DropZone = EItemDropZone::AboveItem;
		}
		else
		{
			TargetEntry = Current[DesiredIndex];
			DropZone = EItemDropZone::BelowItem;
		}

		const UNiagaraStackEntry::FDropRequest Req(
			DragOp,
			DropZone,
			UNiagaraStackEntry::EDragOptions::None,
			UNiagaraStackEntry::EDropOptions::Overview);

		TOptional<UNiagaraStackEntry::FDropRequestResponse> CanDropRes = TargetEntry->CanDrop(Req);
		if (!CanDropRes.IsSet() || !CanDropRes->DropZone.IsSet())
		{
			OutError = FString::Printf(
				TEXT("Cannot move module '%s' from index %d to %d: %s"),
				*ModuleItem.GetModuleNode().GetFunctionName(),
				CurrentIdx,
				DesiredIndex,
				CanDropRes.IsSet() ? *CanDropRes->DropMessage.ToString() : TEXT("drop rejected by stack group"));
			return false;
		}

		TargetEntry->Drop(Req);
		ScriptGroup.RefreshChildren();
		return true;
	}

	bool DeleteModuleSafe(
		UNiagaraStackModuleItem& ModuleItem,
		const TSet<FGuid>* InheritedGuids,
		FString& OutError)
	{
		const bool bIsInherited = (InheritedGuids && InheritedGuids->Contains(ModuleItem.GetModuleNode().NodeGuid))
			|| ModuleItem.GetIsInherited()
			|| !ModuleItem.CanMoveAndDelete();
		if (bIsInherited)
		{
			OutError = FString::Printf(
				TEXT("Module '%s' is inherited or locked and cannot be deleted."),
				*ModuleItem.GetModuleNode().GetFunctionName());
			return false;
		}
		ModuleItem.Delete();
		return true;
	}

	namespace
	{
		// Strictly exported local equivalent of unexported FNiagaraStackGraphUtilities::ResetGraphForOutput.
		bool ResetGraphForOutputExported(UNiagaraGraph& Graph, ENiagaraScriptUsage Usage, const FGuid& UsageId, FString& OutError)
		{
			Graph.Modify();

			UNiagaraNodeOutput* OutputNode = Graph.FindEquivalentOutputNode(Usage, UsageId);
			if (!OutputNode)
			{
				FGraphNodeCreator<UNiagaraNodeOutput> OutCreator(Graph);
				OutputNode = OutCreator.CreateNode(false);
				OutputNode->SetUsage(Usage);
				OutputNode->SetUsageId(UsageId);
				OutputNode->Outputs.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetParameterMapDef(), TEXT("Out")));
				OutCreator.Finalize();
			}

			UEdGraphPin* OutputInputPin = nullptr;
			for (UEdGraphPin* Pin : OutputNode->Pins)
			{
				if (Pin && Pin->Direction == EGPD_Input && OutputNode->IsParameterMapPin(Pin))
				{
					OutputInputPin = Pin;
					break;
				}
			}
			if (!OutputInputPin)
			{
				OutError = TEXT("Created UNiagaraNodeOutput lacks a ParameterMap input pin.");
				return false;
			}

			FGraphNodeCreator<UNiagaraNodeInput> InCreator(Graph);
			UNiagaraNodeInput* InputNode = InCreator.CreateNode(false);
			InputNode->Input = FNiagaraVariable(FNiagaraTypeDefinition::GetParameterMapDef(), TEXT("InputMap"));
			InputNode->Usage = ENiagaraInputNodeUsage::Parameter;
			InCreator.Finalize();

			UEdGraphPin* InputOutputPin = nullptr;
			for (UEdGraphPin* Pin : InputNode->Pins)
			{
				if (Pin && Pin->Direction == EGPD_Output && InputNode->IsParameterMapPin(Pin))
				{
					InputOutputPin = Pin;
					break;
				}
			}
			if (!InputOutputPin)
			{
				OutError = TEXT("Created UNiagaraNodeInput lacks a ParameterMap output pin.");
				return false;
			}

			OutputInputPin->BreakAllPinLinks(true);
			OutputInputPin->MakeLinkTo(InputOutputPin);
			OutputNode->PinConnectionListChanged(OutputInputPin);
			InputNode->PinConnectionListChanged(InputOutputPin);
			return true;
		}
	}

	bool AddEventHandler(
		FNiagaraEmitterHandleViewModel& EmitterHandleVM,
		FNiagaraEventScriptProperties& InOutProps,
		FString& OutError)
	{
		FNiagaraEmitterHandle* Handle = EmitterHandleVM.GetEmitterHandle();
		if (!Handle || !Handle->GetInstance().Emitter)
		{
			OutError = TEXT("Emitter handle is invalid when adding event handler.");
			return false;
		}

		TSharedRef<FNiagaraEmitterViewModel> EmitterVM = EmitterHandleVM.GetEmitterViewModel();
		FVersionedNiagaraEmitter VersionedEmitter = Handle->GetInstance();

		FNiagaraSystemUpdateContext UpdateCtx;
		UpdateCtx.SetDestroyOnAdd(true);
		UpdateCtx.Add(VersionedEmitter, true);

		EmitterVM->AddEventHandler(InOutProps, /*bResetGraphForOutput=*/true);
		if (!InOutProps.Script)
		{
			OutError = TEXT("AddEventHandler did not create an event script.");
			return false;
		}

		VersionedEmitter.Emitter->OnPropertiesChanged().Broadcast();
		if (UNiagaraStackViewModel* StackVM = EmitterHandleVM.GetEmitterStackViewModel())
		{
			if (UNiagaraStackEntry* Root = StackVM->GetRootEntry())
			{
				Root->RefreshChildren();
			}
		}
		return true;
	}

	bool IsEventHandlerInherited(const UNiagaraStackScriptItemGroup& EventGroup)
	{
		if (const UNiagaraStackEventScriptItemGroup* EvGroup = Cast<UNiagaraStackEventScriptItemGroup>(&EventGroup))
		{
			return EvGroup->GetIsInherited();
		}
		return false;
	}

	bool IsSimulationStageInherited(const UNiagaraStackScriptItemGroup& SimStageGroup)
	{
		if (const UNiagaraStackSimulationStageGroup* StageGroup = Cast<UNiagaraStackSimulationStageGroup>(&SimStageGroup))
		{
			return StageGroup->GetIsInherited();
		}
		return false;
	}

	bool DeleteEventHandlerSafe(UNiagaraStackScriptItemGroup& EventGroup, FString& OutError)
	{
		UNiagaraStackEventScriptItemGroup* EvGroup = Cast<UNiagaraStackEventScriptItemGroup>(&EventGroup);
		if (!EvGroup)
		{
			OutError = TEXT("Target group is not a UNiagaraStackEventScriptItemGroup.");
			return false;
		}
		if (EvGroup->GetIsInherited())
		{
			OutError = TEXT("Inherited event handler cannot be deleted.");
			return false;
		}
		FText Reason;
		if (!EvGroup->TestCanDeleteWithMessage(Reason))
		{
			OutError = FString::Printf(TEXT("Event handler cannot be deleted: %s"), *Reason.ToString());
			return false;
		}
		EvGroup->Delete();
		return true;
	}

	bool DeleteSimulationStageSafe(UNiagaraStackScriptItemGroup& SimStageGroup, FString& OutError)
	{
		UNiagaraStackSimulationStageGroup* StageGroup = Cast<UNiagaraStackSimulationStageGroup>(&SimStageGroup);
		if (!StageGroup)
		{
			OutError = TEXT("Target group is not a UNiagaraStackSimulationStageGroup.");
			return false;
		}
		if (StageGroup->GetIsInherited())
		{
			OutError = TEXT("Inherited simulation stage cannot be deleted.");
			return false;
		}
		FText Reason;
		if (!StageGroup->TestCanDeleteWithMessage(Reason))
		{
			OutError = FString::Printf(TEXT("Simulation stage cannot be deleted: %s"), *Reason.ToString());
			return false;
		}
		StageGroup->Delete();
		return true;
	}

	UNiagaraSimulationStageGeneric* AddSimulationStage(
		FNiagaraEmitterHandleViewModel& EmitterHandleVM,
		FName StageName,
		FString& OutError)
	{
		FNiagaraEmitterHandle* Handle = EmitterHandleVM.GetEmitterHandle();
		if (!Handle)
		{
			OutError = TEXT("Null emitter handle when creating simulation stage.");
			return nullptr;
		}
		FVersionedNiagaraEmitter VersionedEmitter = Handle->GetInstance();
		FVersionedNiagaraEmitterData* EmitterData = Handle->GetEmitterData();
		if (!VersionedEmitter.Emitter || !EmitterData)
		{
			OutError = TEXT("Missing emitter data when creating simulation stage.");
			return nullptr;
		}
		UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(EmitterData->GraphSource);
		UNiagaraGraph* Graph = Source ? Source->NodeGraph : nullptr;
		if (!Source || !Graph)
		{
			OutError = TEXT("Emitter lacks a UNiagaraScriptSource/UNiagaraGraph.");
			return nullptr;
		}

		FNiagaraSystemUpdateContext UpdateCtx;
		UpdateCtx.SetDestroyOnAdd(true);
		UpdateCtx.Add(VersionedEmitter, true);

		// Create new objects and wire Stage->Script BEFORE setting RF_Transactional so Undo rollback
		// never observes a live simulation stage with a null Script pointer.
		UNiagaraSimulationStageGeneric* Stage = NewObject<UNiagaraSimulationStageGeneric>(
			VersionedEmitter.Emitter,
			UNiagaraSimulationStageGeneric::StaticClass(),
			NAME_None,
			RF_NoFlags);
		Stage->SimulationStageName = StageName.IsNone() ? FName(TEXT("SimulationStage")) : StageName;
		Stage->Script = NewObject<UNiagaraScript>(
			Stage,
			MakeUniqueObjectName(Stage, UNiagaraScript::StaticClass(), TEXT("SimulationStage")),
			RF_NoFlags);
		Stage->Script->SetUsage(ENiagaraScriptUsage::ParticleSimulationStageScript);
		Stage->Script->SetUsageId(Stage->GetMergeId());
		Stage->Script->SetLatestSource(Source);
		Stage->SetFlags(RF_Transactional);
		Stage->Script->SetFlags(RF_Transactional);

		VersionedEmitter.Emitter->Modify();
		VersionedEmitter.Emitter->AddSimulationStage(Stage, VersionedEmitter.Version);

		if (!ResetGraphForOutputExported(*Graph, ENiagaraScriptUsage::ParticleSimulationStageScript, Stage->Script->GetUsageId(), OutError))
		{
			return nullptr;
		}

		VersionedEmitter.Emitter->OnPropertiesChanged().Broadcast();
		if (UNiagaraStackViewModel* StackVM = EmitterHandleVM.GetEmitterStackViewModel())
		{
			if (UNiagaraStackEntry* Root = StackVM->GetRootEntry())
			{
				Root->RefreshChildren();
			}
		}
		return Stage;
	}

	bool MoveSimulationStageToIndex(
		FNiagaraEmitterHandleViewModel& EmitterHandleVM,
		UNiagaraSimulationStageBase& Stage,
		int32 DesiredFinalIndex,
		FString& OutError)
	{
		FNiagaraEmitterHandle* Handle = EmitterHandleVM.GetEmitterHandle();
		if (!Handle || !Handle->GetInstance().Emitter || !Handle->GetEmitterData())
		{
			OutError = TEXT("Invalid emitter handle when moving simulation stage.");
			return false;
		}
		const TArray<UNiagaraSimulationStageBase*>& Stages = Handle->GetEmitterData()->GetSimulationStages();
		const int32 CurrentIdx = Stages.IndexOfByKey(&Stage);
		if (CurrentIdx == INDEX_NONE)
		{
			OutError = FString::Printf(TEXT("Simulation stage '%s' not found on emitter."), *Stage.SimulationStageName.ToString());
			return false;
		}
		DesiredFinalIndex = FMath::Clamp(DesiredFinalIndex, 0, FMath::Max(0, Stages.Num() - 1));
		if (CurrentIdx == DesiredFinalIndex)
		{
			return true;
		}

		// MoveSimulationStageToIndex does NOT call Modify() and expects a pre-removal slot index!
		Handle->GetInstance().Emitter->Modify();
		const int32 InsertIndex = (DesiredFinalIndex > CurrentIdx) ? (DesiredFinalIndex + 1) : DesiredFinalIndex;
		Handle->GetInstance().Emitter->MoveSimulationStageToIndex(&Stage, InsertIndex, Handle->GetInstance().Version);

		if (UNiagaraStackViewModel* StackVM = EmitterHandleVM.GetEmitterStackViewModel())
		{
			if (UNiagaraStackEntry* Root = StackVM->GetRootEntry())
			{
				Root->RefreshChildren();
			}
		}
		return true;
	}

	UNiagaraNodeAssignment* GetAssignmentNode(const UNiagaraStackModuleItem& ModuleItem)
	{
		return Cast<UNiagaraNodeAssignment>(&ModuleItem.GetModuleNode());
	}

	bool StageNameToUsage(const FString& StageName, ENiagaraScriptUsage& OutUsage)
	{
		if (StageName.Equals(TEXT("SystemSpawn"), ESearchCase::IgnoreCase) || StageName.Equals(TEXT("SystemSpawnScript"), ESearchCase::IgnoreCase))
		{
			OutUsage = ENiagaraScriptUsage::SystemSpawnScript;
			return true;
		}
		if (StageName.Equals(TEXT("SystemUpdate"), ESearchCase::IgnoreCase) || StageName.Equals(TEXT("SystemUpdateScript"), ESearchCase::IgnoreCase))
		{
			OutUsage = ENiagaraScriptUsage::SystemUpdateScript;
			return true;
		}
		if (StageName.Equals(TEXT("EmitterSpawn"), ESearchCase::IgnoreCase) || StageName.Equals(TEXT("EmitterSpawnScript"), ESearchCase::IgnoreCase))
		{
			OutUsage = ENiagaraScriptUsage::EmitterSpawnScript;
			return true;
		}
		if (StageName.Equals(TEXT("EmitterUpdate"), ESearchCase::IgnoreCase) || StageName.Equals(TEXT("EmitterUpdateScript"), ESearchCase::IgnoreCase))
		{
			OutUsage = ENiagaraScriptUsage::EmitterUpdateScript;
			return true;
		}
		if (StageName.Equals(TEXT("ParticleSpawn"), ESearchCase::IgnoreCase) || StageName.Equals(TEXT("ParticleSpawnScript"), ESearchCase::IgnoreCase))
		{
			OutUsage = ENiagaraScriptUsage::ParticleSpawnScript;
			return true;
		}
		if (StageName.Equals(TEXT("ParticleUpdate"), ESearchCase::IgnoreCase) || StageName.Equals(TEXT("ParticleUpdateScript"), ESearchCase::IgnoreCase))
		{
			OutUsage = ENiagaraScriptUsage::ParticleUpdateScript;
			return true;
		}
		return false;
	}

	FString UsageToStageName(ENiagaraScriptUsage Usage)
	{
		switch (Usage)
		{
		case ENiagaraScriptUsage::SystemSpawnScript: return TEXT("SystemSpawn");
		case ENiagaraScriptUsage::SystemUpdateScript: return TEXT("SystemUpdate");
		case ENiagaraScriptUsage::EmitterSpawnScript: return TEXT("EmitterSpawn");
		case ENiagaraScriptUsage::EmitterUpdateScript: return TEXT("EmitterUpdate");
		case ENiagaraScriptUsage::ParticleSpawnScript: return TEXT("ParticleSpawn");
		case ENiagaraScriptUsage::ParticleSpawnScriptInterpolated: return TEXT("ParticleSpawnInterpolated");
		case ENiagaraScriptUsage::ParticleUpdateScript: return TEXT("ParticleUpdate");
		case ENiagaraScriptUsage::ParticleEventScript: return TEXT("ParticleEvent");
		case ENiagaraScriptUsage::ParticleSimulationStageScript: return TEXT("SimulationStage");
		case ENiagaraScriptUsage::ParticleGPUComputeScript: return TEXT("ParticleGPUCompute");
		default: return TEXT("UnknownStage");
		}
	}

	bool IsSystemStage(ENiagaraScriptUsage Usage)
	{
		return Usage == ENiagaraScriptUsage::SystemSpawnScript || Usage == ENiagaraScriptUsage::SystemUpdateScript;
	}

	bool ResolveScriptAsset(
		const FString& PathOrShortName,
		ENiagaraScriptUsage ExpectedUsage,
		UNiagaraScript*& OutScript,
		FString& OutError,
		UNiagaraSystem* ContextSystem)
	{
		OutScript = nullptr;
		if (PathOrShortName.IsEmpty())
		{
			OutError = TEXT("Script path or name cannot be empty.");
			return false;
		}

		// 0. Check embedded Scratch Pad scripts on ContextSystem first ("scratch-pad/Name" or short name).
		if (ContextSystem)
		{
			if (UNiagaraScript* Scratch = ScratchPad::FindScratchPadScript(*ContextSystem, PathOrShortName))
			{
				if (Scratch->GetUsage() == ExpectedUsage)
				{
					OutScript = Scratch;
					return true;
				}
				if (PathOrShortName.StartsWith(TEXT("scratch-pad/"), ESearchCase::IgnoreCase))
				{
					OutError = FString::Printf(TEXT("Scratch pad script '%s' has wrong usage for this slot."), *PathOrShortName);
					return false;
				}
			}
			else if (PathOrShortName.StartsWith(TEXT("scratch-pad/"), ESearchCase::IgnoreCase))
			{
				OutError = FString::Printf(TEXT("Scratch pad script '%s' was not found on system '%s'."), *PathOrShortName, *ContextSystem->GetName());
				return false;
			}
		}

		// 1. Direct full object path load.
		if (PathOrShortName.StartsWith(TEXT("/")))
		{
			UNiagaraScript* Loaded = LoadObject<UNiagaraScript>(nullptr, *PathOrShortName);
			if (!Loaded)
			{
				// Allow package path without ".AssetName" suffix.
				const FString ShortAssetName = FPackageName::GetLongPackageAssetName(PathOrShortName);
				const FString FullPath = FString::Printf(TEXT("%s.%s"), *PathOrShortName, *ShortAssetName);
				Loaded = LoadObject<UNiagaraScript>(nullptr, *FullPath);
			}
			if (!Loaded)
			{
				OutError = FString::Printf(TEXT("Could not load Niagara script at '%s'."), *PathOrShortName);
				return false;
			}
			// Never allow a cross-package reference to a private embedded script (e.g. another System's or Emitter's
			// ScratchPad/ParentScratchPad), which compiles in-memory but fails SavePackage ("Illegal reference to private object").
			const bool bIsPrivateSubobject =
				!Loaded->HasAnyFlags(RF_Public)
				|| Loaded->GetOuter() != Loaded->GetOutermost()
				|| Loaded->GetTypedOuter<UNiagaraSystem>() != nullptr
				|| Loaded->GetTypedOuter<UNiagaraEmitter>() != nullptr;
			const bool bSamePackage = ContextSystem && (Loaded->GetOutermost() == ContextSystem->GetOutermost());
			if (bIsPrivateSubobject && !bSamePackage)
			{
				OutError = FString::Printf(
					TEXT("Refusing to reference private embedded Niagara script '%s' from another package (saving would fail with 'Illegal reference to private object'). Define it as a local (scratch-pad `%s` ...) and use `:script \"scratch-pad/%s\"` instead."),
					*Loaded->GetPathName(),
					*Loaded->GetName(),
					*Loaded->GetName());
				return false;
			}
			if (Loaded->GetUsage() != ExpectedUsage)
			{
				OutError = FString::Printf(TEXT("Script '%s' has wrong usage for this slot."), *Loaded->GetPathName());
				return false;
			}
			OutScript = Loaded;
			return true;
		}

		// 2. Short-name search via AssetRegistry across /Niagara and /Game (exact normalized name match).
		auto NormalizeName = [](const FString& In) -> FString
		{
			FString Out;
			Out.Reserve(In.Len());
			for (TCHAR Ch : In)
			{
				if (FChar::IsAlnum(Ch))
				{
					Out.AppendChar(FChar::ToLower(Ch));
				}
			}
			return Out;
		};

		const FString TargetNorm = NormalizeName(PathOrShortName);
		FAssetRegistryModule& AssetRegistryModule = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		FARFilter Filter;
		Filter.ClassPaths.Add(UNiagaraScript::StaticClass()->GetClassPathName());
		Filter.bRecursivePaths = true;
		Filter.PackagePaths.Add(FName(TEXT("/Niagara")));
		Filter.PackagePaths.Add(FName(TEXT("/Game")));

		TArray<FAssetData> Assets;
		AssetRegistryModule.Get().GetAssets(Filter, Assets);

		TArray<FAssetData> ExactMatches;
		TArray<FAssetData> ExposedMatches;
		for (const FAssetData& Data : Assets)
		{
			const FString AssetName = Data.AssetName.ToString();
			if (!AssetName.Equals(PathOrShortName, ESearchCase::IgnoreCase)
				&& NormalizeName(AssetName) != TargetNorm)
			{
				continue;
			}

			// Filter by Usage tag when available before loading.
			FString UsageTag;
			if (Data.GetTagValue(FName(TEXT("Usage")), UsageTag))
			{
				const bool bMatchesModule = (ExpectedUsage == ENiagaraScriptUsage::Module && UsageTag.Contains(TEXT("Module")));
				const bool bMatchesDI = (ExpectedUsage == ENiagaraScriptUsage::DynamicInput && UsageTag.Contains(TEXT("DynamicInput")));
				if (!bMatchesModule && !bMatchesDI)
				{
					continue;
				}
			}

			ExactMatches.Add(Data);
			FString VisibilityTag;
			if (Data.GetTagValue(FName(TEXT("LibraryVisibility")), VisibilityTag) && VisibilityTag.Contains(TEXT("Library")))
			{
				ExposedMatches.Add(Data);
			}
		}

		const TArray<FAssetData>& Pool = ExposedMatches.Num() > 0 ? ExposedMatches : ExactMatches;
		TArray<UNiagaraScript*> ValidCandidates;
		for (const FAssetData& Candidate : Pool)
		{
			if (UNiagaraScript* Script = Cast<UNiagaraScript>(Candidate.GetAsset()))
			{
				if (Script->GetUsage() == ExpectedUsage)
				{
					ValidCandidates.AddUnique(Script);
				}
			}
		}

		if (ValidCandidates.Num() == 1)
		{
			OutScript = ValidCandidates[0];
			return true;
		}
		if (ValidCandidates.Num() > 1)
		{
			TArray<FString> Paths;
			for (UNiagaraScript* Cand : ValidCandidates)
			{
				Paths.Add(Cand->GetPathName());
			}
			Paths.Sort();
			OutError = FString::Printf(
				TEXT("Ambiguous script name '%s'. Specify :script explicitly from: [%s]"),
				*PathOrShortName,
				*FString::Join(Paths, TEXT(", ")));
			return false;
		}

		OutError = FString::Printf(TEXT("No Niagara script matching '%s' was found under /Niagara or /Game."), *PathOrShortName);
		return false;
	}

	UClass* ResolveSubclassByName(const FString& ClassPathOrName, UClass* BaseClass)
	{
		if (ClassPathOrName.IsEmpty() || !BaseClass)
		{
			return nullptr;
		}
		if (ClassPathOrName.StartsWith(TEXT("/")))
		{
			if (!ClassPathOrName.StartsWith(TEXT("/Script/")))
			{
				return nullptr;
			}
			UClass* Loaded = FindObject<UClass>(nullptr, *ClassPathOrName);
			if (!Loaded)
			{
				Loaded = LoadObject<UClass>(nullptr, *ClassPathOrName, nullptr, LOAD_Quiet | LOAD_NoWarn);
			}
			return (Loaded && Loaded->IsChildOf(BaseClass)) ? Loaded : nullptr;
		}
		for (TObjectIterator<UClass> It; It; ++It)
		{
			UClass* Candidate = *It;
			if (!Candidate || !Candidate->IsChildOf(BaseClass) || Candidate->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated))
			{
				continue;
			}
			const FString Name = Candidate->GetName();
			if (Name.Equals(ClassPathOrName, ESearchCase::IgnoreCase)
				|| (TEXT("U") + Name).Equals(ClassPathOrName, ESearchCase::IgnoreCase)
				|| Candidate->GetPathName().Equals(ClassPathOrName, ESearchCase::IgnoreCase))
			{
				return Candidate;
			}
		}
		return nullptr;
	}

	int32 CountCurrentCompileErrors(UNiagaraSystem& System)
	{
		TArray<TPair<FString, UNiagaraScript*>> Scripts;
		GatherCompilableScripts(System, Scripts);

		int32 ErrorCount = 0;
		for (const TPair<FString, UNiagaraScript*>& Pair : Scripts)
		{
			const FNiagaraVMExecutableData& ExecData = Pair.Value->GetVMExecutableData();
			if (ExecData.LastCompileStatus == ENiagaraScriptCompileStatus::NCS_Error)
			{
				int32 ScriptEventErrors = 0;
				for (const FNiagaraCompileEvent& Event : ExecData.LastCompileEvents)
				{
					if (Event.Severity == FNiagaraCompileEventSeverity::Error)
					{
						++ScriptEventErrors;
					}
				}
				ErrorCount += FMath::Max(1, ScriptEventErrors);
			}
		}
		return ErrorCount;
	}

	bool HasAnyGpuEmitter(const UNiagaraSystem& System)
	{
		for (const FNiagaraEmitterHandle& Handle : System.GetEmitterHandles())
		{
			if (!Handle.GetIsEnabled() || IsStatelessEmitter(Handle))
			{
				continue;
			}
			if (const FVersionedNiagaraEmitterData* Data = Handle.GetEmitterData())
			{
				if (Data->SimTarget == ENiagaraSimTarget::GPUComputeSim)
				{
					return true;
				}
			}
		}
		return false;
	}

	bool IsGpuEmitter(const UNiagaraEmitter& Emitter)
	{
		if (const FVersionedNiagaraEmitterData* Data = Emitter.GetLatestEmitterData())
		{
			return Data->SimTarget == ENiagaraSimTarget::GPUComputeSim;
		}
		return false;
	}

	bool IsGpuOnlyStandaloneScript(const UNiagaraScript& Script)
	{
		if (!Script.IsStandaloneScript())
		{
			return false;
		}
#if WITH_EDITORONLY_DATA
		if (const FVersionedNiagaraScriptData* ScriptData = Script.GetLatestScriptData())
		{
			constexpr int32 GpuOnlyUsageMask =
				(1 << static_cast<int32>(ENiagaraScriptUsage::ParticleSimulationStageScript))
				| (1 << static_cast<int32>(ENiagaraScriptUsage::ParticleGPUComputeScript));
			if (ScriptData->ModuleUsageBitmask != 0 && (ScriptData->ModuleUsageBitmask & ~GpuOnlyUsageMask) == 0)
			{
				return true;
			}
		}
#endif
		const UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(Script.GetLatestSource());
		const UNiagaraGraph* Graph = Source ? Source->NodeGraph : nullptr;
		if (!Graph)
		{
			return false;
		}
		const UEdGraphSchema_Niagara* Schema = GetDefault<UEdGraphSchema_Niagara>();
		for (const UEdGraphNode* Node : Graph->Nodes)
		{
			if (!Node)
			{
				continue;
			}
			if (const UNiagaraNodeFunctionCall* CallNode = Cast<UNiagaraNodeFunctionCall>(Node))
			{
				if (!CallNode->FunctionScript && CallNode->Signature.IsValid()
					&& CallNode->Signature.bSupportsGPU && !CallNode->Signature.bSupportsCPU)
				{
					return true;
				}
			}
			if (Schema)
			{
				for (const UEdGraphPin* Pin : Node->Pins)
				{
					if (!Pin) continue;
					const FNiagaraTypeDefinition TypeDef = Schema->PinToTypeDefinition(Pin);
					if (TypeDef.IsDataInterface())
					{
						if (const UClass* DIClass = TypeDef.GetClass())
						{
							if (const UNiagaraDataInterface* CDO = Cast<UNiagaraDataInterface>(DIClass->GetDefaultObject()))
							{
								if (CDO->CanExecuteOnTarget(ENiagaraSimTarget::GPUComputeSim)
									&& !CDO->CanExecuteOnTarget(ENiagaraSimTarget::CPUSim))
								{
									return true;
								}
							}
						}
					}
				}
			}
		}
		return false;
	}

	int32 CountCurrentEmitterCompileErrors(UNiagaraEmitter& Emitter)
	{
		int32 ErrorCount = 0;
		if (FVersionedNiagaraEmitterData* Data = Emitter.GetLatestEmitterData())
		{
			TArray<UNiagaraScript*> Scripts;
			Data->GetScripts(Scripts, /*bCompilableOnly=*/true, /*bEnabledOnly=*/true);
			for (UNiagaraScript* Script : Scripts)
			{
				if (!Script) continue;
				const FNiagaraVMExecutableData& ExecData = Script->GetVMExecutableData();
				int32 ScriptErrs = 0;
				for (const FNiagaraCompileEvent& Ev : ExecData.LastCompileEvents)
				{
					if (Ev.Severity == FNiagaraCompileEventSeverity::Error)
					{
						++ScriptErrs;
					}
				}
				if (ExecData.LastCompileStatus == ENiagaraScriptCompileStatus::NCS_Error && ScriptErrs == 0)
				{
					ScriptErrs = 1;
				}
				ErrorCount += ScriptErrs;
			}
		}
		return ErrorCount;
	}

	int32 CountCurrentScriptCompileErrors(UNiagaraScript& Script)
	{
		const FNiagaraVMExecutableData& ExecData = Script.GetVMExecutableData();
		const bool bGpuOnly = IsGpuOnlyStandaloneScript(Script);
		int32 ScriptErrs = 0;
		bool bSkippedGpuOnlyVmError = false;
#if WITH_EDITORONLY_DATA
		const bool bHasHlslTranslation = !ExecData.LastHlslTranslation.IsEmpty();
#else
		const bool bHasHlslTranslation = true;
#endif
		for (const FNiagaraCompileEvent& Ev : ExecData.LastCompileEvents)
		{
			if (Ev.Severity == FNiagaraCompileEventSeverity::Error)
			{
				if (bGpuOnly && IsVectorVmBackendFailureEvent(Ev) && bHasHlslTranslation)
				{
					bSkippedGpuOnlyVmError = true;
					continue;
				}
				++ScriptErrs;
			}
		}
		if (!bSkippedGpuOnlyVmError && ExecData.LastCompileStatus == ENiagaraScriptCompileStatus::NCS_Error && ScriptErrs == 0)
		{
			ScriptErrs = 1;
		}
		return ScriptErrs;
	}

	void CompileSystemSynchronously(
		UNiagaraSystem& System,
		bool bWaitForGPUShaders,
		bool bForce,
		FNiagaraDslCompileResult& OutResult)
	{
		OutResult = FNiagaraDslCompileResult();

		System.RequestCompile(bForce);

		// Loop guards against RequestPendingForcedRetry inside QueryCompileComplete.
		constexpr int32 MaxCompilePasses = 4;
		for (int32 Pass = 0; Pass < MaxCompilePasses; ++Pass)
		{
			if (!System.NeedsRequestCompile() && !System.HasOutstandingCompilationRequests(/*bIncludingGPUShaders=*/false))
			{
				break;
			}
			if (System.NeedsRequestCompile())
			{
				System.RequestCompile(false);
			}
			System.WaitForCompilationComplete(/*bIncludingGPUShaders=*/false, /*bShowProgress=*/false);
		}

		if (bWaitForGPUShaders)
		{
			// Second pass captures GPU shaders enqueued during VM Apply().
			for (int32 Pass = 0; Pass < MaxCompilePasses; ++Pass)
			{
				if (!System.HasOutstandingCompilationRequests(/*bIncludingGPUShaders=*/true))
				{
					break;
				}
				System.WaitForCompilationComplete(/*bIncludingGPUShaders=*/true, /*bShowProgress=*/false);
			}

			// Explicitly drain any GPU compute shader compilation jobs that started during or after Apply().
			for (const FNiagaraEmitterHandle& Handle : System.GetEmitterHandles())
			{
				if (!Handle.GetIsEnabled() || IsStatelessEmitter(Handle))
				{
					continue;
				}
				if (FVersionedNiagaraEmitterData* EmitterData = Handle.GetEmitterData())
				{
					if (EmitterData->SimTarget == ENiagaraSimTarget::GPUComputeSim)
					{
						if (UNiagaraScript* GpuScript = EmitterData->GetGPUComputeScript())
						{
							if (FNiagaraShaderScript* ShaderScript = GpuScript->GetRenderThreadScript())
							{
								if (!ShaderScript->IsCompilationFinished())
								{
									ShaderScript->FinishCompilation();
								}
#if WITH_EDITOR
								// If VM translation succeeded and no shader map or errors exist yet, ensure GPU shaders are cached.
								if (GpuScript->CanBeRunOnGpu()
									&& !ShaderScript->IsShaderMapComplete()
									&& ShaderScript->GetCompileErrors().IsEmpty())
								{
									GpuScript->CacheResourceShadersForRendering(/*bRegenerateId=*/false, /*bForceRecompile=*/bForce);
									if (FNiagaraShaderScript* RefreshedScript = GpuScript->GetRenderThreadScript())
									{
										if (!RefreshedScript->IsCompilationFinished())
										{
											RefreshedScript->FinishCompilation();
										}
									}
								}
#endif
							}
						}
					}
				}
			}
		}

		TArray<TPair<FString, UNiagaraScript*>> Scripts;
		GatherCompilableScripts(System, Scripts);
		OutResult.CompiledScripts = Scripts.Num();

		bool bAnyError = false;
		bool bAnyWarning = false;
		ENiagaraScriptCompileStatus WorstStatus = ENiagaraScriptCompileStatus::NCS_UpToDate;

		for (const TPair<FString, UNiagaraScript*>& Pair : Scripts)
		{
			UNiagaraScript* Script = Pair.Value;
			const FNiagaraVMExecutableData& ExecData = Script->GetVMExecutableData();
			if (ExecData.LastCompileStatus == ENiagaraScriptCompileStatus::NCS_Error)
			{
				bAnyError = true;
				WorstStatus = ENiagaraScriptCompileStatus::NCS_Error;
			}
			else if ((ExecData.LastCompileStatus == ENiagaraScriptCompileStatus::NCS_UpToDateWithWarnings
				|| ExecData.LastCompileStatus == ENiagaraScriptCompileStatus::NCS_ComputeUpToDateWithWarnings)
				&& WorstStatus != ENiagaraScriptCompileStatus::NCS_Error)
			{
				bAnyWarning = true;
				WorstStatus = ExecData.LastCompileStatus;
			}

			int32 ScriptErrorEvents = 0;
			for (const FNiagaraCompileEvent& Event : ExecData.LastCompileEvents)
			{
				if (Event.Severity == FNiagaraCompileEventSeverity::Error)
				{
					++ScriptErrorEvents;
					OutResult.Errors.Add(FString::Printf(TEXT("[%s] %s"), *Pair.Key, *Event.Message));
				}
				else if (Event.Severity == FNiagaraCompileEventSeverity::Warning)
				{
					bAnyWarning = true;
					OutResult.Warnings.Add(FString::Printf(TEXT("[%s] %s"), *Pair.Key, *Event.Message));
				}
			}

			if (ExecData.LastCompileStatus == ENiagaraScriptCompileStatus::NCS_Error && ScriptErrorEvents == 0)
			{
				OutResult.Errors.Add(FString::Printf(TEXT("[%s] Script compilation failed with no detailed event message."), *Pair.Key));
			}

			// When waiting for GPU shaders, also verify the actual GPU compute shader map & compiler diagnostics
			// (GetVMExecutableData() only reflects Niagara-to-HLSL translation, NOT DXC/FXC/compute shader compilation).
			const FVersionedNiagaraEmitterData* OwnerEmitterData = Script->GetOuterEmitter().GetEmitterData();
			const bool bOwnerSupportsGpu = OwnerEmitterData && OwnerEmitterData->SimTarget == ENiagaraSimTarget::GPUComputeSim;
			if (bWaitForGPUShaders
				&& Script->GetUsage() == ENiagaraScriptUsage::ParticleGPUComputeScript
				&& bOwnerSupportsGpu
				&& ExecData.LastCompileStatus != ENiagaraScriptCompileStatus::NCS_Error)
			{
				FNiagaraShaderScript* ShaderScript = Script->GetRenderThreadScript();
				if (ShaderScript && !ShaderScript->IsCompilationFinished())
				{
					ShaderScript->FinishCompilation();
				}

				if (Script->CanBeRunOnGpu())
				{
					const FNiagaraShaderMap* ShaderMap = ShaderScript ? ShaderScript->GetGameThreadShaderMap() : nullptr;
					const bool bShaderMapValid = ShaderScript && ShaderScript->IsShaderMapComplete() && ShaderMap != nullptr && ShaderMap->IsValid();

#if WITH_EDITOR
					static const TArray<FString> EmptyShaderErrors;
					const TArray<FString>& ShaderErrors = ShaderScript ? ShaderScript->GetCompileErrors() : EmptyShaderErrors;
					auto UnmangleShaderDiagnostic = [](const FString& In) -> FString
					{
						// UNiagaraScript::ProcessCompilationErrors replaces "Error" with "Err0r" to avoid log scrapers.
						return In.Replace(TEXT("Err0r"), TEXT("Error"), ESearchCase::CaseSensitive);
					};
#endif

					if (!bShaderMapValid)
					{
						bAnyError = true;
						WorstStatus = ENiagaraScriptCompileStatus::NCS_Error;
						bool bAddedError = false;
#if WITH_EDITOR
						for (const FString& ShaderErr : ShaderErrors)
						{
							if (!ShaderErr.IsEmpty())
							{
								OutResult.Errors.Add(FString::Printf(TEXT("[%s] %s"), *Pair.Key, *UnmangleShaderDiagnostic(ShaderErr)));
								bAddedError = true;
							}
						}
#endif
						if (!bAddedError)
						{
							OutResult.Errors.Add(FString::Printf(
								TEXT("[%s] GPU compute shader compilation failed (no valid shader map was produced)."),
								*Pair.Key));
						}
					}
#if WITH_EDITOR
					else if (!ShaderErrors.IsEmpty())
					{
						for (const FString& ShaderWarn : ShaderErrors)
						{
							if (!ShaderWarn.IsEmpty())
							{
								bAnyWarning = true;
								OutResult.Warnings.Add(FString::Printf(TEXT("[%s] %s"), *Pair.Key, *UnmangleShaderDiagnostic(ShaderWarn)));
							}
						}
						if (WorstStatus == ENiagaraScriptCompileStatus::NCS_UpToDate)
						{
							WorstStatus = ENiagaraScriptCompileStatus::NCS_ComputeUpToDateWithWarnings;
						}
					}
#endif
				}
				else if (!ExecData.LastHlslTranslationGPU.IsEmpty())
				{
					bAnyError = true;
					WorstStatus = ENiagaraScriptCompileStatus::NCS_Error;
					OutResult.Errors.Add(FString::Printf(
						TEXT("[%s] GPU compute script cannot execute on GPU (incompatible DataInterface or invalid compiled VM data)."),
						*Pair.Key));
				}
			}
		}

		OutResult.bSuccess = !bAnyError;
		OutResult.Status = CompileStatusToString(bAnyError ? ENiagaraScriptCompileStatus::NCS_Error
			: (bAnyWarning ? ENiagaraScriptCompileStatus::NCS_UpToDateWithWarnings : WorstStatus));
	}

	void CompileStandaloneEmitterSynchronously(
		UNiagaraEmitter& Emitter,
		bool bWaitForGPUShaders,
		bool bForce,
		FNiagaraDslCompileResult& OutResult)
	{
		FScopedNiagaraEditSession PlaceholderSession(Emitter);
		if (!PlaceholderSession.IsValid())
		{
			OutResult = FNiagaraDslCompileResult();
			OutResult.bSuccess = false;
			OutResult.Status = TEXT("Error");
			OutResult.Errors.Add(TEXT("Failed to create placeholder system for standalone emitter compile."));
			return;
		}
		CompileSystemSynchronously(PlaceholderSession.GetSystem(), bWaitForGPUShaders, bForce, OutResult);
	}

	void CompileStandaloneScriptSynchronously(
		UNiagaraScript& Script,
		bool bForce,
		FNiagaraDslCompileResult& OutResult)
	{
		OutResult = FNiagaraDslCompileResult();
		OutResult.CompiledScripts = 1;

		const bool bGpuOnly = IsGpuOnlyStandaloneScript(Script);
		{
#if !NO_LOGGING
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 9)
			TOptional<FLogScopedVerbosityOverride> SuppressGpuOnlyVmLog;
			if (bGpuOnly)
			{
				if (FLogSuppressionInterface* LogSupp = FLogSuppressionInterface::TryGet())
				{
					if (const FLogCategoryBase* CompilerCat = LogSupp->FindCategory(FName(TEXT("LogNiagaraCompiler"))))
					{
						// UNiagaraScript::RequestCompile() always invokes the CPU Vector VM backend on standalone
						// Modules, logging a spurious LogNiagaraCompiler Error for GPU-only scripts even when graph
						// and HLSL translation succeeded. Translator diagnostics remain untouched in LastCompileEvents.
						SuppressGpuOnlyVmLog.Emplace(const_cast<FLogCategoryBase*>(CompilerCat), ELogVerbosity::Fatal);
					}
				}
			}
#else
			struct FScopedLegacyLogCmdGuard
			{
				bool bActive = false;
				explicit FScopedLegacyLogCmdGuard(bool bInEnable) : bActive(bInEnable)
				{
					if (bActive)
					{
						FOutputDeviceNull NullAr;
						FSelfRegisteringExec::StaticExec(nullptr, TEXT("log LogNiagaraCompiler off"), NullAr);
					}
				}
				~FScopedLegacyLogCmdGuard()
				{
					if (bActive)
					{
						FOutputDeviceNull NullAr;
						FSelfRegisteringExec::StaticExec(nullptr, TEXT("log LogNiagaraCompiler default"), NullAr);
					}
				}
			};
			FScopedLegacyLogCmdGuard SuppressGpuOnlyVmLog(bGpuOnly);
#endif
#endif
			Script.RequestCompile(Script.GetExposedVersion().VersionGuid, bForce);
		}

		const FNiagaraVMExecutableData& ExecData = Script.GetVMExecutableData();

		bool bAnyError = false;
		bool bAnyWarning = (ExecData.LastCompileStatus == ENiagaraScriptCompileStatus::NCS_UpToDateWithWarnings
			|| ExecData.LastCompileStatus == ENiagaraScriptCompileStatus::NCS_ComputeUpToDateWithWarnings);

		TArray<FString> IncludeErrors;
		ValidateCustomHlslIncludeFiles(Script, IncludeErrors);
		if (!IncludeErrors.IsEmpty())
		{
			bAnyError = true;
			OutResult.Errors.Append(IncludeErrors);
		}

		int32 ScriptErrorEvents = 0;
		bool bSkippedGpuOnlyVmError = false;
#if WITH_EDITORONLY_DATA
		const bool bHasHlslTranslation = !ExecData.LastHlslTranslation.IsEmpty();
#else
		const bool bHasHlslTranslation = true;
#endif
		for (const FNiagaraCompileEvent& Event : ExecData.LastCompileEvents)
		{
			if (Event.Severity == FNiagaraCompileEventSeverity::Error)
			{
				// UE's UNiagaraScript::RequestCompile always invokes the CPU Vector VM (ES 2 HLSLcc) backend
				// for standalone Modules/Functions, which cannot compile GPU-only simulation stage intrinsics
				// or GPU-only DataInterfaces. Keep all graph/translator errors fatal, but treat pure Vector VM
				// backend rejections on GPU-only scripts as advisory warnings once HLSL translation succeeded.
				if (bGpuOnly && IsVectorVmBackendFailureEvent(Event) && bHasHlslTranslation)
				{
					bSkippedGpuOnlyVmError = true;
					bAnyWarning = true;
					OutResult.Warnings.Add(FString::Printf(
						TEXT("[%s] Standalone script targets GPU-only execution: Niagara graph and HLSL translation succeeded, but CPU Vector VM compilation is not applicable. Compile a host GPU UNiagaraSystem with bWaitForGPUShaders=true to validate GPU compute shaders."),
						*Script.GetName()));
					continue;
				}
				++ScriptErrorEvents;
				bAnyError = true;
				OutResult.Errors.Add(FString::Printf(TEXT("[%s] %s"), *Script.GetName(), *Event.Message));
			}
			else if (Event.Severity == FNiagaraCompileEventSeverity::Warning)
			{
				bAnyWarning = true;
				OutResult.Warnings.Add(FString::Printf(TEXT("[%s] %s"), *Script.GetName(), *Event.Message));
			}
		}
		if (!bSkippedGpuOnlyVmError && ExecData.LastCompileStatus == ENiagaraScriptCompileStatus::NCS_Error && ScriptErrorEvents == 0)
		{
			bAnyError = true;
			const FString Msg = ExecData.ErrorMsg.IsEmpty()
				? TEXT("Standalone script compilation failed with no detailed event message.")
				: ExecData.ErrorMsg;
			OutResult.Errors.Add(FString::Printf(TEXT("[%s] %s"), *Script.GetName(), *Msg));
		}

		OutResult.bSuccess = !bAnyError;
		const ENiagaraScriptCompileStatus EffectiveStatus = bAnyError
			? ENiagaraScriptCompileStatus::NCS_Error
			: (bAnyWarning
				? ENiagaraScriptCompileStatus::NCS_UpToDateWithWarnings
				: (bSkippedGpuOnlyVmError ? ENiagaraScriptCompileStatus::NCS_UpToDateWithWarnings : ExecData.LastCompileStatus));
		OutResult.Status = CompileStatusToString(EffectiveStatus);
	}

	void SyncDependentEmittersFromParent(UNiagaraEmitter& ParentEmitter)
	{
		for (TObjectIterator<UNiagaraEmitter> It; It; ++It)
		{
			UNiagaraEmitter* Candidate = *It;
			if (!Candidate || Candidate == &ParentEmitter || Candidate->HasAnyFlags(RF_ClassDefaultObject | RF_Transient))
			{
				continue;
			}
			const FVersionedNiagaraEmitterData* Data = Candidate->GetLatestEmitterData();
			if (Data && Data->GetParent().Emitter == &ParentEmitter && !Candidate->IsSynchronizedWithParent())
			{
				Candidate->MergeChangesFromParent();
				if (UNiagaraSystem* OwningSystem = Cast<UNiagaraSystem>(Candidate->GetOuter()))
				{
					SyncOpenEditorViewModel(OwningSystem, /*bEmitterListChanged=*/false);
				}
			}
		}
	}

	UNiagaraSystem* CreateEmptyNiagaraSystemAsset(
		const FString& AssetName,
		const FString& FolderPath,
		FString& OutError)
	{
		if (AssetName.IsEmpty() || FolderPath.IsEmpty())
		{
			OutError = TEXT("AssetName and FolderPath must both be non-empty.");
			return nullptr;
		}

#if WITH_NIAGARA_EXTERNAL_EDIT
		FNiagaraExternalEditContext Context;
		UNiagaraSystem* NewSystem = UNiagaraExternalEditUtilities::CreateNiagaraSystem(
			AssetName,
			FolderPath,
			/*TemplateSystem=*/nullptr,
			Context);

		if (!NewSystem || Context.HasErrors())
		{
			TArray<FString> ErrorStrings;
			for (const FText& Err : Context.Errors)
			{
				ErrorStrings.Add(Err.ToString());
			}
			OutError = ErrorStrings.Num() > 0
				? FString::Join(ErrorStrings, TEXT("; "))
				: FString::Printf(TEXT("Failed to create empty Niagara System '%s' in '%s'."), *AssetName, *FolderPath);
			return nullptr;
		}
		return NewSystem;
#else
		FString CleanFolder = FolderPath;
		CleanFolder.RemoveFromEnd(TEXT("/"));
		const FString PackageName = FString::Printf(TEXT("%s/%s"), *CleanFolder, *AssetName);
		UPackage* Package = CreatePackage(*PackageName);
		if (!Package)
		{
			OutError = FString::Printf(TEXT("Failed to create package '%s'."), *PackageName);
			return nullptr;
		}
		Package->SetFlags(RF_Public | RF_Standalone | RF_Transactional);

		UNiagaraSystem* NewSystem = NewObject<UNiagaraSystem>(Package, UNiagaraSystem::StaticClass(), *AssetName, RF_Public | RF_Standalone | RF_Transactional);
		if (!NewSystem)
		{
			OutError = FString::Printf(TEXT("Failed to allocate UNiagaraSystem '%s'."), *PackageName);
			return nullptr;
		}
		UNiagaraSystemFactoryNew::InitializeSystem(NewSystem, /*bCreateDefaultNodes=*/true);
		NewSystem->GetStatData().Init();
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 5)
		Package->SetAssetAccessSpecifier(EAssetAccessSpecifier::Public);
#endif
		FAssetRegistryModule::AssetCreated(NewSystem);
		Package->MarkPackageDirty();
		return NewSystem;
#endif
	}

	UNiagaraEmitter* CreateStandaloneEmitterAsset(
		const FString& AssetName,
		const FString& FolderPath,
		const FString& ParentEmitterPath,
		FString& OutError)
	{
		if (AssetName.IsEmpty() || FolderPath.IsEmpty())
		{
			OutError = TEXT("AssetName and FolderPath must both be non-empty.");
			return nullptr;
		}
		if (!ValidateNewEmitterName(AssetName, OutError))
		{
			return nullptr;
		}

		UNiagaraEmitter* ParentEmitter = nullptr;
		if (!ParentEmitterPath.IsEmpty())
		{
			ParentEmitter = LoadObject<UNiagaraEmitter>(nullptr, *ParentEmitterPath);
			if (!ParentEmitter)
			{
				OutError = FString::Printf(TEXT("Could not load parent emitter '%s'."), *ParentEmitterPath);
				return nullptr;
			}
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
			if (!ParentEmitter->bIsInheritable)
			{
				OutError = FString::Printf(TEXT("Parent emitter '%s' is marked non-inheritable."), *ParentEmitterPath);
				return nullptr;
			}
#endif
		}

		FString CleanFolder = FolderPath;
		CleanFolder.RemoveFromEnd(TEXT("/"));
		const FString PackageName = FString::Printf(TEXT("%s/%s"), *CleanFolder, *AssetName);
		UPackage* Package = CreatePackage(*PackageName);
		if (!Package)
		{
			OutError = FString::Printf(TEXT("Failed to create package '%s'."), *PackageName);
			return nullptr;
		}
		Package->SetFlags(RF_Public | RF_Standalone | RF_Transactional);

		UNiagaraEmitter* NewEmitter = nullptr;
		if (ParentEmitter)
		{
			NewEmitter = UNiagaraEmitter::CreateWithParentAndOwner(
				FVersionedNiagaraEmitter(ParentEmitter, ParentEmitter->GetExposedVersion().VersionGuid),
				Package,
				*AssetName,
				RF_Public | RF_Standalone | RF_Transactional);
			if (NewEmitter)
			{
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
				NewEmitter->bIsInheritable = true;
#endif
				NewEmitter->SetUniqueEmitterName(AssetName);
#if WITH_EDITORONLY_DATA
				NewEmitter->TemplateAssetDescription = FText::GetEmpty();
				NewEmitter->Category = FText::GetEmpty();
#endif
			}
		}
		else
		{
			NewEmitter = NewObject<UNiagaraEmitter>(Package, UNiagaraEmitter::StaticClass(), *AssetName, RF_Public | RF_Standalone | RF_Transactional);
			if (NewEmitter)
			{
				UNiagaraEmitterFactoryNew::InitializeEmitter(NewEmitter, /*bAddDefaultModulesAndRenderers=*/false);
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
				NewEmitter->bIsInheritable = true;
#endif
				NewEmitter->SetUniqueEmitterName(AssetName);
				if (FVersionedNiagaraEmitterData* Data = NewEmitter->GetLatestEmitterData())
				{
					Data->GetStatData().Init();
				}
			}
		}

		if (!NewEmitter)
		{
			OutError = FString::Printf(TEXT("Failed to create standalone UNiagaraEmitter '%s'."), *PackageName);
			return nullptr;
		}

#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 5)
		Package->SetAssetAccessSpecifier(EAssetAccessSpecifier::Public);
#endif
		FAssetRegistryModule::AssetCreated(NewEmitter);
		Package->MarkPackageDirty();
		return NewEmitter;
	}

	UNiagaraScript* CreateStandaloneScriptAsset(
		const FString& AssetName,
		const FString& FolderPath,
		ENiagaraScriptUsage Usage,
		FString& OutError)
	{
		if (AssetName.IsEmpty() || FolderPath.IsEmpty())
		{
			OutError = TEXT("AssetName and FolderPath must both be non-empty.");
			return nullptr;
		}
		if (Usage != ENiagaraScriptUsage::Module
			&& Usage != ENiagaraScriptUsage::DynamicInput
			&& Usage != ENiagaraScriptUsage::Function)
		{
			OutError = TEXT("Standalone script usage must be Module, DynamicInput, or Function.");
			return nullptr;
		}

		FString CleanFolder = FolderPath;
		CleanFolder.RemoveFromEnd(TEXT("/"));
		const FString PackageName = FString::Printf(TEXT("%s/%s"), *CleanFolder, *AssetName);
		UPackage* Package = CreatePackage(*PackageName);
		if (!Package)
		{
			OutError = FString::Printf(TEXT("Failed to create package '%s'."), *PackageName);
			return nullptr;
		}
		Package->SetFlags(RF_Public | RF_Standalone | RF_Transactional);

		UNiagaraScript* NewScript = NewObject<UNiagaraScript>(Package, UNiagaraScript::StaticClass(), *AssetName, RF_Public | RF_Standalone | RF_Transactional);
		if (!NewScript)
		{
			OutError = FString::Printf(TEXT("Failed to allocate UNiagaraScript '%s'."), *PackageName);
			return nullptr;
		}
		NewScript->SetUsage(Usage);

		UNiagaraScriptSource* Source = NewObject<UNiagaraScriptSource>(NewScript, NAME_None, RF_Transactional);
		UNiagaraGraph* Graph = NewObject<UNiagaraGraph>(Source, NAME_None, RF_Transactional);
		Source->NodeGraph = Graph;

		// Build a minimal valid Input -> Output graph appropriate for Usage.
		FGraphNodeCreator<UNiagaraNodeOutput> OutCreator(*Graph);
		UNiagaraNodeOutput* OutputNode = OutCreator.CreateNode(false);
		OutputNode->SetUsage(Usage);
		if (Usage == ENiagaraScriptUsage::Module)
		{
			OutputNode->Outputs.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetParameterMapDef(), TEXT("Output")));
		}
		else
		{
			OutputNode->Outputs.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetFloatDef(), TEXT("Output")));
		}
		OutCreator.Finalize();
		OutputNode->NodePosX = 360;
		OutputNode->NodePosY = 0;

		FGraphNodeCreator<UNiagaraNodeInput> InCreator(*Graph);
		UNiagaraNodeInput* InputNode = InCreator.CreateNode(false);
		if (Usage == ENiagaraScriptUsage::Module || Usage == ENiagaraScriptUsage::DynamicInput)
		{
			InputNode->Input = FNiagaraVariable(FNiagaraTypeDefinition::GetParameterMapDef(), TEXT("InputMap"));
		}
		else
		{
			InputNode->Input = FNiagaraVariable(FNiagaraTypeDefinition::GetFloatDef(), TEXT("Input"));
		}
		InputNode->Usage = ENiagaraInputNodeUsage::Parameter;
		InCreator.Finalize();
		InputNode->NodePosX = 0;
		InputNode->NodePosY = 0;

		const UEdGraphSchema_Niagara* Schema = GetDefault<UEdGraphSchema_Niagara>();
		if (Usage == ENiagaraScriptUsage::Module || Usage == ENiagaraScriptUsage::Function)
		{
			UEdGraphPin* SrcPin = nullptr;
			for (UEdGraphPin* P : InputNode->Pins)
			{
				if (P && P->Direction == EGPD_Output) { SrcPin = P; break; }
			}
			UEdGraphPin* DstPin = nullptr;
			for (UEdGraphPin* P : OutputNode->Pins)
			{
				if (P && P->Direction == EGPD_Input) { DstPin = P; break; }
			}
			if (SrcPin && DstPin)
			{
				Schema->TryCreateConnection(SrcPin, DstPin);
			}
		}

		// SetLatestSource triggers CheckVersionDataAvailable() and initializes VersionData[0].
		NewScript->SetLatestSource(Source);
		Graph->NotifyGraphChanged();

#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 5)
		Package->SetAssetAccessSpecifier(EAssetAccessSpecifier::Public);
#endif
		FAssetRegistryModule::AssetCreated(NewScript);
		Package->MarkPackageDirty();
		NewScript->RequestCompile(NewScript->GetExposedVersion().VersionGuid, /*bForceCompile=*/false);
		return NewScript;
	}

	bool SplitScopeSegments(const FString& Scope, TArray<FString>& OutSegments)
	{
		OutSegments.Reset();
		if (Scope.IsEmpty())
		{
			return true;
		}
		FString Current;
		bool bInBacktick = false;
		bool bEscape = false;
		for (int32 Idx = 0; Idx < Scope.Len(); ++Idx)
		{
			const TCHAR Ch = Scope[Idx];
			if (bEscape)
			{
				Current.AppendChar(Ch);
				bEscape = false;
				continue;
			}
			if (bInBacktick && Ch == TEXT('\\'))
			{
				Current.AppendChar(Ch);
				bEscape = true;
				continue;
			}
			if (Ch == TEXT('`'))
			{
				bInBacktick = !bInBacktick;
				Current.AppendChar(Ch);
				continue;
			}
			if (!bInBacktick && Ch == TEXT('/'))
			{
				if (Current.IsEmpty())
				{
					return false;
				}
				OutSegments.Add(Names::DecodeSegment(Current));
				Current.Reset();
				continue;
			}
			Current.AppendChar(Ch);
		}
		if (bInBacktick || Current.IsEmpty())
		{
			return false;
		}
		OutSegments.Add(Names::DecodeSegment(Current));
		return true;
	}
}
