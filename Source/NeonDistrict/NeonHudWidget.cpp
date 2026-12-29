#include "NeonHudWidget.h"

#include "Camera/PlayerCameraManager.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonHudModel.h"
#include "NeonInterface.h"
#include "NeonMinimap.h"
#include "NeonPolice.h"
#include "NeonStyle.h"
#include "NeonUserSettings.h"
#include "NeonVehicle.h"
#include "SceneView.h"

using namespace NeonColor;

// Distance from the edges of the screen
static constexpr float Margin = 56;
static constexpr float MapRadius = 118;
static constexpr float BarHeight = 118;
/** Beats per second when the player is almost down */
static constexpr float HeartRate = 1.1f;

void SNeonHud::Construct(const FArguments& Arguments, UNeonInterface* NewOwner)
{
	Owner = NewOwner;
	SetVisibility(EVisibility::HitTestInvisible);
	SetCanTick(true);
}

static ENeonIcon GetIcon(const FNeonMarker& Marker)
{
	switch (Marker.Kind)
	{
	case ENeonMarker::Mission: return ENeonIcon::Mission;
	case ENeonMarker::Enemy: return ENeonIcon::Enemy;
	case ENeonMarker::Person: return ENeonIcon::Person;
	case ENeonMarker::Vehicle: return ENeonIcon::Vehicle;
	default: return Marker.Id == TEXT("Waypoint") ? ENeonIcon::Waypoint : ENeonIcon::Goal;
	}
}

static FLinearColor GetColor(const FNeonMarker& Marker)
{
	switch (Marker.Kind)
	{
	case ENeonMarker::Goal: return Pink;
	case ENeonMarker::Enemy: return PoliceRed;
	default: return Cyan;
	}
}

static FString FormatDistance(double Cm)
{
	const double Meters = Cm / 100;
	return Meters < 1000 ? FString::Printf(TEXT("%d m"), FMath::RoundToInt32(Meters)) : FString::Printf(TEXT("%.1f km"), Meters / 1000);
}

// ---- State that changes over time ----

void SNeonHud::Tick(const FGeometry& Geometry, const double SlateSeconds, const float SlateDelta)
{
	const UNeonInterface* Interface = Owner.Get();
	World = Interface ? Interface->GetWorld() : nullptr;
	Model = UNeonHudModel::Get(World);
	Police = UNeonPolice::Get(World);
	Player = ANeonCharacter::Get(World);
	Car = Player ? Player->GetVehicle() : nullptr;
	if (!Model)
	{
		return;
	}
	Now = World->GetTimeSeconds();
	const float Delta = FMath::Min(World->GetDeltaSeconds(), 0.1f);
	const bool bPlaying = Player && !Model->bCinema && !Interface->IsOpen();

	Playing.Update(bPlaying, Delta, 0.4f, 0.3f);
	Cinema.Update(Model->bCinema, Delta, 0.5f, 0.5f);
	Driving.Update(bPlaying && Car, Delta, 0.35f, 0.35f);
	UpdateMinimap(Delta);

	// Health
	const float NewHealth = Player ? Player->GetHealth() : 1;
	if (NewHealth < SeenHealth - 0.001f)
	{
		HurtSeen = Now;
	}
	SeenHealth = NewHealth;
	Health.Update(bPlaying && (NewHealth < 0.995f || Now - HurtSeen < 2), Delta, 0.1f, 0.8f);

	// The car
	if (Car)
	{
		ShownSpeed = FMath::FInterpTo(ShownSpeed, Car->GetSpeed(), Delta, 14);
		ShownRpm = FMath::FInterpTo(ShownRpm, FMath::Clamp(Car->GetRpmShare(), 0.0f, 1.0f), Delta, 16);
		ShownGear = Car->GetGear();
		if (Car->GetHealth() < CarHealth - 0.002f)
		{
			CarHurtSeen = Now;
		}
		CarHealth = Car->GetHealth();
	}
	else
	{
		CarHurtSeen = -100;
	}

	// Police
	const int32 Stars = Police ? Police->GetWanted() : 0;
	if (Stars != SeenStars)
	{
		StarsSince = Now;
	}
	if (Stars > 0)
	{
		SeenStars = Stars; // stays while the stars fade out
	}
	Wanted.Update(bPlaying && Stars > 0, Delta, 0.15f, 0.8f);

	// The street the player is in
	if (Now >= NextStreetCheck)
	{
		NextStreetCheck = Now + 0.5;
		const UNeonCity* City = UNeonCity::Get(World);
		const FString Name = City && City->IsReady() && Player ? City->GetStreetName(Car ? Car->GetActorLocation() : Player->GetActorLocation()) : FString();
		if (!Name.IsEmpty() && Name != StreetName)
		{
			StreetName = Name;
			StreetSince = Now;
		}
	}
	Street.Update(bPlaying && !StreetName.IsEmpty() && Now - StreetSince < GetDefault<UNeonInterfaceSettings>()->StreetSeconds, Delta, 0.1f, 1.2f);

	// The objective gets quieter after a while.
	if (Model->GetObjective() != LastObjective)
	{
		if (!Model->GetObjective().IsEmpty())
		{
			LastObjective = Model->GetObjective();
			ObjectiveSince = Now;
			Objective.Alpha = 0;
		}
	}
	Objective.Update(bPlaying && !Model->GetObjective().IsEmpty(), Delta, 0.1f, 0.4f);
	if (Model->GetObjective().IsEmpty() && Objective.Alpha <= 0)
	{
		LastObjective.Reset(); // The same task can come again later.
	}

	Clock.Update(bPlaying && Model->GetTimer() >= 0, Delta, 0.2f, 0.4f);
	Bar.Update(bPlaying && Model->BarShare >= 0, Delta, 0.15f, 0.4f);
	if (Model->BarShare >= 0)
	{
		LastBar = Model->BarLabel;
		ShownBar = FMath::FInterpTo(ShownBar, FMath::Clamp(Model->BarShare, 0.0f, 1.0f), Delta, 12);
	}
	Prompt.Update(Player && !Interface->IsOpen() && !Model->Prompt.IsEmpty(), Delta, 0.12f, 0.12f);
	if (!Model->Prompt.IsEmpty())
	{
		LastPrompt = Model->Prompt;
		PromptHold = Model->PromptHold;
	}

	// Money counts up.
	if (const UNeonGame* Game = UNeonGame::Get(World))
	{
		const int32 Yen = Game->GetProgress().Money;
		if (KnownMoney != Yen)
		{
			if (KnownMoney >= 0)
			{
				MoneySince = Now;
				if (Yen > KnownMoney)
				{
					Interface->PlaySound(TEXT("Money"));
				}
			}
			else
			{
				ShownMoney = Yen;
			}
			KnownMoney = Yen;
		}
		ShownMoney = FMath::FInterpTo(ShownMoney, static_cast<float>(Yen), Delta, 5);
	}
	Money.Update(bPlaying && Now - MoneySince < 5, Delta, 0.2f, 0.6f);
	UpdateSounds();
}

