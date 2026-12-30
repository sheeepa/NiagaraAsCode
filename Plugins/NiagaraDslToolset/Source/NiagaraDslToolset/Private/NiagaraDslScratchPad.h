#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/DslForm.h"
#include "GraphDsl/GraphDslDomain.h"
#include "NiagaraDslNiagaraBridge.h"

class UNiagaraScript;
class UNiagaraSystem;

namespace UE::GraphDsl::NiagaraDsl::ScratchPad
{
	/** Finds a scratch pad script by name (with optional "scratch-pad/" prefix) on System or its emitters. */
	UNiagaraScript* FindScratchPadScript(UNiagaraSystem& System, const FString& NameOrRef);

	/** Formats a script reference: returns "scratch-pad/<Name>" for embedded scratch pads, else full object path. */
	FString FormatScriptReference(const UNiagaraSystem* ContextSystem, const UNiagaraScript* Script);

	/** Raises a Scratch Pad UNiagaraScript (Module, DynamicInput, or Function) to a canonical (scratch-pad ...) FDslForm. */
	bool RaiseScratchPadScript(
		const UNiagaraSystem& ContextSystem,
		const UNiagaraScript& Script,
		FDslForm& OutForm,
		FGraphDslError& OutError);

	/** Creates or updates a Scratch Pad UNiagaraScript from a (scratch-pad ...) FDslForm transactionally. */
	bool LowerScratchPadScript(
		Bridge::FScopedNiagaraEditSession& Session,
		UNiagaraSystem& System,
		const FDslForm& Form,
		FGraphDslError& OutError);

	/** Deletes a System Scratch Pad script via UNiagaraScratchPadViewModel. */
	EGraphDslDeleteEntry DeleteScratchPadScript(
		Bridge::FScopedNiagaraEditSession& Session,
		UNiagaraSystem& System,
		const FString& Name,
		FGraphDslError& OutError);

	/** Raises a standalone UNiagaraScript asset (Module, DynamicInput, or Function) to a canonical (script ...) FDslForm. */
	bool RaiseStandaloneScript(
		const UNiagaraScript& Script,
		FDslForm& OutForm,
		FGraphDslError& OutError);

	/** Updates a standalone UNiagaraScript asset from a (script ...) FDslForm transactionally. */
	bool LowerStandaloneScript(
		UNiagaraScript& Script,
		const FDslForm& Form,
		FGraphDslError& OutError);
}
