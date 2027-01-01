#include "NeonScreen.h"

#if PLATFORM_MAC
#include <CoreGraphics/CoreGraphics.h>
#elif PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#endif

FNeonScreen FNeonScreen::Read()
{
	FNeonScreen Screen;
#if PLATFORM_MAC
	if (CGDisplayModeRef Mode = CGDisplayCopyDisplayMode(CGMainDisplayID()))
	{
		Screen.Width = static_cast<int32>(CGDisplayModeGetPixelWidth(Mode));
		Screen.Height = static_cast<int32>(CGDisplayModeGetPixelHeight(Mode));
		Screen.Hz = FMath::RoundToInt(CGDisplayModeGetRefreshRate(Mode));
		CGDisplayModeRelease(Mode);
	}
#elif PLATFORM_WINDOWS
	DEVMODEW Mode = {};
	Mode.dmSize = sizeof(Mode);
	if (::EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &Mode))
	{
		Screen.Width = static_cast<int32>(Mode.dmPelsWidth);
		Screen.Height = static_cast<int32>(Mode.dmPelsHeight);
		// 0 and 1 mean "the default of the screen", so Windows doesn't say.
		Screen.Hz = Mode.dmDisplayFrequency > 1 ? static_cast<int32>(Mode.dmDisplayFrequency) : 0;
	}
#endif
	return Screen;
}

#if PLATFORM_WINDOWS
#include "Windows/HideWindowsPlatformTypes.h"
#endif
