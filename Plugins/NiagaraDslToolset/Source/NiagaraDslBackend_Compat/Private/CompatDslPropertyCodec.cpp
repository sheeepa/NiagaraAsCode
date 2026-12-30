#include "GraphDsl/GraphDslPropertyCodec.h"
#include "GraphDsl/GraphDslSchemaForms.h"
#include "GraphDsl/DslForm.h"
#include "GraphDsl/DslFormatter.h"
#include "GraphDsl/DslValueForms.h"

#include "Runtime/Launch/Resources/Version.h"
#include "UObject/Class.h"
#include "UObject/EnumProperty.h"
#include "UObject/Field.h"
#include "UObject/Object.h"
#include "UObject/Package.h"
#include "UObject/SoftObjectPtr.h"
#include "UObject/TextProperty.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"

namespace UE::GraphDsl::Props
{
	namespace
	{
		inline int32 GetPropertyElementSizeCompat(const FProperty* Property)
		{
#if (ENGINE_MAJOR_VERSION > 5) || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 5)
			return Property->GetElementSize();
#else
			return Property->ElementSize;
#endif
		}

		bool IsVectorTupleStruct(const UScriptStruct* Struct, int32& OutArity, bool& bOutIsDouble)
		{
			if (!Struct)
			{
				return false;
			}
			if (Struct == TBaseStructure<FVector2D>::Get()) { OutArity = 2; bOutIsDouble = true; return true; }
			if (Struct == TBaseStructure<FVector>::Get())   { OutArity = 3; bOutIsDouble = true; return true; }
			if (Struct == TBaseStructure<FVector4>::Get())  { OutArity = 4; bOutIsDouble = true; return true; }
			if (Struct == TBaseStructure<FQuat>::Get())     { OutArity = 4; bOutIsDouble = true; return true; }
			if (Struct == TBaseStructure<FRotator>::Get())  { OutArity = 3; bOutIsDouble = true; return true; }
			if (Struct == TVariantStructure<FVector2f>::Get()) { OutArity = 2; bOutIsDouble = false; return true; }
			if (Struct == TVariantStructure<FVector3f>::Get()) { OutArity = 3; bOutIsDouble = false; return true; }
			if (Struct == TVariantStructure<FVector4f>::Get()) { OutArity = 4; bOutIsDouble = false; return true; }
			if (Struct == TVariantStructure<FQuat4f>::Get())   { OutArity = 4; bOutIsDouble = false; return true; }
			if (Struct == TBaseStructure<FLinearColor>::Get()) { OutArity = 4; bOutIsDouble = false; return true; }
			return false;
		}

		bool ReadTupleStruct(const UScriptStruct* Struct, const void* StructPtr, FDslForm& OutForm)
		{
			int32 Arity = 0;
			bool bIsDouble = false;
			if (!IsVectorTupleStruct(Struct, Arity, bIsDouble))
			{
				return false;
			}

			TArray<FDslForm> Items;
			Items.Reserve(Arity);
			if (Struct == TBaseStructure<FVector2D>::Get())
			{
				const FVector2D& V = *static_cast<const FVector2D*>(StructPtr);
				Items = { FDslForm::MakeFloat(V.X), FDslForm::MakeFloat(V.Y) };
			}
			else if (Struct == TBaseStructure<FVector>::Get())
			{
				const FVector& V = *static_cast<const FVector*>(StructPtr);
				Items = { FDslForm::MakeFloat(V.X), FDslForm::MakeFloat(V.Y), FDslForm::MakeFloat(V.Z) };
			}
			else if (Struct == TBaseStructure<FVector4>::Get())
			{
				const FVector4& V = *static_cast<const FVector4*>(StructPtr);
				Items = { FDslForm::MakeFloat(V.X), FDslForm::MakeFloat(V.Y), FDslForm::MakeFloat(V.Z), FDslForm::MakeFloat(V.W) };
			}
			else if (Struct == TBaseStructure<FQuat>::Get())
			{
				const FQuat& Q = *static_cast<const FQuat*>(StructPtr);
				Items = { FDslForm::MakeFloat(Q.X), FDslForm::MakeFloat(Q.Y), FDslForm::MakeFloat(Q.Z), FDslForm::MakeFloat(Q.W) };
			}
			else if (Struct == TBaseStructure<FRotator>::Get())
			{
				const FRotator& R = *static_cast<const FRotator*>(StructPtr);
				Items = { FDslForm::MakeFloat(R.Pitch), FDslForm::MakeFloat(R.Yaw), FDslForm::MakeFloat(R.Roll) };
			}
			else if (Struct == TVariantStructure<FVector2f>::Get())
			{
				const FVector2f& V = *static_cast<const FVector2f*>(StructPtr);
				Items = { FDslForm::MakeFloat(V.X), FDslForm::MakeFloat(V.Y) };
			}
			else if (Struct == TVariantStructure<FVector3f>::Get())
			{
				const FVector3f& V = *static_cast<const FVector3f*>(StructPtr);
				Items = { FDslForm::MakeFloat(V.X), FDslForm::MakeFloat(V.Y), FDslForm::MakeFloat(V.Z) };
			}
			else if (Struct == TVariantStructure<FVector4f>::Get())
			{
				const FVector4f& V = *static_cast<const FVector4f*>(StructPtr);
				Items = { FDslForm::MakeFloat(V.X), FDslForm::MakeFloat(V.Y), FDslForm::MakeFloat(V.Z), FDslForm::MakeFloat(V.W) };
			}
			else if (Struct == TVariantStructure<FQuat4f>::Get())
			{
				const FQuat4f& Q = *static_cast<const FQuat4f*>(StructPtr);
				Items = { FDslForm::MakeFloat(Q.X), FDslForm::MakeFloat(Q.Y), FDslForm::MakeFloat(Q.Z), FDslForm::MakeFloat(Q.W) };
			}
			else if (Struct == TBaseStructure<FLinearColor>::Get())
			{
				const FLinearColor& C = *static_cast<const FLinearColor*>(StructPtr);
				Items = { FDslForm::MakeFloat(C.R), FDslForm::MakeFloat(C.G), FDslForm::MakeFloat(C.B), FDslForm::MakeFloat(C.A) };
			}
			OutForm = FDslForm::MakeArray(MoveTemp(Items));
			return true;
		}

