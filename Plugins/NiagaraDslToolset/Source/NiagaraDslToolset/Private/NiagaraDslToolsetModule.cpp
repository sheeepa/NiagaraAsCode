#include "Modules/ModuleManager.h"

#include "GraphDsl/GraphDslVocabulary.h"
#include "NiagaraDslDiskSync.h"
#include "NiagaraDslDomain.h"
#include "NiagaraDslNiagaraBridge.h"
#include "NiagaraDslToolset.h"
#include "ToolsetRegistry/UToolsetRegistry.h"

class FNiagaraDslToolsetModule final : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		FModuleManager::Get().LoadModuleChecked(TEXT("GraphDsl"));
		FModuleManager::Get().LoadModuleChecked(TEXT("ToolsetRegistry"));

		if (!GIsEditor)
		{
			return;
		}

		FString VocabError;
		if (!UE::GraphDsl::ValidateDomainVocabulary(UE::GraphDsl::NiagaraDsl::FNiagaraDslDomain::Get().GetInfo(), VocabError))
		{
			UE_LOG(LogNiagaraDsl, Error, TEXT("NiagaraDslToolset vocabulary validation failed: %s"), *VocabError);
			return;
		}

		UToolsetRegistry::RegisterToolsetClass(UNiagaraDslToolset::StaticClass());
		UE::GraphDsl::NiagaraDsl::FNiagaraDslDiskSync::Get().Initialize();
		bRegistered = true;
		UE_LOG(LogNiagaraDsl, Log, TEXT("NiagaraDslToolset registered with FToolsetRegistry (GraphDsl domain 'niagara')."));
	}

	virtual void ShutdownModule() override
	{
		UE::GraphDsl::NiagaraDsl::FNiagaraDslDiskSync::Get().Shutdown();
		if (bRegistered)
		{
			UToolsetRegistry::UnregisterToolsetClass(UNiagaraDslToolset::StaticClass());
			bRegistered = false;
		}
	}

private:
	bool bRegistered = false;
};

IMPLEMENT_MODULE(FNiagaraDslToolsetModule, NiagaraDslToolset)