void SNeonHud::UpdateSounds()
{
	const TArray<UNeonHudModel::FNotice>& Notices = Model->GetNotices();
	if (Notices.Num() > 0 && Notices.Last().Since > LastNotice)
	{
		LastNotice = Notices.Last().Since;
		if (!Notices.Last().Text.StartsWith(TEXT("+"))) // Money has its own sound.
		{
			Owner->PlaySound(TEXT("Message"));
		}
	}
	// Close to the end the player hears their own heart, at the same speed as the red edges beat.
	if (Player && !Player->IsDown() && SeenHealth < 0.35f && !Owner->IsOpen() && Now >= NextHeartbeat)
	{
		NextHeartbeat = Now + 1 / HeartRate;
		Owner->PlaySound(TEXT("Heartbeat"));
	}
}

void SNeonHud::UpdateMinimap(float Delta)
{
	const APlayerController* Controller = World->GetFirstPlayerController();
	if (Controller && Controller->PlayerCameraManager)
	{
		CameraYaw = Controller->PlayerCameraManager->GetCameraRotation().Yaw;
	}
	// The faster, the farther the map reaches.
	const float Speed = Player ? static_cast<float>(Player->GetMovement().Size2D()) : 0;
	const UNeonInterfaceSettings* Settings = GetDefault<UNeonInterfaceSettings>();
	const float Reach = Car ? FMath::GetMappedRangeValueClamped(FVector2f(300, 3900), FVector2f(Settings->MapReachDriving), Speed) : Settings->MapReachWalking;
	MapReach = FMath::FInterpTo(MapReach, FMath::Max(Reach, 1000.0f), Delta, 1.6f);
}

// ---- Painting ----

int32 SNeonHud::OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& CullingRect, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool bParentEnabled) const
{
	const UNeonInterface* Interface = Owner.Get();
	if (!Interface || !World || !Model || Interface->IsHidden())
	{
		return Layer;
	}
	FNeonPainter Painter(Geometry, Out, Layer);
	const float Width = Painter.GetWidth();

	if (Playing.Alpha > 0)
	{
		PaintHurt(Painter);
		PaintMarkers(Painter);
		PaintMinimap(Painter);
		PaintStreet(Painter);
		PaintObjective(Painter);
		PaintClock(Painter);
		PaintBar(Painter);
		PaintWanted(Painter);
		PaintNotices(Painter);
		PaintSpeed(Painter);
	}
	Painter.Alpha = 1;
	Painter.Next();
	if (Cinema.Alpha > 0)
	{
		const float Tall = BarHeight * NeonEase(Cinema.Alpha);
		Painter.Box(0, 0, Width, Tall, FLinearColor::Black);
		Painter.Box(0, FNeonPainter::Height - Tall, Width, Tall, FLinearColor::Black);
		Painter.Next();
	}
	if (!Interface->IsOpen())
	{
		PaintPrompt(Painter);
	}
	// A black screen still lets people talk and shows titles.
	if (Model->GetFade() > 0)
	{
		Painter.Alpha = 1;
		Painter.Next();
		Painter.Box(0, 0, Width, FNeonPainter::Height, FLinearColor(0, 0, 0, FMath::Clamp(Model->GetFade(), 0.0f, 1.0f)));
		Painter.Next();
	}
	if (!Interface->IsOpen())
	{
		PaintSubtitle(Painter);
		PaintTitle(Painter);
	}
	Painter.Next();
	return Painter.GetLayer();
}

void SNeonHud::PaintHurt(FNeonPainter& Painter) const
{
	const float Weak = SeenHealth < 0.35f ? (0.35f - SeenHealth) / 0.35f * (0.55f + 0.45f * NeonPulse(Now, HeartRate)) : 0;
	const float Strength = FMath::Clamp(FMath::Max(Model->GetHurt(), Weak * 0.8f), 0.0f, 1.0f) * Playing.Alpha;
	if (Strength <= 0.01f)
	{
		return;
	}
	Painter.Alpha = Strength;
	const FLinearColor Edge = Fade(FLinearColor(0.6f, 0.0f, 0.03f), 0.75f);
	const FLinearColor Clear = Fade(Edge, 0);
	const float Width = Painter.GetWidth();
	Painter.Gradient(0, 0, Width * 0.24f, FNeonPainter::Height, Edge, Clear);
	Painter.Gradient(Width * 0.76f, 0, Width * 0.24f, FNeonPainter::Height, Clear, Edge);
	Painter.Gradient(0, 0, Width, 230, Edge, Clear, true);
	Painter.Gradient(0, FNeonPainter::Height - 230, Width, 230, Clear, Edge, true);
	Painter.Alpha = 1;
	Painter.Next();
}

