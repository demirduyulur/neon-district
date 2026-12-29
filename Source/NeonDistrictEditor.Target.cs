using UnrealBuildTool;

public class NeonDistrictEditorTarget : TargetRules
{
	public NeonDistrictEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("NeonDistrict");
	}
}
