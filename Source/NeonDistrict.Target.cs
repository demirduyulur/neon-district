using UnrealBuildTool;

public class NeonDistrictTarget : TargetRules
{
	public NeonDistrictTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("NeonDistrict");
	}
}
