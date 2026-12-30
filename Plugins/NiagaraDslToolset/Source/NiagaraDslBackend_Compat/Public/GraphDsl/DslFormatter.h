#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/DslForm.h"

namespace UE::GraphDsl
{
	struct FDslFormatOptions
	{
		TArray<FString> DisplayBlockHeads;
		int32 IndentSpaces = 2;
	};

	NIAGARADSLTOOLSET_API FString FormatDslDocument(const TArray<FDslForm>& Forms, const FDslFormatOptions& Options = FDslFormatOptions());
	NIAGARADSLTOOLSET_API FString FormatDslFormInline(const FDslForm& Form);
}
