#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"
#include "UObject/UnrealType.h"

class UObject;

namespace UE::GraphDsl
{
	struct FDslForm;
}

namespace UE::GraphDsl::Props
{
	enum class EReadResult : uint8
	{
		Value,
		AtDefault,
		Unsupported,
	};

	enum class EDslHookVerdict : uint8
	{
		NotHandled,
		Handled,
		Failed,
	};

	struct FDslPropertyCodecHooks
	{
		TFunction<bool(const UScriptStruct*)> IsCustomStruct;
		TFunction<bool(const UScriptStruct* Struct, void* StructPtr, const FDslForm& Value, FString& OutError)> WriteCustomStruct;
		TFunction<EReadResult(const UScriptStruct* Struct, const void* StructPtr, FDslForm& OutForm)> ReadCustomStruct;
		TFunction<TOptional<bool>(const UScriptStruct* Struct, const void* StructPtr, const void* DefaultPtr)> IsCustomStructAtDefault;
		TFunction<EDslHookVerdict(const UScriptStruct* Struct, const FProperty* OwnerProperty, const void* StructPtr, FDslForm& OutForm)> TryReadStruct;
		TFunction<EDslHookVerdict(const UScriptStruct* Struct, const FProperty* OwnerProperty, void* StructPtr, const FDslForm& Value, FString& OutError)> TryWriteStruct;
		TFunction<bool(const FProperty&)> IsSubobjectField;
		bool bNativeMakeBreak = false;
	};

	class FScratchValue
	{
	public:
		explicit FScratchValue(const FProperty* InProperty)
			: Property(InProperty)
			, Memory(FMemory::Malloc(FMath::Max(1, InProperty->GetSize()), InProperty->GetMinAlignment()))
		{
			Property->InitializeValue(Memory);
		}
		~FScratchValue()
		{
			Property->DestroyValue(Memory);
			FMemory::Free(Memory);
		}
		FScratchValue(const FScratchValue&) = delete;
		FScratchValue& operator=(const FScratchValue&) = delete;

		void CopyFrom(const void* Source) { Property->CopySingleValue(Memory, Source); }
		void CommitTo(void* Destination) const { Property->CopySingleValue(Destination, Memory); }
		void CopyAllFrom(const void* Source) { Property->CopyCompleteValue(Memory, Source); }
		void CommitAllTo(void* Destination) const { Property->CopyCompleteValue(Destination, Memory); }

		void* Get() { return Memory; }
		const void* Get() const { return Memory; }

	private:
		const FProperty* Property;
		void* Memory;
	};

	class FStructScratch
	{
	public:
		enum class EInit : uint8 { Constructed, Zeroed };

		explicit FStructScratch(const UScriptStruct& InStruct, EInit InMode = EInit::Constructed)
			: Struct(InStruct)
			, Mode(InMode)
			, Memory(FMemory::Malloc(FMath::Max(1, InStruct.GetStructureSize()), InStruct.GetMinAlignment()))
		{
			if (Mode == EInit::Constructed)
			{
				Struct.InitializeStruct(Memory);
			}
			else
			{
				FMemory::Memzero(Memory, FMath::Max(1, Struct.GetStructureSize()));
			}
		}
		~FStructScratch()
		{
			if (Mode == EInit::Constructed)
			{
				Struct.DestroyStruct(Memory);
			}
			FMemory::Free(Memory);
		}
		FStructScratch(const FStructScratch&) = delete;
		FStructScratch& operator=(const FStructScratch&) = delete;

		void* Get() { return Memory; }
		const void* Get() const { return Memory; }

	private:
		const UScriptStruct& Struct;
		EInit Mode;
		void* Memory;
	};

	NIAGARADSLTOOLSET_API bool WriteProperty(
		UObject* Object,
		FProperty* Property,
		const FDslForm& Value,
		FString& OutError,
		const FDslPropertyCodecHooks* Hooks = nullptr);

	NIAGARADSLTOOLSET_API bool WritePropertyValue(
		FProperty* Property,
		void* ValuePtr,
		const FDslForm& Value,
		FString& OutError,
		const FDslPropertyCodecHooks* Hooks = nullptr,
		UObject* Owner = nullptr);

	NIAGARADSLTOOLSET_API FText EditedText(const FText& Current, const FString& Source, const UObject* Owner);

	NIAGARADSLTOOLSET_API EReadResult ReadProperty(
		const UObject* Object,
		const FProperty* Property,
		const UObject* DefaultObject,
		FDslForm& OutForm,
		FString& OutError,
		const FDslPropertyCodecHooks* Hooks = nullptr);

	NIAGARADSLTOOLSET_API EReadResult ReadPropertyValue(
		const FProperty* Property,
		const void* ValuePtr,
		const void* DefaultValuePtr,
		FDslForm& OutForm,
		FString& OutError,
		const FDslPropertyCodecHooks* Hooks = nullptr);

	NIAGARADSLTOOLSET_API bool IsPropertyAtDefault(
		const FProperty* Property,
		const void* ValuePtr,
		const void* DefaultValuePtr,
		const FDslPropertyCodecHooks* Hooks = nullptr);

	NIAGARADSLTOOLSET_API bool WriteStructValue(
		const UScriptStruct* Struct,
		void* StructPtr,
		const FDslForm& Value,
		FString& OutError,
		const FDslPropertyCodecHooks* Hooks = nullptr);

	NIAGARADSLTOOLSET_API EReadResult ReadStructValue(
		const UScriptStruct* Struct,
		const void* StructPtr,
		FDslForm& OutForm,
		const FDslPropertyCodecHooks* Hooks = nullptr);

	NIAGARADSLTOOLSET_API UScriptStruct* TupleStruct(int32 Arity);
}
