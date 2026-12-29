#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "NeonFrameRecorder.h"
#include "NeonScreen.h"

#include "NeonHUD.generated.h"

/** The overlay with frame rate, frame times and memory. Red means a limit or a target is missed. */
UCLASS()
class ANeonHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;
	void ToggleOverlay() { bShowOverlay = !bShowOverlay; }
	bool IsOverlayShown() const { return bShowOverlay; }

private:
	bool bShowOverlay = true;
	double NextRefresh = 0;
	FNeonFrameStats Stats;
	FNeonFrame Frame;
	FNeonScreen Screen;
	bool bHasOtherMode = false;
};
