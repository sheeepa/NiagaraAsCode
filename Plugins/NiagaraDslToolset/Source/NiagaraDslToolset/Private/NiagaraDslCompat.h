#pragma once

#include "CoreMinimal.h"
#include "Runtime/Launch/Resources/Version.h"
#include "UObject/Stack.h"

#if (ENGINE_MAJOR_VERSION > 5) || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 8)
#include "Kismet/KismetSystemLibrary.h"
#endif

#ifndef NIAGARA_DSL_USE_NATIVE_GRAPHDSL
#define NIAGARA_DSL_USE_NATIVE_GRAPHDSL 0
#endif

#ifndef WITH_NIAGARA_STATELESS
#define WITH_NIAGARA_STATELESS 0
#endif

#ifndef WITH_NIAGARA_EXTERNAL_EDIT
#define WITH_NIAGARA_EXTERNAL_EDIT 0
#endif

#ifndef WITH_NIAGARA_DATA_CHANNEL_ASSET
#define WITH_NIAGARA_DATA_CHANNEL_ASSET 0
#endif

#define NIAGARA_DSL_UE_VERSION_AT_LEAST(Major, Minor) \
	((ENGINE_MAJOR_VERSION > (Major)) || (ENGINE_MAJOR_VERSION == (Major) && ENGINE_MINOR_VERSION >= (Minor)))

namespace UE::GraphDsl::NiagaraDsl::Compat
{
	/**
	 * Thread-local error capture scope used by the UE 5.3-5.8 embedded MCP server so that
	 * tool calls returning via RaiseScriptError report exact isError=true diagnostics.
	 */
	struct FScopedScriptErrorCapture
	{
		FString* PreviousTarget = nullptr;
		FString CapturedError;

		static FString*& ActiveTarget()
		{
			static thread_local FString* Target = nullptr;
			return Target;
		}

		FScopedScriptErrorCapture()
		{
			PreviousTarget = ActiveTarget();
			ActiveTarget() = &CapturedError;
		}

		~FScopedScriptErrorCapture()
		{
			ActiveTarget() = PreviousTarget;
		}

		FScopedScriptErrorCapture(const FScopedScriptErrorCapture&) = delete;
		FScopedScriptErrorCapture& operator=(const FScopedScriptErrorCapture&) = delete;

		bool HasError() const { return !CapturedError.IsEmpty(); }
	};

	/**
	 * Cross-version equivalent of UE 5.8+'s UKismetSystemLibrary::RaiseScriptError.
	 * In UE 5.3 RaiseScriptError does not exist, and in UE 5.7 it is not ENGINE_API exported.
	 */
	inline void RaiseScriptError(const FString& ErrorMessage)
	{
		if (FString* Capture = FScopedScriptErrorCapture::ActiveTarget())
		{
			if (Capture->IsEmpty())
			{
				*Capture = ErrorMessage;
			}
			else
			{
				*Capture += TEXT("\n") + ErrorMessage;
			}
			return;
		}

#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 8)
		UKismetSystemLibrary::RaiseScriptError(ErrorMessage);
#else
		if (FFrame::GetThreadLocalTopStackFrame() != nullptr)
		{
			FFrame::KismetExecutionMessage(*ErrorMessage, ELogVerbosity::Error);
		}
		else
		{
			UE_LOG(LogTemp, Error, TEXT("NiagaraDsl script error: %s"), *ErrorMessage);
		}
#endif
	}

	template <typename TArrayType>
	inline auto PopNoShrink(TArrayType& Array)
	{
#if NIAGARA_DSL_UE_VERSION_AT_LEAST(5, 4)
		return Array.Pop(EAllowShrinking::No);
#else
		return Array.Pop(/*bAllowShrinking=*/false);
#endif
	}
}
