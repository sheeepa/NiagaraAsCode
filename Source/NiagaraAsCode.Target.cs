using UnrealBuildTool;

public class NiagaraAsCodeTarget : TargetRules
{
	public NiagaraAsCodeTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("NiagaraAsCode");
	}
}
