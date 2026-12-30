#pragma once

#include "CoreMinimal.h"
#include "Templates/ValueOrError.h"

namespace UE::GraphDsl
{
	struct FDslTextEdit
	{
		FString OldString;
		FString NewString;
		bool bReplaceAll = false;
	};

	struct FDslTextEditError
	{
		int32 EditIndex = INDEX_NONE;
		FName ErrorCode;
		FString Message;
	};

	NIAGARADSLTOOLSET_API TValueOrError<FString, FDslTextEditError> ApplyTextEdits(
		const FString& BaseText,
		const TArray<FDslTextEdit>& Edits);
}
