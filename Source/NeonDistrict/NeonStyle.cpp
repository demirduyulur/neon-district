#include "NeonStyle.h"

#include "Engine/Texture2D.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/Paths.h"
#include "Rendering/DrawElements.h"
#include "Styling/SlateBrush.h"

struct FNeonFace
{
	const TCHAR* File;
	/** Height above the line that letters stand on, as a share of the size */
	float Ascent;
};

static const FNeonFace Faces[static_cast<int32>(ENeonFont::Count)] = {
	{TEXT("Rajdhani-SemiBold.ttf"), 0.930f},
	{TEXT("Rajdhani-Bold.ttf"), 0.930f},
	{TEXT("Teko-Medium.ttf"), 0.958f},
	{TEXT("Teko-Bold.ttf"), 0.958f},
	{TEXT("NotoSansJP-Bold.ttf"), 1.160f},
	{TEXT("DelaGothicOne-Regular.ttf"), 1.160f},
};

// Eight by eight icons on a picture. An icon of size 1 fills 50 of the 64 pixels from its middle to the edge.
static constexpr float IconCell = 1 / 8.0f;
static constexpr float IconMargin = 64 / 50.0f;

FNeonStyle& FNeonStyle::Get()
{
	static FNeonStyle Style;
	return Style;
}

FNeonStyle::FNeonStyle()
{
	const FString Folder = FPaths::ProjectContentDir() / TEXT("Fonts");
	for (int32 Index = 0; Index < static_cast<int32>(ENeonFont::Count); ++Index)
	{
		const TSharedRef<FStandaloneCompositeFont> Font = MakeShared<FStandaloneCompositeFont>(NAME_None, Folder / Faces[Index].File, EFontHinting::Default, EFontLoadingPolicy::LazyLoad);
		// Street names and dialog can contain Japanese.
		Font->FallbackTypeface.Typeface = FTypeface(NAME_None, Folder / Faces[static_cast<int32>(ENeonFont::Japanese)].File, EFontHinting::Default, EFontLoadingPolicy::LazyLoad);
		Font->FallbackTypeface.ScalingFactor = 0.86f;
		Fonts[Index] = Font;
	}

	const auto MakeBrush = [this](int32 Index, const TCHAR* Path)
	{
		TSharedPtr<FSlateBrush> Brush;
		if (UTexture2D* Texture = LoadObject<UTexture2D>(nullptr, Path, nullptr, LOAD_Quiet))
		{
			Textures[Index].Reset(Texture);
			Brush = MakeShared<FSlateBrush>();
			Brush->SetResourceObject(Texture);
			Brush->ImageSize = FVector2f(Texture->GetSizeX(), Texture->GetSizeY());
			Brush->DrawAs = ESlateBrushDrawType::Image;
		}
		return Brush;
	};
	Icons = MakeBrush(0, TEXT("/Game/Interface/T_Icons.T_Icons"));
	Logo = MakeBrush(1, TEXT("/Game/Interface/T_Logo.T_Logo"));
}

void FNeonStyle::Release()
{
	Icons.Reset();
	Logo.Reset();
	for (TStrongObjectPtr<UObject>& Texture : Textures)
	{
		Texture.Reset();
	}
}

FSlateFontInfo FNeonStyle::GetFont(ENeonFont Font, float Size, int32 Spacing) const
{
	FSlateFontInfo Info(Fonts[static_cast<int32>(Font)], Size * 72 / FontConstants::RenderDPI);
	Info.LetterSpacing = Spacing;
	return Info;
}

FNeonPainter::FNeonPainter(const FGeometry& InGeometry, FSlateWindowElementList& InOut, int32 InLayer)
	: Geometry(InGeometry)
	, Out(InOut)
	, Transform(InGeometry.GetAccumulatedRenderTransform())
	, Layer(InLayer)
{
	const FVector2f Size(InGeometry.GetLocalSize());
	Scale = FMath::Max(Size.Y, 1.0f) / Height;
	Width = Size.X / Scale;
	Pixels = FMath::Max(Scale * InGeometry.GetAccumulatedLayoutTransform().GetScale(), 0.01f);
	Vertices.Reserve(2048);
	Indices.Reserve(4096);
}

