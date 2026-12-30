#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/DslForm.h"
#include "GraphDsl/GraphDslDomain.h"
#include "NiagaraDslNiagaraBridge.h"

struct FNiagaraEmitterHandle;
class UNiagaraSystem;

namespace UE::GraphDsl::NiagaraDsl::Stateless
{
	/** Raises a UE 5.9 Stateless / Lightweight emitter to a canonical (emitter `Name` :mode "Stateless" ...) form. */
	bool RaiseStatelessEmitter(
		const UNiagaraSystem& System,
		const FNiagaraEmitterHandle& Handle,
		FDslForm& OutForm,
		FGraphDslError& OutError);

	/** Creates or updates a Stateless / Lightweight emitter from a (emitter `Name` :mode "Stateless" ...) form. */
	bool LowerStatelessEmitter(
		Bridge::FScopedNiagaraEditSession& Session,
		UNiagaraSystem& System,
		FNiagaraEmitterHandle& Handle,
		const FDslForm& EmitterForm,
		int32 SectionStart,
		FGraphDslError& OutError);
}