		bool WriteTupleStruct(const UScriptStruct* Struct, void* StructPtr, const FDslForm& Value, FString& OutError)
		{
			int32 Arity = 0;
			bool bIsDouble = false;
			if (!IsVectorTupleStruct(Struct, Arity, bIsDouble))
			{
				return false;
			}
			if (!IsListLike(Value) || Value.Items.Num() != Arity)
			{
				return false;
			}
			double Comps[4] = { 0, 0, 0, 0 };
			for (int32 i = 0; i < Arity; ++i)
			{
				if (!IsNumberForm(Value.Items[i]))
				{
					OutError = FString::Printf(TEXT("Expected numeric component %d for %s."), i, *Struct->GetName());
					return false;
				}
				Comps[i] = NumberValue(Value.Items[i]);
			}

			if (Struct == TBaseStructure<FVector2D>::Get())
			{
				*static_cast<FVector2D*>(StructPtr) = FVector2D(Comps[0], Comps[1]);
			}
			else if (Struct == TBaseStructure<FVector>::Get())
			{
				*static_cast<FVector*>(StructPtr) = FVector(Comps[0], Comps[1], Comps[2]);
			}
			else if (Struct == TBaseStructure<FVector4>::Get())
			{
				*static_cast<FVector4*>(StructPtr) = FVector4(Comps[0], Comps[1], Comps[2], Comps[3]);
			}
			else if (Struct == TBaseStructure<FQuat>::Get())
			{
				*static_cast<FQuat*>(StructPtr) = FQuat(Comps[0], Comps[1], Comps[2], Comps[3]);
			}
			else if (Struct == TBaseStructure<FRotator>::Get())
			{
				*static_cast<FRotator*>(StructPtr) = FRotator(Comps[0], Comps[1], Comps[2]);
			}
			else if (Struct == TVariantStructure<FVector2f>::Get())
			{
				*static_cast<FVector2f*>(StructPtr) = FVector2f(static_cast<float>(Comps[0]), static_cast<float>(Comps[1]));
			}
			else if (Struct == TVariantStructure<FVector3f>::Get())
			{
				*static_cast<FVector3f*>(StructPtr) = FVector3f(static_cast<float>(Comps[0]), static_cast<float>(Comps[1]), static_cast<float>(Comps[2]));
			}
			else if (Struct == TVariantStructure<FVector4f>::Get())
			{
				*static_cast<FVector4f*>(StructPtr) = FVector4f(static_cast<float>(Comps[0]), static_cast<float>(Comps[1]), static_cast<float>(Comps[2]), static_cast<float>(Comps[3]));
			}
			else if (Struct == TVariantStructure<FQuat4f>::Get())
			{
				*static_cast<FQuat4f*>(StructPtr) = FQuat4f(static_cast<float>(Comps[0]), static_cast<float>(Comps[1]), static_cast<float>(Comps[2]), static_cast<float>(Comps[3]));
			}
			else if (Struct == TBaseStructure<FLinearColor>::Get())
			{
				*static_cast<FLinearColor*>(StructPtr) = FLinearColor(static_cast<float>(Comps[0]), static_cast<float>(Comps[1]), static_cast<float>(Comps[2]), static_cast<float>(Comps[3]));
			}
			return true;
		}

		FString EnumEntryShortName(const UEnum* Enum, int32 Index)
		{
			FString Name = Enum->GetNameStringByIndex(Index);
			int32 ColonIdx = INDEX_NONE;
			if (Name.FindLastChar(TEXT(':'), ColonIdx))
			{
				Name = Name.Mid(ColonIdx + 1);
			}
			return Name;
		}

		bool ResolveEnumValue(const UEnum* Enum, const FDslForm& Value, int64& OutValue, FString& OutError)
		{
			if (!Enum)
			{
				OutError = TEXT("Null UEnum.");
				return false;
			}
			if (Value.Kind == EDslFormKind::Int)
			{
				if (Enum->IsValidEnumValue(Value.IntValue))
				{
					OutValue = Value.IntValue;
					return true;
				}
				OutError = FString::Printf(TEXT("Invalid integer value %lld for enum '%s'."), static_cast<long long>(Value.IntValue), *Enum->GetName());
				return false;
			}
			if (Value.Kind != EDslFormKind::Symbol && Value.Kind != EDslFormKind::String)
			{
				OutError = FString::Printf(TEXT("Expected enum name or integer for '%s', got %s."), *Enum->GetName(), *DescribeForm(Value));
				return false;
			}
			const FString& Query = Value.StringValue;
			const int32 NumEnums = Enum->NumEnums();
			for (int32 i = 0; i < NumEnums; ++i)
			{
				const FString FullName = Enum->GetNameStringByIndex(i);
				const FString ShortName = EnumEntryShortName(Enum, i);
				const FString DisplayName = Enum->GetDisplayNameTextByIndex(i).ToString();
				if (Query.Equals(ShortName, ESearchCase::IgnoreCase)
					|| Query.Equals(FullName, ESearchCase::IgnoreCase)
					|| (!DisplayName.IsEmpty() && Query.Equals(DisplayName, ESearchCase::IgnoreCase)))
				{
					OutValue = Enum->GetValueByIndex(i);
					return true;
				}
			}
			OutError = FString::Printf(TEXT("Unknown enumerator '%s' for enum '%s'."), *Query, *Enum->GetName());
			return false;
		}

		bool ShouldSkipStructField(const FProperty* Prop)
		{
			return !Prop || Prop->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated);
		}

		bool IsStructAtDefaultInternal(const UScriptStruct* Struct, const void* ValuePtr, const void* DefaultPtr, const FDslPropertyCodecHooks* Hooks)
		{
			if (!Struct || !ValuePtr || !DefaultPtr)
			{
				return false;
			}
			if (Hooks && Hooks->IsCustomStructAtDefault)
			{
				if (TOptional<bool> Override = Hooks->IsCustomStructAtDefault(Struct, ValuePtr, DefaultPtr); Override.IsSet())
				{
					return Override.GetValue();
				}
			}
			if (Struct->StructFlags & STRUCT_IdenticalNative)
			{
				uint32 PortFlags = 0;
				bool bResult = false;
				if (Struct->GetCppStructOps() && Struct->GetCppStructOps()->Identical(ValuePtr, DefaultPtr, PortFlags, bResult))
				{
					return bResult;
				}
			}
			for (TFieldIterator<FProperty> It(Struct); It; ++It)
			{
				const FProperty* Field = *It;
				if (ShouldSkipStructField(Field))
				{
					continue;
				}
				const void* FieldVal = Field->ContainerPtrToValuePtr<void>(ValuePtr);
				const void* FieldDef = Field->ContainerPtrToValuePtr<void>(DefaultPtr);
				if (!IsPropertyAtDefault(Field, FieldVal, FieldDef, Hooks))
				{
					return false;
				}
			}
			return true;
		}