void FNeonPainter::Next()
{
	if (Indices.Num() > 0)
	{
		const FSlateBrush* Icons = FNeonStyle::Get().GetIcons();
		FSlateDrawElement::MakeCustomVerts(Out, Layer, Icons ? Icons->GetRenderingResource() : FSlateResourceHandle(), Vertices, Indices, nullptr, 0, 0);
		Vertices.Reset();
		Indices.Reset();
		bDirtyText = true;
	}
	if (bDirtyText)
	{
		Layer += 2;
		bDirtyText = false;
	}
}

FColor FNeonPainter::Pack(const FLinearColor& Color) const
{
	return FLinearColor(Color.R, Color.G, Color.B, Color.A * Alpha).ToFColor(true);
}

uint32 FNeonPainter::Vertex(const FVector2f& At, const FVector2f& Uv, const FColor& Color)
{
	Vertices.Add(FSlateVertex::Make<ESlateVertexRounding::Disabled>(Transform, (At + Move) * Scale, Uv, Color));
	return Vertices.Num() - 1;
}

// The middle of the white icon
static const FVector2f PlainUv(IconCell / 2, IconCell / 2);

void FNeonPainter::Box(float X, float Y, float W, float H, const FLinearColor& Color)
{
	Gradient(X, Y, W, H, Color, Color);
}

void FNeonPainter::Gradient(float X, float Y, float W, float H, const FLinearColor& From, const FLinearColor& To, bool bDown)
{
	// On whole pixels, so that thin lines are equally strong everywhere
	const auto Snap = [this](float Value) { return FMath::RoundToFloat(Value * Pixels) / Pixels; };
	const float Left = Snap(X);
	const float Top = Snap(Y);
	const float Right = FMath::Max(Snap(X + W), Left + (W > 0 ? 1 / Pixels : 0));
	const float Bottom = FMath::Max(Snap(Y + H), Top + (H > 0 ? 1 / Pixels : 0));
	const FColor First = Pack(From);
	const FColor Last = Pack(To);
	const uint32 Start = Vertex(FVector2f(Left, Top), PlainUv, First);
	Vertex(FVector2f(Right, Top), PlainUv, bDown ? First : Last);
	Vertex(FVector2f(Right, Bottom), PlainUv, Last);
	Vertex(FVector2f(Left, Bottom), PlainUv, bDown ? Last : First);
	Indices.Append({Start, Start + 1, Start + 2, Start, Start + 2, Start + 3});
}

void FNeonPainter::Slab(float X, float Y, float W, float H, const FLinearColor& Left, const FLinearColor& Right)
{
	const float Lean = H * Slant;
	const float Soft = 0.5f / Pixels;
	const FVector2f Corners[4] = {FVector2f(X + Lean, Y), FVector2f(X + Lean + W, Y), FVector2f(X + W, Y + H), FVector2f(X, Y + H)};
	const FColor Colors[4] = {Pack(Left), Pack(Right), Pack(Right), Pack(Left)};
	const uint32 Start = Vertices.Num();
	// Only the leaning edges need to be soft.
	for (int32 Corner = 0; Corner < 4; ++Corner)
	{
		const float Side = Corner == 0 || Corner == 3 ? -1 : 1;
		FColor Clear = Colors[Corner];
		Clear.A = 0;
		Vertex(Corners[Corner] - FVector2f(Side * Soft, 0), PlainUv, Colors[Corner]);
		Vertex(Corners[Corner] + FVector2f(Side * Soft, 0), PlainUv, Clear);
	}
	Indices.Append({Start, Start + 2, Start + 4, Start, Start + 4, Start + 6,
		Start + 1, Start, Start + 6, Start + 1, Start + 6, Start + 7,
		Start + 2, Start + 3, Start + 5, Start + 2, Start + 5, Start + 4});
}

