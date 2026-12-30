#include "NiagaraDslScratchPad.h"
#include "NiagaraDslCompat.h"

#include "NiagaraDslComments.h"
#include "NiagaraDslErrorCodes.h"
#include "NiagaraDslValueCodec.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_Niagara.h"
#include "GraphDsl/DslNames.h"
#include "GraphDsl/DslValueForms.h"
#include "Modules/ModuleManager.h"
#include "NiagaraDataInterface.h"
#include "NiagaraEditorModule.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterHandle.h"
#include "NiagaraGraph.h"
#include "NiagaraNode.h"
#include "NiagaraNodeCustomHlsl.h"
#include "NiagaraNodeFunctionCall.h"
#include "NiagaraNodeInput.h"
#include "NiagaraNodeOp.h"
#include "NiagaraNodeOutput.h"
#include "NiagaraNodeWithDynamicPins.h"
#include "NiagaraScratchPadContainer.h"
#include "NiagaraScript.h"
#include "NiagaraScriptSource.h"
#include "NiagaraScriptVariable.h"
#include "NiagaraSystem.h"
#include "UObject/UObjectIterator.h"
#include "ViewModels/NiagaraScratchPadScriptViewModel.h"
#include "ViewModels/NiagaraScratchPadViewModel.h"
#include "ViewModels/NiagaraSystemViewModel.h"
#include "ViewModels/Stack/NiagaraStackGraphUtilities.h"

namespace UE::GraphDsl::NiagaraDsl::ScratchPad
{
	namespace
	{
		bool IsDynamicAddPin(const UEdGraphPin* Pin)
		{
			return Pin
				&& Pin->PinType.PinCategory == UEdGraphSchema_Niagara::PinCategoryMisc
				&& Pin->PinType.PinSubCategory == FName(TEXT("DynamicAddPin"));
		}

		bool IsParameterMapType(const FNiagaraTypeDefinition& TypeDef)
		{
			return TypeDef == FNiagaraTypeDefinition::GetParameterMapDef();
		}

		FString StripScratchPadPrefix(const FString& In)
		{
			static const FString Prefix = TEXT("scratch-pad/");
			return In.StartsWith(Prefix, ESearchCase::IgnoreCase) ? In.Mid(Prefix.Len()) : In;
		}

		UClass* FindNiagaraEditorNodeClass(const TCHAR* ShortName)
		{
			const FString Path = FString::Printf(TEXT("/Script/NiagaraEditor.%s"), ShortName);
			return FindObject<UClass>(nullptr, *Path);
		}

		bool IsNodeClassNamed(const UEdGraphNode* Node, const TCHAR* ClassName)
		{
			return Node && Node->GetClass() && Node->GetClass()->GetName().Equals(ClassName, ESearchCase::CaseSensitive);
		}

		FString UsageToScratchPadString(ENiagaraScriptUsage Usage)
		{
			switch (Usage)
			{
			case ENiagaraScriptUsage::Module: return TEXT("Module");
			case ENiagaraScriptUsage::DynamicInput: return TEXT("DynamicInput");
			case ENiagaraScriptUsage::Function: return TEXT("Function");
			default: return TEXT("Module");
			}
		}

		bool StringToScratchPadUsage(const FString& Str, ENiagaraScriptUsage& OutUsage)
		{
			if (Str.Equals(TEXT("Module"), ESearchCase::IgnoreCase)) { OutUsage = ENiagaraScriptUsage::Module; return true; }
			if (Str.Equals(TEXT("DynamicInput"), ESearchCase::IgnoreCase)) { OutUsage = ENiagaraScriptUsage::DynamicInput; return true; }
			if (Str.Equals(TEXT("Function"), ESearchCase::IgnoreCase)) { OutUsage = ENiagaraScriptUsage::Function; return true; }
			return false;
		}

		int32 DefaultParticleBitmask()
		{
			return (1 << static_cast<int32>(ENiagaraScriptUsage::ParticleSpawnScript))
				| (1 << static_cast<int32>(ENiagaraScriptUsage::ParticleUpdateScript))
				| (1 << static_cast<int32>(ENiagaraScriptUsage::ParticleEventScript))
				| (1 << static_cast<int32>(ENiagaraScriptUsage::ParticleSimulationStageScript));
		}

		int32 DefaultEmitterBitmask()
		{
			return (1 << static_cast<int32>(ENiagaraScriptUsage::EmitterSpawnScript))
				| (1 << static_cast<int32>(ENiagaraScriptUsage::EmitterUpdateScript));
		}

		int32 DefaultSystemBitmask()
		{
			return (1 << static_cast<int32>(ENiagaraScriptUsage::SystemSpawnScript))
				| (1 << static_cast<int32>(ENiagaraScriptUsage::SystemUpdateScript));
		}

		int32 AllStagesBitmask()
		{
			return DefaultParticleBitmask() | DefaultEmitterBitmask() | DefaultSystemBitmask();
		}

		bool ParseSupportedUsageBitmask(const FDslForm& Form, int32& OutMask, ENiagaraScriptUsage& OutPrimaryTarget)
		{
			OutPrimaryTarget = ENiagaraScriptUsage::ParticleUpdateScript;
			if (Form.Kind == EDslFormKind::Int)
			{
				OutMask = static_cast<int32>(Form.IntValue);
				return true;
			}
			if (Form.Kind != EDslFormKind::String && Form.Kind != EDslFormKind::Symbol)
			{
				return false;
			}
			const FString& S = Form.StringValue;
			if (S.Equals(TEXT("Particle"), ESearchCase::IgnoreCase)) { OutMask = DefaultParticleBitmask(); OutPrimaryTarget = ENiagaraScriptUsage::ParticleUpdateScript; return true; }
			if (S.Equals(TEXT("Emitter"), ESearchCase::IgnoreCase)) { OutMask = DefaultEmitterBitmask(); OutPrimaryTarget = ENiagaraScriptUsage::EmitterUpdateScript; return true; }
			if (S.Equals(TEXT("System"), ESearchCase::IgnoreCase)) { OutMask = DefaultSystemBitmask(); OutPrimaryTarget = ENiagaraScriptUsage::SystemUpdateScript; return true; }
			if (S.Equals(TEXT("All"), ESearchCase::IgnoreCase)) { OutMask = AllStagesBitmask(); OutPrimaryTarget = ENiagaraScriptUsage::ParticleUpdateScript; return true; }
			return false;
		}

		FString FormatSupportedUsageBitmask(int32 Mask)
		{
			if (Mask == DefaultParticleBitmask()) return TEXT("Particle");
			if (Mask == DefaultEmitterBitmask()) return TEXT("Emitter");
			if (Mask == DefaultSystemBitmask()) return TEXT("System");
			if (Mask == AllStagesBitmask()) return TEXT("All");
			return FString();
		}

		FString InputUsageToString(ENiagaraInputNodeUsage Usage)
		{
			switch (Usage)
			{
			case ENiagaraInputNodeUsage::Parameter: return TEXT("Parameter");
			case ENiagaraInputNodeUsage::Attribute: return TEXT("Attribute");
			case ENiagaraInputNodeUsage::SystemConstant: return TEXT("SystemConstant");
			case ENiagaraInputNodeUsage::TranslatorConstant: return TEXT("TranslatorConstant");
			case ENiagaraInputNodeUsage::RapidIterationParameter: return TEXT("RapidIterationParameter");
			default: return TEXT("Parameter");
			}
		}

		bool StringToInputUsage(const FString& S, ENiagaraInputNodeUsage& OutUsage)
		{
			if (S.Equals(TEXT("Parameter"), ESearchCase::IgnoreCase)) { OutUsage = ENiagaraInputNodeUsage::Parameter; return true; }
			if (S.Equals(TEXT("Attribute"), ESearchCase::IgnoreCase)) { OutUsage = ENiagaraInputNodeUsage::Attribute; return true; }
			if (S.Equals(TEXT("SystemConstant"), ESearchCase::IgnoreCase)) { OutUsage = ENiagaraInputNodeUsage::SystemConstant; return true; }
			if (S.Equals(TEXT("TranslatorConstant"), ESearchCase::IgnoreCase)) { OutUsage = ENiagaraInputNodeUsage::TranslatorConstant; return true; }
			if (S.Equals(TEXT("RapidIterationParameter"), ESearchCase::IgnoreCase)) { OutUsage = ENiagaraInputNodeUsage::RapidIterationParameter; return true; }
			return false;
		}

		// Traces through UNiagaraNodeReroute nodes to locate the real upstream output pin.
		UEdGraphPin* TraceThroughReroutes(UEdGraphPin* InputPin)
		{
			if (!InputPin || InputPin->LinkedTo.IsEmpty())
			{
				return nullptr;
			}
			UEdGraphPin* Cur = InputPin->LinkedTo[0];
			TSet<const UEdGraphNode*> Visited;
			while (Cur && IsNodeClassNamed(Cur->GetOwningNode(), TEXT("NiagaraNodeReroute")))
			{
				UEdGraphNode* RerouteNode = Cur->GetOwningNode();
				if (Visited.Contains(RerouteNode))
				{
					break;
				}
				Visited.Add(RerouteNode);
				UEdGraphPin* RerouteIn = nullptr;
				for (UEdGraphPin* P : RerouteNode->Pins)
				{
					if (P && P->Direction == EGPD_Input)
					{
						RerouteIn = P;
						break;
					}
				}
				if (!RerouteIn || RerouteIn->LinkedTo.IsEmpty())
				{
					return nullptr;
				}
				Cur = RerouteIn->LinkedTo[0];
			}
			return Cur;
		}

		// Resolves a pin's Niagara type cleanly via exported UEdGraphSchema_Niagara::PinToTypeDefinition.
		FNiagaraTypeDefinition GetPinNiagaraType(const UEdGraphPin* Pin)
		{
			if (!Pin) return FNiagaraTypeDefinition();
			const UEdGraphSchema_Niagara* Schema = GetDefault<UEdGraphSchema_Niagara>();
			return Schema ? Schema->PinToTypeDefinition(Pin) : FNiagaraTypeDefinition();
		}

		bool TypeNameOrParamMap(const FString& Str, FNiagaraTypeDefinition& OutType, FString& OutError)
		{
			if (Str.Equals(TEXT("ParameterMap"), ESearchCase::IgnoreCase))
			{
				OutType = FNiagaraTypeDefinition::GetParameterMapDef();
				return true;
			}
			return Codec::TypeNameToNiagaraTypeDef(Str, OutType, OutError);
		}

		FString TypeDefOrParamMapToName(const FNiagaraTypeDefinition& TypeDef)
		{
			if (IsParameterMapType(TypeDef))
			{
				return TEXT("ParameterMap");
			}
			return Codec::NiagaraTypeDefToTypeName(TypeDef);
		}

		// Reads private UPROPERTY CustomHlsl on UNiagaraNodeCustomHlsl via FStrProperty reflection.
		FString ReadCustomHlslCode(const UNiagaraNodeCustomHlsl& Node)
		{
			if (const FStrProperty* Prop = FindFProperty<FStrProperty>(UNiagaraNodeCustomHlsl::StaticClass(), TEXT("CustomHlsl")))
			{
				return Prop->GetPropertyValue_InContainer(&Node).Replace(TEXT("\r\n"), TEXT("\n"));
			}
			return FString();
		}

		bool WriteCustomHlslCode(UNiagaraNodeCustomHlsl& Node, const FString& Code)
		{
			if (FStrProperty* Prop = FindFProperty<FStrProperty>(UNiagaraNodeCustomHlsl::StaticClass(), TEXT("CustomHlsl")))
			{
				// GraphDsl string literals only unescape \" and \\; also accept \n and \t escapes for single-line HLSL input.
				const FString Normalized = Code
					.Replace(TEXT("\r\n"), TEXT("\n"))
					.Replace(TEXT("\\n"), TEXT("\n"))
					.Replace(TEXT("\\t"), TEXT("\t"));
				Prop->SetPropertyValue_InContainer(&Node, Normalized);
				FPropertyChangedEvent Evt(Prop, EPropertyChangeType::ValueSet);
				Node.PostEditChangeProperty(Evt);
				return true;
			}
			return false;
		}

		// Reflects PinOutputToPinDefaultPersistentId on private UNiagaraNodeParameterMapGet.
		UEdGraphPin* FindMapGetDefaultPin(UNiagaraNode& MapGetNode, const UEdGraphPin& OutputPin)
		{
			if (const FMapProperty* MapProp = FindFProperty<FMapProperty>(MapGetNode.GetClass(), TEXT("PinOutputToPinDefaultPersistentId")))
			{
				FScriptMapHelper Helper(MapProp, MapProp->ContainerPtrToValuePtr<void>(&MapGetNode));
				for (int32 i = 0; i < Helper.GetMaxIndex(); ++i)
				{
					if (!Helper.IsValidIndex(i)) continue;
					const FGuid* KeyGuid = reinterpret_cast<const FGuid*>(Helper.GetKeyPtr(i));
					const FGuid* ValGuid = reinterpret_cast<const FGuid*>(Helper.GetValuePtr(i));
					if (KeyGuid && ValGuid && *KeyGuid == OutputPin.PersistentGuid)
					{
						return MapGetNode.GetPinByPersistentGuid(*ValGuid);
					}
				}
			}
			return nullptr;
		}

		// Decodes a pin's DefaultValue string into a clean DSL form when non-empty.
		bool RaisePinDefaultLiteral(const UEdGraphPin& Pin, FDslForm& OutForm)
		{
			const FNiagaraTypeDefinition TypeDef = GetPinNiagaraType(&Pin);
			if (!TypeDef.IsValid() || IsParameterMapType(TypeDef) || Pin.DefaultValue.IsEmpty())
			{
				return false;
			}
			if (TypeDef == FNiagaraTypeDefinition::GetFloatDef())
			{
				const float V = FCString::Atof(*Pin.DefaultValue);
				return Codec::RaiseBytesValue(TypeDef, reinterpret_cast<const uint8*>(&V), sizeof(float), OutForm);
			}
			if (TypeDef == FNiagaraTypeDefinition::GetIntDef())
			{
				const int32 V = FCString::Atoi(*Pin.DefaultValue);
				return Codec::RaiseBytesValue(TypeDef, reinterpret_cast<const uint8*>(&V), sizeof(int32), OutForm);
			}
			if (TypeDef == FNiagaraTypeDefinition::GetBoolDef())
			{
				FNiagaraBool B;
				B.SetValue(Pin.DefaultValue.Equals(TEXT("true"), ESearchCase::IgnoreCase) || Pin.DefaultValue == TEXT("1"));
				return Codec::RaiseBytesValue(TypeDef, reinterpret_cast<const uint8*>(&B), sizeof(FNiagaraBool), OutForm);
			}
			if (const UScriptStruct* Struct = TypeDef.GetScriptStruct())
			{
				const int32 Size = TypeDef.GetSize();
				if (Size > 0)
				{
					TArray<uint8> Bytes;
					Bytes.SetNumZeroed(Size);
					if (const_cast<UScriptStruct*>(Struct)->ImportText(*Pin.DefaultValue, Bytes.GetData(), nullptr, PPF_None, nullptr, Struct->GetName()))
					{
						return Codec::RaiseBytesValue(TypeDef, Bytes.GetData(), Bytes.Num(), OutForm);
					}
				}
			}
			OutForm = FDslForm::MakeString(Pin.DefaultValue);
			return true;
		}

