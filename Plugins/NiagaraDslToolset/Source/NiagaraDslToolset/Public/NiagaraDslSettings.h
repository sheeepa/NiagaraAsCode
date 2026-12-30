#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"

#include "NiagaraDslSettings.generated.h"

/**
 * Project settings controlling Git-friendly .ndsl disk mirroring and optional reverse file-watching
 * for UNiagaraSystem, UNiagaraEmitter, and UNiagaraScript assets.
 */
UCLASS(Config = Editor, DefaultConfig, meta = (DisplayName = "Niagara DSL"))
class NIAGARADSLTOOLSET_API UNiagaraDslSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UNiagaraDslSettings();

	/** Project-relative (or absolute) root folder where mirrored .ndsl files are written for Git review. */
	UPROPERTY(Config, EditAnywhere, Category = "Disk Sync")
	FString MirrorRootDir = TEXT("NiagaraDsl");

	/**
	 * When enabled, saving any UNiagaraSystem, UNiagaraEmitter, or UNiagaraScript in Unreal Editor
	 * automatically updates its mirrored .ndsl text file on disk so Git diffs stay up to date.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Disk Sync")
	bool bAutoExportOnAssetSave = true;

	/**
	 * When enabled, editing and saving a .ndsl file under MirrorRootDir (e.g. in VS Code or after
	 * git checkout) automatically re-imports the change into the corresponding Unreal Niagara asset
	 * transactionally with compile rollback.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Disk Sync")
	bool bAutoImportOnDiskChange = false;

	/** Content path prefixes excluded from automatic on-save export and batch folder sync (e.g. /Game/Tests). */
	UPROPERTY(Config, EditAnywhere, Category = "Disk Sync")
	TArray<FString> ExcludedContentPrefixes;

	/**
	 * On UE 5.3-5.8 (where Epic's built-in UE 5.9 MCP plugin is unavailable), automatically start
	 * NiagaraAsCode's embedded Streamable HTTP MCP server when running interactive Unreal Editor.
	 * Ignored on UE 5.9+ (which uses Unreal's native ModelContextProtocol plugin).
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Embedded MCP (UE 5.3-5.8)")
	bool bAutoStartEmbeddedMcpServer = true;

	/** Default HTTP port for the embedded UE 5.3-5.8 MCP server (overridden by -ModelContextProtocolPort= or -NiagaraDslMcpPort=). */
	UPROPERTY(Config, EditAnywhere, Category = "Embedded MCP (UE 5.3-5.8)", meta = (ClampMin = "1024", ClampMax = "65535"))
	int32 EmbeddedMcpPort = 8000;

	/** HTTP route path for the embedded UE 5.3-5.8 MCP server (default "/mcp", matching UE 5.9). */
	UPROPERTY(Config, EditAnywhere, Category = "Embedded MCP (UE 5.3-5.8)")
	FString EmbeddedMcpPath = TEXT("/mcp");

	virtual FName GetContainerName() const override { return FName(TEXT("Project")); }
	virtual FName GetCategoryName() const override { return FName(TEXT("Plugins")); }
	virtual FName GetSectionName() const override { return FName(TEXT("NiagaraDsl")); }

#if WITH_EDITOR
	virtual FText GetSectionText() const override;
	virtual FText GetSectionDescription() const override;
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif
};
