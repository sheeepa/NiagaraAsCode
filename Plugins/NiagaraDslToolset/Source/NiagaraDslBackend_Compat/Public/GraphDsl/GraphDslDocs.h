#pragma once

#include "CoreMinimal.h"

namespace UE::GraphDsl
{
	class IGraphDslDomain;

	NIAGARADSLTOOLSET_API const FString& GetCommonGrammarDocs();
	NIAGARADSLTOOLSET_API FString DialectDocsFor(const IGraphDslDomain& Domain);
}
