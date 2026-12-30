#pragma once

#include "CoreMinimal.h"

#include "GraphDslServiceTypes.generated.h"

/**
 * One ordered replacement against the DSL returned by the latest Read.
 */
USTRUCT(BlueprintType)
struct FGraphDslTextReplacement
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadWrite, Category = "GraphDsl",
		meta = (ToolTip = "Exact slice of the working DSL to replace. It must match verbatim and be unique unless bReplaceAll is true; include enough surrounding context to make it unambiguous."))
	FString OldString;

	UPROPERTY(BlueprintReadWrite, Category = "GraphDsl",
		meta = (ToolTip = "Replacement text. Must differ from OldString."))
	FString NewString;

	UPROPERTY(BlueprintReadWrite, Category = "GraphDsl",
		meta = (ToolTip = "Replace every occurrence of OldString instead of requiring a single unique match."))
	bool bReplaceAll = false;
};

/**
 * Return value from Read: canonical DSL text and Revision token for Edit.
 */
USTRUCT(BlueprintType)
struct FGraphDslReadResult
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadWrite, Category = "GraphDsl",
		meta = (ToolTip = "The selected scope's DSL in canonical form. Use it as the basis for Edit."))
	FString Dsl;

	UPROPERTY(BlueprintReadWrite, Category = "GraphDsl",
		meta = (ToolTip = "Opaque revision token. Pass this unchanged to Edit to guard against the asset changing between Read and Edit."))
	FString Revision;
};

/**
 * Result of Write or Edit: canonical DSL when needed, a new revision, and non-fatal warnings.
 */
USTRUCT(BlueprintType)
struct FGraphDslWriteResult
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadWrite, Category = "GraphDsl",
		meta = (ToolTip = "The canonical DSL after the operation. Empty when bDslOmitted is true: the result is exactly the text you could predict, so it is not repeated."))
	FString Dsl;

	UPROPERTY(BlueprintReadWrite, Category = "GraphDsl",
		meta = (ToolTip = "True when Dsl is omitted: the canonical result is byte-identical to the text you could already predict, so your copy is correct as-is."))
	bool bDslOmitted = false;

	UPROPERTY(BlueprintReadWrite, Category = "GraphDsl",
		meta = (ToolTip = "New revision token. Use this to anchor subsequent Edit calls."))
	FString Revision;

	UPROPERTY(BlueprintReadWrite, Category = "GraphDsl",
		meta = (ToolTip = "Non-fatal issues; empty on a clean apply."))
	TArray<FString> Warnings;

	UPROPERTY(BlueprintReadWrite, Category = "GraphDsl",
		meta = (ToolTip = "Number of entries rebuilt whole during the edit."))
	int32 EntryFallbacks = 0;
};
