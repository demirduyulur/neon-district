#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameUserSettings.h"

#include "NeonUserSettings.generated.h"

struct FNeonMode;

/** The player's own choices. The engine keeps them in GameUserSettings.ini. */
UCLASS(Config = GameUserSettings)
class UNeonUserSettings : public UGameUserSettings
{
	GENERATED_BODY()

public:
	static UNeonUserSettings* Get();

	/** Name of the chosen screen mode. Empty until the first start. */
	UPROPERTY(Config)
	FString Mode;

	/** Volumes from 0 to 1 */
	UPROPERTY(Config)
	float MasterVolume = 0.8f;

	UPROPERTY(Config)
	float MusicVolume = 0.7f;

	UPROPERTY(Config)
	float EffectsVolume = 0.85f;

	/** 1 is normal, from 0.2 to 3. */
	UPROPERTY(Config)
	float MouseSensitivity = 1;

	/** 1 is normal, from 0.2 to 3. */
	UPROPERTY(Config)
	float StickSensitivity = 1;

	/** Mouse or stick away from you looks down. */
	UPROPERTY(Config)
	bool bInvertY = false;

	UPROPERTY(Config)
	bool bSubtitles = true;

	/** 0 none, 1 normal */
	UPROPERTY(Config)
	float CameraShake = 1;

	/** 0 dark, 0.5 normal, 1 bright */
	UPROPERTY(Config)
	float Brightness = 0.5f;

	/** The overlay with frame rate and memory */
	UPROPERTY(Config)
	bool bFrameOverlay = false;

	/** Switches to a mode. For a benchmark it lifts the frame cap and doesn't save the choice. */
	void ApplyMode(const FNeonMode& NewMode, bool bForBenchmark);

	/** Brightness and volumes take effect. The rest is read by whoever needs it, every frame. */
	void ApplyChoices(const UObject* WorldContext);
	/** Everything back to normal except the screen mode. */
	void ResetChoices();

	virtual void ApplyNonResolutionSettings() override;

private:
	void ApplyBrightness() const;
};
