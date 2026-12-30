#pragma once

#include "CoreMinimal.h"

namespace UE::GraphDsl
{
	namespace ErrorCodes
	{
		inline const FName ParseError = FName(TEXT("parse-error"));
		inline const FName UnknownHead = FName(TEXT("unknown-head"));
		inline const FName BadArgs = FName(TEXT("bad-args"));
		inline const FName StaleRevision = FName(TEXT("stale-revision"));
		inline const FName AssetNotFound = FName(TEXT("asset-not-found"));
		inline const FName WrongAssetClass = FName(TEXT("wrong-asset-class"));
		inline const FName DuplicateDocument = FName(TEXT("duplicate-document"));
		inline const FName ScopeMismatch = FName(TEXT("scope-mismatch"));
		inline const FName DeleteNotSupported = FName(TEXT("delete-not-supported"));
		inline const FName SchemaUnsupported = FName(TEXT("schema-unsupported"));
		inline const FName EditEmptyOld = FName(TEXT("edit-empty-old"));
		inline const FName EditNotFound = FName(TEXT("edit-not-found"));
		inline const FName EditNotUnique = FName(TEXT("edit-not-unique"));
		inline const FName InvalidTombstone = FName(TEXT("invalid-tombstone"));
		inline const FName UnknownNodeId = FName(TEXT("unknown-node-id"));
		inline const FName InternalError = FName(TEXT("internal-error"));
	}

	enum class EGraphDslErrorKind : uint8
	{
		Parse,
		UnknownHead,
		Schema,
		UnresolvedTypes,
		StaleRevision,
		ApplyFailed,
		NoDomain,
		BadArgs,
		Internal,
	};

	struct FGraphDslErrorItem
	{
		FName ErrorCode;
		FString Message;
		FString Context;
		int32 Line = 0;
	};

	struct FGraphDslError
	{
		EGraphDslErrorKind Kind = EGraphDslErrorKind::Internal;
		TArray<FGraphDslErrorItem> Items;
		FString SchemaText;

		NIAGARADSLTOOLSET_API FString FormatForModel() const;
		NIAGARADSLTOOLSET_API static FGraphDslError Make(
			FName ErrorCode,
			EGraphDslErrorKind Kind,
			const FString& Message,
			const FString& Context = FString(),
			int32 Line = 0);
	};
}
