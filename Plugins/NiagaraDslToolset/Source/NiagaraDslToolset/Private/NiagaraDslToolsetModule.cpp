#include "Modules/ModuleManager.h"

#include "NiagaraDslCompat.h"
#include "GraphDsl/GraphDslVocabulary.h"
#include "NiagaraDslDiskSync.h"
#include "NiagaraDslDomain.h"
#include "NiagaraDslNiagaraBridge.h"
#include "NiagaraDslToolset.h"

#if NIAGARA_DSL_USE_NATIVE_GRAPHDSL
#include "ToolsetRegistry/UToolsetRegistry.h"
#else
#include "NiagaraDslMcpServer.h"
#endif

class FNiagaraDslToolsetModule final : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
#if NIAGARA_DSL_USE_NATIVE_GRAPHDSL
		FModuleManager::Get().LoadModuleChecked(TEXT("GraphDsl"));
		FModuleManager::Get().LoadModuleChecked(TEXT("ToolsetRegistry"));
#endif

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

#if NIAGARA_DSL_USE_NATIVE_GRAPHDSL
		UToolsetRegistry::RegisterToolsetClass(UNiagaraDslToolset::StaticClass());
		UE::GraphDsl::NiagaraDsl::FNiagaraDslDiskSync::Get().Initialize();
		bRegistered = true;
		UE_LOG(LogNiagaraDsl, Log, TEXT("NiagaraDslToolset registered with FToolsetRegistry (native UE 5.9 GraphDsl domain 'niagara')."));
#else
		UE::GraphDsl::NiagaraDsl::FNiagaraDslDiskSync::Get().Initialize();
		UE::GraphDsl::NiagaraDsl::FNiagaraDslMcpServer::Get().Initialize();
		bRegistered = true;
		UE_LOG(LogNiagaraDsl, Log, TEXT("NiagaraDslToolset initialized (standalone UE 5.3-5.8 compatibility backend + embedded MCP)."));
#endif
	}

	virtual void ShutdownModule() override
	{
#if !NIAGARA_DSL_USE_NATIVE_GRAPHDSL
		UE::GraphDsl::NiagaraDsl::FNiagaraDslMcpServer::Get().Shutdown();
#endif
		UE::GraphDsl::NiagaraDsl::FNiagaraDslDiskSync::Get().Shutdown();
		if (bRegistered)
		{
#if NIAGARA_DSL_USE_NATIVE_GRAPHDSL
			UToolsetRegistry::UnregisterToolsetClass(UNiagaraDslToolset::StaticClass());
#endif
			bRegistered = false;
		}
	}

private:
	bool bRegistered = false;
};

IMPLEMENT_MODULE(FNiagaraDslToolsetModule, NiagaraDslToolset)
