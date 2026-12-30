#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/DslForm.h"
#include "GraphDsl/GraphDslError.h"

class UNiagaraEmitter;
class UNiagaraSystem;

namespace UE::GraphDsl::NiagaraDsl
{
	/**
	 * Decompiles a UNiagaraSystem (or single Scope: "" / "system" / "scratch-pad/<Name>" / "emitter/<Name>")
	 * into canonical S-expression FDslForms.
	 */
	bool RaiseSystem(
		UNiagaraSystem& System,
		const FString& Scope,
		TArray<FDslForm>& OutForms,
		FGraphDslError& OutError);

	/** Decompiles only one emitter handle by name into a single (emitter `Name` ...) form. */
	bool RaiseSingleEmitter(
		UNiagaraSystem& System,
		FName EmitterName,
		FDslForm& OutForm,
		FGraphDslError& OutError);

	/** Decompiles a standalone UNiagaraEmitter asset into canonical (emitter ...) (plus emitter scratch-pads). */
	bool RaiseStandaloneEmitter(
		UNiagaraEmitter& Emitter,
		const FString& Scope,
		TArray<FDslForm>& OutForms,
		FGraphDslError& OutError);
}