		EReadResult ReadSingleElement(
			const FProperty* Property,
			const void* ValuePtr,
			const void* DefaultValuePtr,
			FDslForm& OutForm,
			FString& OutError,
			const FDslPropertyCodecHooks* Hooks);

		bool WriteSingleElement(
			FProperty* Property,
			void* ValuePtr,
			const FDslForm& Value,
			FString& OutError,
			const FDslPropertyCodecHooks* Hooks,
			UObject* Owner);

		EReadResult ReadStructInternal(
			const UScriptStruct* Struct,
			const void* StructPtr,
			const void* DefaultPtr,
			FDslForm& OutForm,
			FString& OutError,
			const FDslPropertyCodecHooks* Hooks)
		{
			if (!Struct || !StructPtr)
			{
				return EReadResult::Unsupported;
			}
			if (DefaultPtr && IsStructAtDefaultInternal(Struct, StructPtr, DefaultPtr, Hooks))
			{
				return EReadResult::AtDefault;
			}
			if (Hooks && Hooks->IsCustomStruct && Hooks->IsCustomStruct(Struct))
			{
				if (Hooks->ReadCustomStruct)
				{
					return Hooks->ReadCustomStruct(Struct, StructPtr, OutForm);
				}
				return EReadResult::Unsupported;
			}
			if (ReadTupleStruct(Struct, StructPtr, OutForm))
			{
				return EReadResult::Value;
			}

			FStructScratch DefaultScratch(*Struct);
			const void* Baseline = DefaultPtr ? DefaultPtr : DefaultScratch.Get();

			TArray<FDslForm> Items;
			Items.Add(FDslForm::MakeSymbol(TEXT("struct")));
			for (TFieldIterator<FProperty> It(Struct); It; ++It)
			{
				const FProperty* Field = *It;
				if (ShouldSkipStructField(Field) || !Field->HasAnyPropertyFlags(CPF_Edit | CPF_BlueprintVisible))
				{
					continue;
				}
				const void* FieldVal = Field->ContainerPtrToValuePtr<void>(StructPtr);
				const void* FieldDef = Field->ContainerPtrToValuePtr<void>(Baseline);
				FDslForm FieldForm;
				FString FieldErr;
				const EReadResult FieldRes = ReadPropertyValue(Field, FieldVal, FieldDef, FieldForm, FieldErr, Hooks);
				if (FieldRes == EReadResult::Value)
				{
					Items.Add(Values::KeywordName(Field->GetName()));
					Items.Add(MoveTemp(FieldForm));
				}
			}
			OutForm = FDslForm::MakeList(MoveTemp(Items));
			return EReadResult::Value;
		}

		bool WriteStructInternal(
			const UScriptStruct* Struct,
			void* StructPtr,
			const FDslForm& Value,
			FString& OutError,
			const FDslPropertyCodecHooks* Hooks,
			UObject* Owner)
		{
			if (!Struct || !StructPtr)
			{
				OutError = TEXT("Null struct or memory.");
				return false;
			}
			if (Hooks && Hooks->IsCustomStruct && Hooks->IsCustomStruct(Struct))
			{
				if (!Hooks->WriteCustomStruct)
				{
					OutError = FString::Printf(TEXT("No write hook registered for struct '%s'."), *Struct->GetName());
					return false;
				}
				return Hooks->WriteCustomStruct(Struct, StructPtr, Value, OutError);
			}
			if (IsListLike(Value) && !Values::IsStructForm(Value))
			{
				FString TupleErr;
				if (WriteTupleStruct(Struct, StructPtr, Value, TupleErr))
				{
					return true;
				}
				if (!TupleErr.IsEmpty())
				{
					OutError = MoveTemp(TupleErr);
					return false;
				}
			}
			if (!Values::IsStructForm(Value))
			{
				OutError = FString::Printf(TEXT("Expected (struct ...) for '%s', got %s."), *Struct->GetName(), *DescribeForm(Value));
				return false;
			}

			TArray<TPair<FString, const FDslForm*>> Pairs;
			if (!Values::ParseStructPairs(Value, Pairs))
			{
				OutError = FString::Printf(TEXT("Malformed struct literal for '%s'."), *Struct->GetName());
				return false;
			}

			FStructScratch Scratch(*Struct);
			Struct->CopyScriptStruct(Scratch.Get(), StructPtr);

			for (const TPair<FString, const FDslForm*>& Pair : Pairs)
			{
				FProperty* Field = nullptr;
				for (TFieldIterator<FProperty> It(Struct); It; ++It)
				{
					if ((*It)->GetName().Equals(Pair.Key, ESearchCase::IgnoreCase))
					{
						Field = *It;
						break;
					}
				}
				if (!Field)
				{
					OutError = FString::Printf(TEXT("Unknown field '%s' on struct '%s'."), *Pair.Key, *Struct->GetName());
					return false;
				}
				void* FieldPtr = Field->ContainerPtrToValuePtr<void>(Scratch.Get());
				if (!WritePropertyValue(Field, FieldPtr, *Pair.Value, OutError, Hooks, Owner))
				{
					return false;
				}
			}

			Struct->CopyScriptStruct(StructPtr, Scratch.Get());
			return true;
		}

		bool ExtractAssetPathFromForm(const FDslForm& Value, FString& OutPath, bool& bOutNull)
		{
			bOutNull = false;
			if (IsSymbolNamed(Value, TEXT("null")) || IsSymbolNamed(Value, TEXT("None")))
			{
				bOutNull = true;
				return true;
			}
			if (Value.Kind != EDslFormKind::Symbol && Value.Kind != EDslFormKind::String)
			{
				return false;
			}
			if (Value.StringValue.IsEmpty() || Value.StringValue.Equals(TEXT("None"), ESearchCase::IgnoreCase))
			{
				bOutNull = true;
				return true;
			}
			FString Stripped;
			if (Values::StripRefPrefix(Value.StringValue, Stripped))
			{
				OutPath = MoveTemp(Stripped);
			}
			else
			{
				OutPath = Value.StringValue;
			}
			return true;
		}

