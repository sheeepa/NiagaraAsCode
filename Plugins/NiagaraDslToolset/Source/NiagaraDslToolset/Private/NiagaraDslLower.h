#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/DslForm.h"
#include "GraphDsl/GraphDslDomain.h"
#include "GraphDsl/GraphDslError.h"

class UNiagaraEmitter;
class UNiagaraSystem;

namespace UE::GraphDsl::NiagaraDsl
{
	/**
	 * Applies a full or scoped Niagara DSL document onto System.
	 * Uses upsert semantics for omitted top-level entries, skips unchanged sibling emitters,
	 * protects inherited modules/renderers and opaque forms, and marks bOutEmitterListChanged
	 * so open Niagara Editor ViewModels can be safely refreshed.
	 */
	bool LowerSystem(
		UNiagaraSystem& System,
		const FString& Scope,
		const TArray<FDslForm>& Forms,
		bool& bOutEmitterListChanged,
		TArray<FString>& OutWarnings,
		FGraphDslError& OutError);

	/** Applies a single top-level entry (`system`, `scratch-pad`, or `emitter`) via GraphDsl's LowerEntry fast path. */
	EGraphDslOpResult LowerSingleEntry(
		UNiagaraSystem& System,
		const FGraphDslOpContext& Ctx,
		const FDslForm& EntryForm,
		bool& bOutEmitterListChanged,
		TArray<FString>& OutWarnings,
		FGraphDslError& OutError);

	/** Deletes a tombstoned emitter or scratch-pad entry. */
	EGraphDslDeleteEntry DeleteSingleEntry(
		UNiagaraSystem& System,
		const FString& Scope,
		const FString& Head,
		const FString& Name,
		bool& bOutEmitterListChanged,
		FGraphDslError& OutError);

	/** Applies a standalone (emitter ...) DSL document directly onto a standalone UNiagaraEmitter asset in place. */
	bool LowerStandaloneEmitter(
		UNiagaraEmitter& Emitter,
		const FString& Scope,
		const TArray<FDslForm>& Forms,
		TArray<FString>& OutWarnings,
		FGraphDslError& OutError);
}
