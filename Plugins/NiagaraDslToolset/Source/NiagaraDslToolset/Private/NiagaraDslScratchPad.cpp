#include "NiagaraDslScratchPad.h"
#include "NiagaraDslCompat.h"

#include "NiagaraDslComments.h"
#include "NiagaraDslErrorCodes.h"
#include "NiagaraDslValueCodec.h"
#include "Algo/StableSort.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_Niagara.h"
#include "GraphDsl/DslNames.h"
#include "GraphDsl/DslValueForms.h"
#include "Modules/ModuleManager.h"
#include "NiagaraCommon.h"
#include "NiagaraDataInterface.h"
#include "NiagaraEditorModule.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterHandle.h"
#include "NiagaraGraph.h"
#include "NiagaraNode.h"
#include "NiagaraNodeAssignment.h"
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

		// Reads private VirtualIncludeFilePaths & AbsoluteIncludeFilePaths on UNiagaraNodeCustomHlsl via UPROPERTY reflection.
		void ReadCustomHlslIncludes(
			const UNiagaraNodeCustomHlsl& Node,
			TArray<FString>& OutVirtualIncludes,
			TArray<FString>& OutAbsoluteIncludes)
		{
			OutVirtualIncludes.Reset();
			OutAbsoluteIncludes.Reset();
			if (const FArrayProperty* VirtProp = FindFProperty<FArrayProperty>(UNiagaraNodeCustomHlsl::StaticClass(), TEXT("VirtualIncludeFilePaths")))
			{
				if (const FStrProperty* StrInner = CastField<FStrProperty>(VirtProp->Inner))
				{
					FScriptArrayHelper_InContainer Helper(VirtProp, &Node);
					for (int32 i = 0; i < Helper.Num(); ++i)
					{
						const FString Path = StrInner->GetPropertyValue(Helper.GetRawPtr(i));
						if (!Path.IsEmpty())
						{
							OutVirtualIncludes.Add(Path);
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
						FScriptArrayHelper_InContainer Helper(AbsProp, &Node);
						for (int32 i = 0; i < Helper.Num(); ++i)
						{
							const FString Path = FilePathProp->GetPropertyValue_InContainer(Helper.GetRawPtr(i));
							if (!Path.IsEmpty())
							{
								OutAbsoluteIncludes.Add(Path);
							}
						}
					}
				}
			}
		}

		void WriteCustomHlslIncludes(
			UNiagaraNodeCustomHlsl& Node,
			const TArray<FString>& VirtualIncludes,
			const TArray<FString>& AbsoluteIncludes)
		{
			if (FArrayProperty* VirtProp = FindFProperty<FArrayProperty>(UNiagaraNodeCustomHlsl::StaticClass(), TEXT("VirtualIncludeFilePaths")))
			{
				if (FStrProperty* StrInner = CastField<FStrProperty>(VirtProp->Inner))
				{
					FScriptArrayHelper_InContainer Helper(VirtProp, &Node);
					Helper.Resize(VirtualIncludes.Num());
					for (int32 i = 0; i < VirtualIncludes.Num(); ++i)
					{
						StrInner->SetPropertyValue(Helper.GetRawPtr(i), VirtualIncludes[i]);
					}
					if (!VirtualIncludes.IsEmpty())
					{
						FPropertyChangedEvent Evt(VirtProp, EPropertyChangeType::ValueSet);
						Node.PostEditChangeProperty(Evt);
					}
				}
			}
			if (FArrayProperty* AbsProp = FindFProperty<FArrayProperty>(UNiagaraNodeCustomHlsl::StaticClass(), TEXT("AbsoluteIncludeFilePaths")))
			{
				if (FStructProperty* StructInner = CastField<FStructProperty>(AbsProp->Inner))
				{
					if (FStrProperty* FilePathProp = FindFProperty<FStrProperty>(StructInner->Struct, TEXT("FilePath")))
					{
						FScriptArrayHelper_InContainer Helper(AbsProp, &Node);
						Helper.Resize(AbsoluteIncludes.Num());
						for (int32 i = 0; i < AbsoluteIncludes.Num(); ++i)
						{
							FilePathProp->SetPropertyValue_InContainer(Helper.GetRawPtr(i), AbsoluteIncludes[i]);
						}
						if (!AbsoluteIncludes.IsEmpty())
						{
							FPropertyChangedEvent Evt(AbsProp, EPropertyChangeType::ValueSet);
							Node.PostEditChangeProperty(Evt);
						}
					}
				}
			}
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
			if (TypeDef.IsEnum())
			{
				OutForm = FDslForm::MakeString(Pin.DefaultValue);
				return true;
			}
			// Prefer Niagara's official pin-default decoder (handles scalar, vector, color, quat, position, struct).
			const FNiagaraVariable Var = UEdGraphSchema_Niagara::PinToNiagaraVariable(&Pin, /*bNeedsValue=*/true);
			if (Var.IsDataAllocated() && Var.GetSizeInBytes() > 0)
			{
				if (Codec::RaiseBytesValue(Var.GetType(), Var.GetData(), Var.GetSizeInBytes(), OutForm))
				{
					return true;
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
			if (OutputCount == 1 && (
				Owner->IsA<UNiagaraNodeInput>()
				|| IsNodeClassNamed(Owner, TEXT("NiagaraNodeParameterMapSet"))
				|| IsNodeClassNamed(Owner, TEXT("NiagaraNodeParameterMapFor"))
				|| IsNodeClassNamed(Owner, TEXT("NiagaraNodeParameterMapForWithContinue"))
				|| IsNodeClassNamed(Owner, TEXT("NiagaraNodeParameterMapForIndex"))
				|| IsNodeClassNamed(Owner, TEXT("NiagaraNodeOutputTag"))
				|| IsNodeClassNamed(Owner, TEXT("NiagaraNodeWriteDataSet"))))
			{
				return Values::GraphName(NodeId);
			}
			if (SourcePin.PinName.IsNone())
			{
				if (const UNiagaraNode* NiagaraOwner = Cast<UNiagaraNode>(Owner); NiagaraOwner && NiagaraOwner->IsParameterMapPin(&SourcePin))
				{
					return Values::GraphName(FString::Printf(TEXT("%s.ParameterMap"), *NodeId));
				}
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
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeParameterMapForWithContinue"))) return TEXT("for");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeParameterMapFor"))) return TEXT("for");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeParameterMapForIndex"))) return TEXT("idx");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeParameterMapSet"))) return TEXT("set");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeIf"))) return TEXT("if");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeStaticSwitch"))) return TEXT("sw");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeSelect"))) return TEXT("sel");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeUsageSelector"))) return TEXT("us");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeSimTargetSelector"))) return TEXT("sim");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeConvert"))) return TEXT("conv");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeOutputTag"))) return TEXT("tag");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeReadDataSet"))) return TEXT("rd");
			if (IsNodeClassNamed(Node, TEXT("NiagaraNodeWriteDataSet"))) return TEXT("wr");
			return TEXT("node");
		}

		UEdGraphPin* CreateDynamicPinBeforeAddPin(
			UNiagaraNode* Node,
			EEdGraphPinDirection Dir,
			const FNiagaraTypeDefinition& TypeDef,
			FName PinName)
		{
			if (!Node) return nullptr;
			const UEdGraphSchema_Niagara* Schema = GetDefault<UEdGraphSchema_Niagara>();
			int32 InsertIdx = INDEX_NONE;
			for (int32 i = 0; i < Node->Pins.Num(); ++i)
			{
				if (Node->Pins[i] && Node->Pins[i]->Direction == Dir && IsDynamicAddPin(Node->Pins[i]))
				{
					InsertIdx = i;
					break;
				}
			}
			UEdGraphPin* NewPin = Node->CreatePin(Dir, Schema->TypeDefinitionToPinType(TypeDef), PinName, InsertIdx);
			if (NewPin)
			{
				UNiagaraNode::SetPinDefaultToTypeDefaultIfUnset(NewPin);
			}
			return NewPin;
		}

		FString FormatCompileSeverity(uint8 RawVal)
		{
			switch (RawVal)
			{
			case 0: return TEXT("Log");
			case 1: return TEXT("Display");
			case 2: return TEXT("Warning");
			case 3: return TEXT("Error");
			default: return TEXT("Display");
			}
		}

		bool ParseCompileSeverity(const FString& Str, uint8& OutVal)
		{
			if (Str.Equals(TEXT("Log"), ESearchCase::IgnoreCase)) { OutVal = 0; return true; }
			if (Str.Equals(TEXT("Display"), ESearchCase::IgnoreCase)) { OutVal = 1; return true; }
			if (Str.Equals(TEXT("Warning"), ESearchCase::IgnoreCase)) { OutVal = 2; return true; }
			if (Str.Equals(TEXT("Error"), ESearchCase::IgnoreCase)) { OutVal = 3; return true; }
			return false;
		}

		FString FormatDataSetType(ENiagaraDataSetType Type)
		{
			switch (Type)
			{
			case ENiagaraDataSetType::ParticleData: return TEXT("ParticleData");
			case ENiagaraDataSetType::Shared: return TEXT("Shared");
			case ENiagaraDataSetType::Event: return TEXT("Event");
			default: return TEXT("Event");
			}
		}

		bool ParseDataSetType(const FString& Str, ENiagaraDataSetType& OutType)
		{
			if (Str.Equals(TEXT("ParticleData"), ESearchCase::IgnoreCase)) { OutType = ENiagaraDataSetType::ParticleData; return true; }
			if (Str.Equals(TEXT("Shared"), ESearchCase::IgnoreCase)) { OutType = ENiagaraDataSetType::Shared; return true; }
			if (Str.Equals(TEXT("Event"), ESearchCase::IgnoreCase)) { OutType = ENiagaraDataSetType::Event; return true; }
			return false;
		}

		const UStruct* ResolveDataSetStruct(const FString& StructPath)
		{
			if (StructPath.IsEmpty()) return nullptr;
			if (const UScriptStruct* Found = FindObject<UScriptStruct>(nullptr, *StructPath))
			{
				return Found;
			}
			if (const UScriptStruct* Loaded = LoadObject<UScriptStruct>(nullptr, *StructPath))
			{
				return Loaded;
			}
			for (const FNiagaraTypeDefinition& PayloadType : FNiagaraTypeRegistry::GetRegisteredPayloadTypes())
			{
				if (const UScriptStruct* S = PayloadType.GetScriptStruct())
				{
					if (S->GetPathName().Equals(StructPath, ESearchCase::IgnoreCase)
						|| S->GetName().Equals(StructPath, ESearchCase::IgnoreCase))
					{
						return S;
					}
				}
			}
			return nullptr;
		}

		bool PropertyToNiagaraTypeDef(const FProperty* Prop, FNiagaraTypeDefinition& OutType)
		{
			if (!Prop) return false;
			if (Prop->IsA<FFloatProperty>() || Prop->IsA<FDoubleProperty>()) { OutType = FNiagaraTypeDefinition::GetFloatDef(); return true; }
			if (Prop->IsA<FIntProperty>()) { OutType = FNiagaraTypeDefinition::GetIntDef(); return true; }
			if (Prop->IsA<FBoolProperty>()) { OutType = FNiagaraTypeDefinition::GetBoolDef(); return true; }
			if (const FEnumProperty* EnumProp = CastField<FEnumProperty>(Prop))
			{
				if (UEnum* E = EnumProp->GetEnum()) { OutType = FNiagaraTypeDefinition(E); return true; }
			}
			if (const FByteProperty* ByteProp = CastField<FByteProperty>(Prop))
			{
				if (ByteProp->Enum) { OutType = FNiagaraTypeDefinition(ByteProp->Enum); return true; }
			}
			if (const FStructProperty* StructProp = CastField<FStructProperty>(Prop))
			{
				UScriptStruct* S = StructProp->Struct;
				if (!S) return false;
				const FName SName = S->GetFName();
				if (SName == NAME_Vector || SName == NAME_Vector3f) { OutType = FNiagaraTypeDefinition::GetVec3Def(); return true; }
				if (SName == NAME_Vector2D || SName == NAME_Vector2f) { OutType = FNiagaraTypeDefinition::GetVec2Def(); return true; }
				if (SName == NAME_Vector4 || SName == NAME_Vector4f) { OutType = FNiagaraTypeDefinition::GetVec4Def(); return true; }
				if (SName == NAME_LinearColor) { OutType = FNiagaraTypeDefinition::GetColorDef(); return true; }
				if (SName == NAME_Quat || SName == NAME_Quat4f) { OutType = FNiagaraTypeDefinition::GetQuatDef(); return true; }
				if (S == FNiagaraTypeDefinition::GetPositionStruct()) { OutType = FNiagaraTypeDefinition::GetPositionDef(); return true; }
				if (S == FNiagaraTypeDefinition::GetIDStruct()) { OutType = FNiagaraTypeDefinition::GetIDDef(); return true; }
				OutType = FNiagaraTypeDefinition(S);
				return OutType.IsValid();
			}
			return false;
		}

		bool ParseConvertEndpoint(
			const FString& SpecStr,
			const TMap<FString, UEdGraphPin*>& PinsByName,
			UEdGraphPin*& OutPin,
			TArray<FName>& OutPath)
		{
			OutPin = nullptr;
			OutPath.Reset();
			if (UEdGraphPin* const* Exact = PinsByName.Find(SpecStr))
			{
				OutPin = *Exact;
				return true;
			}
			int32 BestLen = -1;
			FString BestRest;
			for (const auto& KV : PinsByName)
			{
				if (KV.Key.Len() > BestLen && SpecStr.StartsWith(KV.Key + TEXT("."), ESearchCase::CaseSensitive))
				{
					BestLen = KV.Key.Len();
					OutPin = KV.Value;
					BestRest = SpecStr.Mid(KV.Key.Len() + 1);
				}
			}
			if (!OutPin)
			{
				return false;
			}
			TArray<FString> Parts;
			BestRest.ParseIntoArray(Parts, TEXT("."), true);
			for (const FString& Part : Parts)
			{
				OutPath.Add(FName(*Part));
			}
			return true;
		}

		void RaiseSelectorBranchPins(
			const UNiagaraNode* Node,
			const TMap<const UEdGraphNode*, FString>& NodeIds,
			TArray<FDslForm>& BodyItems,
			const FGuid* SkipInputGuid = nullptr)
		{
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
					if (SkipInputGuid && SkipInputGuid->IsValid() && InPin->PersistentGuid == *SkipInputGuid) continue;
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

		// Deterministic, canvas-layout-independent topological sort of graph nodes (excluding reroutes).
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

			auto NodeKindRank = [](const UNiagaraNode& Node) -> int32
			{
				if (Node.IsA<UNiagaraNodeInput>()) return 0;
				if (IsNodeClassNamed(&Node, TEXT("NiagaraNodeParameterMapGet"))) return 1;
				if (IsNodeClassNamed(&Node, TEXT("NiagaraNodeParameterMapSet"))) return 3;
				if (Node.IsA<UNiagaraNodeOutput>()) return 4;
				return 2;
			};

			// Build a semantic, layout-independent key per node so hand-arranged UE graphs and
			// freshly lowered/auto-laid-out graphs serialize in identical canonical order.
			TMap<const UNiagaraNode*, FString> SemanticKeys;
			SemanticKeys.Reserve(AllNodes.Num());
			for (UNiagaraNode* N : AllNodes)
			{
				FString Key;
				if (const UNiagaraNodeInput* InNode = Cast<UNiagaraNodeInput>(N))
				{
					Key = FString::Printf(TEXT("%s|%s"), *InNode->Input.GetName().ToString(), *InputUsageToString(InNode->Usage));
				}
				else if (const UNiagaraNodeCustomHlsl* HlslNode = Cast<UNiagaraNodeCustomHlsl>(N))
				{
					Key = FString::Printf(TEXT("%s|%s"), *HlslNode->GetNodeTitle(ENodeTitleType::ListView).ToString(), *ReadCustomHlslCode(*HlslNode));
				}
				else if (const UNiagaraNodeFunctionCall* CallNode = Cast<UNiagaraNodeFunctionCall>(N))
				{
					const FString FuncName = CallNode->FunctionScript
						? CallNode->FunctionScript->GetName()
						: CallNode->Signature.Name.ToString();
					Key = FString::Printf(TEXT("%s|%s"), *FuncName, *CallNode->GetNodeTitle(ENodeTitleType::ListView).ToString());
				}
				else if (const UNiagaraNodeOp* OpNode = Cast<UNiagaraNodeOp>(N))
				{
					Key = OpNode->OpName.ToString();
				}
				else
				{
					Key = N->GetNodeTitle(ENodeTitleType::ListView).ToString();
				}

				for (UEdGraphPin* Pin : N->Pins)
				{
					if (!Pin || Pin->Direction != EGPD_Input || IsDynamicAddPin(Pin))
					{
						continue;
					}
					Key += TEXT("|");
					Key += Pin->PinName.ToString();
					Key += TEXT("=");
					if (UEdGraphPin* Src = TraceThroughReroutes(Pin))
					{
						Key += Src->PinName.ToString();
					}
					else
					{
						Key += Pin->DefaultValue;
					}
				}
				SemanticKeys.Add(N, MoveTemp(Key));
			}

			auto TieBreakLess = [&](const UNiagaraNode& A, const UNiagaraNode& B)
			{
				const int32 RankA = NodeKindRank(A);
				const int32 RankB = NodeKindRank(B);
				if (RankA != RankB) return RankA < RankB;

				const int32 CmpCls = A.GetClass()->GetName().Compare(B.GetClass()->GetName());
				if (CmpCls != 0) return CmpCls < 0;

				const FString* KeyA = SemanticKeys.Find(&A);
				const FString* KeyB = SemanticKeys.Find(&B);
				if (KeyA && KeyB)
				{
					const int32 CmpKey = KeyA->Compare(*KeyB, ESearchCase::CaseSensitive);
					if (CmpKey != 0) return CmpKey < 0;
				}

				if (A.NodePosX != B.NodePosX) return A.NodePosX < B.NodePosX;
				return A.NodePosY < B.NodePosY;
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
			Algo::StableSort(Ready, [&](const UNiagaraNode* A, const UNiagaraNode* B) { return TieBreakLess(*A, *B); });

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
					Algo::StableSort(Ready, [&](const UNiagaraNode* A, const UNiagaraNode* B) { return TieBreakLess(*A, *B); });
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
			Algo::StableSort(Remainder, [&](const UNiagaraNode* A, const UNiagaraNode* B) { return TieBreakLess(*A, *B); });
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
		bool IsSyntheticNodeOwnedScript(const UNiagaraScript* Script)
		{
			// UNiagaraNodeAssignment (`set-params`) synthesizes a private node-owned UNiagaraScript
			// (`SetVariables_<NodeGuid>`) whose outer is the assignment node itself. It is already
			// serialized declaratively by `(set-params ...)` and regenerated on Lower — never expose
			// it as a user `(scratch-pad ...)`.
			return Script && Script->GetTypedOuter<UNiagaraNodeAssignment>() != nullptr;
		}

		bool IsPrivateEmbeddedScript(const UNiagaraSystem& ContextSystem, const UNiagaraScript* Script)
		{
			if (!Script || IsSyntheticNodeOwnedScript(Script))
			{
				return false;
			}
			// Standalone script assets in UE are always RF_Public and outered directly to their UPackage.
			// Anything inside a UNiagaraSystem, UNiagaraEmitter, scratch-pad container, or non-public subobject
			// cannot be referenced across packages without failing SavePackage ("Illegal reference to private object").
			if (Script->IsIn(&ContextSystem))
			{
				return true;
			}
			if (Script->GetOutermost() == ContextSystem.GetOutermost() && !Script->HasAnyFlags(RF_Public))
			{
				return true;
			}
			if (Script->GetTypedOuter<UNiagaraSystem>() != nullptr
				|| Script->GetTypedOuter<UNiagaraEmitter>() != nullptr)
			{
				return true;
			}
			if (!Script->HasAnyFlags(RF_Public) && Script->GetOuter() != Script->GetOutermost())
			{
				return true;
			}
			return false;
		}

		FString ResolveEmitterOwnerHint(const UNiagaraSystem& System, const UNiagaraScript* Script)
		{
			if (!Script)
			{
				return FString();
			}
			if (const UNiagaraEmitter* OwnerEmitter = Script->GetTypedOuter<UNiagaraEmitter>())
			{
				for (const FNiagaraEmitterHandle& Handle : System.GetEmitterHandles())
				{
					if (Handle.GetInstance().Emitter == OwnerEmitter)
					{
						return Handle.GetName().ToString();
					}
				}
				return OwnerEmitter->GetName();
			}
			return FString();
		}
	}

	void CollectSystemScratchPads(
		const UNiagaraSystem& System,
		TArray<FCollectedScratchPad>& OutScratchPads)
	{
		OutScratchPads.Reset();
#if WITH_EDITORONLY_DATA
		struct FRawScratchEntry
		{
			UNiagaraScript* Script = nullptr;
			FString OwnerHint;
		};
		TArray<FRawScratchEntry> RawEntries;
		TSet<const UNiagaraScript*> SeenScripts;

		auto AddCandidate = [&](UNiagaraScript* Script, const FString& OwnerHint)
		{
			if (!Script || SeenScripts.Contains(Script) || IsSyntheticNodeOwnedScript(Script))
			{
				return;
			}
			SeenScripts.Add(Script);
			RawEntries.Add({ Script, OwnerHint });
		};

		// 1. System-level scratch pad scripts (keep bare names first).
		for (UNiagaraScript* SP : System.ScratchPadScripts)
		{
			AddCandidate(SP, FString());
		}

		// 2. Emitter-level ScratchPads AND ParentScratchPads (covers copied/inherited/merged emitters).
		for (const FNiagaraEmitterHandle& Handle : System.GetEmitterHandles())
		{
			if (const FVersionedNiagaraEmitterData* Data = Handle.GetEmitterData())
			{
				const FString EmitterHint = Handle.GetName().ToString();
				if (Data->ScratchPads)
				{
					for (UNiagaraScript* SP : Data->ScratchPads->Scripts)
					{
						AddCandidate(SP, EmitterHint);
					}
				}
				if (Data->ParentScratchPads)
				{
					for (UNiagaraScript* SP : Data->ParentScratchPads->Scripts)
					{
						AddCandidate(SP, EmitterHint);
					}
				}
			}
		}

		// 3. Graph sweep across System scripts, Emitter graphs, and discovered Scratch Pad graphs so no
		// private embedded FunctionScript (e.g. legacy emitter subobject or nested scratch pad call) can leak.
		TArray<const UNiagaraGraph*> GraphQueue;
		TSet<const UNiagaraGraph*> VisitedGraphs;
		auto EnqueueScriptGraph = [&](const UNiagaraScript* Script)
		{
			if (!Script) return;
			if (const UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(Script->GetLatestSource()))
			{
				if (Source->NodeGraph && !VisitedGraphs.Contains(Source->NodeGraph))
				{
					VisitedGraphs.Add(Source->NodeGraph);
					GraphQueue.Add(Source->NodeGraph);
				}
			}
		};

		EnqueueScriptGraph(System.GetSystemSpawnScript());
		EnqueueScriptGraph(System.GetSystemUpdateScript());
		for (const FNiagaraEmitterHandle& Handle : System.GetEmitterHandles())
		{
			if (const FVersionedNiagaraEmitterData* Data = Handle.GetEmitterData())
			{
				if (const UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(Data->GraphSource))
				{
					if (Source->NodeGraph && !VisitedGraphs.Contains(Source->NodeGraph))
					{
						VisitedGraphs.Add(Source->NodeGraph);
						GraphQueue.Add(Source->NodeGraph);
					}
				}
			}
		}
		for (const FRawScratchEntry& Entry : RawEntries)
		{
			EnqueueScriptGraph(Entry.Script);
		}

		for (int32 QueueIdx = 0; QueueIdx < GraphQueue.Num(); ++QueueIdx)
		{
			const UNiagaraGraph* Graph = GraphQueue[QueueIdx];
			if (!Graph) continue;
			for (const UEdGraphNode* Node : Graph->Nodes)
			{
				// Skip UNiagaraNodeAssignment (`set-params`) and UNiagaraNodeCustomHlsl (`hlsl`): both
				// derive from UNiagaraNodeFunctionCall, and UNiagaraNodeAssignment owns an internal
				// synthetic `SetVariables_<GUID>` script that must never be collected as a scratch pad.
				if (!Node || Node->IsA<UNiagaraNodeAssignment>() || Node->IsA<UNiagaraNodeCustomHlsl>())
				{
					continue;
				}
				if (const UNiagaraNodeFunctionCall* CallNode = Cast<UNiagaraNodeFunctionCall>(Node))
				{
					UNiagaraScript* Called = CallNode->FunctionScript;
					if (Called && IsPrivateEmbeddedScript(System, Called) && !SeenScripts.Contains(Called))
					{
						AddCandidate(Called, ResolveEmitterOwnerHint(System, Called));
						EnqueueScriptGraph(Called);
					}
				}
			}
		}

		// 4. Assign deterministic, collision-free DSL names (preserving exact GetName() whenever unique).
		TSet<FString> UsedNamesLower;
		OutScratchPads.Reserve(RawEntries.Num());
		for (const FRawScratchEntry& Entry : RawEntries)
		{
			const FString BaseName = Entry.Script->GetName();
			FString FinalName = BaseName;
			if (UsedNamesLower.Contains(FinalName.ToLower()))
			{
				if (!Entry.OwnerHint.IsEmpty())
				{
					FinalName = FString::Printf(TEXT("%s_%s"), *Entry.OwnerHint, *BaseName);
				}
				if (UsedNamesLower.Contains(FinalName.ToLower()))
				{
					const FString Stem = FinalName;
					int32 Suffix = 2;
					do
					{
						FinalName = FString::Printf(TEXT("%s_%d"), *Stem, Suffix++);
					} while (UsedNamesLower.Contains(FinalName.ToLower()));
				}
			}
			UsedNamesLower.Add(FinalName.ToLower());
			OutScratchPads.Add({ Entry.Script, MoveTemp(FinalName) });
		}

		OutScratchPads.Sort([](const FCollectedScratchPad& A, const FCollectedScratchPad& B)
		{
			return A.DslName < B.DslName;
		});
#endif
	}

	UNiagaraScript* FindScratchPadScript(UNiagaraSystem& System, const FString& NameOrRef)
	{
		const FString TargetName = StripScratchPadPrefix(NameOrRef);
		if (TargetName.IsEmpty())
		{
			return nullptr;
		}
#if WITH_EDITORONLY_DATA
		TArray<FCollectedScratchPad> Collected;
		CollectSystemScratchPads(System, Collected);
		for (const FCollectedScratchPad& Entry : Collected)
		{
			if (Entry.Script && Entry.DslName.Equals(TargetName, ESearchCase::IgnoreCase))
			{
				return Entry.Script;
			}
		}
		for (const FCollectedScratchPad& Entry : Collected)
		{
			if (Entry.Script && Entry.Script->GetName().Equals(TargetName, ESearchCase::IgnoreCase))
			{
				return Entry.Script;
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
			TArray<FCollectedScratchPad> Collected;
			CollectSystemScratchPads(*ContextSystem, Collected);
			for (const FCollectedScratchPad& Entry : Collected)
			{
				if (Entry.Script == Script)
				{
					return FString::Printf(TEXT("scratch-pad/%s"), *Entry.DslName);
				}
			}
			if (IsPrivateEmbeddedScript(*ContextSystem, Script))
			{
				return FString::Printf(TEXT("scratch-pad/%s"), *Script->GetName());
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
			FGraphDslError& OutError,
			const FString& OverrideName = FString())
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
			TopItems.Add(Values::GraphName(!OverrideName.IsEmpty() ? OverrideName : Script.GetName()));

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
			else if (IsNodeClassNamed(Node, TEXT("NiagaraNodeParameterMapForWithContinue"))
				|| IsNodeClassNamed(Node, TEXT("NiagaraNodeParameterMapFor")))
			{
				const bool bHasContinue = IsNodeClassNamed(Node, TEXT("NiagaraNodeParameterMapForWithContinue"));
				BodyItems.Add(Values::GraphName(bHasContinue ? TEXT("MapForContinue") : TEXT("MapFor")));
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
				if (UEdGraphPin* IterPin = Node->FindPin(TEXT("Iteration Count"), EGPD_Input))
				{
					if (UEdGraphPin* Src = TraceThroughReroutes(IterPin))
					{
						BodyItems.Add(FDslForm::MakeSymbol(TEXT(":iterations")));
						BodyItems.Add(FormatPinRef(*Src, NodeIds));
					}
					else
					{
						FDslForm LitForm;
						if (RaisePinDefaultLiteral(*IterPin, LitForm))
						{
							BodyItems.Add(FDslForm::MakeSymbol(TEXT(":iterations")));
							BodyItems.Add(MoveTemp(LitForm));
						}
					}
				}
				if (bHasContinue)
				{
					if (UEdGraphPin* ContPin = Node->FindPin(TEXT("Iteration Enabled"), EGPD_Input))
					{
						if (UEdGraphPin* Src = TraceThroughReroutes(ContPin))
						{
							BodyItems.Add(FDslForm::MakeSymbol(TEXT(":continue")));
							BodyItems.Add(FormatPinRef(*Src, NodeIds));
						}
						else
						{
							FDslForm LitForm;
							if (RaisePinDefaultLiteral(*ContPin, LitForm))
							{
								BodyItems.Add(FDslForm::MakeSymbol(TEXT(":continue")));
								BodyItems.Add(MoveTemp(LitForm));
							}
						}
					}
				}
				for (UEdGraphPin* Pin : Node->Pins)
				{
					if (!Pin || Pin->Direction != EGPD_Input || IsDynamicAddPin(Pin) || Node->IsParameterMapPin(Pin)) continue;
					if (Pin->PinName == FName(TEXT("Iteration Count")) || (bHasContinue && Pin->PinName == FName(TEXT("Iteration Enabled")))) continue;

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
			else if (IsNodeClassNamed(Node, TEXT("NiagaraNodeParameterMapForIndex")))
			{
				BodyItems.Add(Values::GraphName(TEXT("MapForIndex")));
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
				TArray<FString> VirtualIncludes;
				TArray<FString> AbsoluteIncludes;
				ReadCustomHlslIncludes(*HlslNode, VirtualIncludes, AbsoluteIncludes);
				if (!VirtualIncludes.IsEmpty())
				{
					TArray<FDslForm> IncItems;
					IncItems.Reserve(VirtualIncludes.Num());
					for (const FString& Path : VirtualIncludes)
					{
						IncItems.Add(FDslForm::MakeString(Path));
					}
					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":virtual-includes")));
					BodyItems.Add(FDslForm::MakeArray(MoveTemp(IncItems)));
				}
				if (!AbsoluteIncludes.IsEmpty())
				{
					TArray<FDslForm> IncItems;
					IncItems.Reserve(AbsoluteIncludes.Num());
					for (const FString& Path : AbsoluteIncludes)
					{
						IncItems.Add(FDslForm::MakeString(Path));
					}
					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":absolute-includes")));
					BodyItems.Add(FDslForm::MakeArray(MoveTemp(IncItems)));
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
					// Data Interface member/signature FunctionCall node (e.g. DataChannelRead::Read, DataChannelWrite::Append, Grid2D::Sample).
					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":di-func")));
					BodyItems.Add(FDslForm::MakeString(CallNode->Signature.Name.ToString()));

					// Emit wired ParameterMap exec input pin (created when Signature.bRequiresExecPin is true, with PinName == NAME_None).
					for (UEdGraphPin* Pin : CallNode->Pins)
					{
						if (Pin && Pin->Direction == EGPD_Input && !IsDynamicAddPin(Pin)
							&& CallNode->IsParameterMapPin(Pin) && Pin->PinName.IsNone())
						{
							if (UEdGraphPin* Src = TraceThroughReroutes(Pin))
							{
								BodyItems.Add(FDslForm::MakeSymbol(TEXT(":in")));
								BodyItems.Add(FormatPinRef(*Src, NodeIds));
							}
							break;
						}
					}

					TMap<FName, FName> MergedSpecifiers = CallNode->Signature.FunctionSpecifiers;
					for (const TPair<FName, FName>& KV : CallNode->FunctionSpecifiers)
					{
						MergedSpecifiers.Add(KV.Key, KV.Value);
					}
					if (!MergedSpecifiers.IsEmpty())
					{
						TArray<FDslForm> SpecItems;
						SpecItems.Add(FDslForm::MakeSymbol(TEXT("struct")));
						TArray<FName> SpecKeys;
						MergedSpecifiers.GetKeys(SpecKeys);
						SpecKeys.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
						for (const FName K : SpecKeys)
						{
							if (K.IsNone()) continue;
							SpecItems.Add(Values::KeywordName(K.ToString()));
							SpecItems.Add(FDslForm::MakeString(MergedSpecifiers[K].ToString()));
						}
						if (SpecItems.Num() > 1)
						{
							BodyItems.Add(FDslForm::MakeSymbol(TEXT(":specifiers")));
							BodyItems.Add(FDslForm::MakeList(MoveTemp(SpecItems)));
						}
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
			else if (IsNodeClassNamed(Node, TEXT("NiagaraNodeSelect")))
			{
				BodyItems.Add(Values::GraphName(TEXT("Select")));
				FNiagaraTypeDefinition SelectorType = FNiagaraTypeDefinition::GetIntDef();
				if (const FStructProperty* SelTypeProp = FindFProperty<FStructProperty>(Node->GetClass(), TEXT("SelectorPinType")))
				{
					SelectorType = *SelTypeProp->ContainerPtrToValuePtr<FNiagaraTypeDefinition>(Node);
				}
				FGuid SelectorGuid;
				if (const FStructProperty* SelGuidProp = FindFProperty<FStructProperty>(Node->GetClass(), TEXT("SelectorPinGuid")))
				{
					SelectorGuid = *SelGuidProp->ContainerPtrToValuePtr<FGuid>(Node);
				}
				int32 NumOptions = 2;
				if (const FIntProperty* NumOptProp = FindFProperty<FIntProperty>(Node->GetClass(), TEXT("NumOptionsPerVariable")))
				{
					NumOptions = NumOptProp->GetPropertyValue_InContainer(Node);
				}

				if (SelectorType.IsValid())
				{
					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
					BodyItems.Add(FDslForm::MakeString(TypeDefOrParamMapToName(SelectorType)));
				}
				if (SelectorType == FNiagaraTypeDefinition::GetIntDef() && NumOptions != 2)
				{
					BodyItems.Add(FDslForm::MakeSymbol(TEXT(":options")));
					BodyItems.Add(FDslForm::MakeInt(NumOptions));
				}

				UEdGraphPin* SelPin = SelectorGuid.IsValid() ? Node->GetPinByPersistentGuid(SelectorGuid) : nullptr;
				if (!SelPin)
				{
					SelPin = Node->FindPin(TEXT("Selector"), EGPD_Input);
				}
				if (SelPin)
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
				RaiseSelectorBranchPins(Node, NodeIds, BodyItems, &SelectorGuid);
			}
			else if (IsNodeClassNamed(Node, TEXT("NiagaraNodeUsageSelector")))
			{
				BodyItems.Add(Values::GraphName(TEXT("UsageSelector")));
				RaiseSelectorBranchPins(Node, NodeIds, BodyItems);
			}
			else if (IsNodeClassNamed(Node, TEXT("NiagaraNodeSimTargetSelector")))
			{
				BodyItems.Add(Values::GraphName(TEXT("SimTargetSelector")));
				RaiseSelectorBranchPins(Node, NodeIds, BodyItems);
			}
			else if (IsNodeClassNamed(Node, TEXT("NiagaraNodeConvert")))
			{
				BodyItems.Add(Values::GraphName(TEXT("Convert")));
				TMap<FGuid, const UEdGraphPin*> PinById;
				for (const UEdGraphPin* Pin : Node->Pins)
				{
					if (!Pin || IsDynamicAddPin(Pin)) continue;
					PinById.Add(Pin->PinId, Pin);

					const FNiagaraTypeDefinition PinType = GetPinNiagaraType(Pin);
					TArray<FDslForm> PinItems;
					PinItems.Add(FDslForm::MakeSymbol(TEXT("pin")));
					PinItems.Add(Values::GraphName(Pin->PinName.ToString()));
					PinItems.Add(FDslForm::MakeSymbol(TEXT(":dir")));
					PinItems.Add(FDslForm::MakeString(Pin->Direction == EGPD_Input ? TEXT("in") : TEXT("out")));
					PinItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
					PinItems.Add(FDslForm::MakeString(TypeDefOrParamMapToName(PinType)));
					if (Pin->Direction == EGPD_Input)
					{
						if (UEdGraphPin* Src = TraceThroughReroutes(const_cast<UEdGraphPin*>(Pin)))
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

				if (const FArrayProperty* ConnProp = FindFProperty<FArrayProperty>(Node->GetClass(), TEXT("Connections")))
				{
					if (const FStructProperty* ElemProp = CastField<FStructProperty>(ConnProp->Inner))
					{
						UScriptStruct* ConnStruct = ElemProp->Struct;
						const FStructProperty* SrcIdProp = FindFProperty<FStructProperty>(ConnStruct, TEXT("SourcePinId"));
						const FArrayProperty* SrcPathProp = FindFProperty<FArrayProperty>(ConnStruct, TEXT("SourcePath"));
						const FStructProperty* DstIdProp = FindFProperty<FStructProperty>(ConnStruct, TEXT("DestinationPinId"));
						const FArrayProperty* DstPathProp = FindFProperty<FArrayProperty>(ConnStruct, TEXT("DestinationPath"));

						if (SrcIdProp && SrcPathProp && DstIdProp && DstPathProp)
						{
							FScriptArrayHelper_InContainer ArrHelper(ConnProp, Node);
							for (int32 i = 0; i < ArrHelper.Num(); ++i)
							{
								const void* ElemPtr = ArrHelper.GetRawPtr(i);
								const FGuid SrcId = *SrcIdProp->ContainerPtrToValuePtr<FGuid>(ElemPtr);
								const FGuid DstId = *DstIdProp->ContainerPtrToValuePtr<FGuid>(ElemPtr);
								const UEdGraphPin* const* SrcPinPtr = PinById.Find(SrcId);
								const UEdGraphPin* const* DstPinPtr = PinById.Find(DstId);
								if (!SrcPinPtr || !DstPinPtr) continue;

								const TArray<FName>& SrcPath = *SrcPathProp->ContainerPtrToValuePtr<TArray<FName>>(ElemPtr);
								const TArray<FName>& DstPath = *DstPathProp->ContainerPtrToValuePtr<TArray<FName>>(ElemPtr);

								FString SrcStr = (*SrcPinPtr)->PinName.ToString();
								for (const FName& Seg : SrcPath)
								{
									if (!Seg.IsNone()) { SrcStr += TEXT(".") + Seg.ToString(); }
								}
								FString DstStr = (*DstPinPtr)->PinName.ToString();
								for (const FName& Seg : DstPath)
								{
									if (!Seg.IsNone()) { DstStr += TEXT(".") + Seg.ToString(); }
								}

								BodyItems.Add(FDslForm::MakeList({
									FDslForm::MakeSymbol(TEXT("connect")),
									Values::GraphName(SrcStr),
									Values::GraphName(DstStr)
								}));
							}
						}
					}
				}
			}
			else if (IsNodeClassNamed(Node, TEXT("NiagaraNodeOutputTag")))
			{
				BodyItems.Add(Values::GraphName(TEXT("OutputTag")));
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
				if (const FBoolProperty* EdProp = FindFProperty<FBoolProperty>(Node->GetClass(), TEXT("bEditorOnly")))
				{
					if (EdProp->GetPropertyValue_InContainer(Node))
					{
						BodyItems.Add(FDslForm::MakeSymbol(TEXT(":editor-only")));
						BodyItems.Add(FDslForm::MakeBool(true));
					}
				}
				if (const FBoolProperty* EmitProp = FindFProperty<FBoolProperty>(Node->GetClass(), TEXT("bEmitMessageOnFailure")))
				{
					if (!EmitProp->GetPropertyValue_InContainer(Node))
					{
						BodyItems.Add(FDslForm::MakeSymbol(TEXT(":emit-message")));
						BodyItems.Add(FDslForm::MakeBool(false));
					}
				}
				if (const FProperty* SevProp = FindFProperty<FProperty>(Node->GetClass(), TEXT("FailureSeverity")))
				{
					uint8 RawSev = 1;
					if (const FEnumProperty* EP = CastField<FEnumProperty>(SevProp))
					{
						RawSev = static_cast<uint8>(EP->GetUnderlyingProperty()->GetSignedIntPropertyValue(EP->ContainerPtrToValuePtr<void>(Node)));
					}
					else if (const FByteProperty* BP = CastField<FByteProperty>(SevProp))
					{
						RawSev = BP->GetPropertyValue_InContainer(Node);
					}
					if (RawSev != 1)
					{
						BodyItems.Add(FDslForm::MakeSymbol(TEXT(":severity")));
						BodyItems.Add(FDslForm::MakeString(FormatCompileSeverity(RawSev)));
					}
				}
				for (UEdGraphPin* Pin : Node->Pins)
				{
					if (!Pin || Pin->Direction != EGPD_Input || IsDynamicAddPin(Pin) || Node->IsParameterMapPin(Pin)) continue;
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
			else if (IsNodeClassNamed(Node, TEXT("NiagaraNodeReadDataSet"))
				|| IsNodeClassNamed(Node, TEXT("NiagaraNodeWriteDataSet")))
			{
				const bool bIsWrite = IsNodeClassNamed(Node, TEXT("NiagaraNodeWriteDataSet"));
				BodyItems.Add(Values::GraphName(bIsWrite ? TEXT("WriteDataSet") : TEXT("ReadDataSet")));

				if (UEdGraphPin* InMapPin = Node->FindPin(TEXT("__ParamMapIn"), EGPD_Input))
				{
					if (UEdGraphPin* Src = TraceThroughReroutes(InMapPin))
					{
						BodyItems.Add(FDslForm::MakeSymbol(TEXT(":in")));
						BodyItems.Add(FormatPinRef(*Src, NodeIds));
					}
				}
				if (const FStructProperty* DSProp = FindFProperty<FStructProperty>(Node->GetClass(), TEXT("DataSet")))
				{
					const FNiagaraDataSetID& DS = *DSProp->ContainerPtrToValuePtr<FNiagaraDataSetID>(Node);
					if (!DS.Name.IsNone())
					{
						BodyItems.Add(FDslForm::MakeSymbol(TEXT(":dataset")));
						BodyItems.Add(Values::GraphName(DS.Name.ToString()));
					}
					if (DS.Type != ENiagaraDataSetType::Event)
					{
						BodyItems.Add(FDslForm::MakeSymbol(TEXT(":dataset-type")));
						BodyItems.Add(FDslForm::MakeString(FormatDataSetType(DS.Type)));
					}
				}
				if (bIsWrite)
				{
					if (const FNameProperty* EvProp = FindFProperty<FNameProperty>(Node->GetClass(), TEXT("EventName")))
					{
						const FName EvName = EvProp->GetPropertyValue_InContainer(Node);
						if (!EvName.IsNone())
						{
							BodyItems.Add(FDslForm::MakeSymbol(TEXT(":event")));
							BodyItems.Add(Values::GraphName(EvName.ToString()));
						}
					}
				}
				if (const FObjectPropertyBase* StructProp = FindFProperty<FObjectPropertyBase>(Node->GetClass(), TEXT("ExternalStructAsset")))
				{
					if (const UObject* StructObj = StructProp->GetObjectPropertyValue_InContainer(Node))
					{
						BodyItems.Add(FDslForm::MakeSymbol(TEXT(":struct")));
						BodyItems.Add(FDslForm::MakeString(StructObj->GetPathName()));
					}
				}
				if (bIsWrite)
				{
					if (UEdGraphPin* CondPin = Node->FindPin(TEXT("__Condition"), EGPD_Input))
					{
						if (UEdGraphPin* Src = TraceThroughReroutes(CondPin))
						{
							BodyItems.Add(FDslForm::MakeSymbol(TEXT(":condition")));
							BodyItems.Add(FormatPinRef(*Src, NodeIds));
						}
						else if (!CondPin->DefaultValue.IsEmpty() && !CondPin->DefaultValue.Equals(TEXT("true"), ESearchCase::IgnoreCase))
						{
							FDslForm LitForm;
							if (RaisePinDefaultLiteral(*CondPin, LitForm))
							{
								BodyItems.Add(FDslForm::MakeSymbol(TEXT(":condition")));
								BodyItems.Add(MoveTemp(LitForm));
							}
						}
					}
				}

				if (const FArrayProperty* VarsProp = FindFProperty<FArrayProperty>(Node->GetClass(), TEXT("Variables")))
				{
					const TArray<FNiagaraVariable>& Vars = *VarsProp->ContainerPtrToValuePtr<TArray<FNiagaraVariable>>(Node);
					for (const FNiagaraVariable& Var : Vars)
					{
						TArray<FDslForm> PinItems;
						PinItems.Add(FDslForm::MakeSymbol(TEXT("pin")));
						PinItems.Add(Values::GraphName(Var.GetName().ToString()));
						PinItems.Add(FDslForm::MakeSymbol(TEXT(":type")));
						PinItems.Add(FDslForm::MakeString(TypeDefOrParamMapToName(Var.GetType())));

						if (bIsWrite)
						{
							if (UEdGraphPin* InPin = Node->FindPin(Var.GetName(), EGPD_Input))
							{
								if (UEdGraphPin* Src = TraceThroughReroutes(InPin))
								{
									PinItems.Add(FDslForm::MakeSymbol(TEXT(":value")));
									PinItems.Add(FormatPinRef(*Src, NodeIds));
								}
								else
								{
									FDslForm LitForm;
									if (RaisePinDefaultLiteral(*InPin, LitForm))
									{
										PinItems.Add(FDslForm::MakeSymbol(TEXT(":value")));
										PinItems.Add(MoveTemp(LitForm));
									}
								}
							}
						}
						BodyItems.Add(FDslForm::MakeList(MoveTemp(PinItems)));
					}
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
				TArray<FString> VirtualIncludes;
				TArray<FString> AbsoluteIncludes;

				auto ParseStringArray = [&](const FDslForm& ArrForm, const TCHAR* KeyName, TArray<FString>& OutStrings) -> bool
				{
					if (!IsListLike(ArrForm))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("CustomHlsl :%s expects an array of path strings."), KeyName), FString(), ArrForm.Line);
						return false;
					}
					for (const FDslForm& Elem : ArrForm.Items)
					{
						if (Elem.Kind != EDslFormKind::String && Elem.Kind != EDslFormKind::Symbol)
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("CustomHlsl :%s elements must be path strings."), KeyName), FString(), Elem.Line);
							return false;
						}
						if (!Elem.StringValue.IsEmpty())
						{
							OutStrings.Add(Elem.StringValue);
						}
					}
					return true;
				};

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
					else if (Key == TEXT("virtual-includes"))
					{
						if (!ParseStringArray(Val, TEXT("virtual-includes"), VirtualIncludes)) return false;
					}
					else if (Key == TEXT("absolute-includes"))
					{
						if (!ParseStringArray(Val, TEXT("absolute-includes"), AbsoluteIncludes)) return false;
					}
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
				WriteCustomHlslIncludes(*HlslNode, VirtualIncludes, AbsoluteIncludes);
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
				const FDslForm* ExecInForm = nullptr;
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
						else if (Key == TEXT("in")) ExecInForm = &Val;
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

					// Hydrate full engine signature metadata (flags, owner class, exec pin, variadic rules) from DI CDO when available,
					// picking the best matching overload when a DI exposes multiple signatures with the same name.
					bool bMatchedCdoSignature = false;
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
							const FName TargetFuncName(*DiFuncName);
							int32 BestScore = MIN_int32;
							const FNiagaraFunctionSignature* BestCand = nullptr;
							for (const FNiagaraFunctionSignature& Cand : FuncSigs)
							{
								if (Cand.Name != TargetFuncName)
								{
									continue;
								}
								int32 Score = 0;
								if (ExecInForm != nullptr)
								{
									Score += Cand.bRequiresExecPin ? 100 : -50;
								}
								else if (!Cand.bRequiresExecPin)
								{
									Score += 20;
								}
								if (Cand.VariadicInput())
								{
									Score += (SigInputs.Num() >= Cand.RequiredInputs) ? 30 : -30;
								}
								else
								{
									Score += (SigInputs.Num() == Cand.Inputs.Num()) ? 50 : -20;
								}
								if (Cand.VariadicOutput())
								{
									Score += (SigOutputs.Num() >= Cand.RequiredOutputs) ? 30 : -30;
								}
								else
								{
									Score += (SigOutputs.Num() == Cand.Outputs.Num()) ? 50 : -20;
								}
								for (int32 i = 0; i < Cand.Inputs.Num() && i < SigInputs.Num(); ++i)
								{
									if (Cand.Inputs[i].GetName() == SigInputs[i].GetName()
										&& Cand.Inputs[i].GetType() == SigInputs[i].GetType())
									{
										Score += 4;
									}
								}
								for (int32 i = 0; i < Cand.Outputs.Num() && i < SigOutputs.Num(); ++i)
								{
									if (Cand.Outputs[i].GetName() == SigOutputs[i].GetName()
										&& Cand.Outputs[i].GetType() == SigOutputs[i].GetType())
									{
										Score += 4;
									}
								}
								if (Score > BestScore)
								{
									BestScore = Score;
									BestCand = &Cand;
								}
							}
							if (BestCand)
							{
								CallNode->Signature = *BestCand;
								bMatchedCdoSignature = true;
							}
						}
					}

					if (ExecInForm != nullptr && !CallNode->Signature.bRequiresExecPin)
					{
						CallNode->Signature.bRequiresExecPin = true;
					}

					if (!SigInputs.IsEmpty())
					{
						// Preserve default value payloads from the matched CDO signature inputs (e.g. Emit=true, Index=0).
						if (bMatchedCdoSignature)
						{
							const TArray<FNiagaraVariable>& CdoInputs = CallNode->Signature.Inputs;
							for (int32 i = 0; i < SigInputs.Num() && i < CdoInputs.Num(); ++i)
							{
								if (SigInputs[i].GetName() == CdoInputs[i].GetName()
									&& SigInputs[i].GetType() == CdoInputs[i].GetType()
									&& CdoInputs[i].IsDataAllocated())
								{
									SigInputs[i].SetData(CdoInputs[i].GetData());
								}
							}
						}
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

					if (ExecInForm != nullptr)
					{
						UEdGraphPin* ExecInPin = nullptr;
						for (UEdGraphPin* Pin : CallNode->Pins)
						{
							if (Pin && Pin->Direction == EGPD_Input && !IsDynamicAddPin(Pin)
								&& CallNode->IsParameterMapPin(Pin) && Pin->PinName.IsNone())
							{
								ExecInPin = Pin;
								break;
							}
						}
						if (!ExecInPin)
						{
							for (UEdGraphPin* Pin : CallNode->Pins)
							{
								if (Pin && Pin->Direction == EGPD_Input && !IsDynamicAddPin(Pin)
									&& CallNode->IsParameterMapPin(Pin))
								{
									ExecInPin = Pin;
									break;
								}
							}
						}
						if (!ExecInPin)
						{
							OutError = FGraphDslError::Make(ErrorCodes::UnknownInput, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("DI FunctionCall '%s' received :in exec wire but has no ParameterMap exec input pin."), *DiFuncName),
								FString(), ExecInForm->Line);
							return false;
						}
						PendingWires.Add({ ExecInPin, ExecInForm, ExecInForm->Line });
					}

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
						if (!Bridge::ResolveScriptAsset(ScriptSpec, ENiagaraScriptUsage::Function, CalledScript, ScriptErr, ContextSystem))
						{
							if (!Bridge::ResolveScriptAsset(ScriptSpec, ENiagaraScriptUsage::DynamicInput, CalledScript, ScriptErr, ContextSystem))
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
			else if (NodeKind.Equals(TEXT("Select"), ESearchCase::CaseSensitive)
				|| NodeKind.Equals(TEXT("UsageSelector"), ESearchCase::CaseSensitive)
				|| NodeKind.Equals(TEXT("SimTargetSelector"), ESearchCase::CaseSensitive))
			{
				const bool bIsSelect = NodeKind.Equals(TEXT("Select"), ESearchCase::CaseSensitive);
				const TCHAR* ClassShortName = bIsSelect ? TEXT("NiagaraNodeSelect")
					: (NodeKind.Equals(TEXT("SimTargetSelector"), ESearchCase::CaseSensitive)
						? TEXT("NiagaraNodeSimTargetSelector") : TEXT("NiagaraNodeUsageSelector"));

				UClass* SelClass = FindNiagaraEditorNodeClass(ClassShortName);
				if (!SelClass)
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal,
						FString::Printf(TEXT("Could not find U%s class."), ClassShortName));
					return false;
				}
				UNiagaraNode* SelNode = NewObject<UNiagaraNode>(Graph, SelClass, NAME_None, RF_Transactional);
				Graph->AddNode(SelNode, false, false);
				SelNode->CreateNewGuid();
				SelNode->PostPlacedNewNode();

				FNiagaraTypeDefinition SelectorType = FNiagaraTypeDefinition::GetIntDef();
				int32 NumOptions = 2;
				const FDslForm* SelectorForm = nullptr;

				int32 ItemIdx = 1;
				while (ItemIdx < Spec.Items.Num() && Spec.Items[ItemIdx].IsKeyword())
				{
					if (ItemIdx + 1 >= Spec.Items.Num()) break;
					const FString Key = Spec.Items[ItemIdx].KeywordBody();
					const FDslForm& Val = Spec.Items[ItemIdx + 1];
					ItemIdx += 2;

					if (bIsSelect && Key == TEXT("type"))
					{
						FString TypeErr;
						if (!TypeNameOrParamMap(Val.StringValue, SelectorType, TypeErr))
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), Val.Line);
							return false;
						}
					}
					else if (bIsSelect && Key == TEXT("options") && Val.Kind == EDslFormKind::Int)
					{
						NumOptions = FMath::Max(2, static_cast<int32>(Val.IntValue));
					}
					else if (bIsSelect && Key == TEXT("selector"))
					{
						SelectorForm = &Val;
					}
				}

				struct FSelOutSpec
				{
					FNiagaraVariable Var;
					TArray<TPair<FString, const FDslForm*>> Cases;
				};
				TArray<FSelOutSpec> OutSpecs;
				for (; ItemIdx < Spec.Items.Num(); ++ItemIdx)
				{
					const FDslForm& PinForm = Spec.Items[ItemIdx];
					if (!IsListForm(PinForm) || !PinForm.Head().Equals(TEXT("pin"), ESearchCase::CaseSensitive) || PinForm.Items.Num() < 2 || !IsSymbolForm(PinForm.Items[1])) continue;
					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(PinForm, 2, Pairs)) continue;
					FString PinTypeStr = TEXT("Float");
					FSelOutSpec OS;
					for (const auto& P : Pairs)
					{
						if (P.Key == TEXT("type")) PinTypeStr = P.Value->StringValue;
						else OS.Cases.Add(P);
					}
					FNiagaraTypeDefinition OutType;
					FString TypeErr;
					if (!TypeNameOrParamMap(PinTypeStr, OutType, TypeErr))
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), PinForm.Line);
						return false;
					}
					OS.Var = FNiagaraVariable(OutType, FName(*PinForm.Items[1].StringValue));
					OutSpecs.Add(MoveTemp(OS));
				}

				if (bIsSelect)
				{
					if (FStructProperty* SelTypeProp = FindFProperty<FStructProperty>(SelClass, TEXT("SelectorPinType")))
					{
						*SelTypeProp->ContainerPtrToValuePtr<FNiagaraTypeDefinition>(SelNode) = SelectorType;
					}
					if (FStructProperty* SelGuidProp = FindFProperty<FStructProperty>(SelClass, TEXT("SelectorPinGuid")))
					{
						FGuid& G = *SelGuidProp->ContainerPtrToValuePtr<FGuid>(SelNode);
						if (!G.IsValid()) { G = FGuid::NewGuid(); }
					}
					if (SelectorType == FNiagaraTypeDefinition::GetIntDef())
					{
						if (FIntProperty* NumOptProp = FindFProperty<FIntProperty>(SelClass, TEXT("NumOptionsPerVariable")))
						{
							NumOptProp->SetPropertyValue_InContainer(SelNode, NumOptions);
						}
					}
				}

				if (FArrayProperty* OutVarsProp = FindFProperty<FArrayProperty>(SelClass, TEXT("OutputVars")))
				{
					TArray<FNiagaraVariable>* OutVarsPtr = OutVarsProp->ContainerPtrToValuePtr<TArray<FNiagaraVariable>>(SelNode);
					OutVarsPtr->Reset();
					for (const FSelOutSpec& OS : OutSpecs) { OutVarsPtr->Add(OS.Var); }
				}
				if (FArrayProperty* OutGuidsProp = FindFProperty<FArrayProperty>(SelClass, TEXT("OutputVarGuids")))
				{
					TArray<FGuid>* OutGuidsPtr = OutGuidsProp->ContainerPtrToValuePtr<TArray<FGuid>>(SelNode);
					OutGuidsPtr->Reset();
					for (int32 i = 0; i < OutSpecs.Num(); ++i) { OutGuidsPtr->Add(FGuid::NewGuid()); }
				}

				SelNode->AllocateDefaultPins();

				if (bIsSelect && SelectorForm)
				{
					UEdGraphPin* SelPin = SelNode->FindPin(TEXT("Selector"), EGPD_Input);
					if (SelPin)
					{
						PendingWires.Add({ SelPin, SelectorForm, SelectorForm->Line });
					}
				}

				for (const FSelOutSpec& OS : OutSpecs)
				{
					const FString OutName = OS.Var.GetName().ToString();
					for (const auto& CasePair : OS.Cases)
					{
						const FString ExpectedPinName = FString::Printf(TEXT("%s if %s"), *OutName, *CasePair.Key);
						UEdGraphPin* CasePin = SelNode->FindPin(*ExpectedPinName, EGPD_Input);
						if (!CasePin)
						{
							for (UEdGraphPin* P : SelNode->Pins)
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
								FString::Printf(TEXT("Unknown %s branch ':%s' for output '%s'."), *NodeKind, *CasePair.Key, *OutName), FString(), CasePair.Value->Line);
							return false;
						}
						PendingWires.Add({ CasePin, CasePair.Value, CasePair.Value->Line });
					}
				}

				SelNode->MarkNodeRequiresSynchronization(TEXT("NiagaraDslSelector"), true);
				NodesById.Add(NodeId, SelNode);
			}
			else if (NodeKind.Equals(TEXT("Convert"), ESearchCase::CaseSensitive))
			{
				UClass* ConvClass = FindNiagaraEditorNodeClass(TEXT("NiagaraNodeConvert"));
				if (!ConvClass)
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal, TEXT("Could not find UNiagaraNodeConvert class."));
					return false;
				}
				UNiagaraNode* ConvNode = NewObject<UNiagaraNode>(Graph, ConvClass, NAME_None, RF_Transactional);
				Graph->AddNode(ConvNode, false, false);
				ConvNode->CreateNewGuid();
				ConvNode->PostPlacedNewNode();
				ConvNode->AllocateDefaultPins();

				TMap<FString, UEdGraphPin*> InPinsByName;
				TMap<FString, UEdGraphPin*> OutPinsByName;
				TArray<TPair<FString, FString>> PendingConns;
				TArray<int32> PendingConnLines;

				for (int32 ItemIdx = 1; ItemIdx < Spec.Items.Num(); ++ItemIdx)
				{
					const FDslForm& Entry = Spec.Items[ItemIdx];
					if (!IsListForm(Entry) || Entry.Items.IsEmpty()) continue;

					if (Entry.Head().Equals(TEXT("pin"), ESearchCase::CaseSensitive))
					{
						if (Entry.Items.Num() < 2 || !IsSymbolForm(Entry.Items[1]))
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
								TEXT("Convert expects (pin `Name` :dir \"in\"|\"out\" :type \"Type\" [:value ...])."), FString(), Entry.Line);
							return false;
						}
						TArray<TPair<FString, const FDslForm*>> Pairs;
						if (!Values::ParseKeywordPairs(Entry, 2, Pairs))
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse, TEXT("Malformed Convert (pin ...)."), FString(), Entry.Line);
							return false;
						}
						FString DirStr = TEXT("in");
						FString TypeStr = TEXT("Float");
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
							OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs, TypeErr, FString(), Entry.Line);
							return false;
						}
						const FString PinName = Entry.Items[1].StringValue;
						const EEdGraphPinDirection Dir = DirStr.Equals(TEXT("out"), ESearchCase::IgnoreCase) ? EGPD_Output : EGPD_Input;
						UEdGraphPin* NewPin = CreateDynamicPinBeforeAddPin(ConvNode, Dir, PinType, FName(*PinName));
						if (!NewPin)
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Internal,
								FString::Printf(TEXT("Failed to create Convert pin '%s'."), *PinName), FString(), Entry.Line);
							return false;
						}
						if (Dir == EGPD_Input)
						{
							InPinsByName.Add(PinName, NewPin);
							if (ValForm)
							{
								PendingWires.Add({ NewPin, ValForm, ValForm->Line });
							}
						}
						else
						{
							OutPinsByName.Add(PinName, NewPin);
						}
					}
					else if (Entry.Head().Equals(TEXT("connect"), ESearchCase::CaseSensitive))
					{
						if (Entry.Items.Num() != 3 || !IsSymbolForm(Entry.Items[1]) || !IsSymbolForm(Entry.Items[2]))
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::Parse,
								TEXT("Convert expects (connect `SrcPin[.Field]` `DstPin[.Field]`)."), FString(), Entry.Line);
							return false;
						}
						PendingConns.Add(TPair<FString, FString>(Entry.Items[1].StringValue, Entry.Items[2].StringValue));
						PendingConnLines.Add(Entry.Line);
					}
				}

				if (FArrayProperty* ConnProp = FindFProperty<FArrayProperty>(ConvClass, TEXT("Connections")))
				{
					if (const FStructProperty* ElemProp = CastField<FStructProperty>(ConnProp->Inner))
					{
						UScriptStruct* ConnStruct = ElemProp->Struct;
						FStructProperty* SrcIdProp = FindFProperty<FStructProperty>(ConnStruct, TEXT("SourcePinId"));
						FArrayProperty* SrcPathProp = FindFProperty<FArrayProperty>(ConnStruct, TEXT("SourcePath"));
						FStructProperty* DstIdProp = FindFProperty<FStructProperty>(ConnStruct, TEXT("DestinationPinId"));
						FArrayProperty* DstPathProp = FindFProperty<FArrayProperty>(ConnStruct, TEXT("DestinationPath"));

						if (SrcIdProp && SrcPathProp && DstIdProp && DstPathProp)
						{
							FScriptArrayHelper_InContainer ArrHelper(ConnProp, ConvNode);
							ArrHelper.EmptyValues();
							for (int32 i = 0; i < PendingConns.Num(); ++i)
							{
								UEdGraphPin* SrcPin = nullptr;
								UEdGraphPin* DstPin = nullptr;
								TArray<FName> SrcPath, DstPath;
								if (!ParseConvertEndpoint(PendingConns[i].Key, InPinsByName, SrcPin, SrcPath))
								{
									OutError = FGraphDslError::Make(ErrorCodes::UnknownInput, EGraphDslErrorKind::BadArgs,
										FString::Printf(TEXT("Unknown Convert source endpoint '%s'."), *PendingConns[i].Key), FString(), PendingConnLines[i]);
									return false;
								}
								if (!ParseConvertEndpoint(PendingConns[i].Value, OutPinsByName, DstPin, DstPath))
								{
									OutError = FGraphDslError::Make(ErrorCodes::UnknownInput, EGraphDslErrorKind::BadArgs,
										FString::Printf(TEXT("Unknown Convert destination endpoint '%s'."), *PendingConns[i].Value), FString(), PendingConnLines[i]);
									return false;
								}
								const int32 NewIdx = ArrHelper.AddValue();
								void* ElemPtr = ArrHelper.GetRawPtr(NewIdx);
								*SrcIdProp->ContainerPtrToValuePtr<FGuid>(ElemPtr) = SrcPin->PinId;
								*SrcPathProp->ContainerPtrToValuePtr<TArray<FName>>(ElemPtr) = MoveTemp(SrcPath);
								*DstIdProp->ContainerPtrToValuePtr<FGuid>(ElemPtr) = DstPin->PinId;
								*DstPathProp->ContainerPtrToValuePtr<TArray<FName>>(ElemPtr) = MoveTemp(DstPath);
							}
						}
					}
				}

				NodesById.Add(NodeId, ConvNode);
			}
			else if (NodeKind.Equals(TEXT("OutputTag"), ESearchCase::CaseSensitive))
			{
				UClass* TagClass = FindNiagaraEditorNodeClass(TEXT("NiagaraNodeOutputTag"));
				if (!TagClass)
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal, TEXT("Could not find UNiagaraNodeOutputTag class."));
					return false;
				}
				UNiagaraNode* TagNode = NewObject<UNiagaraNode>(Graph, TagClass, NAME_None, RF_Transactional);
				Graph->AddNode(TagNode, false, false);
				TagNode->CreateNewGuid();
				TagNode->PostPlacedNewNode();

				const FDslForm* InMapRef = nullptr;
				int32 ItemIdx = 1;
				while (ItemIdx < Spec.Items.Num() && Spec.Items[ItemIdx].IsKeyword())
				{
					if (ItemIdx + 1 >= Spec.Items.Num()) break;
					const FString Key = Spec.Items[ItemIdx].KeywordBody();
					const FDslForm& Val = Spec.Items[ItemIdx + 1];
					ItemIdx += 2;

					if (Key == TEXT("in")) { InMapRef = &Val; }
					else if (Key == TEXT("editor-only") && Val.Kind == EDslFormKind::Bool)
					{
						if (FBoolProperty* P = FindFProperty<FBoolProperty>(TagClass, TEXT("bEditorOnly")))
						{
							P->SetPropertyValue_InContainer(TagNode, Val.bBoolValue);
						}
					}
					else if (Key == TEXT("emit-message") && Val.Kind == EDslFormKind::Bool)
					{
						if (FBoolProperty* P = FindFProperty<FBoolProperty>(TagClass, TEXT("bEmitMessageOnFailure")))
						{
							P->SetPropertyValue_InContainer(TagNode, Val.bBoolValue);
						}
					}
					else if (Key == TEXT("severity"))
					{
						uint8 SevVal = 1;
						if (!ParseCompileSeverity(Val.StringValue, SevVal))
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Invalid OutputTag :severity '%s' (expected Log|Display|Warning|Error)."), *Val.StringValue), FString(), Val.Line);
							return false;
						}
						if (FProperty* SevProp = FindFProperty<FProperty>(TagClass, TEXT("FailureSeverity")))
						{
							if (FEnumProperty* EP = CastField<FEnumProperty>(SevProp))
							{
								EP->GetUnderlyingProperty()->SetIntPropertyValue(EP->ContainerPtrToValuePtr<void>(TagNode), static_cast<int64>(SevVal));
							}
							else if (FByteProperty* BP = CastField<FByteProperty>(SevProp))
							{
								BP->SetPropertyValue_InContainer(TagNode, SevVal);
							}
						}
					}
				}

				TagNode->AllocateDefaultPins();
				if (InMapRef)
				{
					for (UEdGraphPin* Pin : TagNode->Pins)
					{
						if (Pin && Pin->Direction == EGPD_Input && TagNode->IsParameterMapPin(Pin))
						{
							PendingWires.Add({ Pin, InMapRef, InMapRef->Line });
							break;
						}
					}
				}
				for (; ItemIdx < Spec.Items.Num(); ++ItemIdx)
				{
					const FDslForm& PinForm = Spec.Items[ItemIdx];
					if (!IsListForm(PinForm) || !PinForm.Head().Equals(TEXT("pin"), ESearchCase::CaseSensitive) || PinForm.Items.Num() < 2 || !IsSymbolForm(PinForm.Items[1])) continue;
					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(PinForm, 2, Pairs)) continue;
					FString TypeStr = TEXT("Float");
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
					UEdGraphPin* NewPin = CreateDynamicPinBeforeAddPin(TagNode, EGPD_Input, PinType, FName(*PinForm.Items[1].StringValue));
					if (NewPin && ValForm)
					{
						PendingWires.Add({ NewPin, ValForm, ValForm->Line });
					}
				}
				NodesById.Add(NodeId, TagNode);
			}
			else if (NodeKind.Equals(TEXT("MapFor"), ESearchCase::CaseSensitive)
				|| NodeKind.Equals(TEXT("MapForContinue"), ESearchCase::CaseSensitive))
			{
				const bool bHasContinue = NodeKind.Equals(TEXT("MapForContinue"), ESearchCase::CaseSensitive);
				const TCHAR* ClassShortName = bHasContinue ? TEXT("NiagaraNodeParameterMapForWithContinue") : TEXT("NiagaraNodeParameterMapFor");
				UClass* ForClass = FindNiagaraEditorNodeClass(ClassShortName);
				if (!ForClass)
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal,
						FString::Printf(TEXT("Could not find U%s class."), ClassShortName));
					return false;
				}
				UNiagaraNode* ForNode = NewObject<UNiagaraNode>(Graph, ForClass, NAME_None, RF_Transactional);
				Graph->AddNode(ForNode, false, false);
				ForNode->CreateNewGuid();
				ForNode->PostPlacedNewNode();
				ForNode->AllocateDefaultPins();

				const FDslForm* InMapRef = nullptr;
				const FDslForm* IterForm = nullptr;
				const FDslForm* ContForm = nullptr;
				int32 ItemIdx = 1;
				while (ItemIdx < Spec.Items.Num() && Spec.Items[ItemIdx].IsKeyword())
				{
					if (ItemIdx + 1 >= Spec.Items.Num()) break;
					const FString Key = Spec.Items[ItemIdx].KeywordBody();
					const FDslForm& Val = Spec.Items[ItemIdx + 1];
					ItemIdx += 2;
					if (Key == TEXT("in")) InMapRef = &Val;
					else if (Key == TEXT("iterations")) IterForm = &Val;
					else if (bHasContinue && Key == TEXT("continue")) ContForm = &Val;
				}

				if (InMapRef)
				{
					for (UEdGraphPin* Pin : ForNode->Pins)
					{
						if (Pin && Pin->Direction == EGPD_Input && ForNode->IsParameterMapPin(Pin))
						{
							PendingWires.Add({ Pin, InMapRef, InMapRef->Line });
							break;
						}
					}
				}
				if (IterForm)
				{
					if (UEdGraphPin* IterPin = ForNode->FindPin(TEXT("Iteration Count"), EGPD_Input))
					{
						PendingWires.Add({ IterPin, IterForm, IterForm->Line });
					}
				}
				if (bHasContinue && ContForm)
				{
					if (UEdGraphPin* ContPin = ForNode->FindPin(TEXT("Iteration Enabled"), EGPD_Input))
					{
						PendingWires.Add({ ContPin, ContForm, ContForm->Line });
					}
				}

				for (; ItemIdx < Spec.Items.Num(); ++ItemIdx)
				{
					const FDslForm& PinForm = Spec.Items[ItemIdx];
					if (!IsListForm(PinForm) || !PinForm.Head().Equals(TEXT("pin"), ESearchCase::CaseSensitive) || PinForm.Items.Num() < 2 || !IsSymbolForm(PinForm.Items[1])) continue;
					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(PinForm, 2, Pairs)) continue;
					FString TypeStr = TEXT("Float");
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
					AddVariableToParameterMapNodeCompat(ForNode, /*bCreateInputPin=*/true, FNiagaraVariable(PinType, VarName));
					if (ValForm)
					{
						if (UEdGraphPin* AddedPin = ForNode->FindPin(VarName, EGPD_Input))
						{
							PendingWires.Add({ AddedPin, ValForm, ValForm->Line });
						}
					}
				}
				NodesById.Add(NodeId, ForNode);
			}
			else if (NodeKind.Equals(TEXT("MapForIndex"), ESearchCase::CaseSensitive))
			{
				UClass* IdxClass = FindNiagaraEditorNodeClass(TEXT("NiagaraNodeParameterMapForIndex"));
				if (!IdxClass)
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal, TEXT("Could not find UNiagaraNodeParameterMapForIndex class."));
					return false;
				}
				UNiagaraNode* IdxNode = NewObject<UNiagaraNode>(Graph, IdxClass, NAME_None, RF_Transactional);
				Graph->AddNode(IdxNode, false, false);
				IdxNode->CreateNewGuid();
				IdxNode->PostPlacedNewNode();
				IdxNode->AllocateDefaultPins();
				NodesById.Add(NodeId, IdxNode);
			}
			else if (NodeKind.Equals(TEXT("ReadDataSet"), ESearchCase::CaseSensitive)
				|| NodeKind.Equals(TEXT("WriteDataSet"), ESearchCase::CaseSensitive))
			{
				const bool bIsWrite = NodeKind.Equals(TEXT("WriteDataSet"), ESearchCase::CaseSensitive);
				const TCHAR* ClassShortName = bIsWrite ? TEXT("NiagaraNodeWriteDataSet") : TEXT("NiagaraNodeReadDataSet");
				UClass* DSClass = FindNiagaraEditorNodeClass(ClassShortName);
				if (!DSClass)
				{
					OutError = FGraphDslError::Make(ErrorCodes::InvalidAsset, EGraphDslErrorKind::Internal,
						FString::Printf(TEXT("Could not find U%s class."), ClassShortName));
					return false;
				}
				UNiagaraNode* DSNode = NewObject<UNiagaraNode>(Graph, DSClass, NAME_None, RF_Transactional);
				Graph->AddNode(DSNode, false, false);
				DSNode->CreateNewGuid();
				DSNode->PostPlacedNewNode();

				FNiagaraDataSetID DSId;
				DSId.Type = ENiagaraDataSetType::Event;
				FName EventName = NAME_None;
				const UStruct* StructAsset = nullptr;
				const FDslForm* InMapRef = nullptr;
				const FDslForm* CondForm = nullptr;

				int32 ItemIdx = 1;
				while (ItemIdx < Spec.Items.Num() && Spec.Items[ItemIdx].IsKeyword())
				{
					if (ItemIdx + 1 >= Spec.Items.Num()) break;
					const FString Key = Spec.Items[ItemIdx].KeywordBody();
					const FDslForm& Val = Spec.Items[ItemIdx + 1];
					ItemIdx += 2;

					if (Key == TEXT("in")) { InMapRef = &Val; }
					else if (Key == TEXT("dataset")) { DSId.Name = FName(*Val.StringValue); }
					else if (Key == TEXT("dataset-type"))
					{
						if (!ParseDataSetType(Val.StringValue, DSId.Type))
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Invalid :dataset-type '%s' (expected Event|ParticleData|Shared)."), *Val.StringValue), FString(), Val.Line);
							return false;
						}
					}
					else if (bIsWrite && Key == TEXT("event")) { EventName = FName(*Val.StringValue); }
					else if (bIsWrite && Key == TEXT("condition")) { CondForm = &Val; }
					else if (Key == TEXT("struct"))
					{
						StructAsset = ResolveDataSetStruct(Val.StringValue);
						if (!StructAsset)
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidType, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Could not resolve payload :struct '%s'."), *Val.StringValue), FString(), Val.Line);
							return false;
						}
					}
				}

				TArray<FNiagaraVariable> Vars;
				TArray<FString> FriendlyNames;
				TArray<TPair<FName, const FDslForm*>> WritePinValues;
				for (; ItemIdx < Spec.Items.Num(); ++ItemIdx)
				{
					const FDslForm& PinForm = Spec.Items[ItemIdx];
					if (!IsListForm(PinForm) || !PinForm.Head().Equals(TEXT("pin"), ESearchCase::CaseSensitive) || PinForm.Items.Num() < 2 || !IsSymbolForm(PinForm.Items[1])) continue;
					TArray<TPair<FString, const FDslForm*>> Pairs;
					if (!Values::ParseKeywordPairs(PinForm, 2, Pairs)) continue;
					FString TypeStr = TEXT("Float");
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
					Vars.Add(FNiagaraVariable(PinType, VarName));
					FriendlyNames.Add(VarName.ToString());
					if (bIsWrite && ValForm)
					{
						WritePinValues.Add(TPair<FName, const FDslForm*>(VarName, ValForm));
					}
				}

				// Auto-extract fields from :struct if caller omitted explicit (pin ...) entries.
				if (Vars.IsEmpty() && StructAsset)
				{
					for (TFieldIterator<FProperty> PropIt(StructAsset, EFieldIteratorFlags::IncludeSuper); PropIt; ++PropIt)
					{
						const FProperty* Prop = *PropIt;
						if (!Prop || Prop->GetFName() == FName(TEXT("__Condition"))) continue;
						FNiagaraTypeDefinition PropType;
						if (PropertyToNiagaraTypeDef(Prop, PropType))
						{
							Vars.Add(FNiagaraVariable(PropType, Prop->GetFName()));
							FriendlyNames.Add(Prop->GetDisplayNameText().ToString());
						}
					}
				}
				if (DSId.Name.IsNone() && StructAsset)
				{
					DSId.Name = StructAsset->GetFName();
				}
				if (bIsWrite && EventName.IsNone())
				{
					EventName = DSId.Name;
				}

				if (FStructProperty* DSProp = FindFProperty<FStructProperty>(DSClass, TEXT("DataSet")))
				{
					*DSProp->ContainerPtrToValuePtr<FNiagaraDataSetID>(DSNode) = DSId;
				}
				if (FArrayProperty* VarsProp = FindFProperty<FArrayProperty>(DSClass, TEXT("Variables")))
				{
					*VarsProp->ContainerPtrToValuePtr<TArray<FNiagaraVariable>>(DSNode) = Vars;
				}
				if (FArrayProperty* NamesProp = FindFProperty<FArrayProperty>(DSClass, TEXT("VariableFriendlyNames")))
				{
					*NamesProp->ContainerPtrToValuePtr<TArray<FString>>(DSNode) = FriendlyNames;
				}
				if (StructAsset)
				{
					if (FObjectPropertyBase* ExtProp = FindFProperty<FObjectPropertyBase>(DSClass, TEXT("ExternalStructAsset")))
					{
						ExtProp->SetObjectPropertyValue_InContainer(DSNode, const_cast<UStruct*>(StructAsset));
					}
				}
				if (bIsWrite)
				{
					if (FNameProperty* EvProp = FindFProperty<FNameProperty>(DSClass, TEXT("EventName")))
					{
						EvProp->SetPropertyValue_InContainer(DSNode, EventName);
					}
				}

				DSNode->AllocateDefaultPins();

				if (InMapRef)
				{
					if (UEdGraphPin* InMapPin = DSNode->FindPin(TEXT("__ParamMapIn"), EGPD_Input))
					{
						PendingWires.Add({ InMapPin, InMapRef, InMapRef->Line });
					}
				}
				if (bIsWrite && CondForm)
				{
					if (UEdGraphPin* CondPin = DSNode->FindPin(TEXT("__Condition"), EGPD_Input))
					{
						PendingWires.Add({ CondPin, CondForm, CondForm->Line });
					}
				}
				for (const auto& KV : WritePinValues)
				{
					if (UEdGraphPin* InPin = DSNode->FindPin(KV.Key, EGPD_Input))
					{
						PendingWires.Add({ InPin, KV.Value, KV.Value->Line });
					}
				}
				NodesById.Add(NodeId, DSNode);
			}
			else
			{
				OutError = FGraphDslError::Make(ErrorCodes::InvalidForm, EGraphDslErrorKind::BadArgs,
					FString::Printf(TEXT("Unsupported script node kind '%s'. Supported: Input, MapGet, MapSet, MapFor, MapForContinue, MapForIndex, CustomHlsl, Op, FunctionCall, If, StaticSwitch, Select, UsageSelector, SimTargetSelector, Convert, OutputTag, ReadDataSet, WriteDataSet, Output."), *NodeKind),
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
					if (RightPin.Equals(TEXT("ParameterMap"), ESearchCase::IgnoreCase)
						|| RightPin.Equals(TEXT("None"), ESearchCase::IgnoreCase))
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
				bool bEncoded = false;
				if (TargetType.IsEnum() && TargetType.GetEnum())
				{
					UEnum* E = TargetType.GetEnum();
					int32 EnumIdx = INDEX_NONE;
					if (ParseEnumEntryIndex(E, *Wire.ValueForm, EnumIdx) && EnumIdx != INDEX_NONE)
					{
						DefaultStr = E->GetNameStringByIndex(EnumIdx);
						bEncoded = true;
					}
					else
					{
						OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
							FString::Printf(TEXT("Invalid enum literal %s for '%s'."),
								*DescribeForm(*Wire.ValueForm), *Wire.TargetPin->PinName.ToString()),
							FString(), Wire.Line);
						return false;
					}
				}
				else
				{
					TArray<uint8> Bytes;
					if (Codec::LowerBytesValue(TargetType, *Wire.ValueForm, Bytes, DefErr) && Bytes.Num() > 0)
					{
						FNiagaraVariable Var(TargetType, Wire.TargetPin->PinName);
						Var.AllocateData();
						if (Var.GetSizeInBytes() == Bytes.Num())
						{
							Var.SetData(Bytes.GetData());
							bEncoded = Schema->TryGetPinDefaultValueFromNiagaraVariable(Var, DefaultStr);
						}
					}
					if (!bEncoded)
					{
						if (!Codec::LowerDefaultValueString(TargetType, *Wire.ValueForm, DefaultStr, DefErr))
						{
							OutError = FGraphDslError::Make(ErrorCodes::InvalidValue, EGraphDslErrorKind::BadArgs,
								FString::Printf(TEXT("Invalid pin value/reference %s for '%s': %s"),
									*DescribeForm(*Wire.ValueForm), *Wire.TargetPin->PinName.ToString(), *DefErr),
								FString(), Wire.Line);
							return false;
						}
					}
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
		FGraphDslError& OutError,
		const FString& OverrideName)
	{
		return RaiseScriptImpl(&ContextSystem, Script, /*bStandalone=*/false, OutForm, OutError, OverrideName);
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
		if (TargetScript)
		{
			// Skip mutating an existing (including inherited ParentScratchPads) script when the DSL form is already identical.
			FDslForm ExistingForm;
			FGraphDslError IgnoreErr;
			if (RaiseScratchPadScript(System, *TargetScript, ExistingForm, IgnoreErr, ScriptName)
				&& Comments::FormsEqualWithComments(ExistingForm, Form, /*bIgnoreMetaKeywords=*/false))
			{
				return true;
			}
		}
		else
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
