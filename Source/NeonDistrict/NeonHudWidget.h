#pragma once

#include "CoreMinimal.h"
#include "Widgets/SLeafWidget.h"

class ANeonCharacter;
class ANeonVehicle;
class FNeonPainter;
class UNeonHudModel;
class UNeonInterface;
class UNeonPolice;
class UWorld;
struct FNeonMapView;
struct FNeonMarker;

/** Everything on the screen while playing. It reads UNeonHudModel, UNeonPolice, the player and the car, and never changes them. */
class SNeonHud : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SNeonHud) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& Arguments, UNeonInterface* NewOwner);

	virtual void Tick(const FGeometry& Geometry, const double SlateSeconds, const float SlateDelta) override;
	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& CullingRect, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool bParentEnabled) const override;
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1920, 1080); }

private:
	/** Something that comes and goes softly. */
	struct FShown
	{
		float Alpha = 0;
		void Update(bool bWanted, float Delta, float InSeconds = 0.2f, float OutSeconds = 0.5f)
		{
			Alpha = FMath::Clamp(Alpha + (bWanted ? Delta / InSeconds : -Delta / OutSeconds), 0.0f, 1.0f);
		}
	};

	void UpdateMinimap(float Delta);
	void UpdateSounds();
	void PaintMarkers(FNeonPainter& Painter) const;
	void PaintMinimap(FNeonPainter& Painter) const;
	void PaintMapMarker(FNeonPainter& Painter, const FNeonMapView& View, float Radius, const FNeonMarker& Marker) const;
	void PaintSearch(FNeonPainter& Painter, const FNeonMapView& View, float Radius) const;
	void PaintStreet(FNeonPainter& Painter) const;
	void PaintObjective(FNeonPainter& Painter) const;
	void PaintClock(FNeonPainter& Painter) const;
	void PaintBar(FNeonPainter& Painter) const;
	void PaintWanted(FNeonPainter& Painter) const;
	void PaintNotices(FNeonPainter& Painter) const;
	void PaintSpeed(FNeonPainter& Painter) const;
	void PaintPrompt(FNeonPainter& Painter) const;
	void PaintSubtitle(FNeonPainter& Painter) const;
	void PaintTitle(FNeonPainter& Painter) const;
	void PaintHurt(FNeonPainter& Painter) const;

	TWeakObjectPtr<UNeonInterface> Owner;

	// Looked up again in every frame, valid only while painting
	UWorld* World = nullptr;
	UNeonHudModel* Model = nullptr;
	UNeonPolice* Police = nullptr;
	ANeonCharacter* Player = nullptr;
	ANeonVehicle* Car = nullptr;
	/** World seconds: they stop while the game is paused. */
	double Now = 0;

	FShown Playing;
	FShown Driving;
	FShown Health;
	FShown Wanted;
	FShown Cinema;
	FShown Prompt;
	FShown Bar;
	FShown Clock;
	FShown Money;
	FShown Street;
	FShown Objective;

	// Minimap
	double CameraYaw = 0;
	float MapReach = 9000;
	float SeenHealth = 1;
	double HurtSeen = -100;

	// Speed
	float ShownSpeed = 0;
	float ShownRpm = 0;
	float CarHealth = 1;
	double CarHurtSeen = -100;
	int32 ShownGear = 1;

	FString StreetName;
	double StreetSince = 0;
	double NextStreetCheck = 0;
	FString LastPrompt;
	float PromptHold = 0;
	FString LastObjective;
	double ObjectiveSince = 0;
	FString LastBar;
	float ShownBar = 0;
	double LastNotice = -1;
	double NextHeartbeat = 0;
	int32 KnownMoney = -1;
	float ShownMoney = 0;
	double MoneySince = -100;
	int32 SeenStars = 0;
	double StarsSince = -100;
};