void FNeonPainter::Shape(TConstArrayView<FVector2f> Points, const FLinearColor& Color)
{
	const int32 Count = Points.Num();
	if (Count < 3)
	{
		return;
	}
	float Area = 0;
	for (int32 Index = 0; Index < Count; ++Index)
	{
		Area += FVector2f::CrossProduct(Points[Index], Points[(Index + 1) % Count]);
	}
	const float Outward = Area > 0 ? 1 : -1;
	const float Soft = 0.5f / Pixels;
	const FColor Full = Pack(Color);
	FColor Clear = Full;
	Clear.A = 0;
	const uint32 Start = Vertices.Num();
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const FVector2f Before = (Points[Index] - Points[(Index + Count - 1) % Count]).GetSafeNormal();
		const FVector2f After = (Points[(Index + 1) % Count] - Points[Index]).GetSafeNormal();
		const FVector2f Normal(Before.Y, -Before.X);
		const FVector2f Bisector = (Normal + FVector2f(After.Y, -After.X)).GetSafeNormal();
		const FVector2f Shift = Bisector * (Outward * Soft / FMath::Max(Bisector | Normal, 0.3f));
		Vertex(Points[Index] - Shift, PlainUv, Full);
		Vertex(Points[Index] + Shift, PlainUv, Clear);
	}
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const uint32 Here = Start + Index * 2;
		const uint32 There = Start + (Index + 1) % Count * 2;
		if (Index > 0 && Index + 1 < Count)
		{
			Indices.Append({Start, Here, There});
		}
		Indices.Append({Here, Here + 1, There + 1, Here, There + 1, There});
	}
}

void FNeonPainter::Strip(TConstArrayView<FVector2f> Points, TConstArrayView<FLinearColor> Colors, float Thickness, bool bClosed)
{
	const int32 Count = Points.Num();
	if (Count < 2)
	{
		return;
	}
	const float Soft = 0.5f / Pixels;
	// Lines thinner than a pixel get weaker instead of thinner.
	const float Strength = FMath::Min(Thickness * Pixels, 1.0f);
	const float Half = FMath::Max(Thickness / 2, Soft);
	const float Rows[4] = {-Half - Soft, -Half + Soft, Half - Soft, Half + Soft};
	const uint32 Start = Vertices.Num();
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const bool bFirst = Index == 0 && !bClosed;
		const bool bLast = Index == Count - 1 && !bClosed;
		const FVector2f Before = bFirst ? FVector2f::ZeroVector : (Points[Index] - Points[(Index + Count - 1) % Count]).GetSafeNormal();
		const FVector2f After = bLast ? FVector2f::ZeroVector : (Points[(Index + 1) % Count] - Points[Index]).GetSafeNormal();
		const FVector2f Direction = NeonDirection(Before + After, bFirst ? After : Before);
		const FVector2f Side(-Direction.Y, Direction.X);
		const FVector2f& Straight = bFirst ? After : Before;
		const float Stretch = 1 / FMath::Max(FMath::Abs(Side | FVector2f(-Straight.Y, Straight.X)), 0.5f);
		FColor Full = Pack(NeonColor::Fade(Colors[Colors.Num() == Count ? Index : 0], Strength));
		FColor Clear = Full;
		Clear.A = 0;
		for (int32 Row = 0; Row < 4; ++Row)
		{
			Vertex(Points[Index] + Side * (Rows[Row] * Stretch), PlainUv, Row == 0 || Row == 3 ? Clear : Full);
		}
	}
	for (int32 Index = 0; Index < (bClosed ? Count : Count - 1); ++Index)
	{
		const uint32 Here = Start + Index * 4;
		const uint32 There = Start + (Index + 1) % Count * 4;
		for (uint32 Row = 0; Row < 3; ++Row)
		{
			Indices.Append({Here + Row, There + Row, There + Row + 1, Here + Row, There + Row + 1, Here + Row + 1});
		}
	}
}

