#include "NeonUserSettings.h"

#include "NeonSettings.h"

UNeonUserSettings* UNeonUserSettings::Get()
{
	return CastChecked<UNeonUserSettings>(GetGameUserSettings());
}

void UNeonUserSettings::ApplyMode(const FNeonMode& NewMode, bool bForBenchmark)
{
	SetScreenResolution(FIntPoint(NewMode.Width, NewMode.Height));
	SetFullscreenMode(EWindowMode::Fullscreen);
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
