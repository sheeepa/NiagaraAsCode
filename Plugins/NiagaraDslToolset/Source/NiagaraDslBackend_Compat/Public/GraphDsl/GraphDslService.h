#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/DslTextEdits.h"
#include "GraphDsl/GraphDslDomain.h"
#include "Templates/ValueOrError.h"

namespace UE::GraphDsl
{
	struct FGraphDslResult
	{
		FString Dsl;
		FString Revision;
		TArray<FString> Warnings;
		bool bUsedFastPath = false;
		bool bDslMatchesInput = false;
		int32 EntryFallbacks = 0;
	};

	struct FGraphDslTombstone
	{
		FString Head;
		FString Name;
		int32 Line = 0;
	};

	struct FGraphDslSession
	{
		FString AssetPath;
		FString Scope;
		FString Revision;
		FString LastDsl;
		TArray<FDslForm> BaselineForms;
		uint64 ChangeCounter = 0;
	};

	class FGraphDslService
	{
	public:
		NIAGARADSLTOOLSET_API static FGraphDslService& Get();

		NIAGARADSLTOOLSET_API TValueOrError<FGraphDslResult, FGraphDslError> Read(
			IGraphDslDomain& Domain,
			const FString& AssetPath,
			const FString& Scope,
			bool bIncludePositions);

		NIAGARADSLTOOLSET_API TValueOrError<FGraphDslResult, FGraphDslError> Write(
			IGraphDslDomain& Domain,
			const FString& AssetPath,
			const FString& Dsl,
			const FString& Scope);

		NIAGARADSLTOOLSET_API TValueOrError<FGraphDslResult, FGraphDslError> Edit(
			IGraphDslDomain& Domain,
			const FString& AssetPath,
			const TArray<FDslTextEdit>& Edits,
			const FString& Revision,
			const FString& Scope = FString());

		NIAGARADSLTOOLSET_API TValueOrError<FString, FGraphDslError> NodeSchema(
			IGraphDslDomain& Domain,
			const FString& AssetPath,
			const FString& NodeType);

	private:
		TMap<FString, FGraphDslSession> Sessions;
	};

	NIAGARADSLTOOLSET_API bool ExtractTombstones(
		TArray<FDslForm>& Forms,
		const FGraphDslDomainInfo& Info,
		TArray<FGraphDslTombstone>& OutTombstones,
		FGraphDslError& OutError);
}