		// Formats a reference to an upstream output pin as `NodeId` (single output) or `NodeId.PinName`.
		FDslForm FormatPinRef(const UEdGraphPin& SourcePin, const TMap<const UEdGraphNode*, FString>& NodeIds)
		{
			const UEdGraphNode* Owner = SourcePin.GetOwningNode();
			const FString* IdPtr = NodeIds.Find(Owner);
			const FString NodeId = IdPtr ? *IdPtr : TEXT("unknown");

			// Count non-add output pins; if the node is Input or MapSet (single output), bare `NodeId` is unambiguous.
			int32 OutputCount = 0;
			for (const UEdGraphPin* P : Owner->Pins)
			{
				if (P && P->Direction == EGPD_Output && !IsDynamicAddPin(P))
				{
					++OutputCount;
				}
			}
			if (OutputCount == 1 && (Owner->IsA<UNiagaraNodeInput>() || IsNodeClassNamed(Owner, TEXT("NiagaraNodeParameterMapSet"))))
			{
				return Values::GraphName(NodeId);
			}
			return Values::GraphName(FString::Printf(TEXT("%s.%s"), *NodeId, *SourcePin.PinName.ToString()));
		}

		FString NodePrefixForClass(const UEdGraphNode* Node)
		{
			if (!Node) return TEXT("node");
			if (Node->IsA<UNiagaraNodeInput>()) return TEXT("in");
			if (Node->IsA<UNiagaraNodeOutput>()) return TEXT("out");
			if (Node->IsA<UNiagaraNodeCustomHlsl>()) return TEXT("hlsl");
			if (Node->IsA<UNiagaraNodeOp>()) return TEXT("op");
			if (Node->IsA<UNiagaraNodeFunctionCall>()) return TEXT("fn");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeParameterMapGet"))) return TEXT("get");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeParameterMapSet"))) return TEXT("set");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeIf"))) return TEXT("if");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeStaticSwitch"))) return TEXT("sw");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeConvert"))) return TEXT("conv");
			return TEXT("node");
		}

		// Deterministic topological sort of graph nodes (excluding reroutes).
		void SortGraphNodesDeterministically(const UNiagaraGraph& Graph, TArray<UNiagaraNode*>& OutOrdered)
		{
			OutOrdered.Reset();
			TArray<UNiagaraNode*> AllNodes;
			for (UEdGraphNode* RawNode : Graph.Nodes)
			{
				if (UNiagaraNode* N = Cast<UNiagaraNode>(RawNode))
				{
					if (!IsNodeClassNamed(N, TEXT("NiagaraNodeReroute")))
					{
						AllNodes.Add(N);
					}
				}
			}

			auto TieBreakLess = [](const UNiagaraNode& A, const UNiagaraNode& B)
			{
				if (A.NodePosX != B.NodePosX) return A.NodePosX < B.NodePosX;
				if (A.NodePosY != B.NodePosY) return A.NodePosY < B.NodePosY;
				const int32 CmpCls = A.GetClass()->GetName().Compare(B.GetClass()->GetName());
				if (CmpCls != 0) return CmpCls < 0;
				return A.GetNodeTitle(ENodeTitleType::ListView).ToString() < B.GetNodeTitle(ENodeTitleType::ListView).ToString();
			};

			TMap<UNiagaraNode*, int32> InDegree;
			TMap<UNiagaraNode*, TArray<UNiagaraNode*>> Dependents;
			for (UNiagaraNode* N : AllNodes)
			{
				InDegree.Add(N, 0);
			}
			for (UNiagaraNode* N : AllNodes)
			{
				TSet<UNiagaraNode*> UpstreamSet;
				for (UEdGraphPin* Pin : N->Pins)
				{
					if (Pin && Pin->Direction == EGPD_Input)
					{
						if (UEdGraphPin* Src = TraceThroughReroutes(Pin))
						{
							if (UNiagaraNode* SrcNode = Cast<UNiagaraNode>(Src->GetOwningNode()))
							{
								if (SrcNode != N && InDegree.Contains(SrcNode) && !UpstreamSet.Contains(SrcNode))
								{
									UpstreamSet.Add(SrcNode);
									Dependents.FindOrAdd(SrcNode).Add(N);
									InDegree[N]++;
								}
							}
						}
					}
				}
			}

			TArray<UNiagaraNode*> Ready;
			for (UNiagaraNode* N : AllNodes)
			{
				if (InDegree[N] == 0)
				{
					Ready.Add(N);
				}
			}
			Ready.Sort([&](const UNiagaraNode& A, const UNiagaraNode& B) { return TieBreakLess(A, B); });

			TSet<UNiagaraNode*> Emitted;
			while (Ready.Num() > 0)
			{
				UNiagaraNode* Cur = Ready[0];
				Ready.RemoveAt(0);
				if (Emitted.Contains(Cur)) continue;
				Emitted.Add(Cur);
				OutOrdered.Add(Cur);

				if (TArray<UNiagaraNode*>* Deps = Dependents.Find(Cur))
				{
					for (UNiagaraNode* Dep : *Deps)
					{
						if (--InDegree[Dep] == 0)
						{
							Ready.Add(Dep);
						}
					}
					Ready.Sort([&](const UNiagaraNode& A, const UNiagaraNode& B) { return TieBreakLess(A, B); });
				}
			}

			// Append any remaining cycle/unvisited nodes deterministically.
			TArray<UNiagaraNode*> Remainder;
			for (UNiagaraNode* N : AllNodes)
			{
				if (!Emitted.Contains(N))
				{
					Remainder.Add(N);
				}
			}
			Remainder.Sort([&](const UNiagaraNode& A, const UNiagaraNode& B) { return TieBreakLess(A, B); });
			OutOrdered.Append(Remainder);
		}

		void AddVariableToParameterMapNodeCompat(UNiagaraNode* MapNode, bool bCreateInputPin, const FNiagaraVariable& Var)
		{
			if (!MapNode)
			{
				return;
			}
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 8)
			FNiagaraStackGraphUtilities::AddNewVariableToParameterMapNode(
				reinterpret_cast<UNiagaraNodeParameterMapBase*>(MapNode),
				bCreateInputPin,
				Var);
#else
			struct FDynamicPinAccessor : public UNiagaraNodeWithDynamicPins
			{
				static void InvokeOnNewTypedPinAdded(UNiagaraNodeWithDynamicPins* Target, UEdGraphPin*& Pin)
				{
					(Target->*(&FDynamicPinAccessor::OnNewTypedPinAdded))(Pin);
				}
			};
			const EEdGraphPinDirection Dir = bCreateInputPin ? EGPD_Input : EGPD_Output;
			UEdGraphPin* AddPin = nullptr;
			for (UEdGraphPin* Pin : MapNode->Pins)
			{
				if (Pin && Pin->Direction == Dir && IsDynamicAddPin(Pin))
				{
					AddPin = Pin;
					break;
				}
			}
			if (AddPin)
			{
				MapNode->Modify();
				AddPin->Modify();
				const UEdGraphSchema_Niagara* NiagaraSchema = GetDefault<UEdGraphSchema_Niagara>();
				AddPin->PinType = NiagaraSchema->TypeDefinitionToPinType(Var.GetType());
				AddPin->PinName = Var.GetName();
				MapNode->CreatePin(
					Dir,
					FEdGraphPinType(UEdGraphSchema_Niagara::PinCategoryMisc, FName(TEXT("DynamicAddPin")), nullptr, EPinContainerType::None, false, FEdGraphTerminalType()),
					TEXT("Add"));
				FDynamicPinAccessor::InvokeOnNewTypedPinAdded(static_cast<UNiagaraNodeWithDynamicPins*>(MapNode), AddPin);
				MapNode->MarkNodeRequiresSynchronization(TEXT("NiagaraDslAddParamPin"), true);
			}
#endif
		}

		// Refreshes every loaded UNiagaraNodeFunctionCall referencing a standalone UNiagaraScript.
		void RefreshReferencingFunctionCallsGlobal(UNiagaraScript* Script)
		{
			if (!Script) return;
			for (TObjectIterator<UNiagaraNodeFunctionCall> It; It; ++It)
			{
				UNiagaraNodeFunctionCall* CallNode = *It;
				if (CallNode && !CallNode->HasAnyFlags(RF_ClassDefaultObject) && CallNode->FunctionScript == Script)
				{
					CallNode->RefreshFromExternalChanges();
					CallNode->MarkNodeRequiresSynchronization(TEXT("NiagaraDslScriptUpdated"), true);
				}
			}
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
			if (FModuleManager::Get().IsModuleLoaded(TEXT("NiagaraEditor")))
			{
				FNiagaraEditorModule& EditorMod = FModuleManager::GetModuleChecked<FNiagaraEditorModule>(TEXT("NiagaraEditor"));
				EditorMod.ScriptApplied(Script, Script->GetExposedVersion().VersionGuid);
			}
#endif
		}

		FString LibraryVisibilityToString(ENiagaraScriptLibraryVisibility Vis)
		{
			switch (Vis)
			{
			case ENiagaraScriptLibraryVisibility::Library: return TEXT("Library");
			case ENiagaraScriptLibraryVisibility::Hidden: return TEXT("Hidden");
			case ENiagaraScriptLibraryVisibility::Unexposed:
			default: return TEXT("Unexposed");
			}
		}

		bool StringToLibraryVisibility(const FString& Str, ENiagaraScriptLibraryVisibility& OutVis)
		{
			if (Str.Equals(TEXT("Library"), ESearchCase::IgnoreCase)) { OutVis = ENiagaraScriptLibraryVisibility::Library; return true; }
			if (Str.Equals(TEXT("Unexposed"), ESearchCase::IgnoreCase)) { OutVis = ENiagaraScriptLibraryVisibility::Unexposed; return true; }
			if (Str.Equals(TEXT("Hidden"), ESearchCase::IgnoreCase)) { OutVis = ENiagaraScriptLibraryVisibility::Hidden; return true; }
			return false;
		}

		FString GetEnumEntryLabel(const UEnum* Enum, int32 Index)
		{
			if (!Enum || Index < 0 || Index >= Enum->NumEnums() - 1)
			{
				return FString::FromInt(Index);
			}
			FString Name = Enum->GetNameStringByIndex(Index);
			int32 ColonIdx = INDEX_NONE;
			if (Name.FindLastChar(TEXT(':'), ColonIdx))
			{
				Name = Name.Mid(ColonIdx + 1);
			}
			if (Name.StartsWith(TEXT("NewEnumerator")))
			{
				const FString Display = Enum->GetDisplayNameTextByIndex(Index).ToString();
				if (!Display.IsEmpty())
				{
					Name = Display;
				}
			}
			return Name;
		}

		bool ParseEnumEntryIndex(const UEnum* Enum, const FDslForm& ValForm, int32& OutIndex)
		{
			if (!Enum) return false;
			if (ValForm.Kind == EDslFormKind::Int)
			{
				const int32 Idx = static_cast<int32>(ValForm.IntValue);
				if (Idx >= 0 && Idx < Enum->NumEnums() - 1)
				{
					OutIndex = Idx;
					return true;
				}
				return false;
			}
			if (ValForm.Kind != EDslFormKind::String && ValForm.Kind != EDslFormKind::Symbol)
			{
				return false;
			}
			const FString& Target = ValForm.StringValue;
			const int32 NumEntries = Enum->NumEnums() - 1;
			for (int32 i = 0; i < NumEntries; ++i)
			{
				const FString ShortName = GetEnumEntryLabel(Enum, i);
				const FString FullName = Enum->GetNameStringByIndex(i);
				const FString DisplayName = Enum->GetDisplayNameTextByIndex(i).ToString();
				const FString* SourceStr = FTextInspector::GetSourceString(Enum->GetDisplayNameTextByIndex(i));
				if (Target.Equals(ShortName, ESearchCase::IgnoreCase)
					|| Target.Equals(FullName, ESearchCase::IgnoreCase)
					|| Target.Equals(DisplayName, ESearchCase::IgnoreCase)
					|| (SourceStr && Target.Equals(*SourceStr, ESearchCase::IgnoreCase)))
				{
					OutIndex = i;
					return true;
				}
			}
			return false;
		}

		// Refreshes every UNiagaraNodeFunctionCall across System & its emitters that references Script.
		void RefreshReferencingFunctionCalls(UNiagaraSystem& System, UNiagaraScript* Script)
		{
			if (!Script) return;

			auto RefreshGraph = [Script](UNiagaraGraph* Graph)
			{
				if (!Graph) return;
				TArray<UNiagaraNodeFunctionCall*> CallNodes;
				Graph->GetNodesOfClass<UNiagaraNodeFunctionCall>(CallNodes);
				for (UNiagaraNodeFunctionCall* CallNode : CallNodes)
				{
					if (CallNode && CallNode->FunctionScript == Script)
					{
						CallNode->RefreshFromExternalChanges();
						CallNode->MarkNodeRequiresSynchronization(TEXT("NiagaraDslScratchPadUpdated"), true);
					}
				}
			};

			if (UNiagaraScript* SpawnScript = System.GetSystemSpawnScript())
			{
				if (UNiagaraScriptSource* Src = Cast<UNiagaraScriptSource>(SpawnScript->GetLatestSource()))
				{
					RefreshGraph(Src->NodeGraph);
				}
			}
			if (UNiagaraScript* UpdateScript = System.GetSystemUpdateScript())
			{
				if (UNiagaraScriptSource* Src = Cast<UNiagaraScriptSource>(UpdateScript->GetLatestSource()))
				{
					RefreshGraph(Src->NodeGraph);
				}
			}
			for (const FNiagaraEmitterHandle& Handle : System.GetEmitterHandles())
			{
				if (FVersionedNiagaraEmitterData* Data = Handle.GetEmitterData())
				{
					if (UNiagaraScriptSource* Src = Cast<UNiagaraScriptSource>(Data->GraphSource))
					{
						RefreshGraph(Src->NodeGraph);
					}
				}
			}
		}

		// Assigns neat left-to-right NodePosX / NodePosY based on graph depth.
		void LayoutGraphCleanly(UNiagaraGraph& Graph)
		{
			TArray<UNiagaraNode*> Ordered;
			SortGraphNodesDeterministically(Graph, Ordered);

			TMap<UNiagaraNode*, int32> Depth;
			TMap<int32, int32> RowCountByDepth;
			for (UNiagaraNode* Node : Ordered)
			{
				int32 MaxParentDepth = -1;
				for (UEdGraphPin* Pin : Node->Pins)
				{
					if (Pin && Pin->Direction == EGPD_Input)
					{
						if (UEdGraphPin* Src = TraceThroughReroutes(Pin))
						{
							if (UNiagaraNode* SrcNode = Cast<UNiagaraNode>(Src->GetOwningNode()))
							{
								if (const int32* D = Depth.Find(SrcNode))
								{
									MaxParentDepth = FMath::Max(MaxParentDepth, *D);
								}
							}
						}
					}
				}
				const int32 MyDepth = MaxParentDepth + 1;
				Depth.Add(Node, MyDepth);
				const int32 Row = RowCountByDepth.FindOrAdd(MyDepth)++;
				Node->NodePosX = MyDepth * 360;
				Node->NodePosY = Row * 220;
			}
		}
	}

	UNiagaraScript* FindScratchPadScript(UNiagaraSystem& System, const FString& NameOrRef)
	{
		const FString TargetName = StripScratchPadPrefix(NameOrRef);
		if (TargetName.IsEmpty())
		{
			return nullptr;
		}
#if WITH_EDITORONLY_DATA
		for (UNiagaraScript* Script : System.ScratchPadScripts)
		{
			if (Script && Script->GetName().Equals(TargetName, ESearchCase::IgnoreCase))
			{
				return Script;
			}
		}
		for (const FNiagaraEmitterHandle& Handle : System.GetEmitterHandles())
		{
			if (FVersionedNiagaraEmitterData* Data = Handle.GetEmitterData())
			{
				if (Data->ScratchPads)
				{
					for (UNiagaraScript* Script : Data->ScratchPads->Scripts)
					{
						if (Script && Script->GetName().Equals(TargetName, ESearchCase::IgnoreCase))
						{
							return Script;
						}
					}
				}
			}
		}
#endif
		return nullptr;
	}

	FString FormatScriptReference(const UNiagaraSystem* ContextSystem, const UNiagaraScript* Script)
	{
		if (!Script)
		{
			return FString();
		}
#if WITH_EDITORONLY_DATA
		if (ContextSystem)
		{
			for (const UNiagaraScript* SP : ContextSystem->ScratchPadScripts)
			{
				if (SP == Script)
				{
					return FString::Printf(TEXT("scratch-pad/%s"), *Script->GetName());
				}
			}
			for (const FNiagaraEmitterHandle& Handle : ContextSystem->GetEmitterHandles())
			{
				if (const FVersionedNiagaraEmitterData* Data = Handle.GetEmitterData())
				{
					if (Data->ScratchPads)
					{
						for (const UNiagaraScript* SP : Data->ScratchPads->Scripts)
						{
							if (SP == Script)
							{
								return FString::Printf(TEXT("scratch-pad/%s"), *Script->GetName());
							}
						}
					}
				}
			}
		}
#endif
		return Script->GetPathName();
	}

	namespace
	{
		bool RaiseScriptImpl(
			const UNiagaraSystem* ContextSystem,
			const UNiagaraScript& Script,
			bool bStandalone,
			FDslForm& OutForm,
			FGraphDslError& OutError)
		{
			const UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(Script.GetLatestSource());
			UNiagaraGraph* Graph = Source ? Source->NodeGraph : nullptr;
			if (!Graph)
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal,
					FString::Printf(TEXT("Niagara script '%s' has no UNiagaraGraph."), *Script.GetName()));
				return false;
			}

			TArray<FDslForm> TopItems;
			TopItems.Add(FDslForm::MakeSymbol(bStandalone ? TEXT("script") : TEXT("scratch-pad")));
			TopItems.Add(Values::GraphName(Script.GetName()));

			const ENiagaraScriptUsage Usage = Script.GetUsage();
			if (bStandalone || Usage != ENiagaraScriptUsage::Module)
			{
				TopItems.Add(FDslForm::MakeSymbol(TEXT(":usage")));
				TopItems.Add(FDslForm::MakeString(UsageToScratchPadString(Usage)));
			}

