using UnrealBuildTool;

public class NeonDistrict : ModuleRules
{
	public NeonDistrict(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrivateDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "DeveloperSettings", "Engine", "InputCore", "RHI" });
		PublicFrameworks.Add("CoreGraphics");
	}
}
