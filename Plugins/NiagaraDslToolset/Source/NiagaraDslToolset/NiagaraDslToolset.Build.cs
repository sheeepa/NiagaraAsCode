using UnrealBuildTool;

public class NiagaraDslToolset : ModuleRules
{
	public NiagaraDslToolset(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"GraphDsl",
			"ToolsetRegistry",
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
			"Slate",
			"SlateCore",
			"ToolsetCore",
			"UnrealEd",
		});
	}
}
