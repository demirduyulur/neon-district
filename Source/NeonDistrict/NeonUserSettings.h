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

	/** Switches the screen to a mode. For a benchmark it lifts the frame cap and doesn't save the choice. */
	void ApplyMode(const FNeonMode& NewMode, bool bForBenchmark);
};