void SNeonHud::PaintMarkers(FNeonPainter& Painter) const
{
	const ULocalPlayer* Local = World->GetFirstLocalPlayerFromController();
	FSceneViewProjectionData View;
	if (!Player || Model->GetMarkers().IsEmpty() || !Local || !Local->ViewportClient || !Local->ViewportClient->Viewport || !Local->GetProjectionData(Local->ViewportClient->Viewport, View))
	{
		return;
	}
	const FMatrix ToScreen = View.ComputeViewProjectionMatrix();
	const FVector Here = Car ? Car->GetActorLocation() : Player->GetActorLocation();
	const FVector2f Center(Painter.GetWidth() / 2, FNeonPainter::Height / 2);
	const FVector2f Reach(Center.X - 110, Center.Y - 140);

	for (const FNeonMarker& Marker : Model->GetMarkers())
	{
		const FVector Place = Marker.GetPlace();
		const double Distance = FVector::Dist(Here, Place);
		const bool bGoal = Marker.Kind == ENeonMarker::Goal;
		const bool bClamped = bGoal || Marker.Kind == ENeonMarker::Person || Marker.Kind == ENeonMarker::Vehicle;
		// Only goals may cover the view from far away.
		const float Far = bClamped ? 1 : 1 - FMath::GetMappedRangeValueClamped(FVector2f(6000, 9000), FVector2f(0, 1), static_cast<float>(Distance));
		// Inside the search area or right in front of it, the marker is in the way.
		const float Near = FMath::GetMappedRangeValueClamped(FVector2f(1, 1.4f), FVector2f(0, 1), static_cast<float>(Distance / FMath::Max(Marker.Radius, Car ? 900.0f : 350.0f)));
		Painter.Alpha = Playing.Alpha * Far * Near;
		if (Painter.Alpha < 0.02f)
		{
			continue;
		}

		const FVector4 Clip = ToScreen.TransformFVector4(FVector4(Place + FVector(0, 0, Marker.Kind == ENeonMarker::Enemy || Marker.Kind == ENeonMarker::Person ? 130 : 210), 1));
		FVector2f Spot = Center;
		bool bInside = false;
		if (Clip.W > 1)
		{
			Spot += FVector2f(static_cast<float>(Clip.X / Clip.W), static_cast<float>(-Clip.Y / Clip.W)) * Center;
			bInside = ((Spot - Center) / Reach).SizeSquared() < 1;
		}
		if (!bInside)
		{
			if (!bClamped)
			{
				continue;
			}
			// Along an ellipse at the edge of the screen. Behind the player, down is the better direction than up.
			FVector2f Way(static_cast<float>(Clip.X), static_cast<float>(Clip.W > 1 ? -Clip.Y : FMath::Abs(Clip.Y)));
			Way = NeonDirection(Way / Reach, FVector2f(0, 1));
			Spot = Center + Way * Reach;
			const FVector2f Pointer = (Way * Reach).GetSafeNormal();
			Painter.Icon(ENeonIcon::Chevron, Spot + Pointer * 30, 17, GetColor(Marker), FMath::RadiansToDegrees(FMath::Atan2(Pointer.Y, Pointer.X)));
		}

		const FLinearColor Color = GetColor(Marker);
		const float Size = Marker.Kind == ENeonMarker::Enemy ? 17 : 27;
		Painter.Glow(Spot.X - 8, Spot.Y - 8, 16, 16, 34, Fade(FLinearColor::Black, 0.5f));
		Painter.Icon(GetIcon(Marker), Spot, Size + 5, Fade(FLinearColor::Black, 0.55f));
		Painter.Icon(GetIcon(Marker), Spot, Size, Color);
		if (Marker.Kind == ENeonMarker::Enemy)
		{
			continue;
		}
		Painter.OutlinedText(Spot.X, Spot.Y + 41, FormatDistance(Distance), ENeonFont::Head, 27, White, ENeonAlign::Middle);
		// The name only shows when the player looks at it.
		const float Looked = 1 - FMath::GetMappedRangeValueClamped(FVector2f(110, 190), FVector2f(0, 1), FVector2f::Distance(Spot, Center));
		if (bInside && !Marker.Label.IsEmpty() && Looked > 0)
		{
			Painter.OutlinedText(Spot.X, Spot.Y - 26, Marker.Label, ENeonFont::Strong, 23, Fade(White, Looked), ENeonAlign::Middle);
		}
	}
	Painter.Alpha = 1;
	Painter.Next();
}

/** A circle on the round map, cut off at its rim. */
static TArray<FVector2f, TInlineAllocator<64>> GetCutCircle(const FVector2f& Middle, float Radius, const FVector2f& MapMiddle, float MapRadius_)
{
	TArray<FVector2f, TInlineAllocator<64>> Points;
	for (int32 Step = 0; Step < 48; ++Step)
	{
		const float Angle = Step * 2 * UE_PI / 48;
		Points.Add(MapMiddle + (Middle + FVector2f(FMath::Sin(Angle), -FMath::Cos(Angle)) * Radius - MapMiddle).GetClampedToMaxSize(MapRadius_));
	}
	return Points;
}

