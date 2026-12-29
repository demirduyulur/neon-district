#include "NeonUserSettings.h"

#include "Engine/Engine.h"
#include "NeonAudio.h"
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

void UNeonUserSettings::ApplyNonResolutionSettings()
{
	Super::ApplyNonResolutionSettings();
	ApplyBrightness();
}

void UNeonUserSettings::ApplyBrightness() const
{
	// The engine's own gamma is 2.2. A higher one lifts the dark parts and leaves black and white alone.
	if (GEngine)
	{
		GEngine->DisplayGamma = 2.2f + (FMath::Clamp(Brightness, 0.0f, 1.0f) - 0.5f) * 1.2f;
	}
}

void UNeonUserSettings::ApplyChoices(const UObject* WorldContext)
{
	ApplyBrightness();
	if (UNeonAudio* Audio = UNeonAudio::Get(WorldContext))
	{
		Audio->SetMasterVolume(MasterVolume);
		Audio->SetMusicVolume(MusicVolume);
		Audio->SetEffectsVolume(EffectsVolume);
	}
}

void UNeonUserSettings::ResetChoices()
{
	MasterVolume = 0.8f;
	MusicVolume = 0.7f;
	EffectsVolume = 0.85f;
	MouseSensitivity = 1;
	StickSensitivity = 1;
	bInvertY = false;
	bSubtitles = true;
	CameraShake = 1;
	Brightness = 0.5f;
	bFrameOverlay = false;
}
