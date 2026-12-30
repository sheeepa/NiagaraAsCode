#pragma once

#include "CoreMinimal.h"

namespace UE::GraphDsl
{
	struct FGraphDslDomainInfo;

	NIAGARADSLTOOLSET_API bool ValidateDomainVocabulary(const FGraphDslDomainInfo& Info, FString& OutError);
}
