using UnrealBuildTool;

public class NiagaraAsCodeEditorTarget : TargetRules
{
	public NiagaraAsCodeEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("NiagaraAsCode");
	}
}