		EReadResult ReadSingleElement(
			const FProperty* Property,
			const void* ValuePtr,
			const void* DefaultValuePtr,
			FDslForm& OutForm,
			FString& OutError,
			const FDslPropertyCodecHooks* Hooks)
		{
			if (const FBoolProperty* BoolProp = CastField<FBoolProperty>(Property))
			{
				OutForm = FDslForm::MakeBool(BoolProp->GetPropertyValue(ValuePtr));
				return EReadResult::Value;
			}
			if (const FEnumProperty* EnumProp = CastField<FEnumProperty>(Property))
			{
				const UEnum* Enum = EnumProp->GetEnum();
				const int64 RawVal = EnumProp->GetUnderlyingProperty()->GetSignedIntPropertyValue(ValuePtr);
				if (Enum)
				{
					const int32 Idx = Enum->GetIndexByValue(RawVal);
					if (Idx != INDEX_NONE)
					{
						OutForm = Values::BareOrString(EnumEntryShortName(Enum, Idx));
						return EReadResult::Value;
					}
				}
				OutForm = FDslForm::MakeInt(RawVal);
				return EReadResult::Value;
			}
			if (const FByteProperty* ByteProp = CastField<FByteProperty>(Property))
			{
				const uint8 RawVal = ByteProp->GetPropertyValue(ValuePtr);
				if (const UEnum* Enum = ByteProp->Enum)
				{
					const int32 Idx = Enum->GetIndexByValue(RawVal);
					if (Idx != INDEX_NONE)
					{
						OutForm = Values::BareOrString(EnumEntryShortName(Enum, Idx));
						return EReadResult::Value;
					}
				}
				OutForm = FDslForm::MakeInt(static_cast<int64>(RawVal));
				return EReadResult::Value;
			}
			if (const FNumericProperty* NumProp = CastField<FNumericProperty>(Property))
			{
				if (NumProp->IsFloatingPoint())
				{
					if (const FFloatProperty* FloatProp = CastField<FFloatProperty>(Property))
					{
						OutForm = FDslForm::MakeFloat(static_cast<double>(FloatProp->GetPropertyValue(ValuePtr)));
					}
					else
					{
						OutForm = FDslForm::MakeFloat(NumProp->GetFloatingPointPropertyValue(ValuePtr));
					}
					return EReadResult::Value;
				}
				if (NumProp->IsInteger())
				{
					OutForm = FDslForm::MakeInt(NumProp->GetSignedIntPropertyValue(ValuePtr));
					return EReadResult::Value;
				}
			}
			if (const FStrProperty* StrProp = CastField<FStrProperty>(Property))
			{
				OutForm = FDslForm::MakeString(StrProp->GetPropertyValue(ValuePtr));
				return EReadResult::Value;
			}
			if (const FNameProperty* NameProp = CastField<FNameProperty>(Property))
			{
				OutForm = FDslForm::MakeString(NameProp->GetPropertyValue(ValuePtr).ToString());
				return EReadResult::Value;
			}
			if (const FTextProperty* TextProp = CastField<FTextProperty>(Property))
			{
				const FText& T = TextProp->GetPropertyValue(ValuePtr);
				const FString* Src = FTextInspector::GetSourceString(T);
				OutForm = FDslForm::MakeString(Src ? *Src : T.ToString());
				return EReadResult::Value;
			}
			if (const FClassProperty* ClassProp = CastField<FClassProperty>(Property))
			{
				UObject* Obj = ClassProp->GetObjectPropertyValue(ValuePtr);
				OutForm = Obj ? Values::BareOrString(Obj->GetPathName()) : FDslForm::MakeSymbol(TEXT("null"));
				return EReadResult::Value;
			}
			if (const FSoftClassProperty* SoftClassProp = CastField<FSoftClassProperty>(Property))
			{
				const FSoftObjectPtr& Soft = SoftClassProp->GetPropertyValue(ValuePtr);
				const FString Path = Soft.ToSoftObjectPath().ToString();
				OutForm = Path.IsEmpty() ? FDslForm::MakeSymbol(TEXT("null")) : Values::BareOrString(Path);
				return EReadResult::Value;
			}
			if (const FSoftObjectProperty* SoftObjProp = CastField<FSoftObjectProperty>(Property))
			{
				const FSoftObjectPtr& Soft = SoftObjProp->GetPropertyValue(ValuePtr);
				const FString Path = Soft.ToSoftObjectPath().ToString();
				OutForm = Path.IsEmpty() ? FDslForm::MakeSymbol(TEXT("null")) : Values::BareOrString(Path);
				return EReadResult::Value;
			}
			if (const FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Property))
			{
				UObject* Obj = ObjProp->GetObjectPropertyValue(ValuePtr);
				OutForm = Obj ? Values::BareOrString(Obj->GetPathName()) : FDslForm::MakeSymbol(TEXT("null"));
				return EReadResult::Value;
			}
			if (const FStructProperty* StructProp = CastField<FStructProperty>(Property))
			{
				return ReadStructInternal(StructProp->Struct, ValuePtr, DefaultValuePtr, OutForm, OutError, Hooks);
			}
			if (const FArrayProperty* ArrProp = CastField<FArrayProperty>(Property))
			{
				FScriptArrayHelper Helper(ArrProp, ValuePtr);
				TArray<FDslForm> Elements;
				Elements.Reserve(Helper.Num());
				for (int32 i = 0; i < Helper.Num(); ++i)
				{
					FDslForm ElemForm;
					const EReadResult ElemRes = ReadSingleElement(ArrProp->Inner, Helper.GetRawPtr(i), nullptr, ElemForm, OutError, Hooks);
					if (ElemRes == EReadResult::Unsupported)
					{
						return EReadResult::Unsupported;
					}
					Elements.Add(MoveTemp(ElemForm));
				}
				OutForm = FDslForm::MakeArray(MoveTemp(Elements));
				return EReadResult::Value;
			}
			if (const FSetProperty* SetProp = CastField<FSetProperty>(Property))
			{
				FScriptSetHelper Helper(SetProp, ValuePtr);
				TArray<FDslForm> Elements;
				for (int32 i = 0; i < Helper.GetMaxIndex(); ++i)
				{
					if (!Helper.IsValidIndex(i))
					{
						continue;
					}
					FDslForm ElemForm;
					const EReadResult ElemRes = ReadSingleElement(SetProp->ElementProp, Helper.GetElementPtr(i), nullptr, ElemForm, OutError, Hooks);
					if (ElemRes == EReadResult::Unsupported)
					{
						return EReadResult::Unsupported;
					}
					Elements.Add(MoveTemp(ElemForm));
				}
				OutForm = FDslForm::MakeArray(MoveTemp(Elements));
				return EReadResult::Value;
			}
			if (const FMapProperty* MapProp = CastField<FMapProperty>(Property))
			{
				FScriptMapHelper Helper(MapProp, ValuePtr);
				TArray<FDslForm> Entries;
				for (int32 i = 0; i < Helper.GetMaxIndex(); ++i)
				{
					if (!Helper.IsValidIndex(i))
					{
						continue;
					}
					FDslForm KeyForm, ValForm;
					if (ReadSingleElement(MapProp->KeyProp, Helper.GetKeyPtr(i), nullptr, KeyForm, OutError, Hooks) == EReadResult::Unsupported
						|| ReadSingleElement(MapProp->ValueProp, Helper.GetValuePtr(i), nullptr, ValForm, OutError, Hooks) == EReadResult::Unsupported)
					{
						return EReadResult::Unsupported;
					}
					Entries.Add(FDslForm::MakeList({ MoveTemp(KeyForm), MoveTemp(ValForm) }));
				}
				OutForm = FDslForm::MakeArray(MoveTemp(Entries));
				return EReadResult::Value;
			}

