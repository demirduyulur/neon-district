#pragma once

#include "Camera/PlayerCameraManager.h"
#include "CoreMinimal.h"

#include "NeonCamera.generated.h"

class ANeonCharacter;
class ANeonVehicle;

/** Where the camera looks from while the player drives */
enum class ENeonCarView : uint8
{
	Behind,
	Far,
	Bumper,
	Count
};

/**
 * The camera of the game: over the shoulder on foot, behind the car while driving, and a slow flight above the crossing
 * for the start screen. Scenes and the benchmark take over by making another actor the view target.
 */
UCLASS()
class ANeonCameraManager : public APlayerCameraManager
{
	GENERATED_BODY()

public:
	ANeonCameraManager();

	/** The player suddenly is somewhere else: starts there without a swing. */
	void Cut();
	/** 0 to 1. Calms down by itself. */
	void AddShake(float Strength);
	/** Sinks for a moment, after a landing. 0 to 1 */
	void Dip(float Strength);

	/** How far mouse or stick moved the view, in degrees. In a car the view comes back by itself. */
	void Look(const FVector2D& Degrees, bool bFromStick);
	void SetLookBack(bool bBack) { bLookBack = bBack; }
	void SwapShoulder() { bLeftShoulder = !bLeftShoulder; }
	/** On foot nearer or further, in a car the next view */
	void NextView();
	/** In a car: at the bumper or back */
	void ToggleBumper();
	ENeonCarView GetCarView() const { return CarView; }

	/** The start screen */
	void SetFlight(bool bOn);
	bool IsFlying() const { return bFlight; }

protected:
	virtual void UpdateViewTarget(FTViewTarget& OutVT, float DeltaTime) override;

private:
	struct FView
	{
		FVector Place = FVector::ZeroVector;
		FRotator Turn = FRotator::ZeroRotator;
		float Angle = 80;
	};

	void UpdateWalkView(const ANeonCharacter& Player, float DeltaTime, FView& Out);
	void UpdateCarView(const ANeonCharacter& Player, const ANeonVehicle& Car, float DeltaTime, FView& Out);
	void UpdateFlight(float DeltaTime, FView& Out);
	void AddLife(const ANeonCharacter& Player, float DeltaTime, FView& View);
	/** How far a ball gets from one point to another, 0 to 1. Lamp posts and other thin things don't count. */
	float FindRoom(const FVector& From, const FVector& To, const AActor* Ignore) const;
	bool IsInsideWall(const FVector& At, const AActor* Ignore) const;

	bool bCut = true;
	bool bLookBack = false;
	bool bFlight = false;

	// On foot
	FVector Middle = FVector::ZeroVector;
	float Room = 1;
	float RoomSpeed = 0;
	float RoomWait = 0;
	float SideRoom = 1;
	float Shoulder = 1;
	bool bLeftShoulder = false;
	bool bNear = false;
	float Closeness = 0;
	float SprintShare = 0;
	float SneakShare = 0;
	float AirShare = 0;
	float DownShare = 0;
	float BackYaw = 0;

	// In a car
	ENeonCarView CarView = ENeonCarView::Behind;
	ENeonCarView LastView = ENeonCarView::Behind;
	bool bWasInCar = false;
	double CarYaw = 0;
	double CarPitch = 0;
	double CarHeight = 0;
	float CarRoom = 1;
	float Bend = 0;
	float Pull = 0;
	float LastSpeed = 0;
	FRotator FreeLook = FRotator::ZeroRotator;
	double LookedAt = -10;
	double ReverseSince = -1;

	// Changing between walking and driving
	FView BlendFrom;
	FView Shown;
	float BlendLeft = 0;
	float BlendSeconds = 1;

	// Life
	double Clock = 0;
	double NoiseTime = 0;
	float Shake = 0;
	float DipNow = 0;
	float DipSpeed = 0;
	double FlightTime = 0;
};
