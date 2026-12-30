#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/DslForm.h"
#include "Templates/ValueOrError.h"

namespace UE::GraphDsl
{
	struct FDslParseError
	{
		int32 Line = 0;
		int32 Column = 0;
		FString Token;
		FString Message;
	};

	struct FDslDanglingComment
	{
		int32 Line = 0;
		TArray<FString> Lines;
	};

	class FDslParser
	{
	public:
		NIAGARADSLTOOLSET_API static TValueOrError<TArray<FDslForm>, FDslParseError> Parse(
			FStringView Source,
			TArray<FDslDanglingComment>* OutDanglingComments = nullptr);
	};
}