#if WITH_EDITORONLY_DATA
			if (const FVersionedNiagaraScriptData* ScriptData = Script.GetLatestScriptData())
			{
				if (Usage == ENiagaraScriptUsage::Module || Usage == ENiagaraScriptUsage::DynamicInput)
				{
					const int32 Mask = ScriptData->ModuleUsageBitmask;
					if (Mask != 0 && Mask != DefaultParticleBitmask())
					{
						TopItems.Add(FDslForm::MakeSymbol(TEXT(":supported-usage")));
						const FString NamedMask = FormatSupportedUsageBitmask(Mask);
						TopItems.Add(NamedMask.IsEmpty() ? FDslForm::MakeInt(Mask) : FDslForm::MakeString(NamedMask));
					}
				}
				if (bStandalone)
				{
					if (ScriptData->LibraryVisibility != ENiagaraScriptLibraryVisibility::Unexposed)
					{
						TopItems.Add(FDslForm::MakeSymbol(TEXT(":library-visibility")));
						TopItems.Add(FDslForm::MakeString(LibraryVisibilityToString(ScriptData->LibraryVisibility)));
					}
					if (!ScriptData->Category.IsEmpty())
					{
						TopItems.Add(FDslForm::MakeSymbol(TEXT(":category")));
						TopItems.Add(FDslForm::MakeString(ScriptData->Category.ToString()));
					}
					if (!ScriptData->Description.IsEmpty())
					{
						TopItems.Add(FDslForm::MakeSymbol(TEXT(":description")));
						TopItems.Add(FDslForm::MakeString(ScriptData->Description.ToString()));
					}
					if (!ScriptData->Keywords.IsEmpty())
					{
						TopItems.Add(FDslForm::MakeSymbol(TEXT(":keywords")));
						TopItems.Add(FDslForm::MakeString(ScriptData->Keywords.ToString()));
					}
				}
			}
