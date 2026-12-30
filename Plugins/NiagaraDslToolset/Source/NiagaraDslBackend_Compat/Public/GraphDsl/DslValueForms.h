#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/DslForm.h"

namespace UE::GraphDsl::Values
{
	inline constexpr const TCHAR* ObjPrefix = TEXT("obj:");
	inline constexpr const TCHAR* ClassPrefix = TEXT("class:");
	inline constexpr const TCHAR* SoftPrefix = TEXT("soft:");
	inline constexpr const TCHAR* StructPrefix = TEXT("struct:");

	NIAGARADSLTOOLSET_API FDslForm BareOrString(const FString& Text);
	NIAGARADSLTOOLSET_API FDslForm LocalName(const FString& Name);
	inline FDslForm GraphName(const FString& Name) { return FDslForm::MakeExternalName(Name); }
	inline FDslForm KeywordName(const FString& Key) { return FDslForm::MakeExternalName(TEXT(":") + Key); }
	NIAGARADSLTOOLSET_API bool StripRefPrefix(const FString& Text, FString& OutPath);
	NIAGARADSLTOOLSET_API bool IsTupleForm(const FDslForm& Form);
	NIAGARADSLTOOLSET_API bool IsStructForm(const FDslForm& Form);
	NIAGARADSLTOOLSET_API bool ParseStructPairs(const FDslForm& Form, TArray<TPair<FString, const FDslForm*>>& OutPairs);
	NIAGARADSLTOOLSET_API bool ParseKeywordPairs(const FDslForm& Form, int32 First, TArray<TPair<FString, const FDslForm*>>& OutPairs);
}