			OutError = FString::Printf(TEXT("Unsupported property type '%s' for '%s'."), *Property->GetCPPType(), *Property->GetName());
			return EReadResult::Unsupported;
		}

		bool WriteSingleElement(
			FProperty* Property,
			void* ValuePtr,
			const FDslForm& Value,
			FString& OutError,
			const FDslPropertyCodecHooks* Hooks,
			UObject* Owner)
		{
			if (FBoolProperty* BoolProp = CastField<FBoolProperty>(Property))
			{
				if (Value.Kind != EDslFormKind::Bool)
				{
					OutError = FString::Printf(TEXT("Expected bool for '%s', got %s."), *Property->GetName(), *DescribeForm(Value));
					return false;
				}
				BoolProp->SetPropertyValue(ValuePtr, Value.bBoolValue);
				return true;
			}
			if (FEnumProperty* EnumProp = CastField<FEnumProperty>(Property))
			{
				int64 EnumVal = 0;
				if (!ResolveEnumValue(EnumProp->GetEnum(), Value, EnumVal, OutError))
				{
					return false;
				}
				EnumProp->GetUnderlyingProperty()->SetIntPropertyValue(ValuePtr, EnumVal);
				return true;
			}
			if (FByteProperty* ByteProp = CastField<FByteProperty>(Property))
			{
				if (ByteProp->Enum)
				{
					int64 EnumVal = 0;
					if (!ResolveEnumValue(ByteProp->Enum, Value, EnumVal, OutError))
					{
						return false;
					}
					ByteProp->SetPropertyValue(ValuePtr, static_cast<uint8>(EnumVal));
					return true;
				}
				if (Value.Kind != EDslFormKind::Int || Value.IntValue < 0 || Value.IntValue > 255)
				{
					OutError = FString::Printf(TEXT("Expected byte [0..255] for '%s', got %s."), *Property->GetName(), *DescribeForm(Value));
					return false;
				}
				ByteProp->SetPropertyValue(ValuePtr, static_cast<uint8>(Value.IntValue));
				return true;
			}
			if (FNumericProperty* NumProp = CastField<FNumericProperty>(Property))
			{
				if (!IsNumberForm(Value))
				{
					OutError = FString::Printf(TEXT("Expected number for '%s', got %s."), *Property->GetName(), *DescribeForm(Value));
					return false;
				}
				if (NumProp->IsFloatingPoint())
				{
					NumProp->SetFloatingPointPropertyValue(ValuePtr, NumberValue(Value));
					return true;
				}
				if (NumProp->IsInteger())
				{
					const int64 IntVal = (Value.Kind == EDslFormKind::Int) ? Value.IntValue : static_cast<int64>(FMath::RoundToInt64(Value.FloatValue));
					NumProp->SetIntPropertyValue(ValuePtr, IntVal);
					return true;
				}
			}
			if (FStrProperty* StrProp = CastField<FStrProperty>(Property))
			{
				if (Value.Kind != EDslFormKind::String && Value.Kind != EDslFormKind::Symbol)
				{
					OutError = FString::Printf(TEXT("Expected string for '%s', got %s."), *Property->GetName(), *DescribeForm(Value));
					return false;
				}
				StrProp->SetPropertyValue(ValuePtr, Value.StringValue);
				return true;
			}
			if (FNameProperty* NameProp = CastField<FNameProperty>(Property))
			{
				if (Value.Kind != EDslFormKind::String && Value.Kind != EDslFormKind::Symbol)
				{
					OutError = FString::Printf(TEXT("Expected name for '%s', got %s."), *Property->GetName(), *DescribeForm(Value));
					return false;
				}
				NameProp->SetPropertyValue(ValuePtr, FName(*Value.StringValue));
				return true;
			}
			if (FTextProperty* TextProp = CastField<FTextProperty>(Property))
			{
				if (Value.Kind != EDslFormKind::String && Value.Kind != EDslFormKind::Symbol)
				{
					OutError = FString::Printf(TEXT("Expected text string for '%s', got %s."), *Property->GetName(), *DescribeForm(Value));
					return false;
				}
				const FText& Cur = TextProp->GetPropertyValue(ValuePtr);
				TextProp->SetPropertyValue(ValuePtr, EditedText(Cur, Value.StringValue, Owner));
				return true;
			}
			if (FClassProperty* ClassProp = CastField<FClassProperty>(Property))
			{
				FString Path;
				bool bNull = false;
				if (!ExtractAssetPathFromForm(Value, Path, bNull))
				{
					OutError = FString::Printf(TEXT("Expected class path or null for '%s', got %s."), *Property->GetName(), *DescribeForm(Value));
					return false;
				}
				if (bNull)
				{
					ClassProp->SetObjectPropertyValue(ValuePtr, nullptr);
					return true;
				}
				UClass* LoadedClass = LoadObject<UClass>(nullptr, *Path, nullptr, LOAD_Quiet | LOAD_NoWarn);
				if (!LoadedClass)
				{
					LoadedClass = FindFirstObject<UClass>(*Path, EFindFirstObjectOptions::NativeFirst);
				}
				if (!LoadedClass || (ClassProp->MetaClass && !LoadedClass->IsChildOf(ClassProp->MetaClass)))
				{
					OutError = FString::Printf(TEXT("Could not resolve class '%s' for '%s'."), *Path, *Property->GetName());
					return false;
				}
				ClassProp->SetObjectPropertyValue(ValuePtr, LoadedClass);
				return true;
			}
			if (FSoftClassProperty* SoftClassProp = CastField<FSoftClassProperty>(Property))
			{
				FString Path;
				bool bNull = false;
				if (!ExtractAssetPathFromForm(Value, Path, bNull))
				{
					OutError = FString::Printf(TEXT("Expected soft class path or null for '%s'."), *Property->GetName());
					return false;
				}
				SoftClassProp->SetPropertyValue(ValuePtr, bNull ? FSoftObjectPtr() : FSoftObjectPtr(FSoftObjectPath(Path)));
				return true;
			}
			if (FSoftObjectProperty* SoftObjProp = CastField<FSoftObjectProperty>(Property))
			{
				FString Path;
				bool bNull = false;
				if (!ExtractAssetPathFromForm(Value, Path, bNull))
				{
					OutError = FString::Printf(TEXT("Expected soft object path or null for '%s'."), *Property->GetName());
					return false;
				}
				SoftObjProp->SetPropertyValue(ValuePtr, bNull ? FSoftObjectPtr() : FSoftObjectPtr(FSoftObjectPath(Path)));
				return true;
			}
			if (FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Property))
			{
				FString Path;
				bool bNull = false;
				if (!ExtractAssetPathFromForm(Value, Path, bNull))
				{
					OutError = FString::Printf(TEXT("Expected object path or null for '%s', got %s."), *Property->GetName(), *DescribeForm(Value));
					return false;
				}
				if (bNull)
				{
					ObjProp->SetObjectPropertyValue(ValuePtr, nullptr);
					return true;
				}
				UObject* Loaded = StaticLoadObject(ObjProp->PropertyClass, nullptr, *Path, nullptr, LOAD_Quiet | LOAD_NoWarn);
				if (!Loaded)
				{
					OutError = FString::Printf(TEXT("Could not load object '%s' (%s) for '%s'."), *Path, *ObjProp->PropertyClass->GetName(), *Property->GetName());
					return false;
				}
				ObjProp->SetObjectPropertyValue(ValuePtr, Loaded);
				return true;
			}
			if (FStructProperty* StructProp = CastField<FStructProperty>(Property))
			{
				return WriteStructInternal(StructProp->Struct, ValuePtr, Value, OutError, Hooks, Owner);
			}
			if (FArrayProperty* ArrProp = CastField<FArrayProperty>(Property))
			{
				if (!IsListLike(Value))
				{
					OutError = FString::Printf(TEXT("Expected array for '%s', got %s."), *Property->GetName(), *DescribeForm(Value));
					return false;
				}
				FScratchValue Scratch(ArrProp);
				FScriptArrayHelper Helper(ArrProp, Scratch.Get());
				Helper.Resize(Value.Items.Num());
				for (int32 i = 0; i < Value.Items.Num(); ++i)
				{
					if (!WriteSingleElement(ArrProp->Inner, Helper.GetRawPtr(i), Value.Items[i], OutError, Hooks, Owner))
					{
						return false;
					}
				}
				Scratch.CommitTo(ValuePtr);
				return true;
			}
			if (FSetProperty* SetProp = CastField<FSetProperty>(Property))
			{
				if (!IsListLike(Value))
				{
					OutError = FString::Printf(TEXT("Expected array for set '%s'."), *Property->GetName());
					return false;
				}
				FScratchValue Scratch(SetProp);
				FScriptSetHelper Helper(SetProp, Scratch.Get());
				for (const FDslForm& Item : Value.Items)
				{
					const int32 Idx = Helper.AddDefaultValue_Invalid_NeedsRehash();
					if (!WriteSingleElement(SetProp->ElementProp, Helper.GetElementPtr(Idx), Item, OutError, Hooks, Owner))
					{
						return false;
					}
				}
				Helper.Rehash();
				Scratch.CommitTo(ValuePtr);
				return true;
			}
			if (FMapProperty* MapProp = CastField<FMapProperty>(Property))
			{
				if (!IsListLike(Value))
				{
					OutError = FString::Printf(TEXT("Expected array of (key value) pairs for map '%s'."), *Property->GetName());
					return false;
				}
				FScratchValue Scratch(MapProp);
				FScriptMapHelper Helper(MapProp, Scratch.Get());
				for (const FDslForm& Entry : Value.Items)
				{
					if (!IsListLike(Entry) || Entry.Items.Num() != 2)
					{
						OutError = FString::Printf(TEXT("Expected (key value) pair in map '%s'."), *Property->GetName());
						return false;
					}
					const int32 Idx = Helper.AddDefaultValue_Invalid_NeedsRehash();
					if (!WriteSingleElement(MapProp->KeyProp, Helper.GetKeyPtr(Idx), Entry.Items[0], OutError, Hooks, Owner)
						|| !WriteSingleElement(MapProp->ValueProp, Helper.GetValuePtr(Idx), Entry.Items[1], OutError, Hooks, Owner))
					{
						return false;
					}
				}
				Helper.Rehash();
				Scratch.CommitTo(ValuePtr);
				return true;
			}

			OutError = FString::Printf(TEXT("Unsupported property type '%s' for '%s'."), *Property->GetCPPType(), *Property->GetName());
			return false;
		}
	} // anonymous namespace

	FText EditedText(const FText& Current, const FString& Source, const UObject* Owner)
	{
		const FString* ExistingSource = FTextInspector::GetSourceString(Current);
		if (ExistingSource && ExistingSource->Equals(Source, ESearchCase::CaseSensitive))
		{
			return Current;
		}
		if (Source.IsEmpty())
		{
			return FText::GetEmpty();
		}
		return FText::FromString(Source);
	}

	bool IsPropertyAtDefault(const FProperty* Property, const void* ValuePtr, const void* DefaultValuePtr, const FDslPropertyCodecHooks* Hooks)
	{
		if (!Property || !ValuePtr || !DefaultValuePtr)
		{
			return false;
		}
		for (int32 Dim = 0; Dim < Property->ArrayDim; ++Dim)
		{
			const uint8* ValElem = static_cast<const uint8*>(ValuePtr) + Dim * GetPropertyElementSizeCompat(Property);
			const uint8* DefElem = static_cast<const uint8*>(DefaultValuePtr) + Dim * GetPropertyElementSizeCompat(Property);
			if (const FStructProperty* StructProp = CastField<FStructProperty>(Property))
			{
				if (!IsStructAtDefaultInternal(StructProp->Struct, ValElem, DefElem, Hooks))
				{
					return false;
				}
			}
			else if (!Property->Identical(ValElem, DefElem))
			{
				return false;
			}
		}
		return true;
	}

	EReadResult ReadPropertyValue(
		const FProperty* Property,
		const void* ValuePtr,
		const void* DefaultValuePtr,
		FDslForm& OutForm,
		FString& OutError,
		const FDslPropertyCodecHooks* Hooks)
	{
		if (!Property || !ValuePtr)
		{
			return EReadResult::Unsupported;
		}
		if (DefaultValuePtr && IsPropertyAtDefault(Property, ValuePtr, DefaultValuePtr, Hooks))
		{
			return EReadResult::AtDefault;
		}
		if (Property->ArrayDim == 1)
		{
			return ReadSingleElement(Property, ValuePtr, DefaultValuePtr, OutForm, OutError, Hooks);
		}
		TArray<FDslForm> Elements;
		Elements.Reserve(Property->ArrayDim);
		for (int32 Dim = 0; Dim < Property->ArrayDim; ++Dim)
		{
			const uint8* ElemPtr = static_cast<const uint8*>(ValuePtr) + Dim * GetPropertyElementSizeCompat(Property);
			FDslForm ElemForm;
			if (ReadSingleElement(Property, ElemPtr, nullptr, ElemForm, OutError, Hooks) == EReadResult::Unsupported)
			{
				return EReadResult::Unsupported;
			}
			Elements.Add(MoveTemp(ElemForm));
		}
		OutForm = FDslForm::MakeArray(MoveTemp(Elements));
		return EReadResult::Value;
	}

	EReadResult ReadProperty(
		const UObject* Object,
		const FProperty* Property,
		const UObject* DefaultObject,
		FDslForm& OutForm,
		FString& OutError,
		const FDslPropertyCodecHooks* Hooks)
	{
		if (!Object || !Property)
		{
			return EReadResult::Unsupported;
		}
		const void* ValPtr = Property->ContainerPtrToValuePtr<void>(Object);
		const void* DefPtr = (DefaultObject && DefaultObject->GetClass()->IsChildOf(Property->GetOwnerClass()))
			? Property->ContainerPtrToValuePtr<void>(DefaultObject)
			: nullptr;
		return ReadPropertyValue(Property, ValPtr, DefPtr, OutForm, OutError, Hooks);
	}

	bool WritePropertyValue(
		FProperty* Property,
		void* ValuePtr,
		const FDslForm& Value,
		FString& OutError,
		const FDslPropertyCodecHooks* Hooks,
		UObject* Owner)
	{
		if (!Property || !ValuePtr)
		{
			OutError = TEXT("Null property or value pointer.");
			return false;
		}
		if (Property->ArrayDim == 1)
		{
			return WriteSingleElement(Property, ValuePtr, Value, OutError, Hooks, Owner);
		}
		if (!IsListLike(Value) || Value.Items.Num() != Property->ArrayDim)
		{
			OutError = FString::Printf(TEXT("Expected fixed array of %d elements for '%s'."), Property->ArrayDim, *Property->GetName());
			return false;
		}
		FScratchValue Scratch(Property);
		Scratch.CopyAllFrom(ValuePtr);
		for (int32 Dim = 0; Dim < Property->ArrayDim; ++Dim)
		{
			uint8* ElemPtr = static_cast<uint8*>(Scratch.Get()) + Dim * GetPropertyElementSizeCompat(Property);
			if (!WriteSingleElement(Property, ElemPtr, Value.Items[Dim], OutError, Hooks, Owner))
			{
				return false;
			}
		}
		Scratch.CommitAllTo(ValuePtr);
		return true;
	}

	bool WriteProperty(
		UObject* Object,
		FProperty* Property,
		const FDslForm& Value,
		FString& OutError,
		const FDslPropertyCodecHooks* Hooks)
	{
		if (!Object || !Property)
		{
			OutError = TEXT("Null object or property.");
			return false;
		}
		void* ValPtr = Property->ContainerPtrToValuePtr<void>(Object);
		return WritePropertyValue(Property, ValPtr, Value, OutError, Hooks, Object);
	}

	bool WriteStructValue(const UScriptStruct* Struct, void* StructPtr, const FDslForm& Value, FString& OutError, const FDslPropertyCodecHooks* Hooks)
	{
		return WriteStructInternal(Struct, StructPtr, Value, OutError, Hooks, nullptr);
	}

	EReadResult ReadStructValue(const UScriptStruct* Struct, const void* StructPtr, FDslForm& OutForm, const FDslPropertyCodecHooks* Hooks)
	{
		FString IgnoredErr;
		return ReadStructInternal(Struct, StructPtr, nullptr, OutForm, IgnoredErr, Hooks);
	}

	UScriptStruct* TupleStruct(int32 Arity)
	{
		if (Arity == 2) return TBaseStructure<FVector2D>::Get();
		if (Arity == 3) return TBaseStructure<FVector>::Get();
		return nullptr;
	}
}

