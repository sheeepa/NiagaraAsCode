#pragma once

#include "CoreMinimal.h"
#include "Containers/StringView.h"

namespace UE::GraphDsl
{
	enum class EDslFormKind : uint8
	{
		Symbol,
		String,
		Int,
		Float,
		Bool,
		List,
		Array,
	};

	struct FDslForm
	{
		EDslFormKind Kind = EDslFormKind::Symbol;
		FString StringValue;
		int64 IntValue = 0;
		double FloatValue = 0.0;
		bool bBoolValue = false;
		bool bExternalName = false;
		TArray<FDslForm> Items;
		int32 Line = 0;
		int32 Column = 0;
		TArray<FString> LeadingCommentLines;
		FString TrailingComment;
		FString InternalNodeId;

		NIAGARADSLTOOLSET_API FString Head() const;
		NIAGARADSLTOOLSET_API bool IsKeyword() const;
		NIAGARADSLTOOLSET_API bool IsMetaKeyword() const;
		NIAGARADSLTOOLSET_API FString KeywordBody() const;
		NIAGARADSLTOOLSET_API FString MetaName() const;
		NIAGARADSLTOOLSET_API const FDslForm* FindKeywordValue(FStringView Key) const;
		NIAGARADSLTOOLSET_API bool Equals(const FDslForm& Other, bool bIgnoreMetaKeywords = false) const;

		NIAGARADSLTOOLSET_API static FDslForm MakeSymbol(const FString& Name);
		NIAGARADSLTOOLSET_API static FDslForm MakeExternalName(const FString& Name);
		NIAGARADSLTOOLSET_API static FDslForm MakeString(const FString& Value);
		NIAGARADSLTOOLSET_API static FDslForm MakeInt(int64 Value);
		NIAGARADSLTOOLSET_API static FDslForm MakeFloat(double Value);
		NIAGARADSLTOOLSET_API static FDslForm MakeBool(bool bValue);
		NIAGARADSLTOOLSET_API static FDslForm MakeList(TArray<FDslForm> InItems = {});
		NIAGARADSLTOOLSET_API static FDslForm MakeArray(TArray<FDslForm> InItems = {});
	};

	NIAGARADSLTOOLSET_API void RemoveMetaKeywordPairs(TArray<FDslForm>& Forms, FStringView MetaKey);

	inline bool IsListForm(const FDslForm& Form) { return Form.Kind == EDslFormKind::List; }
	inline bool IsArrayForm(const FDslForm& Form) { return Form.Kind == EDslFormKind::Array; }
	inline bool IsListLike(const FDslForm& Form) { return IsListForm(Form) || IsArrayForm(Form); }
	inline bool IsSymbolForm(const FDslForm& Form) { return Form.Kind == EDslFormKind::Symbol; }
	inline bool IsSymbolNamed(const FDslForm& Form, const TCHAR* Name)
	{
		return IsSymbolForm(Form) && Form.StringValue.Equals(Name, ESearchCase::CaseSensitive);
	}
	inline bool IsNumberForm(const FDslForm& Form)
	{
		return Form.Kind == EDslFormKind::Int || Form.Kind == EDslFormKind::Float;
	}
	inline double NumberValue(const FDslForm& Form)
	{
		return Form.Kind == EDslFormKind::Int ? static_cast<double>(Form.IntValue) : Form.FloatValue;
	}

	NIAGARADSLTOOLSET_API FString DescribeForm(const FDslForm& Form);
}