void SNeonHud::PaintSearch(FNeonPainter& Painter, const FNeonMapView& View, float Radius) const
{
	if (!Police || Police->GetWanted() <= 0)
	{
		return;
	}
	const float Beat = NeonPulse(World->GetTimeSeconds(), 1.2f);
	const FLinearColor Color = FMath::Lerp(PoliceRed, PoliceBlue, Beat);
	if (Police->IsSeen())
	{
		// Seen: the rim itself flashes.
		Painter.Arc(View.Middle, Radius + 1, 0, 360, 5, Fade(Color, 0.9f));
		return;
	}
	const FVector2f Spot = View.ToScreen(FVector2D(Police->GetSearchPlace()));
	const float Size = Police->GetSearchRadius() * View.Scale;
	if (Size > 2 && FVector2f::Distance(Spot, View.Middle) < Size + Radius)
	{
		const auto Points = GetCutCircle(Spot, Size, View.Middle, Radius);
		Painter.Shape(Points, Fade(Color, 0.16f + 0.1f * Beat));
		Painter.Lines(Points, 2, Fade(Color, 0.9f), true);
	}
}

void SNeonHud::PaintMapMarker(FNeonPainter& Painter, const FNeonMapView& View, float Radius, const FNeonMarker& Marker) const
{
	const FVector2f Spot = View.ToScreen(FVector2D(Marker.GetPlace()));
	const FLinearColor Color = GetColor(Marker);
	const float Distance = FVector2f::Distance(Spot, View.Middle);
	if (Marker.Radius > 0 && Distance < Marker.Radius * View.Scale + Radius)
	{
		const auto Points = GetCutCircle(Spot, Marker.Radius * View.Scale, View.Middle, Radius);
		Painter.Shape(Points, Fade(Color, 0.2f));
		Painter.Lines(Points, 1.5f, Color, true);
		if (Distance < Marker.Radius * View.Scale)
		{
			return; // The player is inside, so there is nothing to point at.
		}
	}
	const float Size = Marker.Kind == ENeonMarker::Enemy ? 13 : 19;
	if (Distance < Radius - 12)
	{
		Painter.Icon(ENeonIcon::Glow, Spot, Size * 2.4f, Fade(FLinearColor::Black, 0.8f));
		Painter.Icon(GetIcon(Marker), Spot, Size, Color);
	}
	else if (Marker.Kind != ENeonMarker::Enemy && (Marker.Kind != ENeonMarker::Mission || FVector::Dist2D(Marker.GetPlace(), FVector(View.At, 0)) < 60000))
	{
		// Outside: a small one at the rim, with an arrow
		const FVector2f Way = NeonDirection(Spot - View.Middle, FVector2f(0, -1));
		const FVector2f Rim = View.Middle + Way * (Radius + 1);
		Painter.Disc(Rim, 14, Fade(Glass, 0.9f));
		Painter.Icon(GetIcon(Marker), Rim, Size * 0.86f, Color);
		Painter.Icon(ENeonIcon::Chevron, Rim + Way * 20, 11, Color, FMath::RadiansToDegrees(FMath::Atan2(Way.Y, Way.X)));
	}
}

void SNeonHud::PaintMinimap(FNeonPainter& Painter) const
{
	if (!Player)
	{
		return;
	}
	Painter.Alpha = Playing.Alpha;
	FNeonMapView View;
	View.At = FVector2D(Car ? Car->GetActorLocation() : Player->GetActorLocation());
	View.Yaw = CameraYaw;
	View.Scale = MapRadius / MapReach;
	View.Middle = FVector2f(Margin + MapRadius + 4, FNeonPainter::Height - Margin - MapRadius);
	const FVector2f& Middle = View.Middle;
	const FNeonMap& Map = Owner->GetMap();

	Painter.Glow(Middle.X - 70, Middle.Y - 70, 140, 140, 92, Fade(FLinearColor::Black, 0.55f));
	Painter.Disc(Middle, MapRadius + 2, Fade(Glass, 0.9f));
	Map.PaintRound(Painter, View, MapRadius, 1.15f);
	Map.PaintRoute(Painter, View, MapRadius - 2, 5, Now);
	PaintSearch(Painter, View, MapRadius);

	// Rim with a mark for every 30 degrees and north
	Painter.Arc(Middle, MapRadius + 1, 0, 360, 1.5f, Fade(White, 0.4f));
	for (int32 Step = 0; Step < 12; ++Step)
	{
		const float Angle = FMath::DegreesToRadians(static_cast<float>(Step * 30 - CameraYaw));
		const FVector2f Way(FMath::Sin(Angle), -FMath::Cos(Angle));
		Painter.Line(Middle + Way * (MapRadius + 5), Middle + Way * (MapRadius + (Step % 3 == 0 ? 11 : 8)), 1.5f, Fade(White, Step % 3 == 0 ? 0.6f : 0.3f));
	}

	// The player, with the part of the city that the camera sees
	Painter.Cone(Middle, 58, -36, 36, Fade(White, 0.3f), Fade(White, 0));
	const float Heading = static_cast<float>((Car ? Car->GetActorRotation().Yaw : Player->GetActorRotation().Yaw) - CameraYaw);
	Painter.Icon(ENeonIcon::Player, Middle, 30, Fade(FLinearColor::Black, 0.7f), Heading);
	Painter.Icon(ENeonIcon::Player, Middle, 23, White, Heading);

	// Goals above everything else
	for (const bool bGoals : {false, true})
	{
		for (const FNeonMarker& Marker : Model->GetMarkers())
		{
			if ((Marker.Kind == ENeonMarker::Goal) == bGoals)
			{
				PaintMapMarker(Painter, View, MapRadius, Marker);
			}
		}
	}
	const float North = FMath::DegreesToRadians(static_cast<float>(-CameraYaw));
	const FVector2f NorthAt = Middle + FVector2f(FMath::Sin(North), -FMath::Cos(North)) * (MapRadius + 1);
	Painter.Disc(NorthAt, 10.5f, Glass);
	Painter.Text(NorthAt.X, NorthAt.Y + 6, TEXT("N"), ENeonFont::Strong, 18, White, ENeonAlign::Middle);

	// Health on the left of the rim, only while the player is hurt
	if (Health.Alpha > 0)
	{
		Painter.Next();
		Painter.Alpha = Playing.Alpha * Health.Alpha;
		const FLinearColor Color = SeenHealth < 0.35f ? Fade(Pink, 0.6f + 0.4f * NeonPulse(Now, 2)) : White;
		Painter.Arc(Middle, MapRadius + 17, 212, 328, 9, Fade(Glass, 0.8f));
		Painter.Arc(Middle, MapRadius + 17, 213, 213 + 114 * FMath::Max(SeenHealth, 0.01f), 6, Color);
		Painter.Icon(ENeonIcon::Health, Middle + FVector2f(-MapRadius * 0.72f - 14, MapRadius * 0.84f + 16), 17, Color);
	}
	Painter.Alpha = 1;
	Painter.Next();
}