void FNeonPainter::Line(const FVector2f& From, const FVector2f& To, float Thickness, const FLinearColor& Color)
{
	Strip({From, To}, {Color}, Thickness, false);
}

void FNeonPainter::Line(const FVector2f& From, const FVector2f& To, float Thickness, const FLinearColor& Color, const FLinearColor& ToColor)
{
	Strip({From, To}, {Color, ToColor}, Thickness, false);
}

void FNeonPainter::Lines(TConstArrayView<FVector2f> Points, float Thickness, const FLinearColor& Color, bool bClosed)
{
	Strip(Points, {Color}, Thickness, bClosed);
}

void FNeonPainter::Arc(const FVector2f& Middle, float Radius, float From, float To, float Thickness, const FLinearColor& Color, const FLinearColor& ToColor)
{
	const float Turn = FMath::Abs(To - From);
	const bool bCircle = Turn >= 360;
	const int32 Steps = FMath::Clamp(FMath::CeilToInt32(Turn / 360 * (20 + Radius * 0.45f)), 2, 128);
	TArray<FVector2f, TInlineAllocator<130>> Points;
	TArray<FLinearColor, TInlineAllocator<130>> Colors;
	for (int32 Step = 0; Step < (bCircle ? Steps : Steps + 1); ++Step)
	{
		const float Share = static_cast<float>(Step) / Steps;
		const float Angle = FMath::DegreesToRadians(FMath::Lerp(From, To, Share));
		Points.Add(Middle + FVector2f(FMath::Sin(Angle), -FMath::Cos(Angle)) * Radius);
		Colors.Add(FMath::Lerp(Color, ToColor, Share));
	}
	Strip(Points, Colors, Thickness, bCircle);
}

void FNeonPainter::Disc(const FVector2f& Middle, float Radius, const FLinearColor& Color)
{
	const int32 Steps = FMath::Clamp(FMath::CeilToInt32(16 + Radius * 0.4f), 16, 96);
	TArray<FVector2f, TInlineAllocator<96>> Points;
	for (int32 Step = 0; Step < Steps; ++Step)
	{
		const float Angle = Step * 2 * UE_PI / Steps;
		Points.Add(Middle + FVector2f(FMath::Sin(Angle), -FMath::Cos(Angle)) * Radius);
	}
	Shape(Points, Color);
}

void FNeonPainter::Cone(const FVector2f& Middle, float Radius, float From, float To, const FLinearColor& Tip, const FLinearColor& Rim)
{
	static constexpr int32 Steps = 16;
	const FColor Outside = Pack(Rim);
	const uint32 Start = Vertex(Middle, PlainUv, Pack(Tip));
	for (int32 Step = 0; Step <= Steps; ++Step)
	{
		const float Angle = FMath::DegreesToRadians(FMath::Lerp(From, To, static_cast<float>(Step) / Steps));
		Vertex(Middle + FVector2f(FMath::Sin(Angle), -FMath::Cos(Angle)) * Radius, PlainUv, Outside);
		if (Step > 0)
		{
			Indices.Append({Start, Start + Step, Start + Step + 1});
		}
	}
}

void FNeonPainter::Icon(ENeonIcon Icon, const FVector2f& Middle, float Size, const FLinearColor& Color, float Angle)
{
	if (!FNeonStyle::Get().GetIcons())
	{
		return; // Without the picture every icon would be a white square.
	}
	const float Half = Size / 2 * IconMargin;
	const float Sin = FMath::Sin(FMath::DegreesToRadians(Angle));
	const float Cos = FMath::Cos(FMath::DegreesToRadians(Angle));
	const FVector2f Cell(static_cast<int32>(Icon) % 8 * IconCell, static_cast<int32>(Icon) / 8 * IconCell);
	const FColor Packed = Pack(Color);
	const uint32 Start = Vertices.Num();
	for (const FVector2f& Corner : {FVector2f(0, 0), FVector2f(1, 0), FVector2f(1, 1), FVector2f(0, 1)})
	{
		const FVector2f Flat = (Corner * 2 - FVector2f(1, 1)) * Half;
		Vertex(Middle + FVector2f(Flat.X * Cos - Flat.Y * Sin, Flat.X * Sin + Flat.Y * Cos), Cell + Corner * IconCell, Packed);
	}
	Indices.Append({Start, Start + 1, Start + 2, Start, Start + 2, Start + 3});
}