namespace UE::GraphDsl::Schema
{
	FDslForm MakeDecl(const FString& Name, const FString& Type)
	{
		return FDslForm::MakeList({ Values::GraphName(Name), FDslForm::MakeSymbol(Type) });
	}

	FDslForm MakeDecl(const FString& Name, FDslForm TypeForm)
	{
		return FDslForm::MakeList({ Values::GraphName(Name), MoveTemp(TypeForm) });
	}

	FDslForm MakeSection(const FString& Head, TArray<FDslForm> Decls)
	{
		TArray<FDslForm> Items;
		Items.Reserve(Decls.Num() + 1);
		Items.Add(FDslForm::MakeSymbol(Head));
		for (FDslForm& D : Decls)
		{
			Items.Add(MoveTemp(D));
		}
		return FDslForm::MakeList(MoveTemp(Items));
	}

	FGraphDslNodeSchema MakeNodeSchema(
		const FString& NodeType,
		TArray<FDslForm> InDecls,
		TArray<FDslForm> OutDecls,
		TArray<FDslForm> ParamDecls,
		TArray<FString> DeterminingKeys)
	{
		TArray<FDslForm> RootItems;
		RootItems.Add(FDslForm::MakeSymbol(TEXT("node")));
		RootItems.Add(Values::GraphName(NodeType));
		if (!InDecls.IsEmpty())
		{
			RootItems.Add(MakeSection(TEXT("in"), MoveTemp(InDecls)));
		}
		if (!OutDecls.IsEmpty())
		{
			RootItems.Add(MakeSection(TEXT("out"), MoveTemp(OutDecls)));
		}
		if (!ParamDecls.IsEmpty())
		{
			RootItems.Add(MakeSection(TEXT("params"), MoveTemp(ParamDecls)));
		}
		if (!DeterminingKeys.IsEmpty())
		{
			TArray<FDslForm> DetItems;
			DetItems.Add(FDslForm::MakeSymbol(TEXT("determines")));
			for (const FString& Key : DeterminingKeys)
			{
				DetItems.Add(Values::GraphName(Key));
			}
			RootItems.Add(FDslForm::MakeList(MoveTemp(DetItems)));
		}

		FDslFormatOptions Opts;
		Opts.DisplayBlockHeads = { TEXT("node") };
		FGraphDslNodeSchema Result;
		Result.SchemaDslText = FormatDslDocument({ FDslForm::MakeList(MoveTemp(RootItems)) }, Opts);
		Result.DeterminingKeys = MoveTemp(DeterminingKeys);
		return Result;
	}

