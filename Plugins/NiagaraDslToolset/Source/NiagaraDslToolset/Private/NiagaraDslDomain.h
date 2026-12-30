#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/GraphDslDomainBase.h"
#include "NiagaraSystem.h"

namespace UE::GraphDsl::NiagaraDsl
{
	struct FNiagaraDslMutationScratch
	{
		TArray<FString> Warnings;
		int32 BaselineCompileErrors = 0;
		bool bEmitterListChanged = false;
	};

	/**
	 * Graph DSL domain adapter for Unreal Engine UNiagaraSystem, standalone UNiagaraEmitter,
	 * and standalone UNiagaraScript (Module / DynamicInput / Function) assets.
	 * Plugs directly into UE::GraphDsl::FGraphDslService for canonical Read, transactional Write/Edit,
	 * per-entry LowerEntry fast path, tombstone DeleteEntry, synchronous compile verification,
	 * and multi-kind Schema introspection.
	 */
	class FNiagaraDslDomain final : public TGraphDslDomainBase<UObject, FNiagaraDslMutationScratch>
	{
	public:
		static FNiagaraDslDomain& Get();

		//~ Begin IGraphDslDomain interface
		virtual const FGraphDslDomainInfo& GetInfo() const override;
		virtual bool Raise(UObject* Asset, const FString& Scope, TArray<FDslForm>& OutForms, FGraphDslError& OutError) override;
		virtual bool Lower(UObject* Asset, const FString& Scope, const TArray<FDslForm>& Forms, TArray<FString>& OutWarnings, FGraphDslError& OutError) override;
		virtual EGraphDslOpResult LowerEntry(UObject* Asset, const FGraphDslOpContext& Ctx, const FDslForm& EntryForm, TArray<FString>& OutWarnings, FGraphDslError& OutError) override;
		virtual EGraphDslDeleteEntry DeleteEntry(UObject* Asset, const FString& Scope, const FString& Head, const FString& Name, FGraphDslError& OutError) override;
		virtual bool VerifyAfterMutation(UObject* Asset, const FString& Scope, FGraphDslError& OutError) override;
		virtual bool GetNodeSchema(UObject* Asset, const FString& NodeType, FGraphDslNodeSchema& OutSchema, FGraphDslError& OutError) const override;
		//~ End IGraphDslDomain interface

	protected:
		virtual void OnBeginMutation(UObject* Asset, const FString& Scope) override;
		virtual void OnEndMutation(UObject* Asset, const FString& Scope, bool bSuccess, FNiagaraDslMutationScratch* Scratch) override;

	private:
		FNiagaraDslDomain();
		FGraphDslDomainInfo Info;
	};
}
