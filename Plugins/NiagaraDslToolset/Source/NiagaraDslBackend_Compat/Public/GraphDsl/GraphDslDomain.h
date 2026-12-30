#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/DslForm.h"
#include "GraphDsl/GraphDslError.h"
#include "UObject/UObjectBaseUtility.h"

class UObject;
class UClass;

namespace UE::GraphDsl
{
	namespace Meta
	{
		struct FDslMetaKeywordDesc
		{
			FString Name;
			FString Description;
		};
	}

	struct FStatementMatch
	{
		int32 BaselineIndex = INDEX_NONE;
		int32 NewIndex = INDEX_NONE;
	};

	struct FGraphDslNodeSchema
	{
		FString SchemaDslText;
		TArray<FString> DeterminingKeys;
	};

	struct FGraphDslEndpoint
	{
		FString NodeId;
		FString Pin;
	};

	struct FGraphDslOpContext
	{
		FString Scope;
		FString Entry;
		FString EntryHead;
	};

	inline void StampNodeId(FDslForm& Form, const UObjectBaseUtility& Node)
	{
		Form.InternalNodeId = Node.GetPathName();
	}

	struct FGraphDslDomainInfo
	{
		FName DomainName;
		TArray<UClass*> AssetClasses;
		TArray<FString> ContainerHeads;
		TArray<FString> StatementHeads;
		TArray<FString> ValueFormHeads;
		TArray<FString> DisplayBlockHeads;
		bool bExecStatementBodies = false;
		bool bWireValueForms = false;
		bool bStatementMatching = false;
		bool bStatementDeleteForms = false;
		TConstArrayView<Meta::FDslMetaKeywordDesc> MetaKeywords;
		TArray<FString> AcceptedCoreMetaKeywords;
		TArray<FString> Vocabulary;
		FString DialectDocs;
		bool bDomainOwnsLayout = false;
	};

	enum class EGraphDslOpResult : uint8
	{
		Succeeded,
		NotImplemented,
		Failed,
	};

	enum class EGraphDslDeleteEntry : uint8
	{
		Deleted,
		NotFound,
		Failed,
		NotSupported,
	};

	class IGraphDslDomain
	{
	public:
		virtual ~IGraphDslDomain() = default;

		virtual const FGraphDslDomainInfo& GetInfo() const = 0;

		virtual bool Raise(UObject* Asset, const FString& Scope, TArray<FDslForm>& OutForms, FGraphDslError& OutError) = 0;

		virtual bool Lower(UObject* Asset, const FString& Scope, const TArray<FDslForm>& Forms, TArray<FString>& OutWarnings, FGraphDslError& OutError) = 0;

		virtual EGraphDslDeleteEntry DeleteEntry(UObject* Asset, const FString& Scope, const FString& Head, const FString& Name, FGraphDslError& OutError)
		{
			OutError = FGraphDslError::Make(
				ErrorCodes::DeleteNotSupported,
				EGraphDslErrorKind::BadArgs,
				FString::Printf(TEXT("the '%s' dialect does not support deleting entries with :!delete."), *GetInfo().DomainName.ToString()));
			return EGraphDslDeleteEntry::NotSupported;
		}

		virtual EGraphDslOpResult LowerEntry(UObject* Asset, const FGraphDslOpContext& Ctx, const FDslForm& EntryForm, TArray<FString>& OutWarnings, FGraphDslError& OutError)
		{
			return EGraphDslOpResult::NotImplemented;
		}

		virtual void BeginMutation(UObject* Asset, const FString& Scope) {}

		virtual void EndMutation(UObject* Asset, const FString& Scope, bool bSuccess) {}

		virtual bool VerifyAfterMutation(UObject* Asset, const FString& Scope, FGraphDslError& OutError)
		{
			return true;
		}

		virtual void TakeMutationWarnings(UObject* Asset, TArray<FString>& OutWarnings) {}

		virtual bool GetNodeSchema(UObject* Asset, const FString& NodeType, FGraphDslNodeSchema& OutSchema, FGraphDslError& OutError) const
		{
			OutError = FGraphDslError::Make(
				ErrorCodes::SchemaUnsupported,
				EGraphDslErrorKind::BadArgs,
				FString::Printf(TEXT("the '%s' dialect does not provide node schemas."), *GetInfo().DomainName.ToString()));
			return false;
		}

		virtual uint64 GetChangeCounter(UObject* Asset) const
		{
			return 0;
		}
	};
}
