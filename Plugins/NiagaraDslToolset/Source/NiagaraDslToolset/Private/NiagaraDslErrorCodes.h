#pragma once

#include "CoreMinimal.h"

namespace UE::GraphDsl::NiagaraDsl::ErrorCodes
{
	inline const FName InvalidAsset = FName(TEXT("invalid-asset"));
	inline const FName InvalidScope = FName(TEXT("invalid-scope"));
	inline const FName InvalidForm = FName(TEXT("invalid-form"));
	inline const FName InvalidValue = FName(TEXT("invalid-value"));
	inline const FName InvalidType = FName(TEXT("invalid-type"));
	inline const FName ReservedEmitterName = FName(TEXT("reserved-emitter-name"));
	inline const FName DuplicateName = FName(TEXT("duplicate-name"));
	inline const FName UnknownScript = FName(TEXT("unknown-script"));
	inline const FName AmbiguousScript = FName(TEXT("ambiguous-script"));
	inline const FName UnknownStage = FName(TEXT("unknown-stage"));
	inline const FName UnknownInput = FName(TEXT("unknown-input"));
	inline const FName UnknownProperty = FName(TEXT("unknown-property"));
	inline const FName UnknownClass = FName(TEXT("unknown-class"));
	inline const FName InheritedImmutable = FName(TEXT("inherited-immutable"));
	inline const FName OpaqueImmutable = FName(TEXT("opaque-immutable"));
	inline const FName StatelessUnsupported = FName(TEXT("stateless-unsupported"));
	inline const FName CompileFailed = FName(TEXT("compile-failed"));
	inline const FName CreateFailed = FName(TEXT("create-failed"));
	inline const FName UnknownSchemaTarget = FName(TEXT("unknown-schema-target"));
}
