using UnrealBuildTool;

public class NeonDistrict : ModuleRules
{
	public NeonDistrict(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		bUseUnity = false; // Compiles every file by itself. Lumped together, equal names in different files clash.
		PrivateDependencyModuleNames.AddRange(new string[] {
			"AnimGraphRuntime", "ApplicationCore", "AudioMixer", "ChaosVehicles", "ChaosVehiclesCore", "Chaos", "Core", "CoreUObject", "DeveloperSettings", "Engine", "EnhancedInput",
			"InputCore", "Json", "PhysicsCore", "RHI", "RenderCore", "Slate", "SlateCore", "UMG" });
		if (Target.Platform == UnrealTargetPlatform.Mac)
		{
			PublicFrameworks.Add("CoreGraphics");
		}
	}
}