void FNeonPainter::Glow(float X, float Y, float W, float H, float Spread, const FLinearColor& Color)
{
	if (!FNeonStyle::Get().GetIcons())
	{
		return;
	}
	// Stretches the middle of the soft spot over the box and leaves its edges outside.
	const float Columns[4] = {X - Spread, X + Spread * 0.2f, X + W - Spread * 0.2f, X + W + Spread};
	const float Lines[4] = {Y - Spread, Y + Spread * 0.2f, Y + H - Spread * 0.2f, Y + H + Spread};
	const float Cuts[4] = {0, 0.5f, 0.5f, 1};
	const FVector2f Cell(static_cast<int32>(ENeonIcon::Glow) * IconCell, 0);
	const FColor Packed = Pack(Color);
	const uint32 Start = Vertices.Num();
	for (int32 Row = 0; Row < 4; ++Row)
	{
		for (int32 Column = 0; Column < 4; ++Column)
		{
			Vertex(FVector2f(Columns[Column], Lines[Row]), Cell + FVector2f(Cuts[Column], Cuts[Row]) * IconCell, Packed);
		}
	}
	for (uint32 Row = 0; Row < 3; ++Row)
	{
		for (uint32 Column = 0; Column < 3; ++Column)
		{
			const uint32 Here = Start + Row * 4 + Column;
			Indices.Append({Here, Here + 1, Here + 5, Here, Here + 5, Here + 4});
		}
	}
}

void FNeonPainter::Panel(float X, float Y, float W, float H, const FLinearColor& Accent, float Strength)
{
	const float Lean = H * Slant;
	Glow(X, Y, W, H, 26, NeonColor::Fade(FLinearColor::Black, 0.35f * Strength));
	const FVector2f Corners[4] = {FVector2f(X, Y), FVector2f(X + W, Y), FVector2f(X + W - Lean, Y + H), FVector2f(X, Y + H)};
	Shape(Corners, NeonColor::Fade(NeonColor::Glass, 0.8f * Strength));
	Line(FVector2f(X + W, Y), FVector2f(X + W - Lean, Y + H), 1, NeonColor::Fade(NeonColor::White, 0.22f * Strength), NeonColor::Fade(NeonColor::White, 0.04f * Strength));
	Box(X, Y, 3, H, NeonColor::Fade(Accent, Strength));
}

void FNeonPainter::Picture(const FSlateBrush& Brush, TConstArrayView<FVector2f> Points, TConstArrayView<FVector2f> Uvs, TConstArrayView<FLinearColor> Colors, TConstArrayView<uint32> Triangles, bool bLight)
{
	Next();
	TArray<FSlateVertex> Corners;
	Corners.Reserve(Points.Num());
	for (int32 Index = 0; Index < Points.Num(); ++Index)
	{
		FLinearColor Color = Colors[Colors.Num() == Points.Num() ? Index : 0];
		if (bLight)
		{
			// Light adds to what is behind it, so it fades with its color and not only with its alpha.
			const float Strength = Color.A * Alpha;
			Color = FLinearColor(Color.R * Strength, Color.G * Strength, Color.B * Strength, Color.A);
		}
		Corners.Add(FSlateVertex::Make<ESlateVertexRounding::Disabled>(Transform, (Points[Index] + Move) * Scale, Uvs[Index], Pack(Color)));
	}
	TArray<SlateIndex> Order(Triangles.GetData(), Triangles.Num());
	FSlateDrawElement::MakeCustomVerts(Out, Layer, Brush.GetRenderingResource(), Corners, Order, nullptr, 0, 0, bLight ? ESlateDrawEffect::PreMultipliedAlpha : ESlateDrawEffect::None);
	Layer += 2;
	bDirtyText = false;
}

