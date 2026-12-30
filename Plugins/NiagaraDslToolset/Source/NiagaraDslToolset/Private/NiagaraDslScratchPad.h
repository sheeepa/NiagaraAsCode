#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/DslForm.h"
#include "GraphDsl/GraphDslDomain.h"
#include "NiagaraDslNiagaraBridge.h"

class UNiagaraScript;
class UNiagaraSystem;

namespace UE::GraphDsl::NiagaraDsl::ScratchPad
{
	struct FCollectedScratchPad
	{
		UNiagaraScript* Script = nullptr;
		FString DslName;
	};

	/**
	 * Collects all system- and emitter-private scratch pad scripts owned by or embedded in System
	 * (System.ScratchPadScripts, EmitterData->ScratchPads, EmitterData->ParentScratchPads, and any
	 * private UNiagaraScript subobject referenced by graphs inside System), assigning each unique
	 * script pointer a deterministic, collision-free DSL scratch-pad name.
	 */
	void CollectSystemScratchPads(
		const UNiagaraSystem& System,
		TArray<FCollectedScratchPad>& OutScratchPads);

	/** Finds a scratch pad script by name (with optional "scratch-pad/" prefix) on System or its emitters. */
	UNiagaraScript* FindScratchPadScript(UNiagaraSystem& System, const FString& NameOrRef);

	/** Formats a script reference: returns "scratch-pad/<Name>" for embedded scratch pads, else full object path. */
	FString FormatScriptReference(const UNiagaraSystem* ContextSystem, const UNiagaraScript* Script);

	/** Raises a Scratch Pad UNiagaraScript (Module, DynamicInput, or Function) to a canonical (scratch-pad ...) FDslForm. */
	bool RaiseScratchPadScript(
		const UNiagaraSystem& ContextSystem,
		const UNiagaraScript& Script,
		FDslForm& OutForm,
		FGraphDslError& OutError,
		const FString& OverrideName = FString());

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
