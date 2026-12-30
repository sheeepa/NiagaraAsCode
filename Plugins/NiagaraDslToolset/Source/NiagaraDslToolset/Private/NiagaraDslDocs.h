#pragma once

#include "CoreMinimal.h"

namespace UE::GraphDsl::NiagaraDsl
{
	/** Canonical top-level sentinel name for the unique (system `$system` ...) container. */
	inline constexpr const TCHAR* SystemContainerName = TEXT("$system");

	/** Dialect reference concatenated after GraphDsl common grammar in Docs(). */
	const FString& UsageDocs();
}