float FNeonPainter::Measure(const FString& Words, ENeonFont Font, float Size, int32 Spacing) const
{
	if (Words.IsEmpty())
	{
		return 0;
	}
	// In real pixels, because letters are a little wider or narrower at every size.
	return FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Words, FNeonStyle::Get().GetFont(Font, Size, Spacing), Pixels).X / Pixels;
}

float FNeonPainter::DrawText(float X, float Y, const FString& Words, const FSlateFontInfo& Info, ENeonFont Font, float Size, const FLinearColor& Color, ENeonAlign Align, bool bMeasure)
{
	if (Words.IsEmpty() || Color.A * Alpha < 0.004f)
	{
		return 0;
	}
	const float TextWidth = bMeasure || Align != ENeonAlign::Left ? Measure(Words, Font, Size, Info.LetterSpacing) : 0;
	const float Left = X - (Align == ENeonAlign::Left ? 0 : Align == ENeonAlign::Middle ? TextWidth / 2 : TextWidth);
	const float Top = Y - Size * Faces[static_cast<int32>(Font)].Ascent;
	const FVector2f At = (FVector2f(Left, Top) + Move) * Scale;
	FSlateDrawElement::MakeText(Out, Layer + 1, Geometry.ToPaintGeometry(FVector2f(TextWidth + 4, Size * 1.5f), FSlateLayoutTransform(Scale, At)), Words, Info, ESlateDrawEffect::None,
		FLinearColor(Color.R, Color.G, Color.B, Color.A * Alpha));
	bDirtyText = true;
	return TextWidth;
}

float FNeonPainter::Text(float X, float Y, const FString& Words, ENeonFont Font, float Size, const FLinearColor& Color, ENeonAlign Align, int32 Spacing)
{
	return DrawText(X, Y, Words, FNeonStyle::Get().GetFont(Font, Size, Spacing), Font, Size, Color, Align);
}

float FNeonPainter::OutlinedText(float X, float Y, const FString& Words, ENeonFont Font, float Size, const FLinearColor& Color, ENeonAlign Align, int32 Spacing)
{
	FSlateFontInfo Info = FNeonStyle::Get().GetFont(Font, Size, Spacing);
	Info.OutlineSettings = FFontOutlineSettings(2, NeonColor::Fade(FLinearColor(0.004f, 0.005f, 0.015f), 0.72f * Color.A * Alpha));
	return DrawText(X, Y, Words, Info, Font, Size, Color, Align);
}

float FNeonPainter::ArrivingText(float X, float Y, const FString& Words, ENeonFont Font, float Size, const FLinearColor& Color, float Age, ENeonAlign Align, int32 Spacing)
{
	static constexpr float Arrival = 0.45f;
	if (Age >= Arrival)
	{
		return OutlinedText(X, Y, Words, Font, Size, Color, Align, Spacing);
	}
	static const FString Noise = TEXT("ABCDEFGHJKLMNPRSTUVXYZ0123456789#/+-");
	FString Mixed = Words;
	const int32 Frame = FMath::FloorToInt32(Age * 30);
	for (int32 Index = 0; Index < Mixed.Len(); ++Index)
	{
		const float Settled = Arrival * (0.15f + 0.85f * Index / Mixed.Len());
		if (Age < Settled && !FChar::IsWhitespace(Mixed[Index]))
		{
			Mixed[Index] = Noise[FMath::FloorToInt32(NeonRandom(Index * 57 + Frame) * (Noise.Len() - 1))];
		}
	}
	const float Split = (1 - Age / Arrival) * Size * 0.16f;
	const FSlateFontInfo Info = FNeonStyle::Get().GetFont(Font, Size, Spacing);
	DrawText(X - Split, Y, Mixed, Info, Font, Size, NeonColor::Fade(NeonColor::Pink, 0.7f * Color.A), Align);
	DrawText(X + Split, Y, Mixed, Info, Font, Size, NeonColor::Fade(NeonColor::Cyan, 0.7f * Color.A), Align);
	return DrawText(X, Y, Mixed, Info, Font, Size, NeonColor::Fade(Color, FMath::Min(1.0f, Age / Arrival * 2)), Align);
}

