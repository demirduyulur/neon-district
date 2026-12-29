#include "NeonUserSettings.h"

#include "NeonSettings.h"

UNeonUserSettings* UNeonUserSettings::Get()
{
	return CastChecked<UNeonUserSettings>(GetGameUserSettings());
}

void UNeonUserSettings::ApplyMode(const FNeonMode& NewMode, bool bForBenchmark)
{
	// The full screen of macOS, at the resolution and refresh rate of the desktop. Unreal's exclusive full screen switched
	// a 180 Hz screen to 50 Hz, moved the picture down by the height of the menu bar and ended macOS's Game Mode.
	SetFullscreenMode(EWindowMode::WindowedFullscreen);
	SetScreenResolution(GetDesktopResolution());
	SetResolutionScaleValueEx(NewMode.ScreenPercentage);
	SetVSyncEnabled(false);
	SetFrameRateLimit(bForBenchmark ? 0 : NewMode.FrameCap);

	if (bForBenchmark)
	{
		ApplyResolutionSettings(false);
		ApplyNonResolutionSettings();
	}
	else
	{
		Mode = NewMode.Name;
		ApplySettings(false); // also saves
	}
}
