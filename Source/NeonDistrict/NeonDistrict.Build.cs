using UnrealBuildTool;

public class NeonDistrict : ModuleRules
{
	public NeonDistrict(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrivateDependencyModuleNames.AddRange(new string[] {
			"AnimGraphRuntime", "ApplicationCore", "AudioMixer", "ChaosVehicles", "Core", "CoreUObject", "DeveloperSettings", "Engine", "EnhancedInput",
			"InputCore", "Json", "PhysicsCore", "RHI", "RenderCore", "Slate", "SlateCore", "UMG" });
		PublicFrameworks.Add("CoreGraphics");
	}
}
