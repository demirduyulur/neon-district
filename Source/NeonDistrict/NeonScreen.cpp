#include "NeonScreen.h"

#include <CoreGraphics/CoreGraphics.h>

FNeonScreen FNeonScreen::Read()
{
	FNeonScreen Screen;
	if (CGDisplayModeRef Mode = CGDisplayCopyDisplayMode(CGMainDisplayID()))
	{
		Screen.Width = static_cast<int32>(CGDisplayModeGetPixelWidth(Mode));
		Screen.Height = static_cast<int32>(CGDisplayModeGetPixelHeight(Mode));
		Screen.Hz = FMath::RoundToInt(CGDisplayModeGetRefreshRate(Mode));
		CGDisplayModeRelease(Mode);
	}
	return Screen;
}
