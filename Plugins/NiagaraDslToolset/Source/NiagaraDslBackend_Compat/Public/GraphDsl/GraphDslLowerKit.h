#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/DslForm.h"
#include "GraphDsl/DslParser.h"
#include "GraphDsl/GraphDslDomain.h"

namespace UE::GraphDsl
{
	NIAGARADSLTOOLSET_API FString NameListText(const TArray<FString>& Items);
	NIAGARADSLTOOLSET_API TArray<FString> SplitLines(const FString& Text);
	NIAGARADSLTOOLSET_API FString DanglingCommentWarning(const FDslDanglingComment& Dropped);

	inline FString UpsertKeptWarning(const FString& What, const FString& Head, const FString& Name)
	{
		return FString::Printf(
			TEXT("%s is not in the written text; it was kept (writes upsert). Delete it with (%s %s :!delete)."),
			*What, *Head, *Name);
	}

	class FLowerDiagnostics
	{
	public:
		FLowerDiagnostics(FGraphDslError& InError, TArray<FString>& InWarnings)
			: Error(InError)
			, Warnings(InWarnings)
		{
		}

		void Warn(FString Message)
		{
			Warnings.Add(MoveTemp(Message));
		}

		NIAGARADSLTOOLSET_API void Fail(FName ErrorCode, EGraphDslErrorKind Kind, const FString& Message, const FString& Context = FString(), int32 Line = 0);
		NIAGARADSLTOOLSET_API void FailWithSchema(FName ErrorCode, EGraphDslErrorKind Kind, const FString& Message, const FString& SchemaText, int32 Line = 0);
		NIAGARADSLTOOLSET_API void AddItem(FName ErrorCode, const FString& Message, const FString& Context = FString(), int32 Line = 0);

		bool Failed() const
		{
			return !Error.Items.IsEmpty();
		}

		NIAGARADSLTOOLSET_API void WrapForm(const FString& FormText, int32 Line = 0);
		NIAGARADSLTOOLSET_API void SetContextIfEmpty(const FString& Context);

	private:
		FGraphDslError& Error;
		TArray<FString>& Warnings;
	};
}

namespace UE::GraphDsl::Forms
{
	struct FDslDocument
	{
		FString Head;
		FString Name;
		const FDslForm* Form = nullptr;
	};

	NIAGARADSLTOOLSET_API bool PartitionDocuments(
		const TArray<FDslForm>& Forms,
		const TArray<FString>& ContainerHeads,
		TArray<FDslDocument>& OutDocuments,
		FGraphDslError& OutError);

	NIAGARADSLTOOLSET_API bool PartitionDocuments(
		const TArray<FDslForm>& Forms,
		const TArray<FString>& ContainerHeads,
		TFunctionRef<bool(const FString& Head, const FString& Name)> CanRepeat,
		TArray<FDslDocument>& OutDocuments,
		FGraphDslError& OutError);

	NIAGARADSLTOOLSET_API const FDslDocument* MatchScopedDocument(
		const TArray<FDslDocument>& Documents,
		const FString& Scope,
		const FString& EntryName,
		const FString& RequiredHead,
		FGraphDslError& OutError);
}
