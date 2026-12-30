#pragma once

#include "CoreMinimal.h"
#include "GraphDsl/GraphDslDomain.h"
#include "Templates/Casts.h"
#include "UObject/ObjectKey.h"
#include "UObject/WeakObjectPtr.h"

namespace UE::GraphDsl
{
	template <typename TAsset, typename TScratch>
	class TGraphDslDomainBase : public IGraphDslDomain
	{
	public:
		virtual void BeginMutation(UObject* Asset, const FString& Scope) override
		{
			if (Asset == nullptr)
			{
				return;
			}
			MutationScratch.Add(FObjectKey(Asset), TScratch());
			OnBeginMutation(AsAsset(Asset), Scope);
		}

		virtual void EndMutation(UObject* Asset, const FString& Scope, bool bSuccess) override
		{
			if (Asset == nullptr)
			{
				return;
			}
			TScratch Scratch;
			const bool bHadScratch = MutationScratch.RemoveAndCopyValue(FObjectKey(Asset), Scratch);
			OnEndMutation(AsAsset(Asset), Scope, bSuccess, bHadScratch ? &Scratch : nullptr);
		}

		virtual void TakeMutationWarnings(UObject* Asset, TArray<FString>& OutWarnings) override
		{
			if (TScratch* Scratch = Asset ? MutationScratch.Find(FObjectKey(Asset)) : nullptr)
			{
				OutWarnings.Append(Scratch->Warnings);
				Scratch->Warnings.Reset();
			}
		}

	protected:
		TAsset* AsAsset(UObject* Asset) const
		{
			return Cast<TAsset>(Asset);
		}

		TScratch& ScratchFor(const UObject* Asset)
		{
			return MutationScratch.FindOrAdd(FObjectKey(Asset));
		}

		TScratch* FindScratch(const UObject* Asset)
		{
			return MutationScratch.Find(FObjectKey(Asset));
		}

		void AddOpWarning(const UObject* Asset, FString Warning)
		{
			ScratchFor(Asset).Warnings.Add(MoveTemp(Warning));
		}

		virtual void OnBeginMutation(TAsset* Asset, const FString& Scope) {}

		virtual void OnEndMutation(TAsset* Asset, const FString& Scope, bool bSuccess, TScratch* Scratch) {}

	private:
		TMap<FObjectKey, TScratch> MutationScratch;
	};
}