float FNeonPainter::Digits(float X, float Y, const FString& Words, ENeonFont Font, float Size, const FLinearColor& Color, ENeonAlign Align)
{
	const float Wide = Measure(TEXT("0"), Font, Size);
	const auto GetStep = [&](TCHAR Letter) { return FChar::IsDigit(Letter) ? Wide : Wide * 0.5f; };
	float Total = 0;
	for (const TCHAR Letter : Words)
	{
		Total += GetStep(Letter);
	}
	float At = X - (Align == ENeonAlign::Left ? 0 : Align == ENeonAlign::Middle ? Total / 2 : Total);
	for (const TCHAR Letter : Words)
	{
		const float Step = GetStep(Letter);
		OutlinedText(At + Step / 2, Y, FString::Chr(Letter), Font, Size, Color, ENeonAlign::Middle);
		At += Step;
	}
	return Total;
}

TArray<FString> FNeonPainter::Wrap(const FString& Words, ENeonFont Font, float Size, float MaxWidth) const
{
	TArray<FString> Parts;
	Words.ParseIntoArray(Parts, TEXT(" "));
	TArray<FString> Result;
	for (const FString& Part : Parts)
	{
		const FString Longer = Result.Num() > 0 ? Result.Last() + TEXT(" ") + Part : Part;
		if (Result.Num() > 0 && Measure(Longer, Font, Size) <= MaxWidth)
		{
			Result.Last() = Longer;
		}
		else
		{
			Result.Add(Part);
		}
	}
	return Result;
}

void FNeonPainter::BeginClip(float X, float Y, float W, float H)
{
	Next();
	Out.PushClip(FSlateClippingZone(Geometry.ToPaintGeometry(FVector2f(W, H) * Scale, FSlateLayoutTransform((FVector2f(X, Y) + Move) * Scale))));
}

void FNeonPainter::EndClip()
{
	Next();
	Out.PopClip();
}

// ---- Keys ----

/** What is on a key: an icon, or a word on a cap. */
struct FNeonKeyFace
{
	ENeonIcon Icon = ENeonIcon::Count;
	FString Word;
	bool bRound = false;
};

