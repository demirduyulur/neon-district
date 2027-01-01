#pragma once

#include "CoreMinimal.h"

/** What the system says about the main screen right now. */
struct FNeonScreen
{
	int32 Width = 0; // in real pixels, also if the system scales the desktop
	int32 Height = 0;
	int32 Hz = 0; // 0 if the system doesn't say

	static FNeonScreen Read();
};
