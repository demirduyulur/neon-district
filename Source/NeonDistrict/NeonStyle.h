#pragma once

#include "CoreMinimal.h"
#include "Fonts/SlateFontInfo.h"
#include "InputCoreTypes.h"
#include "Layout/Geometry.h"
#include "Rendering/RenderingCommon.h"
#include "UObject/StrongObjectPtr.h"

class FSlateWindowElementList;
struct FSlateBrush;

/** The icons in /Game/Interface/T_Icons, in the order of Tools/interface/make_pictures.py. White is a plain square, Glow a soft spot. */
enum class ENeonIcon : uint8
{
	White, Glow, Goal, Mission, Enemy, Person, Vehicle, Player,
	Wanted, WantedEmpty, Waypoint, Chevron, Mouse, MouseLeft, MouseRight, MouseWheel,
	Stick, Dpad, DpadUp, DpadDown, DpadLeft, DpadRight, Ring, Disc,
	Check, Lock, Health, Wrench, Clock, Eye, Umbrella, Voice,
	Yen, Menu, View, Lightning, TailLights, Drop, Warning, Parking,
	Count
};

enum class ENeonFont : uint8
{
	/** Rajdhani, for everything that is read */
	Text,
	Strong,
	/** Teko, narrow, for numbers and headlines */
	Head,
	Heavy,
	/** Noto Sans JP, small labels */
	Japanese,
	/** Dela Gothic One, big Japanese signs */
	Poster,
	Count
};

enum class ENeonAlign : uint8
{
	Left,
	Middle,
	Right
};

namespace NeonColor
{
	/** The accent */
	inline const FLinearColor Pink = FLinearColor::FromSRGBColor(FColor(255, 45, 98));
	inline const FLinearColor Cyan = FLinearColor::FromSRGBColor(FColor(64, 226, 255));
	inline const FLinearColor White = FLinearColor::FromSRGBColor(FColor(240, 244, 255));
	inline const FLinearColor Gray = FLinearColor::FromSRGBColor(FColor(156, 168, 196));
	inline const FLinearColor Amber = FLinearColor::FromSRGBColor(FColor(255, 184, 64));
	inline const FLinearColor PoliceRed = FLinearColor::FromSRGBColor(FColor(255, 40, 56));
	inline const FLinearColor PoliceBlue = FLinearColor::FromSRGBColor(FColor(56, 120, 255));
	/** Dark glass */
	inline const FLinearColor Glass = FLinearColor::FromSRGBColor(FColor(7, 9, 20));

	inline FLinearColor Fade(const FLinearColor& Color, float Alpha) { return FLinearColor(Color.R, Color.G, Color.B, Color.A * Alpha); }
}

/** Fonts and pictures that all painters share. Loaded once, kept until the game ends. */
class FNeonStyle
{
public:
	static FNeonStyle& Get();

	/** Size in units of a screen that is 1080 high. */
	FSlateFontInfo GetFont(ENeonFont Font, float Size, int32 Spacing = 0) const;
	const FSlateBrush* GetIcons() const { return Icons.Get(); }
	const FSlateBrush* GetLogo() const { return Logo.Get(); }
	/** Lets go of the assets when the game ends. */
	void Release();

private:
	FNeonStyle();

	TSharedPtr<const FCompositeFont> Fonts[static_cast<int32>(ENeonFont::Count)];
	TSharedPtr<FSlateBrush> Icons;
	TSharedPtr<FSlateBrush> Logo;
	TStrongObjectPtr<UObject> Textures[2];
};

/**
 * Draws the interface. All sizes are in units of a screen that is 1080 high, so the layout is the same on every screen.
 * Slanted edges lean like the rain in this city: Slant units to the right for every unit up.
 * Shapes go into one list of triangles, so a whole HUD costs only a few draw calls. Text lies above the shapes before the last Next().
 */
class FNeonPainter
{
public:
	static constexpr float Height = 1080;
	static constexpr float Slant = 0.2126f; // 12 degrees

	FNeonPainter(const FGeometry& InGeometry, FSlateWindowElementList& InOut, int32 InLayer);
	~FNeonPainter() { Next(); }
	UE_NONCOPYABLE(FNeonPainter)

	/** Everything after this lies above everything before it. */
	void Next();
	int32 GetLayer() const { return Layer; }
	float GetWidth() const { return Width; }
	/** Real pixels per unit */
	float GetPixels() const { return Pixels; }

	/** Multiplies all colors, and moves everything, until the next change. */
	float Alpha = 1;
	FVector2f Move = FVector2f::ZeroVector;

