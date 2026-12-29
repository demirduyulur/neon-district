#pragma once

#include "CoreMinimal.h"
#include "Tasks/Task.h"

class FNeonPainter;
class UNeonCity;
class UTexture2D;
class UWorld;
struct FNeonMarker;
struct FSlateBrush;

/** Where a map looks: this place lies in the middle, and the direction Yaw points up. */
struct FNeonMapView
{
	FVector2D At = FVector2D::ZeroVector;
	/** Degrees, 0 has north at the top. */
	double Yaw = 0;
	/** Units on the screen per cm in the city */
	float Scale = 0.01f;
	/** Middle of the map on the screen */
	FVector2f Middle = FVector2f::ZeroVector;

	FVector2f ToScreen(const FVector2D& Place) const;
	FVector2D ToCity(const FVector2f& Point) const;
};

/** The map of the city: its picture and the way to the goal. The minimap and the large map both draw from it. */
class FNeonMap
{
public:
	~FNeonMap();

	/** Loads the picture of this world's city, in the background. Does nothing if it already has it. */
	void Load(const UWorld* World);
	/** Keeps the way to the goal up to date. Call it every frame. */
	void Update(const UWorld* World, float DeltaSeconds);
	/** Lets go of everything, for example when the world ends. */
	void Reset();

	/** The way from the player to the goal, in cm. Empty without a goal. */
	const TArray<FVector2D>& GetRoute() const { return Route; }
	/** The marker the route leads to: the player's own waypoint first, then the goal of the mission. */
	static const FNeonMarker* FindGoal(const UWorld* World);

	/** The picture inside a circle. It gets darker at the rim. */
	void PaintRound(FNeonPainter& Painter, const FNeonMapView& View, float Radius, float Brightness) const;
	/** The picture inside a box. */
	void PaintBox(FNeonPainter& Painter, const FNeonMapView& View, const FVector2f& From, const FVector2f& To, float Brightness) const;
	/** The way to the goal, cut off at a circle if Radius is above 0. Seconds lets it flow. */
	void PaintRoute(FNeonPainter& Painter, const FNeonMapView& View, float Radius, float Thickness, double Seconds) const;

private:
	struct FPlan
	{
		TArray<FVector2D> Points;
	};
	/** The picture and smaller copies of it, 4 bytes per pixel */
	struct FPicture
	{
		FIntPoint Size;
		TArray64<uint8> Pixels;
	};

	void FinishLoading();
	void StartPlan(const UNeonCity& City, const FVector& From, const FVector& Direction, const FVector& To, bool bByCar);
	FVector2f GetUv(const FVector2D& Place) const;

	TStrongObjectPtr<UTexture2D> Texture;
	TSharedPtr<FSlateBrush> Brush;
	FBox2D Area = FBox2D(ForceInit);
	UE::Tasks::TTask<TSharedPtr<TArray<FPicture>>> Loading;
	bool bLoading = false;
	bool bTried = false;

	TArray<FVector2D> Route;
	UE::Tasks::TTask<FPlan> Planning;
	bool bPlanning = false;
	FVector PlannedGoal = FVector::ZeroVector;
	bool bPlannedByCar = false;
	double NextPlan = 0;
};