static FNeonKeyFace GetFace(const FKey& Button)
{
	static const TMap<FKey, FNeonKeyFace> Known = {
		{EKeys::LeftMouseButton, {ENeonIcon::MouseLeft}}, {EKeys::RightMouseButton, {ENeonIcon::MouseRight}}, {EKeys::MouseWheelAxis, {ENeonIcon::MouseWheel}},
		{EKeys::MouseScrollUp, {ENeonIcon::MouseWheel}}, {EKeys::MouseScrollDown, {ENeonIcon::MouseWheel}}, {EKeys::Mouse2D, {ENeonIcon::Mouse}},
		{EKeys::Gamepad_FaceButton_Bottom, {ENeonIcon::Count, TEXT("A"), true}}, {EKeys::Gamepad_FaceButton_Right, {ENeonIcon::Count, TEXT("B"), true}},
		{EKeys::Gamepad_FaceButton_Left, {ENeonIcon::Count, TEXT("X"), true}}, {EKeys::Gamepad_FaceButton_Top, {ENeonIcon::Count, TEXT("Y"), true}},
		{EKeys::Gamepad_DPad_Up, {ENeonIcon::DpadUp}}, {EKeys::Gamepad_DPad_Down, {ENeonIcon::DpadDown}}, {EKeys::Gamepad_DPad_Left, {ENeonIcon::DpadLeft}}, {EKeys::Gamepad_DPad_Right, {ENeonIcon::DpadRight}},
		{EKeys::Gamepad_LeftShoulder, {ENeonIcon::Count, TEXT("LB")}}, {EKeys::Gamepad_RightShoulder, {ENeonIcon::Count, TEXT("RB")}},
		{EKeys::Gamepad_LeftTrigger, {ENeonIcon::Count, TEXT("LT")}}, {EKeys::Gamepad_RightTrigger, {ENeonIcon::Count, TEXT("RT")}},
		{EKeys::Gamepad_LeftThumbstick, {ENeonIcon::Stick}}, {EKeys::Gamepad_RightThumbstick, {ENeonIcon::Stick}}, {EKeys::Gamepad_Left2D, {ENeonIcon::Stick}}, {EKeys::Gamepad_Right2D, {ENeonIcon::Stick}},
		{EKeys::Gamepad_Special_Right, {ENeonIcon::Menu}}, {EKeys::Gamepad_Special_Left, {ENeonIcon::View}},
		{EKeys::Escape, {ENeonIcon::Count, TEXT("Esc")}}, {EKeys::SpaceBar, {ENeonIcon::Count, TEXT("Space")}}, {EKeys::Enter, {ENeonIcon::Count, TEXT("Enter")}},
		{EKeys::LeftShift, {ENeonIcon::Count, TEXT("Shift")}}, {EKeys::LeftControl, {ENeonIcon::Count, TEXT("Ctrl")}}, {EKeys::Tab, {ENeonIcon::Count, TEXT("Tab")}},
		{EKeys::BackSpace, {ENeonIcon::Count, TEXT("Back")}},
	};
	const FNeonKeyFace* Found = Known.Find(Button);
	return Found ? *Found : FNeonKeyFace{ENeonIcon::Count, Button.GetDisplayName(false).ToString().ToUpper()};
}

float FNeonPainter::MeasureKey(const FKey& Button, float Size) const
{
	const FNeonKeyFace Face = GetFace(Button);
	return Face.Icon != ENeonIcon::Count || Face.bRound || Face.Word.Len() < 2 ? Size : FMath::Max(Size, Measure(Face.Word, ENeonFont::Strong, Size * 0.58f) + Size * 0.5f);
}

float FNeonPainter::Key(float X, float Y, const FKey& Button, float Size, const FLinearColor& Color)
{
	const FNeonKeyFace Face = GetFace(Button);
	const float Wide = MeasureKey(Button, Size);
	const FVector2f Middle(X + Wide / 2, Y);
	if (Face.Icon != ENeonIcon::Count)
	{
		Icon(Face.Icon, Middle, Size, Color);
		return Wide;
	}
	const float TextSize = Size * (Face.Word.Len() > 1 ? 0.58f : 0.7f);
	if (Face.bRound)
	{
		Disc(Middle, Size / 2, NeonColor::Fade(NeonColor::Glass, 0.75f * Color.A));
		Icon(ENeonIcon::Ring, Middle, Size, Color);
	}
	else
	{
		const float Cut = Size * 0.2f;
		const float Top = Y - Size / 2;
		const FVector2f Corners[6] = {FVector2f(X, Top), FVector2f(X + Wide - Cut, Top), FVector2f(X + Wide, Top + Cut), FVector2f(X + Wide, Top + Size), FVector2f(X + Cut, Top + Size), FVector2f(X, Top + Size - Cut)};
		Shape(Corners, NeonColor::Fade(NeonColor::Glass, 0.75f * Color.A));
		Lines(Corners, 2, Color, true);
	}
	// Capital letters of Rajdhani are 0.64 high.
	Text(Middle.X, Y + TextSize * 0.32f, Face.Word, ENeonFont::Strong, TextSize, Color, ENeonAlign::Middle);
	return Wide;
}