	// Shapes
	void Box(float X, float Y, float W, float H, const FLinearColor& Color);
	/** Colors at the left and right edge, or at the top and bottom. */
	void Gradient(float X, float Y, float W, float H, const FLinearColor& From, const FLinearColor& To, bool bDown = false);
	/** A box that leans. X is the lower left corner. */
	void Slab(float X, float Y, float W, float H, const FLinearColor& Color) { Slab(X, Y, W, H, Color, Color); }
	void Slab(float X, float Y, float W, float H, const FLinearColor& Left, const FLinearColor& Right);
	/** A shape without dents, with smooth edges. */
	void Shape(TConstArrayView<FVector2f> Points, const FLinearColor& Color);
	void Line(const FVector2f& From, const FVector2f& To, float Thickness, const FLinearColor& Color);
	void Line(const FVector2f& From, const FVector2f& To, float Thickness, const FLinearColor& Color, const FLinearColor& ToColor);
	void Lines(TConstArrayView<FVector2f> Points, float Thickness, const FLinearColor& Color, bool bClosed = false);
	/** Degrees clockwise from the top */
	void Arc(const FVector2f& Middle, float Radius, float From, float To, float Thickness, const FLinearColor& Color) { Arc(Middle, Radius, From, To, Thickness, Color, Color); }
	void Arc(const FVector2f& Middle, float Radius, float From, float To, float Thickness, const FLinearColor& Color, const FLinearColor& ToColor);
	void Disc(const FVector2f& Middle, float Radius, const FLinearColor& Color);
	/** A piece of a cake that changes its color from the tip to the rim. */
	void Cone(const FVector2f& Middle, float Radius, float From, float To, const FLinearColor& Tip, const FLinearColor& Rim);
	/** Size is the width of the icon itself, Angle in degrees clockwise. */
	void Icon(ENeonIcon Icon, const FVector2f& Middle, float Size, const FLinearColor& Color, float Angle = 0);
	/** Soft light, or a soft shadow with a dark color, around a box. */
	void Glow(float X, float Y, float W, float H, float Spread, const FLinearColor& Color);
	/** A panel of dark glass with a thin accent line, its right edge leans. */
	void Panel(float X, float Y, float W, float H, const FLinearColor& Accent, float Strength = 1);
	/** A key, a mouse button or a controller button, as large as its Size. Returns how wide it is. X is its left edge, Y its middle. */
	float Key(float X, float Y, const FKey& Button, float Size, const FLinearColor& Color);
	float MeasureKey(const FKey& Button, float Size) const;

	/** Free triangles with another picture, for the map and the logo. Positions are in units. */
	void Picture(const FSlateBrush& Brush, TConstArrayView<FVector2f> Points, TConstArrayView<FVector2f> Uvs, TConstArrayView<FLinearColor> Colors, TConstArrayView<uint32> Indices, bool bLight = false);

	// Text. Y is the line that the letters stand on.
	float Text(float X, float Y, const FString& Words, ENeonFont Font, float Size, const FLinearColor& Color, ENeonAlign Align = ENeonAlign::Left, int32 Spacing = 0);
	/** Text without a panel behind it: a dark edge keeps it readable in front of neon signs. */
	float OutlinedText(float X, float Y, const FString& Words, ENeonFont Font, float Size, const FLinearColor& Color, ENeonAlign Align = ENeonAlign::Left, int32 Spacing = 0);
	/** Letters flicker into place during the first half second. Age is the time since the text appeared. */
	float ArrivingText(float X, float Y, const FString& Words, ENeonFont Font, float Size, const FLinearColor& Color, float Age, ENeonAlign Align = ENeonAlign::Left, int32 Spacing = 0);
	/** Digits that keep their places, so that a running clock doesn't jump. */
	float Digits(float X, float Y, const FString& Words, ENeonFont Font, float Size, const FLinearColor& Color, ENeonAlign Align = ENeonAlign::Left);
	float Measure(const FString& Words, ENeonFont Font, float Size, int32 Spacing = 0) const;
	/** Breaks a text into lines that fit. */
	TArray<FString> Wrap(const FString& Words, ENeonFont Font, float Size, float MaxWidth) const;

	/** Everything outside this box is cut off, until EndClip. */
	void BeginClip(float X, float Y, float W, float H);
	void EndClip();

private:
	uint32 Vertex(const FVector2f& At, const FVector2f& Uv, const FColor& Color);
	FColor Pack(const FLinearColor& Color) const;
	void Strip(TConstArrayView<FVector2f> Points, TConstArrayView<FLinearColor> Colors, float Thickness, bool bClosed);
	float DrawText(float X, float Y, const FString& Words, const FSlateFontInfo& Info, ENeonFont Font, float Size, const FLinearColor& Color, ENeonAlign Align, bool bMeasure = true);

	const FGeometry& Geometry;
	FSlateWindowElementList& Out;
	FSlateRenderTransform Transform;
	int32 Layer;
	float Width;
	/** Slate units per unit */
	float Scale;
	float Pixels;
	bool bDirtyText = false;
	TArray<FSlateVertex> Vertices;
	TArray<SlateIndex> Indices;
};

/** 0 to 1 and back again, for things that breathe. */
inline float NeonPulse(double Seconds, float PerSecond)
{
	return 0.5f + 0.5f * FMath::Sin(static_cast<float>(FMath::Fmod(Seconds * PerSecond, 1.0)) * 2 * UE_PI);
}

/** Starts fast and settles softly. */
inline float NeonEase(float Share)
{
	const float Rest = 1 - FMath::Clamp(Share, 0.0f, 1.0f);
	return 1 - Rest * Rest * Rest;
}

/** Length 1, or another direction if there is none. */
inline FVector2f NeonDirection(const FVector2f& Way, const FVector2f& Otherwise)
{
	const float Size = Way.Size();
	return Size > UE_SMALL_NUMBER ? Way / Size : Otherwise;
}

/** The same random number from 0 to 1 for the same input, for flicker. */
inline float NeonRandom(int32 Seed)
{
	return static_cast<float>(FRandomStream(Seed * 7919 + 13).GetFraction());
}