void SNeonHud::PaintStreet(FNeonPainter& Painter) const
{
	Painter.Alpha = Playing.Alpha * Street.Alpha;
	if (Painter.Alpha <= 0)
	{
		return;
	}
	const float X = Margin + 2 * MapRadius + 42;
	const float Y = FNeonPainter::Height - Margin - 6;
	const float Age = static_cast<float>(Now - StreetSince);
	Painter.Slab(X, Y - 46, 4, 50, Pink);
	Painter.OutlinedText(X + 27, Y - 28, TEXT("天霧区"), ENeonFont::Japanese, 15, Pink);
	Painter.ArrivingText(X + 21, Y, StreetName, ENeonFont::Strong, 31, White, Age);
}

void SNeonHud::PaintObjective(FNeonPainter& Painter) const
{
	const float Age = static_cast<float>(Now - ObjectiveSince);
	const float Quiet = 1 - 0.38f * FMath::Clamp((Age - GetDefault<UNeonInterfaceSettings>()->ObjectiveSeconds) / 2, 0.0f, 1.0f);
	Painter.Alpha = Playing.Alpha * Objective.Alpha * Quiet;
	if (Painter.Alpha <= 0 || LastObjective.IsEmpty())
	{
		return;
	}
	const float X = Margin;
	const float Top = Margin;
	const TArray<FString> Lines = Painter.Wrap(LastObjective, ENeonFont::Strong, 34, 620);
	float Wide = 160;
	for (const FString& Line : Lines)
	{
		Wide = FMath::Max(Wide, Painter.Measure(Line, ENeonFont::Strong, 34));
	}
	const float Tall = 34 + Lines.Num() * 37;

	Painter.Glow(X, Top, Wide * 0.8f, Tall, 70, Fade(FLinearColor::Black, 0.42f));
	Painter.Slab(X, Top, 5, Tall, Pink);
	// A new task: light runs over it once.
	if (Age < 1.1f)
	{
		const float Run = NeonEase(Age / 0.45f);
		const float Rest = 1 - FMath::Clamp((Age - 0.25f) / 0.85f, 0.0f, 1.0f);
		Painter.Slab(X + 8, Top + 28, (Wide + 40) * Run, Tall - 26, Fade(Pink, 0.75f * Rest), Fade(Pink, 0.1f * Rest));
	}
	const float LabelX = X + 14 + Tall * FNeonPainter::Slant;
	const float LabelWide = Painter.OutlinedText(LabelX, Top + 15, TEXT("OBJECTIVE"), ENeonFont::Strong, 18, Pink, ENeonAlign::Left, 160);
	Painter.OutlinedText(LabelX + LabelWide + 8, Top + 14, TEXT("配達任務"), ENeonFont::Japanese, 13, Fade(Gray, 0.9f));
	for (int32 Index = 0; Index < Lines.Num(); ++Index)
	{
		const float Y = Top + 53 + Index * 37;
		Painter.ArrivingText(X + 14 + (Top + Tall - Y + 12) * FNeonPainter::Slant, Y, Lines[Index], ENeonFont::Strong, 34, White, Age - Index * 0.1f);
	}
	Painter.Next();
}

void SNeonHud::PaintClock(FNeonPainter& Painter) const
{
	Painter.Alpha = Playing.Alpha * Clock.Alpha;
	if (Painter.Alpha <= 0)
	{
		return;
	}
	const float Left = FMath::Max(Model->GetTimer(), 0.0f);
	const float X = Painter.GetWidth() / 2;
	const bool bUrgent = Left < 10;
	const float Beat = bUrgent ? 1 - FMath::Fractional(Left) : 0;
	// Tenths only matter in the last minute.
	const FString Words = Left >= 60 ? FString::Printf(TEXT("%d:%02d"), FMath::FloorToInt32(Left) / 60, FMath::FloorToInt32(Left) % 60) : FString::Printf(TEXT("%d.%d"), FMath::FloorToInt32(Left), FMath::FloorToInt32(Left * 10) % 10);
	const FLinearColor Color = bUrgent ? FMath::Lerp(Pink, White, FMath::Square(1 - Beat) * 0.6f) : White;
	Painter.Glow(X - 70, Margin, 140, 50, 70, Fade(FLinearColor::Black, 0.5f));
	Painter.OutlinedText(X, Margin + 12, TEXT("残り時間"), ENeonFont::Japanese, 14, bUrgent ? Pink : Gray, ENeonAlign::Middle);
	Painter.Digits(X, Margin + 72, Words, ENeonFont::Heavy, 78 + (bUrgent ? 8 * FMath::Square(1 - Beat) : 0), Color, ENeonAlign::Middle);
	for (const float Side : {-1.0f, 1.0f})
	{
		Painter.Line(FVector2f(X + Side * 96, Margin + 47), FVector2f(X + Side * 196, Margin + 47), 1.5f, Color, Fade(Color, 0));
	}
	Painter.Next();
}

