using System.IO;
using EpicGames.Core;
using UnrealBuildTool;

public class NiagaraDslToolset : ModuleRules
{
	public NiagaraDslToolset(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		bool bHasGraphDsl = File.Exists(Path.Combine(EngineDirectory, "Plugins", "Experimental", "GraphDsl", "GraphDsl.uplugin"));
		bool bHasToolsetRegistry = File.Exists(Path.Combine(EngineDirectory, "Plugins", "Experimental", "ToolsetRegistry", "ToolsetRegistry.uplugin"));
		bool bHasToolsetCore = Directory.Exists(Path.Combine(EngineDirectory, "Source", "Runtime", "ToolsetCore"));
		bool bUseNativeGraphDsl = bHasGraphDsl && bHasToolsetRegistry && bHasToolsetCore;

		bool bHasNiagaraStateless =
			File.Exists(Path.Combine(EngineDirectory, "Plugins", "FX", "Niagara", "Source", "Niagara", "Classes", "NiagaraEmitterBase.h")) &&
			File.Exists(Path.Combine(EngineDirectory, "Plugins", "FX", "Niagara", "Source", "Niagara", "Public", "Stateless", "NiagaraStatelessDistribution.h"));

		bool bHasNiagaraExternalEdit =
			File.Exists(Path.Combine(EngineDirectory, "Plugins", "FX", "Niagara", "Source", "NiagaraEditor", "Public", "NiagaraExternalSystemEditorUtilities.h"));

		bool bHasNiagaraDataChannelAsset =
			File.Exists(Path.Combine(EngineDirectory, "Plugins", "FX", "Niagara", "Source", "Niagara", "Public", "NiagaraDataChannelAsset.h")) &&
			File.Exists(Path.Combine(EngineDirectory, "Plugins", "FX", "Niagara", "Source", "Niagara", "Public", "NiagaraDataChannelVariable.h"));

		PublicDefinitions.Add("NIAGARA_DSL_USE_NATIVE_GRAPHDSL=" + (bUseNativeGraphDsl ? "1" : "0"));
		PublicDefinitions.Add("WITH_NIAGARA_STATELESS=" + (bHasNiagaraStateless ? "1" : "0"));
		PublicDefinitions.Add("WITH_NIAGARA_EXTERNAL_EDIT=" + (bHasNiagaraExternalEdit ? "1" : "0"));
		PublicDefinitions.Add("WITH_NIAGARA_DATA_CHANNEL_ASSET=" + (bHasNiagaraDataChannelAsset ? "1" : "0"));

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"AssetRegistry",
			"AssetTools",
			"DeveloperSettings",
			"DirectoryWatcher",
			"InputCore",
			"Json",
			"JsonUtilities",
			"Niagara",
			"NiagaraCore",
			"NiagaraEditor",
			"NiagaraShader",
			"Projects",
			"RenderCore",
			"Sequencer",
			"Slate",
			"SlateCore",
			"UnrealEd",
		});

		if (bUseNativeGraphDsl)
		{
			PublicDependencyModuleNames.AddRange(new string[]
			{
				"GraphDsl",
				"ToolsetRegistry",
			});

			PrivateDependencyModuleNames.Add("ToolsetCore");

			ConditionalAddModuleDirectory(new DirectoryReference(Path.Combine(PluginDirectory, "Source", "NiagaraDslBackend_UE59")));
		}
		else
		{
			PrivateDependencyModuleNames.Add("HTTPServer");

			ConditionalAddModuleDirectory(new DirectoryReference(Path.Combine(PluginDirectory, "Source", "NiagaraDslBackend_Compat")));
		}
	}
}