#endif

		TArray<UNiagaraNode*> OrderedNodes;
		SortGraphNodesDeterministically(*Graph, OrderedNodes);

		TMap<const UEdGraphNode*, FString> NodeIds;
		TMap<FString, int32> PrefixCounters;
		for (UNiagaraNode* Node : OrderedNodes)
		{
			const FString Prefix = NodePrefixForClass(Node);
			const int32 Num = ++PrefixCounters.FindOrAdd(Prefix);
			NodeIds.Add(Node, FString::Printf(TEXT("%s_%d"), *Prefix, Num));
		}

		for (UNiagaraNode* Node : OrderedNodes)
		{
			const FString& NodeId = NodeIds[Node];
			TArray<FDslForm> BodyItems;

			if (const UNiagaraNodeInput* InNode = Cast<UNiagaraNodeInput>(Node))
			{
				BodyItems.Add(Values::GraphName(TEXT("Input")));
				BodyItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
				BodyItems.Add(FDslForm::MakeString(TypeDefOrParamMapToName(InNode->Input.GetType())));
				BodyItems.Add(FDslForm::MakeSymbol(TEXT(":name")));
				BodyItems.Add(Values::GraphName(InNode->Input.GetName().ToString()));
				if (InNode->Usage != ENiagaraInputNodeUsage::Parameter)
				{
					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":usage")));
					BodyItems.Add(FDslForm::MakeString(InputUsageToString(InNode->Usage)));
				}
			}
			else if (IsNodeClassNamed(Node, TEXT("NiagaraNodeParameterMapGet")))
			{
				BodyItems.Add(Values::GraphName(TEXT("MapGet")));
				for (UEdGraphPin* Pin : Node->Pins)
				{
					if (Pin && Pin->Direction == EGPD_Input && Node->IsParameterMapPin(Pin))
					{
						if (UEdGraphPin* Src = TraceThroughReroutes(Pin))
						{
							BodyItems.Add(FDslForm::MakeSymbol(TEXT(":in")));
							BodyItems.Add(FormatPinRef(*Src, NodeIds));
						}
						break;
					}
				}
				for (UEdGraphPin* Pin : Node->Pins)
				{
					if (!Pin || Pin->Direction != EGPD_Output || IsDynamicAddPin(Pin))
					{
						continue;
					}
					const FNiagaraTypeDefinition PinType = GetPinNiagaraType(Pin);
					TArray<FDslForm> PinItems;
					PinItems.Add(FDslForm::MakeSymbol(TEXT("pin")));
					PinItems.Add(Values::GraphName(Pin->PinName.ToString()));
					PinItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
					PinItems.Add(FDslForm::MakeString(TypeDefOrParamMapToName(PinType)));

					// Check paired default pin (wired custom default or non-autogenerated literal) and script variable default.
					UEdGraphPin* DefaultPin = FindMapGetDefaultPin(*Node, *Pin);
					if (DefaultPin && TraceThroughReroutes(DefaultPin))
					{
						PinItems.Add(FDslForm::MakeSymbol(TEXT(":default")));
						PinItems.Add(FormatPinRef(*TraceThroughReroutes(DefaultPin), NodeIds));
					}
					else
					{
						bool bEmittedDefault = false;
						if (UNiagaraScriptVariable* ScriptVar = Graph->GetScriptVariable(Pin->PinName))
						{
							if (ScriptVar->DefaultMode == ENiagaraDefaultMode::Value && ScriptVar->Variable.IsDataAllocated())
							{
								const uint8* DefBytes = ScriptVar->GetDefaultValueData();
								const int32 TypeSize = PinType.GetSize();
								bool bAllZero = true;
								if (DefBytes && TypeSize > 0)
								{
									for (int32 b = 0; b < TypeSize; ++b)
									{
										if (DefBytes[b] != 0)
										{
											bAllZero = false;
											break;
										}
									}
								}
								FDslForm LitForm;
								if (!bAllZero && DefBytes && TypeSize > 0 && Codec::RaiseBytesValue(PinType, DefBytes, TypeSize, LitForm))
								{
									PinItems.Add(FDslForm::MakeSymbol(TEXT(":default")));
									PinItems.Add(MoveTemp(LitForm));
									bEmittedDefault = true;
								}
							}
						}
						if (!bEmittedDefault && DefaultPin && !DefaultPin->DefaultValue.IsEmpty()
							&& DefaultPin->DefaultValue != DefaultPin->AutogeneratedDefaultValue)
						{
							FDslForm LitForm;
							if (RaisePinDefaultLiteral(*DefaultPin, LitForm))
							{
								PinItems.Add(FDslForm::MakeSymbol(TEXT(":default")));
								PinItems.Add(MoveTemp(LitForm));
							}
						}
					}

					BodyItems.Add(FDslForm::MakeList(MoveTemp(PinItems)));
				}
			}
			else if (IsNodeClassNamed(Node, TEXT("NiagaraNodeParameterMapSet")))
			{
				BodyItems.Add(Values::GraphName(TEXT("MapSet")));
				for (UEdGraphPin* Pin : Node->Pins)
				{
					if (Pin && Pin->Direction == EGPD_Input && Node->IsParameterMapPin(Pin))
					{
						if (UEdGraphPin* Src = TraceThroughReroutes(Pin))
						{
							BodyItems.Add(FDslForm::MakeSymbol(TEXT(":in")));
							BodyItems.Add(FormatPinRef(*Src, NodeIds));
						}
						break;
					}
				}
				for (UEdGraphPin* Pin : Node->Pins)
				{
					if (!Pin || Pin->Direction != EGPD_Input || IsDynamicAddPin(Pin) || Node->IsParameterMapPin(Pin))
					{
						continue;
					}
					const FNiagaraTypeDefinition PinType = GetPinNiagaraType(Pin);
					TArray<FDslForm> PinItems;
					PinItems.Add(FDslForm::MakeSymbol(TEXT("pin")));
					PinItems.Add(Values::GraphName(Pin->PinName.ToString()));
					PinItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
					PinItems.Add(FDslForm::MakeString(TypeDefOrParamMapToName(PinType)));

					if (UEdGraphPin* Src = TraceThroughReroutes(Pin))
					{
						PinItems.Add(FDslForm::MakeSymbol(TEXT(":value")));
						PinItems.Add(FormatPinRef(*Src, NodeIds));
					}
					else
					{
						FDslForm LitForm;
						if (RaisePinDefaultLiteral(*Pin, LitForm))
						{
							PinItems.Add(FDslForm::MakeSymbol(TEXT(":value")));
							PinItems.Add(MoveTemp(LitForm));
						}
					}
					BodyItems.Add(FDslForm::MakeList(MoveTemp(PinItems)));
				}
			}
			else if (const UNiagaraNodeCustomHlsl* HlslNode = Cast<UNiagaraNodeCustomHlsl>(Node))
			{
				BodyItems.Add(Values::GraphName(TEXT("CustomHlsl")));
				if (!HlslNode->Signature.Name.IsNone())
				{
					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":title")));
					BodyItems.Add(FDslForm::MakeString(HlslNode->Signature.Name.ToString()));
				}
				if (HlslNode->ScriptUsage != ENiagaraScriptUsage::Function)
				{
					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":script-usage")));
					BodyItems.Add(FDslForm::MakeString(UsageToScratchPadString(HlslNode->ScriptUsage)));
				}
				BodyItems.Add(FDslForm::MakeSymbol(TEXT(":code")));
				BodyItems.Add(FDslForm::MakeString(ReadCustomHlslCode(*HlslNode)));

				for (const FNiagaraVariable& InVar : HlslNode->Signature.Inputs)
				{
					TArray<FDslForm> PinItems;
					PinItems.Add(FDslForm::MakeSymbol(TEXT("pin")));
					PinItems.Add(Values::GraphName(InVar.GetName().ToString()));
					PinItems.Add(FDslForm::MakeSymbol(TEXT(":dir")));
					PinItems.Add(FDslForm::MakeString(TEXT("in")));
					PinItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
					PinItems.Add(FDslForm::MakeString(TypeDefOrParamMapToName(InVar.GetType())));

					if (UEdGraphPin* Pin = HlslNode->FindPin(InVar.GetName(), EGPD_Input))
					{
						if (UEdGraphPin* Src = TraceThroughReroutes(Pin))
						{
							PinItems.Add(FDslForm::MakeSymbol(TEXT(":value")));
							PinItems.Add(FormatPinRef(*Src, NodeIds));
						}
						else
						{
							FDslForm LitForm;
							if (RaisePinDefaultLiteral(*Pin, LitForm))
							{
								PinItems.Add(FDslForm::MakeSymbol(TEXT(":value")));
								PinItems.Add(MoveTemp(LitForm));
							}
						}
					}
					BodyItems.Add(FDslForm::MakeList(MoveTemp(PinItems)));
				}
				for (const FNiagaraVariable& OutVar : HlslNode->Signature.Outputs)
				{
					TArray<FDslForm> PinItems;
					PinItems.Add(FDslForm::MakeSymbol(TEXT("pin")));
					PinItems.Add(Values::GraphName(OutVar.GetName().ToString()));
					PinItems.Add(FDslForm::MakeSymbol(TEXT(":dir")));
					PinItems.Add(FDslForm::MakeString(TEXT("out")));
					PinItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
					PinItems.Add(FDslForm::MakeString(TypeDefOrParamMapToName(OutVar.GetType())));
					BodyItems.Add(FDslForm::MakeList(MoveTemp(PinItems)));
				}
			}
			else if (const UNiagaraNodeOp* OpNode = Cast<UNiagaraNodeOp>(Node))
			{
				BodyItems.Add(Values::GraphName(TEXT("Op")));
				BodyItems.Add(FDslForm::MakeSymbol(TEXT(":op")));
				BodyItems.Add(FDslForm::MakeString(OpNode->OpName.ToString()));
				for (UEdGraphPin* Pin : OpNode->Pins)
				{
					if (!Pin || Pin->Direction != EGPD_Input || IsDynamicAddPin(Pin)) continue;
					if (UEdGraphPin* Src = TraceThroughReroutes(Pin))
					{
						BodyItems.Add(Values::KeywordName(Pin->PinName.ToString()));
						BodyItems.Add(FormatPinRef(*Src, NodeIds));
					}
					else
					{
						FDslForm LitForm;
						if (RaisePinDefaultLiteral(*Pin, LitForm))
						{
							BodyItems.Add(Values::KeywordName(Pin->PinName.ToString()));
							BodyItems.Add(MoveTemp(LitForm));
						}
					}
				}
			}
			else if (const UNiagaraNodeFunctionCall* CallNode = Cast<UNiagaraNodeFunctionCall>(Node))
			{
				BodyItems.Add(Values::GraphName(TEXT("FunctionCall")));
				if (CallNode->FunctionScript)
				{
					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":script")));
					BodyItems.Add(FDslForm::MakeString(FormatScriptReference(ContextSystem, CallNode->FunctionScript)));
					const FString NonExposedVer = Bridge::FormatNonExposedScriptVersion(*CallNode->FunctionScript, CallNode->SelectedScriptVersion);
					if (!NonExposedVer.IsEmpty())
					{
						BodyItems.Add(FDslForm::MakeSymbol(TEXT(":version")));
						BodyItems.Add(FDslForm::MakeString(NonExposedVer));
					}
					for (UEdGraphPin* Pin : CallNode->Pins)
					{
						if (!Pin || Pin->Direction != EGPD_Input || IsDynamicAddPin(Pin)) continue;
						if (UEdGraphPin* Src = TraceThroughReroutes(Pin))
						{
							BodyItems.Add(Values::KeywordName(Pin->PinName.ToString()));
							BodyItems.Add(FormatPinRef(*Src, NodeIds));
						}
						else
						{
							FDslForm LitForm;
							if (RaisePinDefaultLiteral(*Pin, LitForm))
							{
								BodyItems.Add(Values::KeywordName(Pin->PinName.ToString()));
								BodyItems.Add(MoveTemp(LitForm));
							}
						}
					}
				}
				else if (!CallNode->Signature.Name.IsNone())
				{
					// Data Interface member/signature FunctionCall node (e.g. DataChannelRead::Read, Grid2D::Sample).
					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":di-func")));
					BodyItems.Add(FDslForm::MakeString(CallNode->Signature.Name.ToString()));
					if (!CallNode->FunctionSpecifiers.IsEmpty())
					{
						TArray<FDslForm> SpecItems;
						SpecItems.Add(FDslForm::MakeSymbol(TEXT("struct")));
						TArray<FName> SpecKeys;
						CallNode->FunctionSpecifiers.GetKeys(SpecKeys);
						SpecKeys.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
						for (const FName K : SpecKeys)
						{
							SpecItems.Add(Values::KeywordName(K.ToString()));
							SpecItems.Add(FDslForm::MakeString(CallNode->FunctionSpecifiers[K].ToString()));
						}
						BodyItems.Add(FDslForm::MakeSymbol(TEXT(":specifiers")));
						BodyItems.Add(FDslForm::MakeList(MoveTemp(SpecItems)));
					}
					for (const FNiagaraVariableBase& InVar : CallNode->Signature.Inputs)
					{
						TArray<FDslForm> PinItems;
						PinItems.Add(FDslForm::MakeSymbol(TEXT("pin")));
						PinItems.Add(Values::GraphName(InVar.GetName().ToString()));
						PinItems.Add(FDslForm::MakeSymbol(TEXT(":dir")));
						PinItems.Add(FDslForm::MakeString(TEXT("in")));
						PinItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
						PinItems.Add(FDslForm::MakeString(TypeDefOrParamMapToName(InVar.GetType())));
						if (UEdGraphPin* Pin = CallNode->FindPin(InVar.GetName(), EGPD_Input))
						{
							if (UEdGraphPin* Src = TraceThroughReroutes(Pin))
							{
								PinItems.Add(FDslForm::MakeSymbol(TEXT(":value")));
								PinItems.Add(FormatPinRef(*Src, NodeIds));
							}
							else
							{
								FDslForm LitForm;
								if (RaisePinDefaultLiteral(*Pin, LitForm))
								{
									PinItems.Add(FDslForm::MakeSymbol(TEXT(":value")));
									PinItems.Add(MoveTemp(LitForm));
								}
							}
						}
						BodyItems.Add(FDslForm::MakeList(MoveTemp(PinItems)));
					}
					for (const FNiagaraVariableBase& OutVar : CallNode->Signature.Outputs)
					{
						TArray<FDslForm> PinItems;
						PinItems.Add(FDslForm::MakeSymbol(TEXT("pin")));
						PinItems.Add(Values::GraphName(OutVar.GetName().ToString()));
						PinItems.Add(FDslForm::MakeSymbol(TEXT(":dir")));
						PinItems.Add(FDslForm::MakeString(TEXT("out")));
						PinItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
						PinItems.Add(FDslForm::MakeString(TypeDefOrParamMapToName(OutVar.GetType())));
						BodyItems.Add(FDslForm::MakeList(MoveTemp(PinItems)));
					}
				}
			}
			else if (const UNiagaraNodeOutput* OutNode = Cast<UNiagaraNodeOutput>(Node))
			{
				BodyItems.Add(Values::GraphName(TEXT("Output")));
				for (const FNiagaraVariable& OutVar : OutNode->Outputs)
				{
					TArray<FDslForm> PinItems;
					PinItems.Add(FDslForm::MakeSymbol(TEXT("pin")));
					PinItems.Add(Values::GraphName(OutVar.GetName().ToString()));
					PinItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
					PinItems.Add(FDslForm::MakeString(TypeDefOrParamMapToName(OutVar.GetType())));
					if (UEdGraphPin* Pin = OutNode->FindPin(OutVar.GetName(), EGPD_Input))
					{
						if (UEdGraphPin* Src = TraceThroughReroutes(Pin))
						{
							PinItems.Add(FDslForm::MakeSymbol(TEXT(":value")));
							PinItems.Add(FormatPinRef(*Src, NodeIds));
						}
						else
						{
							FDslForm LitForm;
							if (RaisePinDefaultLiteral(*Pin, LitForm))
							{
								PinItems.Add(FDslForm::MakeSymbol(TEXT(":value")));
								PinItems.Add(MoveTemp(LitForm));
							}
						}
					}
					BodyItems.Add(FDslForm::MakeList(MoveTemp(PinItems)));
				}
			}
			else if (IsNodeClassNamed(Node, TEXT("NiagaraNodeIf")))
			{
				BodyItems.Add(Values::GraphName(TEXT("If")));
				if (UEdGraphPin* CondPin = Node->FindPin(TEXT("Condition"), EGPD_Input))
				{
					if (UEdGraphPin* Src = TraceThroughReroutes(CondPin))
					{
						BodyItems.Add(FDslForm::MakeSymbol(TEXT(":condition")));
						BodyItems.Add(FormatPinRef(*Src, NodeIds));
					}
					else
					{
						FDslForm Lit;
						if (RaisePinDefaultLiteral(*CondPin, Lit))
						{
							BodyItems.Add(FDslForm::MakeSymbol(TEXT(":condition")));
							BodyItems.Add(MoveTemp(Lit));
						}
					}
				}
				for (UEdGraphPin* OutPin : Node->Pins)
				{
					if (!OutPin || OutPin->Direction != EGPD_Output || IsDynamicAddPin(OutPin)) continue;
					const FNiagaraTypeDefinition OutType = GetPinNiagaraType(OutPin);
					TArray<FDslForm> PinItems;
					PinItems.Add(FDslForm::MakeSymbol(TEXT("pin")));
					PinItems.Add(Values::GraphName(OutPin->PinName.ToString()));
					PinItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
					PinItems.Add(FDslForm::MakeString(TypeDefOrParamMapToName(OutType)));

					const FString TruePinName = FString::Printf(TEXT("%s if True"), *OutPin->PinName.ToString());
					const FString FalsePinName = FString::Printf(TEXT("%s if False"), *OutPin->PinName.ToString());
					if (UEdGraphPin* TP = Node->FindPin(*TruePinName, EGPD_Input))
					{
						if (UEdGraphPin* Src = TraceThroughReroutes(TP))
						{
							PinItems.Add(FDslForm::MakeSymbol(TEXT(":true")));
							PinItems.Add(FormatPinRef(*Src, NodeIds));
						}
						else
						{
							FDslForm Lit;
							if (RaisePinDefaultLiteral(*TP, Lit))
							{
								PinItems.Add(FDslForm::MakeSymbol(TEXT(":true")));
								PinItems.Add(MoveTemp(Lit));
							}
						}
					}
					if (UEdGraphPin* FP = Node->FindPin(*FalsePinName, EGPD_Input))
					{
						if (UEdGraphPin* Src = TraceThroughReroutes(FP))
						{
							PinItems.Add(FDslForm::MakeSymbol(TEXT(":false")));
							PinItems.Add(FormatPinRef(*Src, NodeIds));
						}
						else
						{
							FDslForm Lit;
							if (RaisePinDefaultLiteral(*FP, Lit))
							{
								PinItems.Add(FDslForm::MakeSymbol(TEXT(":false")));
								PinItems.Add(MoveTemp(Lit));
							}
						}
					}
					BodyItems.Add(FDslForm::MakeList(MoveTemp(PinItems)));
				}
			}
			else if (IsNodeClassNamed(Node, TEXT("NiagaraNodeStaticSwitch")))
			{
				BodyItems.Add(Values::GraphName(TEXT("StaticSwitch")));

				FName ParamName = NAME_None;
				if (const FNameProperty* NameProp = FindFProperty<FNameProperty>(Node->GetClass(), TEXT("InputParameterName")))
				{
					ParamName = NameProp->GetPropertyValue_InContainer(Node);
				}

				uint8 SwitchTypeRaw = 0; // 0=Bool, 1=Integer, 2=Enum
				const UEnum* SwitchEnum = nullptr;
				FName SwitchConstant = NAME_None;
				bool bExposeAsPin = false;
				if (const FStructProperty* DataProp = FindFProperty<FStructProperty>(Node->GetClass(), TEXT("SwitchTypeData")))
				{
					const void* DataPtr = DataProp->ContainerPtrToValuePtr<void>(Node);
					if (const FProperty* TypeProp = DataProp->Struct->FindPropertyByName(TEXT("SwitchType")))
					{
						if (const FEnumProperty* EP = CastField<FEnumProperty>(TypeProp))
						{
							SwitchTypeRaw = static_cast<uint8>(EP->GetUnderlyingProperty()->GetUnsignedIntPropertyValue(EP->ContainerPtrToValuePtr<void>(DataPtr)));
						}
						else if (const FByteProperty* BP = CastField<FByteProperty>(TypeProp))
						{
							SwitchTypeRaw = BP->GetPropertyValue_InContainer(DataPtr);
						}
					}
					if (const FObjectPropertyBase* EnumProp = FindFProperty<FObjectPropertyBase>(DataProp->Struct, TEXT("Enum")))
					{
						SwitchEnum = Cast<UEnum>(EnumProp->GetObjectPropertyValue_InContainer(DataPtr));
					}
					if (const FNameProperty* ConstProp = FindFProperty<FNameProperty>(DataProp->Struct, TEXT("SwitchConstant")))
					{
						SwitchConstant = ConstProp->GetPropertyValue_InContainer(DataPtr);
					}
					if (const FBoolProperty* PinProp = FindFProperty<FBoolProperty>(DataProp->Struct, TEXT("bExposeAsPin")))
					{
						bExposeAsPin = PinProp->GetPropertyValue_InContainer(DataPtr);
					}
				}

				int32 NumOptions = 2;
				if (const FIntProperty* NumOptProp = FindFProperty<FIntProperty>(Node->GetClass(), TEXT("NumOptionsPerVariable")))
				{
					NumOptions = NumOptProp->GetPropertyValue_InContainer(Node);
				}

				if (!ParamName.IsNone())
				{
					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":name")));
					BodyItems.Add(Values::GraphName(ParamName.ToString()));
				}

				const FString SwitchTypeStr = (SwitchTypeRaw == 1) ? TEXT("Integer") : (SwitchTypeRaw == 2 ? TEXT("Enum") : TEXT("Bool"));
				BodyItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
				BodyItems.Add(FDslForm::MakeString(SwitchTypeStr));

				if (SwitchTypeRaw == 2 && SwitchEnum)
				{
					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":enum")));
					BodyItems.Add(FDslForm::MakeString(SwitchEnum->GetPathName()));
				}
				if (SwitchTypeRaw == 1 && NumOptions != 2)
				{
					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":options")));
					BodyItems.Add(FDslForm::MakeInt(NumOptions));
				}
				if (!SwitchConstant.IsNone())
				{
					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":constant")));
					BodyItems.Add(FDslForm::MakeString(SwitchConstant.ToString()));
				}
				if (bExposeAsPin && SwitchConstant.IsNone())
				{
					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":expose-as-pin")));
					BodyItems.Add(FDslForm::MakeBool(true));
					if (UEdGraphPin* SelPin = Node->FindPin(TEXT("Selector"), EGPD_Input))
					{
						if (UEdGraphPin* Src = TraceThroughReroutes(SelPin))
						{
							BodyItems.Add(FDslForm::MakeSymbol(TEXT(":selector")));
							BodyItems.Add(FormatPinRef(*Src, NodeIds));
						}
						else
						{
							FDslForm Lit;
							if (RaisePinDefaultLiteral(*SelPin, Lit))
							{
								BodyItems.Add(FDslForm::MakeSymbol(TEXT(":selector")));
								BodyItems.Add(MoveTemp(Lit));
							}
						}
					}
				}
				else if (SwitchConstant.IsNone())
				{
					FNiagaraTypeDefinition InputType = FNiagaraTypeDefinition::GetBoolDef();
					if (SwitchTypeRaw == 1) InputType = FNiagaraTypeDefinition::GetIntDef();
					else if (SwitchTypeRaw == 2 && SwitchEnum) InputType = FNiagaraTypeDefinition(const_cast<UEnum*>(SwitchEnum));

					int32 DefaultVal = 0;
					const TMap<FNiagaraVariable, TObjectPtr<UNiagaraScriptVariable>>& MetaMap = Graph->GetAllMetaData();
					if (const TObjectPtr<UNiagaraScriptVariable>* FoundVar = MetaMap.Find(FNiagaraVariable(InputType, ParamName)))
					{
						if (*FoundVar)
						{
							DefaultVal = (*FoundVar)->GetStaticSwitchDefaultValue();
						}
					}
					else if (const UNiagaraScriptVariable* ByName = Graph->GetScriptVariable(ParamName))
					{
						DefaultVal = ByName->GetStaticSwitchDefaultValue();
					}

					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":default")));
					if (SwitchTypeRaw == 0)
					{
						BodyItems.Add(FDslForm::MakeBool(DefaultVal != 0));
					}
					else if (SwitchTypeRaw == 1)
					{
						BodyItems.Add(FDslForm::MakeInt(DefaultVal));
					}
					else if (SwitchEnum)
					{
						BodyItems.Add(FDslForm::MakeString(GetEnumEntryLabel(SwitchEnum, DefaultVal)));
					}
					else
					{
						BodyItems.Add(FDslForm::MakeInt(DefaultVal));
					}
				}

				// Emit one (pin `OutVar` :type "Type" :`Option1` Val1 :`Option2` Val2 ...) per OutputVar.
				for (UEdGraphPin* OutPin : Node->Pins)
				{
					if (!OutPin || OutPin->Direction != EGPD_Output || IsDynamicAddPin(OutPin)) continue;
					const FNiagaraTypeDefinition OutType = GetPinNiagaraType(OutPin);
					const FString OutName = OutPin->PinName.ToString();
					const FString Prefix = OutName + TEXT(" if ");

					TArray<FDslForm> PinItems;
					PinItems.Add(FDslForm::MakeSymbol(TEXT("pin")));
					PinItems.Add(Values::GraphName(OutName));
					PinItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
					PinItems.Add(FDslForm::MakeString(TypeDefOrParamMapToName(OutType)));

					for (UEdGraphPin* InPin : Node->Pins)
					{
						if (!InPin || InPin->Direction != EGPD_Input || IsDynamicAddPin(InPin)) continue;
						const FString InPinName = InPin->PinName.ToString();
						if (!InPinName.StartsWith(Prefix, ESearchCase::CaseSensitive)) continue;
						const FString Suffix = InPinName.Mid(Prefix.Len());

						if (UEdGraphPin* Src = TraceThroughReroutes(InPin))
						{
							PinItems.Add(Values::KeywordName(Suffix));
							PinItems.Add(FormatPinRef(*Src, NodeIds));
						}
						else
						{
							FDslForm Lit;
							if (RaisePinDefaultLiteral(*InPin, Lit))
							{
								PinItems.Add(Values::KeywordName(Suffix));
								PinItems.Add(MoveTemp(Lit));
							}
						}
					}
					BodyItems.Add(FDslForm::MakeList(MoveTemp(PinItems)));
				}
			}
			else
			{
				BodyItems.Add(FDslForm::MakeSymbol(TEXT("opaque")));
				BodyItems.Add(FDslForm::MakeString(TEXT("NiagaraNode")));
				BodyItems.Add(FDslForm::MakeString(Node->GetClass()->GetName()));
			}

			FDslForm BindForm = FDslForm::MakeList({
				FDslForm::MakeSymbol(TEXT("bind")),
				Values::GraphName(NodeId),
				FDslForm::MakeList(MoveTemp(BodyItems))
			});
			Comments::AttachFormComment(BindForm, Comments::ReadNodeComment(Node));
			TopItems.Add(MoveTemp(BindForm));
		}

		OutForm = FDslForm::MakeList(MoveTemp(TopItems));
		Comments::AttachFormComment(OutForm, Comments::ReadScriptComment(&Script));
		return true;
	}

	bool LowerScriptBodyImpl(
		UNiagaraSystem* ContextSystem,
		UNiagaraScript& TargetScript,
		const FDslForm& Form,
		int32 Cursor,
		const FString& ScriptName,
		ENiagaraScriptUsage Usage,
		int32 SupportedBitmask,
		bool bStandalone,
		TOptional<ENiagaraScriptLibraryVisibility> LibraryVisibility,
		TOptional<FString> Category,
		TOptional<FString> Description,
		TOptional<FString> Keywords,
		FGraphDslError& OutError)
	{
		UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(TargetScript.GetLatestSource());
		UNiagaraGraph* Graph = Source ? Source->NodeGraph : nullptr;
		if (!Source || !Graph)
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal,
				FString::Printf(TEXT("Niagara script '%s' lacks a UNiagaraScriptSource/UNiagaraGraph."), *ScriptName));
			return false;
		}

		TargetScript.Modify();
		Source->Modify();
		Graph->Modify();

		TargetScript.SetUsage(Usage);