void SNeonHud::PaintBar(FNeonPainter& Painter) const
{
	Painter.Alpha = Playing.Alpha * Bar.Alpha;
	if (Painter.Alpha <= 0)
	{
		return;
	}
	static constexpr float Wide = 330;
	static constexpr float Tall = 13;
	const float X = Painter.GetWidth() / 2 - Wide / 2;
	const float Y = Margin + 26 + 100 * Clock.Alpha;
	const FLinearColor Color = Model->BarShare >= 0 ? Model->BarColor : Amber;
	const float Alarm = ShownBar > 0.75f ? NeonPulse(Now, 3) : 0;
	Painter.Glow(X, Y - 16, Wide, 40, 50, Fade(FLinearColor::Black, 0.45f));
	Painter.OutlinedText(X + Wide / 2, Y - 8, LastBar, ENeonFont::Strong, 25, White, ENeonAlign::Middle);
	Painter.Slab(X, Y + 4, Wide, Tall, Fade(Glass, 0.85f));
	Painter.Slab(X, Y + 4, FMath::Max(Wide * ShownBar, 1.0f), Tall, FMath::Lerp(Fade(Color, 0.75f), White, Alarm * 0.4f), FMath::Lerp(Color, White, Alarm * 0.4f));
	for (int32 Part = 1; Part < 10; ++Part)
	{
		Painter.Slab(X + Wide * Part / 10 - 1, Y + 4, 2, Tall, Fade(Glass, 0.7f));
	}
	Painter.Next();
}

void SNeonHud::PaintWanted(FNeonPainter& Painter) const
{
	Painter.Alpha = Playing.Alpha * Wanted.Alpha;
	if (Painter.Alpha <= 0 || !Police)
	{
		return;
	}
	static constexpr float Step = 58;
	const float Right = Painter.GetWidth() - Margin;
	const bool bOver = Police->GetWanted() <= 0;
	const bool bSeen = Police->IsSeen() && !bOver;
	const float Bump = 1 - NeonEase(static_cast<float>(Now - StarsSince) / 0.5f);
	Painter.Glow(Right - Step * 3 + 20, Margin, Step * 3 - 20, 44, 60, Fade(FLinearColor::Black, 0.5f));
	for (int32 Star = 0; Star < 3; ++Star)
	{
		// The first one is on the right, new ones come in from there to the left.
		const FVector2f Middle(Right - 22 - Star * Step, Margin + 22);
		if (Star >= SeenStars)
		{
			Painter.Icon(ENeonIcon::WantedEmpty, Middle, 40, Fade(White, 0.3f));
			continue;
		}
		const float Beat = NeonPulse(Now + Star * 0.17, 2.2f);
		const FLinearColor Color = bSeen ? FMath::Lerp(PoliceRed, PoliceBlue, FMath::SmoothStep(0.3f, 0.7f, Beat)) : Fade(White, 0.35f + 0.65f * NeonPulse(Now, 1.3f));
		if (bSeen)
		{
			Painter.Glow(Middle.X - 8, Middle.Y - 8, 16, 16, 42, Fade(Color, 0.45f));
		}
		Painter.Icon(ENeonIcon::Wanted, Middle, 42 * (1 + 0.45f * Bump), Color);
	}
	const float Y = Margin + 74;
	if (bOver)
	{
		Painter.OutlinedText(Right, Y, TEXT("LOST THEM"), ENeonFont::Strong, 23, Cyan, ENeonAlign::Right, 80);
	}
	else if (bSeen)
	{
		Painter.OutlinedText(Right, Y, TEXT("手配中"), ENeonFont::Japanese, 17, PoliceRed, ENeonAlign::Right, 120);
	}
	else
	{
		// Fills up until they give up.
		static constexpr float Wide = 160;
		Painter.OutlinedText(Right - Wide - 14, Y, TEXT("HIDDEN"), ENeonFont::Strong, 21, White, ENeonAlign::Right, 80);
		Painter.Slab(Right - Wide, Y - 12, Wide, 9, Fade(Glass, 0.8f));
		Painter.Slab(Right - Wide, Y - 12, FMath::Max(Wide * FMath::Clamp(Police->GetEscapeShare(), 0.0f, 1.0f), 1.0f), 9, Cyan);
	}
	Painter.Next();
}

void SNeonHud::PaintNotices(FNeonPainter& Painter) const
{
	const float Right = Painter.GetWidth() - Margin;
	float Y = Margin + 108 * Wanted.Alpha;
	if (Money.Alpha > 0)
	{
		Painter.Alpha = Playing.Alpha * Money.Alpha;
		const FString Words = FString::FormatAsNumber(FMath::RoundToInt32(ShownMoney));
		Painter.Glow(Right - 150, Y, 150, 40, 50, Fade(FLinearColor::Black, 0.45f));
		const float Wide = Painter.OutlinedText(Right, Y + 38, Words, ENeonFont::Heavy, 52, White, ENeonAlign::Right);
		Painter.Icon(ENeonIcon::Yen, FVector2f(Right - Wide - 24, Y + 21), 25, Cyan);
	}
	Y += 58 * NeonEase(Money.Alpha);
	for (const UNeonHudModel::FNotice& Notice : Model->GetNotices())
	{
		const float Age = static_cast<float>(Now - Notice.Since);
		const float In = NeonEase(Age / 0.3f);
		const float Rest = FMath::Clamp((5 - Age) / 0.5f, 0.0f, 1.0f);
		Painter.Alpha = Playing.Alpha * FMath::Min(In, Rest);
		const float Wide = Painter.Measure(Notice.Text, ENeonFont::Strong, 26);
		const float X = Right + (1 - In) * 70;
		Painter.Gradient(X - Wide - 90, Y, Wide + 82, 40, Fade(Glass, 0), Fade(Glass, 0.82f));
		Painter.Slab(X - 12, Y, 4, 40, Cyan);
		Painter.OutlinedText(X - 22, Y + 28, Notice.Text, ENeonFont::Strong, 26, White, ENeonAlign::Right);
		Y += 48 * Rest;
	}
	Painter.Next();
}

