#pragma once

#include "CoreMinimal.h"

namespace UE::GraphDsl
{
	struct FDslName
	{
		FString Value;

		FDslName() = default;
		explicit FDslName(const FString& InValue) : Value(InValue) {}
		explicit FDslName(FString&& InValue) : Value(MoveTemp(InValue)) {}
		explicit FDslName(const TCHAR* InValue) : Value(InValue) {}

		bool operator==(const FDslName& Other) const
		{
			return Value.Equals(Other.Value, ESearchCase::CaseSensitive);
		}
		bool operator!=(const FDslName& Other) const { return !(*this == Other); }

		friend uint32 GetTypeHash(const FDslName& Name)
		{
			return FCrc::StrCrc32<TCHAR>(*Name.Value);
		}
	};
}

namespace UE::GraphDsl::Names
{
	NIAGARADSLTOOLSET_API FString EncodeSegment(const FString& Name);
	NIAGARADSLTOOLSET_API FString EncodeScopeSegment(const FString& Name);
	NIAGARADSLTOOLSET_API FString CanonicalScope(const FString& Scope);
	NIAGARADSLTOOLSET_API FString DecodeSegment(const FString& Segment);
	NIAGARADSLTOOLSET_API FString UniquifyName(const FString& Base, TFunctionRef<bool(const FString&)> IsTaken, bool bClampToNameSize);
	NIAGARADSLTOOLSET_API FName FindExistingName(const FString& Name);
	NIAGARADSLTOOLSET_API TArray<FString> SplitScopeSegments(const FString& Scope);

	inline bool EqualsNoCase(const FString& A, const FString& B)
	{
		return A.Len() == B.Len() && A.ToLower().Equals(B.ToLower(), ESearchCase::CaseSensitive);
	}
}