#if WITH_EDITORONLY_DATA
		if (FVersionedNiagaraScriptData* ScriptData = TargetScript.GetLatestScriptData())
		{
			ScriptData->ModuleUsageBitmask = SupportedBitmask;
			if (bStandalone)
			{
				ScriptData->LibraryVisibility = LibraryVisibility.Get(ENiagaraScriptLibraryVisibility::Unexposed);
				ScriptData->Category = Category.IsSet() ? FText::FromString(*Category) : FText::GetEmpty();
				ScriptData->Description = Description.IsSet() ? FText::FromString(*Description) : FText::GetEmpty();
				ScriptData->Keywords = Keywords.IsSet() ? FText::FromString(*Keywords) : FText::GetEmpty();
			}
		}
#endif
		Comments::WriteScriptComment(&TargetScript, Comments::ExtractFormComment(Form));

		// Clear old nodes transactionally before rebuilding graph from DSL.
		TArray<UEdGraphNode*> OldNodes = Graph->Nodes;
		for (UEdGraphNode* OldNode : OldNodes)
		{
			if (OldNode)
			{
				OldNode->Modify();
				Graph->RemoveNode(OldNode);
			}
		}

		struct FPendingWire
		{
			UEdGraphPin* TargetPin = nullptr;
			const FDslForm* ValueForm = nullptr;
			int32 Line = 0;
		};
		struct FPendingMapGetDefault
		{
			UNiagaraNode* MapGetNode = nullptr;
			FName VarName;
			FNiagaraTypeDefinition TypeDef;
			const FDslForm* DefaultForm = nullptr;
			int32 Line = 0;
		};

		TMap<FString, UNiagaraNode*> NodesById;
		TArray<FPendingWire> PendingWires;
		TArray<FPendingMapGetDefault> PendingMapGetDefaults;
		UNiagaraNodeOutput* CreatedOutputNode = nullptr;

		// Pass 1: Spawn and configure all bound nodes.
		for (int32 Idx = Cursor; Idx < Form.Items.Num(); ++Idx)
		{
			const FDslForm& BindForm = Form.Items[Idx];
			if (!IsListForm(BindForm) || !BindForm.Head().Equals(TEXT("bind"), ESearchCase::CaseSensitive)
				|| BindForm.Items.Num() != 3 || !IsSymbolForm(BindForm.Items[1]) || !IsListForm(BindForm.Items[2]))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					FString::Printf(TEXT("Expected (bind `NodeId` (`NodeKind` ...)) inside scratch-pad '%s', got %s."),
						*ScriptName, *DescribeForm(BindForm)), FString(), BindForm.Line);
				return false;
			}

			const FString NodeId = BindForm.Items[1].StringValue;
			if (NodesById.Contains(NodeId))
			{
				OutError = FGraphDslError::Make(ErrorCodes::DuplicateName, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Duplicate node bind id '%s' in scratch-pad '%s'."), *NodeId, *ScriptName),
					FString(), BindForm.Line);
				return false;
			}

			const FDslForm& Spec = BindForm.Items[2];
			if (Spec.Items.IsEmpty() || !IsSymbolForm(Spec.Items[0]))
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					TEXT("Node spec must start with a node kind symbol (e.g. `Input`, `MapGet`, `CustomHlsl`, `MapSet`, `Output`)."),
					FString(), Spec.Line);
				return false;
			}
			const FString NodeKind = Spec.Items[0].StringValue;

			if (NodeKind.Equals(TEXT("Input"), ESearchCase::CaseSensitive))
			{
				FString TypeStr = TEXT("ParameterMap");
				FString InputName = TEXT("InputMap");
				ENiagaraInputNodeUsage InUsage = ENiagaraInputNodeUsage::Parameter;

				TArray<TPair<FString, const FDslForm*>> Pairs;
				if (!Values::ParseKeywordPairs(Spec, 1, Pairs))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed `Input` node keywords."), FString(), Spec.Line);
					return false;
				}
				for (const auto& P : Pairs)
				{
					if (P.Key == TEXT("type")) TypeStr = P.Value->StringValue;
					else if (P.Key == TEXT("name")) InputName = P.Value->StringValue;
					else if (P.Key == TEXT("usage"))
					{
						if (!StringToInputUsage(P.Value->StringValue, InUsage))
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Invalid Input :usage '%s'."), *P.Value->StringValue), FString(), P.Value->Line);
							return false;
						}
					}
				}
				FNiagaraTypeDefinition TypeDef;
				FString TypeErr;
				if (!TypeNameOrParamMap(TypeStr, TypeDef, TypeErr))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), Spec.Line);
					return false;
				}

				FGraphNodeCreator<UNiagaraNodeInput> Creator(*Graph);
				UNiagaraNodeInput* InNode = Creator.CreateNode(false);
				InNode->Input = FNiagaraVariable(TypeDef, FName(*InputName));
				InNode->Usage = InUsage;
				Creator.Finalize();
				NodesById.Add(NodeId, InNode);
			}
			else if (NodeKind.Equals(TEXT("MapGet"), ESearchCase::CaseSensitive))
			{
				UClass* MapGetClass = FindNiagaraEditorNodeClass(TEXT("NiagaraNodeParameterMapGet"));
				if (!MapGetClass)
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal, TEXT("Could not find UNiagaraNodeParameterMapGet class."));
					return false;
				}
				UNiagaraNode* MapGetNode = NewObject<UNiagaraNode>(Graph, MapGetClass, NAME_None, RF_Transactional);
				Graph->AddNode(MapGetNode, false, false);
				MapGetNode->CreateNewGuid();
				MapGetNode->PostPlacedNewNode();
				MapGetNode->AllocateDefaultPins();

				const FDslForm* InMapRef = nullptr;
				int32 ItemIdx = 1;
				while (ItemIdx < Spec.Items.Num() && Spec.Items[ItemIdx].IsKeyword())
				{
					if (ItemIdx + 1 >= Spec.Items.Num()) break;
					const FString Key = Spec.Items[ItemIdx].KeywordBody();
					const FDslForm& Val = Spec.Items[ItemIdx + 1];
					ItemIdx += 2;
					if (Key == TEXT("in")) InMapRef = &Val;
				}

				if (InMapRef)
				{
					for (UEdGraphPin* Pin : MapGetNode->Pins)
					{
						if (Pin && Pin->Direction == EGPD_Input && MapGetNode->IsParameterMapPin(Pin))
						{
							PendingWires.Add({ Pin, InMapRef, InMapRef->Line });
							break;
						}
					}
				}

				UNiagaraNodeParameterMapBase* MapBase = reinterpret_cast<UNiagaraNodeParameterMapBase*>(MapGetNode);
				for (; ItemIdx < Spec.Items.Num(); ++ItemIdx)
				{
					const FDslForm& PinForm = Spec.Items[ItemIdx];
					if (!IsListForm(PinForm) || !PinForm.Head().Equals(TEXT("pin"), ESearchCase::CaseSensitive) || PinForm.Items.Num() < 2 || !IsSymbolForm(PinForm.Items[1]))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
							TEXT("MapGet expects (pin `VarName` :type \"Type\" [:default Val])."), FString(), PinForm.Line);
						return false;
					}
					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(PinForm, 2, Pairs))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed MapGet (pin ...)."), FString(), PinForm.Line);
						return false;
					}
					FString TypeStr;
					const FDslForm* DefForm = nullptr;
					for (const auto& P : Pairs)
					{
						if (P.Key == TEXT("type")) TypeStr = P.Value->StringValue;
						else if (P.Key == TEXT("default")) DefForm = P.Value;
					}
					FNiagaraTypeDefinition PinType;
					FString TypeErr;
					if (!TypeNameOrParamMap(TypeStr, PinType, TypeErr))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), PinForm.Line);
						return false;
					}
					const FName VarName(*PinForm.Items[1].StringValue);
					AddVariableToParameterMapNodeCompat(MapGetNode, /*bCreateInputPin=*/false, FNiagaraVariable(PinType, VarName));
					if (DefForm)
					{
						PendingMapGetDefaults.Add({ MapGetNode, VarName, PinType, DefForm, DefForm->Line });
					}
				}

				NodesById.Add(NodeId, MapGetNode);
			}
			else if (NodeKind.Equals(TEXT("MapSet"), ESearchCase::CaseSensitive))
			{
				UClass* MapSetClass = FindNiagaraEditorNodeClass(TEXT("NiagaraNodeParameterMapSet"));
				if (!MapSetClass)
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal, TEXT("Could not find UNiagaraNodeParameterMapSet class."));
					return false;
				}
				UNiagaraNode* MapSetNode = NewObject<UNiagaraNode>(Graph, MapSetClass, NAME_None, RF_Transactional);
				Graph->AddNode(MapSetNode, false, false);
				MapSetNode->CreateNewGuid();
				MapSetNode->PostPlacedNewNode();
				MapSetNode->AllocateDefaultPins();

				const FDslForm* InMapRef = nullptr;
				int32 ItemIdx = 1;
				while (ItemIdx < Spec.Items.Num() && Spec.Items[ItemIdx].IsKeyword())
				{
					if (ItemIdx + 1 >= Spec.Items.Num()) break;
					const FString Key = Spec.Items[ItemIdx].KeywordBody();
					const FDslForm& Val = Spec.Items[ItemIdx + 1];
					ItemIdx += 2;
					if (Key == TEXT("in")) InMapRef = &Val;
				}
				if (InMapRef)
				{
					for (UEdGraphPin* Pin : MapSetNode->Pins)
					{
						if (Pin && Pin->Direction == EGPD_Input && MapSetNode->IsParameterMapPin(Pin))
						{
							PendingWires.Add({ Pin, InMapRef, InMapRef->Line });
							break;
						}
					}
				}

				UNiagaraNodeParameterMapBase* MapBase = reinterpret_cast<UNiagaraNodeParameterMapBase*>(MapSetNode);
				for (; ItemIdx < Spec.Items.Num(); ++ItemIdx)
				{
					const FDslForm& PinForm = Spec.Items[ItemIdx];
					if (!IsListForm(PinForm) || !PinForm.Head().Equals(TEXT("pin"), ESearchCase::CaseSensitive) || PinForm.Items.Num() < 2 || !IsSymbolForm(PinForm.Items[1]))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
							TEXT("MapSet expects (pin `VarName` :type \"Type\" :value <ref-or-literal>)."), FString(), PinForm.Line);
						return false;
					}
					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(PinForm, 2, Pairs))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed MapSet (pin ...)."), FString(), PinForm.Line);
						return false;
					}
					FString TypeStr;
					const FDslForm* ValForm = nullptr;
					for (const auto& P : Pairs)
					{
						if (P.Key == TEXT("type")) TypeStr = P.Value->StringValue;
						else if (P.Key == TEXT("value")) ValForm = P.Value;
					}
					FNiagaraTypeDefinition PinType;
					FString TypeErr;
					if (!TypeNameOrParamMap(TypeStr, PinType, TypeErr))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), PinForm.Line);
						return false;
					}
					const FName VarName(*PinForm.Items[1].StringValue);
					AddVariableToParameterMapNodeCompat(MapSetNode, /*bCreateInputPin=*/true, FNiagaraVariable(PinType, VarName));
					UEdGraphPin* NewInputPin = MapSetNode->FindPin(VarName, EGPD_Input);
					if (NewInputPin && ValForm)
					{
						PendingWires.Add({ NewInputPin, ValForm, ValForm->Line });
					}
				}

				NodesById.Add(NodeId, MapSetNode);
			}
			else if (NodeKind.Equals(TEXT("CustomHlsl"), ESearchCase::CaseSensitive))
			{
				FString Title = NodeId;
				ENiagaraScriptUsage HlslUsage = ENiagaraScriptUsage::Function;
				FString Code;

				int32 ItemIdx = 1;
				while (ItemIdx < Spec.Items.Num() && Spec.Items[ItemIdx].IsKeyword())
				{
					if (ItemIdx + 1 >= Spec.Items.Num()) break;
					const FString Key = Spec.Items[ItemIdx].KeywordBody();
					const FDslForm& Val = Spec.Items[ItemIdx + 1];
					ItemIdx += 2;
					if (Key == TEXT("title")) Title = Val.StringValue;
					else if (Key == TEXT("code")) Code = Val.StringValue;
					else if (Key == TEXT("script-usage")) StringToScratchPadUsage(Val.StringValue, HlslUsage);
				}

				UNiagaraNodeCustomHlsl* HlslNode = NewObject<UNiagaraNodeCustomHlsl>(Graph, NAME_None, RF_Transactional);
				Graph->AddNode(HlslNode, false, false);
				HlslNode->CreateNewGuid();
				HlslNode->PostPlacedNewNode();
				HlslNode->ScriptUsage = HlslUsage;
				HlslNode->OnRenameNode(Title);
				HlslNode->Signature.Inputs.Reset();
				HlslNode->Signature.Outputs.Reset();

				TArray<TPair<FName, const FDslForm*>> HlslInputValues;
				for (; ItemIdx < Spec.Items.Num(); ++ItemIdx)
				{
					const FDslForm& PinForm = Spec.Items[ItemIdx];
					if (!IsListForm(PinForm) || !PinForm.Head().Equals(TEXT("pin"), ESearchCase::CaseSensitive) || PinForm.Items.Num() < 2 || !IsSymbolForm(PinForm.Items[1]))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
							TEXT("CustomHlsl expects (pin `Name` :dir \"in\"|\"out\" :type \"Type\" [:value Val])."), FString(), PinForm.Line);
						return false;
					}
					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(PinForm, 2, Pairs))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed CustomHlsl (pin ...)."), FString(), PinForm.Line);
						return false;
					}
					FString DirStr = TEXT("in");
					FString TypeStr;
					const FDslForm* ValForm = nullptr;
					for (const auto& P : Pairs)
					{
						if (P.Key == TEXT("dir")) DirStr = P.Value->StringValue;
						else if (P.Key == TEXT("type")) TypeStr = P.Value->StringValue;
						else if (P.Key == TEXT("value")) ValForm = P.Value;
					}
					FNiagaraTypeDefinition PinType;
					FString TypeErr;
					if (!TypeNameOrParamMap(TypeStr, PinType, TypeErr))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), PinForm.Line);
						return false;
					}
					const FName PinName(*PinForm.Items[1].StringValue);
					if (DirStr.Equals(TEXT("out"), ESearchCase::IgnoreCase))
					{
						HlslNode->Signature.Outputs.Add(FNiagaraVariable(PinType, PinName));
					}
					else
					{
						HlslNode->Signature.Inputs.Add(FNiagaraVariable(PinType, PinName));
						if (ValForm)
						{
							HlslInputValues.Emplace(PinName, ValForm);
						}
					}
				}

				HlslNode->AllocateDefaultPins();
				WriteCustomHlslCode(*HlslNode, Code);
				HlslNode->MarkNodeRequiresSynchronization(TEXT("NiagaraDslCustomHlsl"), true);

				for (const TPair<FName, const FDslForm*>& IV : HlslInputValues)
				{
					if (UEdGraphPin* InPin = HlslNode->FindPin(IV.Key, EGPD_Input))
					{
						PendingWires.Add({ InPin, IV.Value, IV.Value->Line });
					}
				}

				NodesById.Add(NodeId, HlslNode);
			}
			else if (NodeKind.Equals(TEXT("Op"), ESearchCase::CaseSensitive))
			{
				TArray<TPair<FString, const FDslForm*>> Pairs;
				if (!Values::ParseKeywordPairs(Spec, 1, Pairs))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed `Op` node keywords."), FString(), Spec.Line);
					return false;
				}
				FString OpNameStr;
				TArray<TPair<FString, const FDslForm*>> PinValues;
				for (const auto& P : Pairs)
				{
					if (P.Key == TEXT("op")) OpNameStr = P.Value->StringValue;
					else PinValues.Add(P);
				}

				FGraphNodeCreator<UNiagaraNodeOp> Creator(*Graph);
				UNiagaraNodeOp* OpNode = Creator.CreateNode(false);
				OpNode->OpName = FName(*OpNameStr);
				Creator.Finalize();

				if (OpNode->Pins.IsEmpty())
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Unknown Niagara OpName '%s'."), *OpNameStr), FString(), Spec.Line);
					return false;
				}
				for (const auto& PV : PinValues)
				{
					if (UEdGraphPin* InPin = OpNode->FindPin(FName(*PV.Key), EGPD_Input))
					{
						PendingWires.Add({ InPin, PV.Value, PV.Value->Line });
					}
				}
				NodesById.Add(NodeId, OpNode);
			}
			else if (NodeKind.Equals(TEXT("FunctionCall"), ESearchCase::CaseSensitive))
			{
				FString ScriptSpec;
				FString VersionSpec;
				FString DiFuncName;
				TMap<FName, FName> Specifiers;
				TArray<TPair<FString, const FDslForm*>> PinValues;
				TArray<const FDslForm*> PinForms;

				int32 ItemIdx = 1;
				while (ItemIdx < Spec.Items.Num())
				{
					if (Spec.Items[ItemIdx].IsKeyword())
					{
						if (ItemIdx + 1 >= Spec.Items.Num())
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed `FunctionCall` keywords."), FString(), Spec.Line);
							return false;
						}
						const FString Key = Spec.Items[ItemIdx].KeywordBody();
						const FDslForm& Val = Spec.Items[ItemIdx + 1];
						ItemIdx += 2;
						if (Key == TEXT("script")) ScriptSpec = Val.StringValue;
						else if (Key == TEXT("version")) VersionSpec = Val.StringValue;
						else if (Key == TEXT("di-func")) DiFuncName = Val.StringValue;
						else if (Key == TEXT("specifiers") && Values::IsStructForm(Val))
						{
							TArray<TPair<FString, const FDslForm*>> SPairs;
							if (Values::ParseStructPairs(Val, SPairs))
							{
								for (const auto& SP : SPairs)
								{
									Specifiers.Add(FName(*SP.Key), FName(*SP.Value->StringValue));
								}
							}
						}
						else
						{
							PinValues.Emplace(Key, &Val);
						}
					}
					else if (IsListForm(Spec.Items[ItemIdx]) && Spec.Items[ItemIdx].Head().Equals(TEXT("pin"), ESearchCase::CaseSensitive))
					{
						PinForms.Add(&Spec.Items[ItemIdx]);
						++ItemIdx;
					}
					else
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Unexpected item in `FunctionCall`."), FString(), Spec.Items[ItemIdx].Line);
						return false;
					}
				}

				if (!DiFuncName.IsEmpty())
				{
					using FSigOutputVar = decltype(FNiagaraFunctionSignature::Outputs)::ElementType;
					TArray<FNiagaraVariable> SigInputs;
					TArray<FSigOutputVar> SigOutputs;
					TArray<TPair<FName, const FDslForm*>> SigInputWires;
					UClass* FirstDIClass = nullptr;

					for (const FDslForm* PinForm : PinForms)
					{
						if (PinForm->Items.Num() < 2 || !IsSymbolForm(PinForm->Items[1])) continue;
						TArray<TPair<FString, const FDslForm*>> PPairs;
						if (!Values::ParseKeywordPairs(*PinForm, 2, PPairs)) continue;
						FString DirStr = TEXT("in");
						FString TypeStr;
						const FDslForm* ValForm = nullptr;
						for (const auto& P : PPairs)
						{
							if (P.Key == TEXT("dir")) DirStr = P.Value->StringValue;
							else if (P.Key == TEXT("type")) TypeStr = P.Value->StringValue;
							else if (P.Key == TEXT("value")) ValForm = P.Value;
						}
						FNiagaraTypeDefinition PinType;
						FString TypeErr;
						if (!TypeNameOrParamMap(TypeStr, PinType, TypeErr))
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), PinForm->Line);
							return false;
						}
						const FName PinName(*PinForm->Items[1].StringValue);
						if (DirStr.Equals(TEXT("out"), ESearchCase::IgnoreCase))
						{
							SigOutputs.Add(FSigOutputVar(PinType, PinName));
						}
						else
						{
							if (!FirstDIClass && PinType.IsDataInterface())
							{
								FirstDIClass = PinType.GetClass();
							}
							SigInputs.Add(FNiagaraVariable(PinType, PinName));
							if (ValForm)
							{
								SigInputWires.Emplace(PinName, ValForm);
							}
						}
					}

					FGraphNodeCreator<UNiagaraNodeFunctionCall> Creator(*Graph);
					UNiagaraNodeFunctionCall* CallNode = Creator.CreateNode(false);
					CallNode->Signature = FNiagaraFunctionSignature();
					CallNode->Signature.Name = FName(*DiFuncName);
					CallNode->Signature.bMemberFunction = true;
					CallNode->Signature.bSupportsCPU = true;
					CallNode->Signature.bSupportsGPU = true;

					// Hydrate full engine signature metadata (flags, owner class, variadic rules) from DI CDO when available.
					if (FirstDIClass)
					{
						if (UNiagaraDataInterface* CDO = Cast<UNiagaraDataInterface>(FirstDIClass->GetDefaultObject()))
						{
							TArray<FNiagaraFunctionSignature> FuncSigs;
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
							CDO->GetFunctionSignatures(FuncSigs);
#else
							CDO->GetFunctions(FuncSigs);
#endif
							for (const FNiagaraFunctionSignature& Cand : FuncSigs)
							{
								if (Cand.Name == FName(*DiFuncName))
								{
									CallNode->Signature = Cand;
									break;
								}
							}
						}
					}

					if (!SigInputs.IsEmpty())
					{
						CallNode->Signature.Inputs = MoveTemp(SigInputs);
					}
					if (!SigOutputs.IsEmpty())
					{
						CallNode->Signature.Outputs = MoveTemp(SigOutputs);
					}
					CallNode->FunctionSpecifiers = Specifiers;
					for (const auto& KV : Specifiers)
					{
						CallNode->Signature.FunctionSpecifiers.Add(KV.Key, KV.Value);
					}
					Creator.Finalize();

					for (const auto& IW : SigInputWires)
					{
						if (UEdGraphPin* InPin = CallNode->FindPin(IW.Key, EGPD_Input))
						{
							PendingWires.Add({ InPin, IW.Value, IW.Value->Line });
						}
					}
					for (const auto& PV : PinValues)
					{
						if (UEdGraphPin* InPin = CallNode->FindPin(FName(*PV.Key), EGPD_Input))
						{
							PendingWires.Add({ InPin, PV.Value, PV.Value->Line });
						}
					}
					NodesById.Add(NodeId, CallNode);
				}
				else
				{
					UNiagaraScript* CalledScript = ContextSystem ? FindScratchPadScript(*ContextSystem, ScriptSpec) : nullptr;
					if (!CalledScript)
					{
						FString ScriptErr;
						if (!Bridge::ResolveScriptAsset(ScriptSpec, ENiagaraScriptUsage::Function, CalledScript, ScriptErr))
						{
							if (!Bridge::ResolveScriptAsset(ScriptSpec, ENiagaraScriptUsage::DynamicInput, CalledScript, ScriptErr))
							{
								OutError = FGraphDslError::Make(ErrorCodes::UnknownScript, EGraphDslErrorKind::BadArgs, ScriptErr, FString(), Spec.Line);
								return false;
							}
						}
					}
					FGuid TargetVerGuid;
					if (CalledScript)
					{
						FString VerErr;
						if (!Bridge::ResolveScriptVersionGuid(*CalledScript, VersionSpec, TargetVerGuid, VerErr))
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs, VerErr, FString(), Spec.Line);
							return false;
						}
					}

					FGraphNodeCreator<UNiagaraNodeFunctionCall> Creator(*Graph);
					UNiagaraNodeFunctionCall* CallNode = Creator.CreateNode(false);
					CallNode->FunctionScript = CalledScript;
					if (TargetVerGuid.IsValid())
					{
						CallNode->SelectedScriptVersion = TargetVerGuid;
					}
					Creator.Finalize();

					for (const auto& PV : PinValues)
					{
						if (UEdGraphPin* InPin = CallNode->FindPin(FName(*PV.Key), EGPD_Input))
						{
							PendingWires.Add({ InPin, PV.Value, PV.Value->Line });
						}
					}
					NodesById.Add(NodeId, CallNode);
				}
			}
			else if (NodeKind.Equals(TEXT("Output"), ESearchCase::CaseSensitive))
			{
				FGraphNodeCreator<UNiagaraNodeOutput> Creator(*Graph);
				UNiagaraNodeOutput* OutNode = Creator.CreateNode(false);
				OutNode->SetUsage(Usage);
				OutNode->Outputs.Reset();

				TArray<TPair<FName, const FDslForm*>> OutputWires;
				for (int32 ItemIdx = 1; ItemIdx < Spec.Items.Num(); ++ItemIdx)
				{
					const FDslForm& PinForm = Spec.Items[ItemIdx];
					if (!IsListForm(PinForm) || !PinForm.Head().Equals(TEXT("pin"), ESearchCase::CaseSensitive) || PinForm.Items.Num() < 2 || !IsSymbolForm(PinForm.Items[1]))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
							TEXT("Output expects (pin `OutName` :type \"Type\" :value <ref-or-literal>)."), FString(), PinForm.Line);
						return false;
					}
					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(PinForm, 2, Pairs))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed Output (pin ...)."), FString(), PinForm.Line);
						return false;
					}
					FString TypeStr = (Usage == ENiagaraScriptUsage::Module) ? TEXT("ParameterMap") : TEXT("Float");
					const FDslForm* ValForm = nullptr;
					for (const auto& P : Pairs)
					{
						if (P.Key == TEXT("type")) TypeStr = P.Value->StringValue;
						else if (P.Key == TEXT("value")) ValForm = P.Value;
					}
					FNiagaraTypeDefinition PinType;
					FString TypeErr;
					if (!TypeNameOrParamMap(TypeStr, PinType, TypeErr))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), PinForm.Line);
						return false;
					}
					const FName PinName(*PinForm.Items[1].StringValue);
					OutNode->Outputs.Add(FNiagaraVariable(PinType, PinName));
					if (ValForm)
					{
						OutputWires.Emplace(PinName, ValForm);
					}
				}
				if (OutNode->Outputs.IsEmpty() && Usage == ENiagaraScriptUsage::Module)
				{
					OutNode->Outputs.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetParameterMapDef(), TEXT("Out")));
				}
				Creator.Finalize();
				if (FProperty* OutProp = UNiagaraNodeOutput::StaticClass()->FindPropertyByName(TEXT("Outputs")))
				{
					FPropertyChangedEvent Evt(OutProp, EPropertyChangeType::ValueSet);
					OutNode->PostEditChangeProperty(Evt);
				}

				for (const auto& OW : OutputWires)
				{
					if (UEdGraphPin* InPin = OutNode->FindPin(OW.Key, EGPD_Input))
					{
						PendingWires.Add({ InPin, OW.Value, OW.Value->Line });
					}
				}
				CreatedOutputNode = OutNode;
				NodesById.Add(NodeId, OutNode);
			}
			else if (NodeKind.Equals(TEXT("If"), ESearchCase::CaseSensitive))
			{
				UClass* IfClass = FindNiagaraEditorNodeClass(TEXT("NiagaraNodeIf"));
				if (!IfClass)
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal, TEXT("Could not find UNiagaraNodeIf class."));
					return false;
				}
				UNiagaraNode* IfNode = NewObject<UNiagaraNode>(Graph, IfClass, NAME_None, RF_Transactional);
				Graph->AddNode(IfNode, false, false);
				IfNode->CreateNewGuid();
				IfNode->PostPlacedNewNode();

				const FDslForm* CondForm = nullptr;
				int32 ItemIdx = 1;
				while (ItemIdx < Spec.Items.Num() && Spec.Items[ItemIdx].IsKeyword())
				{
					if (ItemIdx + 1 >= Spec.Items.Num()) break;
					const FString Key = Spec.Items[ItemIdx].KeywordBody();
					const FDslForm& Val = Spec.Items[ItemIdx + 1];
					ItemIdx += 2;
					if (Key == TEXT("condition")) CondForm = &Val;
				}

				struct FIfOutSpec { FNiagaraVariable Var; const FDslForm* TrueForm = nullptr; const FDslForm* FalseForm = nullptr; };
				TArray<FIfOutSpec> OutSpecs;
				for (; ItemIdx < Spec.Items.Num(); ++ItemIdx)
				{
					const FDslForm& PinForm = Spec.Items[ItemIdx];
					if (!IsListForm(PinForm) || !PinForm.Head().Equals(TEXT("pin"), ESearchCase::CaseSensitive) || PinForm.Items.Num() < 2 || !IsSymbolForm(PinForm.Items[1])) continue;
					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(PinForm, 2, Pairs)) continue;
					FString TypeStr = TEXT("Float");
					const FDslForm* TrueF = nullptr;
					const FDslForm* FalseF = nullptr;
					for (const auto& P : Pairs)
					{
						if (P.Key == TEXT("type")) TypeStr = P.Value->StringValue;
						else if (P.Key == TEXT("true")) TrueF = P.Value;
						else if (P.Key == TEXT("false")) FalseF = P.Value;
					}
					FNiagaraTypeDefinition OutType;
					FString TypeErr;
					if (!TypeNameOrParamMap(TypeStr, OutType, TypeErr))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), PinForm.Line);
						return false;
					}
					OutSpecs.Add({ FNiagaraVariable(OutType, FName(*PinForm.Items[1].StringValue)), TrueF, FalseF });
				}

				if (FArrayProperty* OutVarsProp = FindFProperty<FArrayProperty>(IfClass, TEXT("OutputVars")))
				{
					TArray<FNiagaraVariable>* OutVarsPtr = OutVarsProp->ContainerPtrToValuePtr<TArray<FNiagaraVariable>>(IfNode);
					OutVarsPtr->Reset();
					for (const FIfOutSpec& OS : OutSpecs) { OutVarsPtr->Add(OS.Var); }
				}
				IfNode->AllocateDefaultPins();

				if (CondForm)
				{
					if (UEdGraphPin* CondPin = IfNode->FindPin(TEXT("Condition"), EGPD_Input))
					{
						PendingWires.Add({ CondPin, CondForm, CondForm->Line });
					}
				}
				for (const FIfOutSpec& OS : OutSpecs)
				{
					const FString TruePinName = FString::Printf(TEXT("%s if True"), *OS.Var.GetName().ToString());
					const FString FalsePinName = FString::Printf(TEXT("%s if False"), *OS.Var.GetName().ToString());
					if (OS.TrueForm)
					{
						if (UEdGraphPin* TP = IfNode->FindPin(*TruePinName, EGPD_Input))
						{
							PendingWires.Add({ TP, OS.TrueForm, OS.TrueForm->Line });
						}
					}
					if (OS.FalseForm)
					{
						if (UEdGraphPin* FP = IfNode->FindPin(*FalsePinName, EGPD_Input))
						{
							PendingWires.Add({ FP, OS.FalseForm, OS.FalseForm->Line });
						}
					}
				}
				NodesById.Add(NodeId, IfNode);
			}
			else if (NodeKind.Equals(TEXT("StaticSwitch"), ESearchCase::CaseSensitive))
			{
				UClass* SwitchClass = FindNiagaraEditorNodeClass(TEXT("NiagaraNodeStaticSwitch"));
				if (!SwitchClass)
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal, TEXT("Could not find UNiagaraNodeStaticSwitch class."));
					return false;
				}
				UNiagaraNode* SwitchNode = NewObject<UNiagaraNode>(Graph, SwitchClass, NAME_None, RF_Transactional);
				Graph->AddNode(SwitchNode, false, false);
				SwitchNode->CreateNewGuid();
				SwitchNode->PostPlacedNewNode();

				FName ParamName = FName(TEXT("Switch"));
				uint8 SwitchTypeRaw = 0; // 0=Bool, 1=Integer, 2=Enum
				UEnum* SwitchEnum = nullptr;
				FName SwitchConstant = NAME_None;
				bool bExposeAsPin = false;
				int32 NumOptions = 2;
				const FDslForm* DefaultValForm = nullptr;
				const FDslForm* SelectorForm = nullptr;

				int32 ItemIdx = 1;
				while (ItemIdx < Spec.Items.Num() && Spec.Items[ItemIdx].IsKeyword())
				{
					if (ItemIdx + 1 >= Spec.Items.Num()) break;
					const FString Key = Spec.Items[ItemIdx].KeywordBody();
					const FDslForm& Val = Spec.Items[ItemIdx + 1];
					ItemIdx += 2;
					if (Key == TEXT("name")) ParamName = FName(*Val.StringValue);
					else if (Key == TEXT("type"))
					{
						if (Val.StringValue.Equals(TEXT("Bool"), ESearchCase::IgnoreCase)) SwitchTypeRaw = 0;
						else if (Val.StringValue.Equals(TEXT("Integer"), ESearchCase::IgnoreCase) || Val.StringValue.Equals(TEXT("Int32"), ESearchCase::IgnoreCase) || Val.StringValue.Equals(TEXT("Int"), ESearchCase::IgnoreCase)) SwitchTypeRaw = 1;
						else if (Val.StringValue.Equals(TEXT("Enum"), ESearchCase::IgnoreCase)) SwitchTypeRaw = 2;
						else
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("StaticSwitch :type must be \"Bool\", \"Integer\", or \"Enum\", got '%s'."), *Val.StringValue), FString(), Val.Line);
							return false;
						}
					}
					else if (Key == TEXT("enum"))
					{
						SwitchEnum = FindFirstObject<UEnum>(*Val.StringValue, EFindFirstObjectOptions::NativeFirst);
						if (!SwitchEnum)
						{
							SwitchEnum = LoadObject<UEnum>(nullptr, *Val.StringValue);
						}
						if (!SwitchEnum)
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Could not resolve StaticSwitch :enum '%s'."), *Val.StringValue), FString(), Val.Line);
							return false;
						}
					}
					else if (Key == TEXT("options") && Val.Kind == EDslFormKind::Int)
					{
						NumOptions = FMath::Max(2, static_cast<int32>(Val.IntValue));
					}
					else if (Key == TEXT("constant")) SwitchConstant = FName(*Val.StringValue);
					else if (Key == TEXT("expose-as-pin") && Val.Kind == EDslFormKind::Bool) bExposeAsPin = Val.bBoolValue;
					else if (Key == TEXT("default")) DefaultValForm = &Val;
					else if (Key == TEXT("selector")) SelectorForm = &Val;
				}

				if (SwitchTypeRaw == 2 && !SwitchEnum)
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs,
						TEXT("StaticSwitch with :type \"Enum\" requires :enum \"/Script/...\"."), FString(), Spec.Line);
					return false;
				}

				struct FSwitchOutSpec
				{
					FNiagaraVariable Var;
					TArray<TPair<FString, const FDslForm*>> Cases;
				};
				TArray<FSwitchOutSpec> OutSpecs;
				for (; ItemIdx < Spec.Items.Num(); ++ItemIdx)
				{
					const FDslForm& PinForm = Spec.Items[ItemIdx];
					if (!IsListForm(PinForm) || !PinForm.Head().Equals(TEXT("pin"), ESearchCase::CaseSensitive)
						|| PinForm.Items.Num() < 2 || !IsSymbolForm(PinForm.Items[1]))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
							TEXT("StaticSwitch expects (pin `OutName` :type \"Type\" :`Option` Val ...)."), FString(), PinForm.Line);
						return false;
					}
					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(PinForm, 2, Pairs))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed StaticSwitch (pin ...)."), FString(), PinForm.Line);
						return false;
					}
					FString TypeStr;
					TArray<TPair<FString, const FDslForm*>> Cases;
					for (const auto& P : Pairs)
					{
						if (P.Key == TEXT("type")) TypeStr = P.Value->StringValue;
						else Cases.Add(P);
					}
					FNiagaraTypeDefinition PinType;
					FString TypeErr;
					if (!TypeNameOrParamMap(TypeStr, PinType, TypeErr))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), PinForm.Line);
						return false;
					}
					if (SwitchTypeRaw == 1)
					{
						for (const auto& C : Cases)
						{
							if (C.Key.IsNumeric())
							{
								NumOptions = FMath::Max(NumOptions, FCString::Atoi(*C.Key) + 1);
							}
						}
					}
					OutSpecs.Add({ FNiagaraVariable(PinType, FName(*PinForm.Items[1].StringValue)), MoveTemp(Cases) });
				}

				if (FNameProperty* NameProp = FindFProperty<FNameProperty>(SwitchClass, TEXT("InputParameterName")))
				{
					NameProp->SetPropertyValue_InContainer(SwitchNode, ParamName);
				}
				if (FStructProperty* DataProp = FindFProperty<FStructProperty>(SwitchClass, TEXT("SwitchTypeData")))
				{
					void* DataPtr = DataProp->ContainerPtrToValuePtr<void>(SwitchNode);
					if (FProperty* TypeProp = DataProp->Struct->FindPropertyByName(TEXT("SwitchType")))
					{
						if (FEnumProperty* EP = CastField<FEnumProperty>(TypeProp))
						{
							EP->GetUnderlyingProperty()->SetIntPropertyValue(EP->ContainerPtrToValuePtr<void>(DataPtr), static_cast<int64>(SwitchTypeRaw));
						}
						else if (FByteProperty* BP = CastField<FByteProperty>(TypeProp))
						{
							BP->SetPropertyValue_InContainer(DataPtr, SwitchTypeRaw);
						}
					}
					if (FObjectPropertyBase* EnumProp = FindFProperty<FObjectPropertyBase>(DataProp->Struct, TEXT("Enum")))
					{
						EnumProp->SetObjectPropertyValue_InContainer(DataPtr, SwitchEnum);
					}
					if (FNameProperty* ConstProp = FindFProperty<FNameProperty>(DataProp->Struct, TEXT("SwitchConstant")))
					{
						ConstProp->SetPropertyValue_InContainer(DataPtr, SwitchConstant);
					}
					if (FBoolProperty* AutoProp = FindFProperty<FBoolProperty>(DataProp->Struct, TEXT("bAutoRefreshEnabled")))
					{
						AutoProp->SetPropertyValue_InContainer(DataPtr, true);
					}
					if (FBoolProperty* PinProp = FindFProperty<FBoolProperty>(DataProp->Struct, TEXT("bExposeAsPin")))
					{
						PinProp->SetPropertyValue_InContainer(DataPtr, bExposeAsPin);
					}
				}
				if (FIntProperty* NumOptProp = FindFProperty<FIntProperty>(SwitchClass, TEXT("NumOptionsPerVariable")))
				{
					NumOptProp->SetPropertyValue_InContainer(SwitchNode, NumOptions);
				}
				if (FArrayProperty* OutVarsProp = FindFProperty<FArrayProperty>(SwitchClass, TEXT("OutputVars")))
				{
					TArray<FNiagaraVariable>* OutVarsPtr = OutVarsProp->ContainerPtrToValuePtr<TArray<FNiagaraVariable>>(SwitchNode);
					OutVarsPtr->Reset();
					for (const FSwitchOutSpec& OS : OutSpecs) { OutVarsPtr->Add(OS.Var); }
				}
				// OutputVarGuids MUST match OutputVars.Num() before AllocateDefaultPins()!
				if (FArrayProperty* OutGuidsProp = FindFProperty<FArrayProperty>(SwitchClass, TEXT("OutputVarGuids")))
				{
					TArray<FGuid>* GuidsPtr = OutGuidsProp->ContainerPtrToValuePtr<TArray<FGuid>>(SwitchNode);
					GuidsPtr->Reset();
					for (int32 g = 0; g < OutSpecs.Num(); ++g) { GuidsPtr->Add(FGuid::NewGuid()); }
				}

				SwitchNode->AllocateDefaultPins();

				// Set default static switch value on the UNiagaraScriptVariable registered by AllocateDefaultPins().
				if (DefaultValForm && !bExposeAsPin && SwitchConstant.IsNone())
				{
					int32 DefaultInt = 0;
					if (SwitchTypeRaw == 0)
					{
						if (DefaultValForm->Kind == EDslFormKind::Bool) DefaultInt = DefaultValForm->bBoolValue ? 1 : 0;
						else if (DefaultValForm->Kind == EDslFormKind::Int) DefaultInt = (DefaultValForm->IntValue != 0) ? 1 : 0;
						else
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								TEXT("Bool StaticSwitch :default must be true or false."), FString(), DefaultValForm->Line);
							return false;
						}
					}
					else if (SwitchTypeRaw == 1)
					{
						if (DefaultValForm->Kind != EDslFormKind::Int)
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								TEXT("Integer StaticSwitch :default must be an Int."), FString(), DefaultValForm->Line);
							return false;
						}
						DefaultInt = static_cast<int32>(DefaultValForm->IntValue);
					}
					else if (SwitchTypeRaw == 2)
					{
						if (!ParseEnumEntryIndex(SwitchEnum, *DefaultValForm, DefaultInt))
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Invalid Enum StaticSwitch :default %s."), *DescribeForm(*DefaultValForm)), FString(), DefaultValForm->Line);
							return false;
						}
					}

					FNiagaraTypeDefinition InputType = FNiagaraTypeDefinition::GetBoolDef();
					if (SwitchTypeRaw == 1) InputType = FNiagaraTypeDefinition::GetIntDef();
					else if (SwitchTypeRaw == 2 && SwitchEnum) InputType = FNiagaraTypeDefinition(SwitchEnum);

					UNiagaraScriptVariable* SwitchVar = nullptr;
					if (TObjectPtr<UNiagaraScriptVariable>* FoundVar = Graph->GetAllMetaData().Find(FNiagaraVariable(InputType, ParamName)))
					{
						SwitchVar = *FoundVar;
					}
					else
					{
						SwitchVar = Graph->GetScriptVariable(ParamName);
					}
					if (SwitchVar)
					{
						SwitchVar->Modify();
						SwitchVar->SetIsStaticSwitch(true);
						SwitchVar->SetStaticSwitchDefaultValue(DefaultInt);
					}
				}

				if (SelectorForm && bExposeAsPin)
				{
					if (UEdGraphPin* SelPin = SwitchNode->FindPin(TEXT("Selector"), EGPD_Input))
					{
						PendingWires.Add({ SelPin, SelectorForm, SelectorForm->Line });
					}
				}

				for (const FSwitchOutSpec& OS : OutSpecs)
				{
					const FString OutName = OS.Var.GetName().ToString();
					for (const auto& CasePair : OS.Cases)
					{
						FString ExpectedPinName = FString::Printf(TEXT("%s if %s"), *OutName, *CasePair.Key);
						UEdGraphPin* CasePin = SwitchNode->FindPin(*ExpectedPinName, EGPD_Input);
						if (!CasePin)
						{
							// Case-insensitive fallback (e.g. :`True` vs `if true`).
							for (UEdGraphPin* P : SwitchNode->Pins)
							{
								if (P && P->Direction == EGPD_Input && P->PinName.ToString().Equals(ExpectedPinName, ESearchCase::IgnoreCase))
								{
									CasePin = P;
									break;
								}
							}
						}
						if (!CasePin)
						{
							OutError = FGraphDslError::Make(ErrorCodes::UnknownInput, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Unknown StaticSwitch branch ':%s' for output '%s'."), *CasePair.Key, *OutName), FString(), CasePair.Value->Line);
							return false;
						}
						PendingWires.Add({ CasePin, CasePair.Value, CasePair.Value->Line });
					}
				}

				SwitchNode->MarkNodeRequiresSynchronization(TEXT("NiagaraDslStaticSwitch"), true);
				NodesById.Add(NodeId, SwitchNode);
			}
			else
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Unsupported script node kind '%s'. Supported: Input, MapGet, MapSet, CustomHlsl, Op, FunctionCall, If, StaticSwitch, Output."), *NodeKind),
					FString(), Spec.Line);
				return false;
			}

			// Persist non-compiled node comments (UEdGraphNode::NodeComment) on every bound node.
			if (UNiagaraNode** CreatedPtr = NodesById.Find(NodeId))
			{
				Comments::WriteNodeComment(*CreatedPtr, Comments::ExtractFormComment(BindForm));
			}
		}

		// Pass 2: Wire connections and set literal defaults.
		const UEdGraphSchema_Niagara* Schema = GetDefault<UEdGraphSchema_Niagara>();
		auto ResolveSourcePin = [&](const FDslForm& RefForm, UEdGraphPin*& OutSrcPin) -> bool
		{
			OutSrcPin = nullptr;
			if (RefForm.Kind != EDslFormKind::Symbol)
			{
				return false;
			}
			const FString& RefStr = RefForm.StringValue;
			// Exact bare NodeId match first (for single-output nodes like Input / MapSet).
			if (UNiagaraNode* const* DirectNode = NodesById.Find(RefStr))
			{
				for (UEdGraphPin* P : (*DirectNode)->Pins)
				{
					if (P && P->Direction == EGPD_Output && !IsDynamicAddPin(P))
					{
						OutSrcPin = P;
						return true;
					}
				}
				return false;
			}
			// Split on FIRST '.' so pin names containing dots (e.g. `get_1.Particles.Position`) stay intact!
			FString LeftId, RightPin;
			if (RefStr.Split(TEXT("."), &LeftId, &RightPin))
			{
				if (UNiagaraNode* const* SrcNodePtr = NodesById.Find(LeftId))
				{
					UNiagaraNode* SrcNode = *SrcNodePtr;
					if (UEdGraphPin* Exact = SrcNode->FindPin(FName(*RightPin), EGPD_Output))
					{
						OutSrcPin = Exact;
						return true;
					}
					if (RightPin.Equals(TEXT("ParameterMap"), ESearchCase::IgnoreCase))
					{
						for (UEdGraphPin* P : SrcNode->Pins)
						{
							if (P && P->Direction == EGPD_Output && SrcNode->IsParameterMapPin(P))
							{
								OutSrcPin = P;
								return true;
							}
						}
					}
				}
			}
			return false;
		};

		for (const FPendingWire& Wire : PendingWires)
		{
			if (!Wire.TargetPin || !Wire.ValueForm) continue;
			UEdGraphPin* SrcPin = nullptr;
			if (ResolveSourcePin(*Wire.ValueForm, SrcPin))
			{
				if (!Schema->TryCreateConnection(SrcPin, Wire.TargetPin))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Failed to connect '%s' to pin '%s' in scratch-pad '%s'."),
							*Wire.ValueForm->StringValue, *Wire.TargetPin->PinName.ToString(), *ScriptName),
						FString(), Wire.Line);
					return false;
				}
			}
			else
			{
				const FNiagaraTypeDefinition TargetType = GetPinNiagaraType(Wire.TargetPin);
				FString DefaultStr;
				FString DefErr;
				if (!Codec::LowerDefaultValueString(TargetType, *Wire.ValueForm, DefaultStr, DefErr))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("Invalid pin value/reference %s for '%s': %s"),
							*DescribeForm(*Wire.ValueForm), *Wire.TargetPin->PinName.ToString(), *DefErr),
						FString(), Wire.Line);
					return false;
				}
				Schema->TrySetDefaultValue(*Wire.TargetPin, DefaultStr);
			}
		}

		// Apply MapGet defaults (both paired DefaultPin and UNiagaraScriptVariable so stack inputs inherit defaults!).
		for (const FPendingMapGetDefault& Def : PendingMapGetDefaults)
		{
			if (!Def.MapGetNode || !Def.DefaultForm) continue;
			UEdGraphPin* OutPin = Def.MapGetNode->FindPin(Def.VarName, EGPD_Output);
			UEdGraphPin* DefaultPin = OutPin ? FindMapGetDefaultPin(*Def.MapGetNode, *OutPin) : nullptr;

			UEdGraphPin* SrcPin = nullptr;
			if (DefaultPin && ResolveSourcePin(*Def.DefaultForm, SrcPin))
			{
				if (UNiagaraScriptVariable* ScriptVar = Graph->GetScriptVariable(Def.VarName))
				{
					ScriptVar->Modify();
					ScriptVar->DefaultMode = ENiagaraDefaultMode::Custom;
				}
				DefaultPin->bNotConnectable = false;
				DefaultPin->bDefaultValueIsReadOnly = false;
				Schema->TryCreateConnection(SrcPin, DefaultPin);
			}
			else
			{
				FString DefaultStr;
				FString DefErr;
				if (!Codec::LowerDefaultValueString(Def.TypeDef, *Def.DefaultForm, DefaultStr, DefErr))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
						FString::Printf(TEXT("MapGet default for '%s': %s"), *Def.VarName.ToString(), *DefErr),
						FString(), Def.Line);
					return false;
				}
				if (DefaultPin)
				{
					// MapGet default pins are created read-only by UE because defaults normally live on UNiagaraScriptVariable;
					// update DefaultValue directly so both the pin display and the script variable stay synchronized.
					DefaultPin->DefaultValue = DefaultStr;
				}
				if (UNiagaraScriptVariable* ScriptVar = Graph->GetScriptVariable(Def.VarName))
				{
					TArray<uint8> Bytes;
					if (Codec::LowerBytesValue(Def.TypeDef, *Def.DefaultForm, Bytes, DefErr) && Bytes.Num() > 0)
					{
						ScriptVar->Modify();
						ScriptVar->DefaultMode = ENiagaraDefaultMode::Value;
						ScriptVar->Variable.AllocateData();
						ScriptVar->SetDefaultValueData(Bytes.GetData());
					}
				}
			}
		}

		// Pass 3: Neat topological layout + notify graph & refresh referencing FunctionCalls.
		LayoutGraphCleanly(*Graph);
		Graph->NotifyGraphChanged();
		if (CreatedOutputNode)
		{
			CreatedOutputNode->MarkNodeRequiresSynchronization(TEXT("NiagaraDslScript"), true);
		}
		TargetScript.InvalidateCompileResults(TEXT("NiagaraDslScript"));
		if (ContextSystem)
		{
			RefreshReferencingFunctionCalls(*ContextSystem, &TargetScript);
		}
		else
		{
			RefreshReferencingFunctionCallsGlobal(&TargetScript);
		}

		return true;
	}
	} // anonymous namespace

	bool RaiseScratchPadScript(
		const UNiagaraSystem& ContextSystem,
		const UNiagaraScript& Script,
		FDslForm& OutForm,
		FGraphDslError& OutError)
	{
		return RaiseScriptImpl(&ContextSystem, Script, /*bStandalone=*/false, OutForm, OutError);
	}

	bool LowerScratchPadScript(
		Bridge::FScopedNiagaraEditSession& Session,
		UNiagaraSystem& System,
		const FDslForm& Form,
		FGraphDslError& OutError)
	{
		if (Form.Items.Num() < 2 || !IsSymbolForm(Form.Items[1]))
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
				TEXT("Expected (scratch-pad `Name` [:usage \"Module\"|\"DynamicInput\"|\"Function\"] (bind ...) ...)."), FString(), Form.Line);
			return false;
		}
		const FString ScriptName = Form.Items[1].StringValue;

		ENiagaraScriptUsage Usage = ENiagaraScriptUsage::Module;
		int32 SupportedBitmask = DefaultParticleBitmask();
		ENiagaraScriptUsage PrimaryTargetUsage = ENiagaraScriptUsage::ParticleUpdateScript;
		FNiagaraTypeDefinition OutputType = FNiagaraTypeDefinition::GetFloatDef();

		int32 Cursor = 2;
		while (Cursor < Form.Items.Num() && Form.Items[Cursor].IsKeyword())
		{
			if (Cursor + 1 >= Form.Items.Num())
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					TEXT("Missing keyword value in (scratch-pad ...)."), FString(), Form.Items[Cursor].Line);
				return false;
			}
			const FString Key = Form.Items[Cursor].KeywordBody();
			const FDslForm& Val = Form.Items[Cursor + 1];
			Cursor += 2;

			if (Key.Equals(TEXT("usage"), ESearchCase::CaseSensitive))
			{
				if ((Val.Kind != EDslFormKind::String && Val.Kind != EDslFormKind::Symbol) || !StringToScratchPadUsage(Val.StringValue, Usage))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
						TEXT("scratch-pad :usage must be \"Module\", \"DynamicInput\", or \"Function\"."), FString(), Val.Line);
					return false;
				}
			}
			else if (Key.Equals(TEXT("supported-usage"), ESearchCase::CaseSensitive))
			{
				if (!ParseSupportedUsageBitmask(Val, SupportedBitmask, PrimaryTargetUsage))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
						TEXT("scratch-pad :supported-usage must be \"Particle\", \"Emitter\", \"System\", \"All\", or an Int bitmask."), FString(), Val.Line);
					return false;
				}
			}
			else if (Key.Equals(TEXT("output-type"), ESearchCase::CaseSensitive))
			{
				FString TypeErr;
				if ((Val.Kind != EDslFormKind::String && Val.Kind != EDslFormKind::Symbol)
					|| !TypeNameOrParamMap(Val.StringValue, OutputType, TypeErr))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), Val.Line);
					return false;
				}
			}
			else
			{
				OutError = FGraphDslError::Make(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Unknown keyword ':%s' on (scratch-pad ...)."), *Key), FString(), Form.Items[Cursor - 2].Line);
				return false;
			}
		}

		// Locate existing scratch pad script or create a brand-new one via UNiagaraScratchPadViewModel.
		UNiagaraScript* TargetScript = FindScratchPadScript(System, ScriptName);
		if (!TargetScript)
		{
			UNiagaraScratchPadViewModel* ScratchPadVM = Session.GetSystemViewModel()->GetScriptScratchPadViewModel();
			if (!ScratchPadVM)
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal,
					TEXT("UNiagaraScratchPadViewModel is unavailable on this session."));
				return false;
			}
			TSharedPtr<FNiagaraScratchPadScriptViewModel> NewScriptVM = ScratchPadVM->CreateNewScript(
				Usage,
				PrimaryTargetUsage,
				Usage == ENiagaraScriptUsage::DynamicInput ? OutputType : FNiagaraTypeDefinition());
			if (!NewScriptVM.IsValid() || !NewScriptVM->GetOriginalScript())
			{
				OutError = FGraphDslError::Make(ErrorCodes::CreateFailed, EGraphDslErrorKind::Internal,
					FString::Printf(TEXT("Failed to create new scratch pad script '%s'."), *ScriptName));
				return false;
			}
			NewScriptVM->SetScriptName(FText::FromString(ScriptName));
			TargetScript = NewScriptVM->GetOriginalScript();
		}

		return LowerScriptBodyImpl(&System, *TargetScript, Form, Cursor, ScriptName, Usage, SupportedBitmask,
			/*bStandalone=*/false, {}, {}, {}, {}, OutError);
	}

	bool RaiseStandaloneScript(
		const UNiagaraScript& Script,
		FDslForm& OutForm,
		FGraphDslError& OutError)
	{
		return RaiseScriptImpl(nullptr, Script, /*bStandalone=*/true, OutForm, OutError);
	}

	bool LowerStandaloneScript(
		UNiagaraScript& Script,
		const FDslForm& Form,
		FGraphDslError& OutError)
	{
		if (Form.Items.Num() < 2 || !IsSymbolForm(Form.Items[1]))
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
				TEXT("Expected (script `Name` :usage \"Module\"|\"DynamicInput\"|\"Function\" (bind ...) ...)."), FString(), Form.Line);
			return false;
		}
		const FString ScriptName = Script.GetName();

		ENiagaraScriptUsage Usage = Script.GetUsage();
		if (Usage != ENiagaraScriptUsage::Module && Usage != ENiagaraScriptUsage::DynamicInput && Usage != ENiagaraScriptUsage::Function)
		{
			Usage = ENiagaraScriptUsage::Module;
		}
		int32 SupportedBitmask = DefaultParticleBitmask();
		ENiagaraScriptUsage PrimaryTargetUsage = ENiagaraScriptUsage::ParticleUpdateScript;
		TOptional<ENiagaraScriptLibraryVisibility> LibraryVisibility;
		TOptional<FString> Category;
		TOptional<FString> Description;
		TOptional<FString> Keywords;

		int32 Cursor = 2;
		while (Cursor < Form.Items.Num() && Form.Items[Cursor].IsKeyword())
		{
			if (Cursor + 1 >= Form.Items.Num())
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
					TEXT("Missing keyword value in (script ...)."), FString(), Form.Items[Cursor].Line);
				return false;
			}
			const FString Key = Form.Items[Cursor].KeywordBody();
			const FDslForm& Val = Form.Items[Cursor + 1];
			Cursor += 2;

			if (Key.Equals(TEXT("usage"), ESearchCase::CaseSensitive))
			{
				if ((Val.Kind != EDslFormKind::String && Val.Kind != EDslFormKind::Symbol) || !StringToScratchPadUsage(Val.StringValue, Usage))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
						TEXT("script :usage must be \"Module\", \"DynamicInput\", or \"Function\"."), FString(), Val.Line);
					return false;
				}
			}
			else if (Key.Equals(TEXT("supported-usage"), ESearchCase::CaseSensitive))
			{
				if (!ParseSupportedUsageBitmask(Val, SupportedBitmask, PrimaryTargetUsage))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
						TEXT("script :supported-usage must be \"Particle\", \"Emitter\", \"System\", \"All\", or an Int bitmask."), FString(), Val.Line);
					return false;
				}
			}
			else if (Key.Equals(TEXT("library-visibility"), ESearchCase::CaseSensitive))
			{
				ENiagaraScriptLibraryVisibility Vis;
				if ((Val.Kind != EDslFormKind::String && Val.Kind != EDslFormKind::Symbol) || !StringToLibraryVisibility(Val.StringValue, Vis))
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
						TEXT("script :library-visibility must be \"Unexposed\", \"Library\", or \"Hidden\"."), FString(), Val.Line);
					return false;
				}
				LibraryVisibility = Vis;
			}
			else if (Key.Equals(TEXT("category"), ESearchCase::CaseSensitive) && Val.Kind == EDslFormKind::String)
			{
				Category = Val.StringValue;
			}
			else if (Key.Equals(TEXT("description"), ESearchCase::CaseSensitive) && Val.Kind == EDslFormKind::String)
			{
				Description = Val.StringValue;
			}
			else if (Key.Equals(TEXT("keywords"), ESearchCase::CaseSensitive) && Val.Kind == EDslFormKind::String)
			{
				Keywords = Val.StringValue;
			}
			else
			{
				OutError = FGraphDslError::Make(ErrorCodes::UnknownProperty, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Unknown keyword ':%s' on (script ...)."), *Key), FString(), Form.Items[Cursor - 2].Line);
				return false;
			}
		}

		return LowerScriptBodyImpl(nullptr, Script, Form, Cursor, ScriptName, Usage, SupportedBitmask,
			/*bStandalone=*/true, LibraryVisibility, Category, Description, Keywords, OutError);
	}

	EGraphDslDeleteEntry DeleteScratchPadScript(
		Bridge::FScopedNiagaraEditSession& Session,
		UNiagaraSystem& System,
		const FString& Name,
		FGraphDslError& OutError)
	{
		UNiagaraScript* Existing = FindScratchPadScript(System, Name);
		if (!Existing)
		{
			return EGraphDslDeleteEntry::NotFound;
		}
		UNiagaraScratchPadViewModel* ScratchPadVM = Session.GetSystemViewModel()->GetScriptScratchPadViewModel();
		if (!ScratchPadVM)
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal, TEXT("UNiagaraScratchPadViewModel is unavailable."));
			return EGraphDslDeleteEntry::Failed;
		}
		TSharedPtr<FNiagaraScratchPadScriptViewModel> ScriptVM = ScratchPadVM->GetViewModelForScript(Existing);
		if (!ScriptVM.IsValid())
		{
			OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal,
				FString::Printf(TEXT("Scratch pad script '%s' is not owned by the System scratch pad."), *Name));
			return EGraphDslDeleteEntry::Failed;
		}
		ScratchPadVM->SetActiveScriptViewModel(ScriptVM.ToSharedRef());
		ScratchPadVM->DeleteActiveScript();
		return EGraphDslDeleteEntry::Deleted;
	}
}