void SNeonHud::PaintSpeed(FNeonPainter& Painter) const
{
	Painter.Alpha = Playing.Alpha * Driving.Alpha;
	if (Painter.Alpha <= 0)
	{
		return;
	}
	static constexpr float Radius = 116;
	static constexpr float From = -128;
	static constexpr float Turn = 256;
	static constexpr float RedFrom = 0.86f;
	Painter.Move = FVector2f((1 - NeonEase(Driving.Alpha)) * 60, 0);
	const FVector2f Middle(Painter.GetWidth() - Margin - Radius - 8, FNeonPainter::Height - Margin - Radius + 14);
	const bool bRed = ShownRpm > RedFrom;

	Painter.Glow(Middle.X - 70, Middle.Y - 70, 140, 140, 95, Fade(FLinearColor::Black, 0.62f));
	Painter.Arc(Middle, Radius, From, From + Turn, 10, Fade(Glass, 0.75f));
	Painter.Arc(Middle, Radius, From, From + Turn, 10, Fade(White, 0.12f));
	Painter.Arc(Middle, Radius + 9, From + Turn * RedFrom, From + Turn, 2, Pink);
	const float Fill = FMath::Max(ShownRpm, 0.005f);
	Painter.Arc(Middle, Radius, From, From + Turn * Fill, 10, Fade(White, 0.55f), bRed ? Pink : White);
	const float Needle = FMath::DegreesToRadians(From + Turn * Fill);
	const FVector2f Way(FMath::Sin(Needle), -FMath::Cos(Needle));
	Painter.Glow(Middle.X + Way.X * Radius - 2, Middle.Y + Way.Y * Radius - 2, 4, 4, 26, Fade(bRed ? Pink : White, 0.5f));
	Painter.Line(Middle + Way * (Radius - 11), Middle + Way * (Radius + 9), 3, bRed ? Pink : White);
	for (int32 Mark = 0; Mark <= 8; ++Mark)
	{
		const float Angle = FMath::DegreesToRadians(From + Turn * Mark / 8);
		const FVector2f Out(FMath::Sin(Angle), -FMath::Cos(Angle));
		Painter.Line(Middle + Out * (Radius - 14), Middle + Out * (Radius - 8), 1.5f, Fade(White, 0.5f));
	}

	Painter.OutlinedText(Middle.X, Middle.Y + 27, FString::FromInt(FMath::RoundToInt32(ShownSpeed)), ENeonFont::Heavy, 112, White, ENeonAlign::Middle);
	Painter.OutlinedText(Middle.X, Middle.Y + 53, TEXT("km/h"), ENeonFont::Strong, 21, Gray, ENeonAlign::Middle, 60);
	const FString Gear = ShownGear < 0 ? FString(TEXT("R")) : ShownGear == 0 ? FString(TEXT("N")) : FString::FromInt(ShownGear);
	Painter.Slab(Middle.X - 23, Middle.Y + 68, 38, 38, Fade(bRed ? Pink : Glass, 0.85f));
	Painter.Text(Middle.X, Middle.Y + 99, Gear, ENeonFont::Heavy, 43, White, ENeonAlign::Middle);

	// Damage: ten small plates that go out one after the other
	const float Hurt = 1 - FMath::Clamp(static_cast<float>(Now - CarHurtSeen) / 0.6f, 0.0f, 1.0f);
	if (CarHealth < 0.995f)
	{
		const FLinearColor Color = CarHealth < 0.3f ? Fade(Pink, 0.55f + 0.45f * NeonPulse(Now, 2)) : CarHealth < 0.6f ? Amber : White;
		const float X = Middle.X - 66;
		const float Y = Middle.Y - Radius - 38;
		Painter.Icon(ENeonIcon::Wrench, FVector2f(X - 13, Y + 7), 20, FMath::Lerp(Color, Pink, Hurt));
		for (int32 Plate = 0; Plate < 10; ++Plate)
		{
			const bool bOn = CarHealth * 10 > Plate;
			Painter.Slab(X + 4 + Plate * 14, Y, 11, 14, bOn ? FMath::Lerp(Color, Pink, Hurt) : Fade(Glass, 0.8f));
		}
	}
	Painter.Move = FVector2f::ZeroVector;
	Painter.Next();
}

void SNeonHud::PaintPrompt(FNeonPainter& Painter) const
{
	Painter.Alpha = Prompt.Alpha;
	if (Painter.Alpha <= 0 || LastPrompt.IsEmpty())
	{
		return;
	}
	static constexpr float Size = 44;
	static constexpr float Letters = 30;
	// Getting in and out of cars has its own button on the controller.
	const bool bAboutCar = LastPrompt.StartsWith(TEXT("Drive ")) || LastPrompt.StartsWith(TEXT("Take the ")) || LastPrompt.StartsWith(TEXT("Get out"));
	const FKey Button = !Owner->IsUsingGamepad() ? EKeys::E : bAboutCar ? EKeys::Gamepad_FaceButton_Top : EKeys::Gamepad_FaceButton_Left;
	const float KeyWide = Painter.MeasureKey(Button, Size);
	const float Wide = KeyWide + 18 + Painter.Measure(LastPrompt, ENeonFont::Strong, Letters);
	const float X = Painter.GetWidth() / 2 - Wide / 2;
	const float Y = 812 + (1 - Prompt.Alpha) * 10;
	Painter.Glow(X, Y - 14, Wide, 28, 46, Fade(FLinearColor::Black, 0.6f));
	const bool bHolding = PromptHold > 0;
	Painter.Key(X, Y, Button, Size, bHolding ? Pink : White);
	if (bHolding)
	{
		const FVector2f Middle(X + KeyWide / 2, Y);
		Painter.Arc(Middle, Size * 0.86f, 0, 360, 5, Fade(Glass, 0.75f));
		Painter.Arc(Middle, Size * 0.86f, 0, 359.9f * FMath::Clamp(PromptHold, 0.01f, 1.0f), 5, Pink);
	}
	Painter.OutlinedText(X + KeyWide + 18 + (bHolding ? 12 : 0), Y + 10, LastPrompt, ENeonFont::Strong, Letters, White);
	Painter.Alpha = 1;
	Painter.Next();
}