	namespace
	{
		FDslForm BuildEnumTypeForm(const UEnum* Enum)
		{
			if (!Enum)
			{
				return FDslForm::MakeSymbol(TEXT("Enum"));
			}
			TArray<FDslForm> Items;
			Items.Add(FDslForm::MakeSymbol(TEXT("Enum")));
			const int32 NumEnums = Enum->NumEnums();
			for (int32 i = 0; i < NumEnums; ++i)
			{
				FString Name = Enum->GetNameStringByIndex(i);
				int32 ColonIdx = INDEX_NONE;
				if (Name.FindLastChar(TEXT(':'), ColonIdx))
				{
					Name = Name.Mid(ColonIdx + 1);
				}
				if (Name.EndsWith(TEXT("_MAX")) || Name.Equals(TEXT("MAX"), ESearchCase::IgnoreCase))
				{
					continue;
				}
#if WITH_EDITOR
				if (Enum->HasMetaData(TEXT("Hidden"), i))
				{
					continue;
				}
#endif
				Items.Add(Values::BareOrString(Name));
			}
			return FDslForm::MakeList(MoveTemp(Items));
		}

		FDslForm PropertyTypeFormImpl(const FProperty& Property, const FPropertyTypeHook& DialectHook, int32 StructDepth)
		{
			if (DialectHook)
			{
				FDslForm HookForm;
				if (DialectHook(Property, HookForm))
				{
					return HookForm;
				}
			}

			if (CastField<FBoolProperty>(&Property)) { return FDslForm::MakeSymbol(TEXT("Bool")); }
			if (const FEnumProperty* EnumProp = CastField<FEnumProperty>(&Property)) { return BuildEnumTypeForm(EnumProp->GetEnum()); }
			if (const FByteProperty* ByteProp = CastField<FByteProperty>(&Property))
			{
				return ByteProp->Enum ? BuildEnumTypeForm(ByteProp->Enum) : FDslForm::MakeSymbol(TEXT("Byte"));
			}
			if (const FNumericProperty* NumProp = CastField<FNumericProperty>(&Property))
			{
				return FDslForm::MakeSymbol(NumProp->IsFloatingPoint() ? TEXT("Float") : TEXT("Int"));
			}
			if (CastField<FStrProperty>(&Property))  { return FDslForm::MakeSymbol(TEXT("String")); }
			if (CastField<FNameProperty>(&Property)) { return FDslForm::MakeSymbol(TEXT("Name")); }
			if (CastField<FTextProperty>(&Property)) { return FDslForm::MakeSymbol(TEXT("Text")); }
			if (const FClassProperty* ClassProp = CastField<FClassProperty>(&Property))
			{
				return FDslForm::MakeList({ FDslForm::MakeSymbol(TEXT("Class")), Values::BareOrString(ClassProp->MetaClass ? ClassProp->MetaClass->GetPathName() : TEXT("Object")) });
			}
			if (const FSoftObjectProperty* SoftProp = CastField<FSoftObjectProperty>(&Property))
			{
				return FDslForm::MakeList({ FDslForm::MakeSymbol(TEXT("SoftObject")), Values::BareOrString(SoftProp->PropertyClass ? SoftProp->PropertyClass->GetPathName() : TEXT("Object")) });
			}
			if (const FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(&Property))
			{
				return FDslForm::MakeList({ FDslForm::MakeSymbol(TEXT("Object")), Values::BareOrString(ObjProp->PropertyClass ? ObjProp->PropertyClass->GetPathName() : TEXT("Object")) });
			}
			if (const FArrayProperty* ArrProp = CastField<FArrayProperty>(&Property))
			{
				return FDslForm::MakeList({ FDslForm::MakeSymbol(TEXT("Array")), PropertyTypeFormImpl(*ArrProp->Inner, DialectHook, StructDepth) });
			}
			if (const FSetProperty* SetProp = CastField<FSetProperty>(&Property))
			{
				return FDslForm::MakeList({ FDslForm::MakeSymbol(TEXT("Set")), PropertyTypeFormImpl(*SetProp->ElementProp, DialectHook, StructDepth) });
			}
			if (const FMapProperty* MapProp = CastField<FMapProperty>(&Property))
			{
				return FDslForm::MakeList({
					FDslForm::MakeSymbol(TEXT("Map")),
					PropertyTypeFormImpl(*MapProp->KeyProp, DialectHook, StructDepth),
					PropertyTypeFormImpl(*MapProp->ValueProp, DialectHook, StructDepth) });
			}
			if (const FStructProperty* StructProp = CastField<FStructProperty>(&Property))
			{
				if (const UScriptStruct* S = StructProp->Struct)
				{
					if (S == TBaseStructure<FVector>::Get())       return FDslForm::MakeSymbol(TEXT("Vector"));
					if (S == TBaseStructure<FVector2D>::Get())     return FDslForm::MakeSymbol(TEXT("Vector2D"));
					if (S == TBaseStructure<FVector4>::Get())      return FDslForm::MakeSymbol(TEXT("Vector4"));
					if (S == TBaseStructure<FRotator>::Get())      return FDslForm::MakeSymbol(TEXT("Rotator"));
					if (S == TBaseStructure<FQuat>::Get())         return FDslForm::MakeSymbol(TEXT("Quat"));
					if (S == TBaseStructure<FLinearColor>::Get())  return FDslForm::MakeSymbol(TEXT("LinearColor"));
					if (StructDepth == 0)
					{
						TArray<FDslForm> Fields;
						Fields.Add(FDslForm::MakeSymbol(TEXT("Struct")));
						Fields.Add(Values::BareOrString(S->GetName()));
						for (TFieldIterator<FProperty> It(S); It; ++It)
						{
							const FProperty* Field = *It;
							if (!Field || !Field->HasAnyPropertyFlags(CPF_Edit)
								|| Field->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_EditConst))
							{
								continue;
							}
							Fields.Add(MakeDecl(Field->GetName(), PropertyTypeFormImpl(*Field, DialectHook, 1)));
						}
						return FDslForm::MakeList(MoveTemp(Fields));
					}
					return Values::BareOrString(S->GetName());
				}
			}
			return Values::BareOrString(Property.GetCPPType());
		}
	}

	FDslForm PropertyTypeForm(const FProperty& Property, const FPropertyTypeHook& DialectHook)
	{
		return PropertyTypeFormImpl(Property, DialectHook, 0);
	}
}
