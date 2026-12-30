#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/DslForm.h"
#include "GraphDsl/GraphDslDomain.h"

class FProperty;

namespace UE::GraphDsl::Schema
{
	NIAGARADSLTOOLSET_API FDslForm MakeDecl(const FString& Name, const FString& Type);
	NIAGARADSLTOOLSET_API FDslForm MakeDecl(const FString& Name, FDslForm TypeForm);
	NIAGARADSLTOOLSET_API FDslForm MakeSection(const FString& Head, TArray<FDslForm> Decls);
	NIAGARADSLTOOLSET_API FGraphDslNodeSchema MakeNodeSchema(
		const FString& NodeType,
		TArray<FDslForm> InDecls,
		TArray<FDslForm> OutDecls,
		TArray<FDslForm> ParamDecls,
		TArray<FString> DeterminingKeys);

	using FPropertyTypeHook = TFunction<bool(const FProperty& Property, FDslForm& OutForm)>;
	NIAGARADSLTOOLSET_API FDslForm PropertyTypeForm(const FProperty& Property, const FPropertyTypeHook& DialectHook = nullptr);
}