void SNeonHud::PaintSubtitle(FNeonPainter& Painter) const
{
	const FNeonSubtitle* Line = Model->GetSubtitle();
	if (!Line || !UNeonUserSettings::Get()->bSubtitles)
	{
		return;
	}
	static constexpr float Size = 34;
	static constexpr float Tall = 40;
	Painter.Alpha = FMath::Clamp(FMath::Min(Now - Line->From, Line->Until - Now) / 0.12, 0.0, 1.0);
	const TArray<FString> Lines = Painter.Wrap(Line->Text, ENeonFont::Text, Size, 1080);
	const float X = Painter.GetWidth() / 2;
	// Two lines fit into the lower black bar of a scene.
	const float Last = FNeonPainter::Height - FMath::Lerp(78.0f, 30.0f, Cinema.Alpha);
	const float First = Last - (Lines.Num() - 1) * Tall;
	float Wide = 0;
	for (const FString& Words : Lines)
	{
		Wide = FMath::Max(Wide, Painter.Measure(Words, ENeonFont::Text, Size));
	}
	if (Cinema.Alpha < 1)
	{
		Painter.Glow(X - Wide / 2, First - 52, Wide, Last - First + 58, 60, Fade(FLinearColor::Black, 0.62f * (1 - Cinema.Alpha)));
	}
	if (!Line->Speaker.IsEmpty())
	{
		// Everybody keeps a color.
		static const FLinearColor Voices[] = {Cyan, Amber, FLinearColor::FromSRGBColor(FColor(150, 255, 170)), FLinearColor::FromSRGBColor(FColor(196, 160, 255))};
		const FLinearColor Color = Line->Speaker.StartsWith(TEXT("Aki")) ? Pink : Voices[GetTypeHash(Line->Speaker) % UE_ARRAY_COUNT(Voices)];
		Painter.OutlinedText(X, First - 37, Line->Speaker.ToUpper(), ENeonFont::Strong, 22, Color, ENeonAlign::Middle, 140);
	}
	for (int32 Index = 0; Index < Lines.Num(); ++Index)
	{
		Painter.OutlinedText(X, First + Index * Tall, Lines[Index], ENeonFont::Text, Size, White, ENeonAlign::Middle);
	}
	Painter.Alpha = 1;
	Painter.Next();
}

void SNeonHud::PaintTitle(FNeonPainter& Painter) const
{
	const UNeonHudModel::FTitle& Title = Model->GetTitle();
	const float Age = static_cast<float>(Now - Title.Since);
	if (Title.Since < 0 || Age < 0 || Age > Title.Seconds || Title.Big.IsEmpty())
	{
		return;
	}
	const float In = NeonEase(Age / 0.45f);
	const float Out = FMath::Clamp((Title.Seconds - Age) / 0.45f, 0.0f, 1.0f);
	const float Width = Painter.GetWidth();
	const float X = Width / 2;
	const float Y = 430;
	const float Half = 118 * FMath::Min(In, NeonEase(Out));

	// A dark band that opens and closes
	Painter.Alpha = Out;
	Painter.Gradient(0, Y - Half, X, Half * 2, Fade(Glass, 0), Fade(Glass, 0.86f));
	Painter.Gradient(X, Y - Half, X, Half * 2, Fade(Glass, 0.86f), Fade(Glass, 0));
	const float Reach = Width * 0.42f * In;
	for (const float Side : {-1.0f, 1.0f})
	{
		Painter.Line(FVector2f(X, Y - Half), FVector2f(X + Side * Reach, Y - Half), 2, Title.Color, Fade(Title.Color, 0));
		Painter.Line(FVector2f(X, Y + Half), FVector2f(X + Side * Reach, Y + Half), 2, Title.Color, Fade(Title.Color, 0));
	}
	Painter.Next();

	const float Settle = FMath::Clamp((Age - 0.1f) / 0.3f, 0.0f, 1.0f);
	Painter.Alpha = Out * Settle;
	float Size = 172;
	const float Wide = Painter.Measure(Title.Big.ToUpper(), ENeonFont::Heavy, Size);
	Size *= FMath::Min(1.0f, Width * 0.8f / FMath::Max(Wide, 1.0f));
	const bool bSmall = !Title.Small.IsEmpty();
	// Capital letters of Teko are 0.64 high.
	const float Line = Y + Size * 0.32f - (bSmall ? 24 : 0);
	Painter.Glow(X - Wide * 0.35f, Y - 40, Wide * 0.7f, 60, 120, Fade(Title.Color, 0.16f));
	Painter.Next();
	Painter.ArrivingText(X, Line, Title.Big.ToUpper(), ENeonFont::Heavy, Size, Title.Color, Age - 0.1f, ENeonAlign::Middle);
	if (bSmall)
	{
		Painter.Alpha = Out * FMath::Clamp((Age - 0.35f) / 0.4f, 0.0f, 1.0f);
		Painter.OutlinedText(X, Y + 82, Title.Small, ENeonFont::Strong, 35, White, ENeonAlign::Middle, 60);
	}
	Painter.Alpha = 1;
	Painter.Next();
}
