#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"

#include "NeonPlayerSettings.generated.h"

/** How the player moves and what the camera does. Config/DefaultGame.ini can change every number. cm, seconds, degrees. */
UCLASS(Config = Game, DefaultConfig)
class UNeonPlayerSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	// On foot

	UPROPERTY(Config, EditAnywhere, Category = "Walking")
	float SneakSpeed = 120;

	UPROPERTY(Config, EditAnywhere, Category = "Walking")
	float WalkSpeed = 160;

	UPROPERTY(Config, EditAnywhere, Category = "Walking")
	float JogSpeed = 380;

	UPROPERTY(Config, EditAnywhere, Category = "Walking")
	float SprintSpeed = 620;

	/** cm per second each second, from standing up to jogging */
	UPROPERTY(Config, EditAnywhere, Category = "Walking")
	float Acceleration = 1300;

	/** The same from jogging up to sprinting */
	UPROPERTY(Config, EditAnywhere, Category = "Walking")
	float SprintAcceleration = 520;

	UPROPERTY(Config, EditAnywhere, Category = "Walking")
	float Braking = 1250;

	/** How fast the direction of movement follows the keys. Lower feels heavier. */
	UPROPERTY(Config, EditAnywhere, Category = "Walking")
	float Grip = 6.5f;

	UPROPERTY(Config, EditAnywhere, Category = "Walking")
	float SprintGrip = 3.8f;

	/** Degrees per second the body turns at most, slow and sprinting */
	UPROPERTY(Config, EditAnywhere, Category = "Walking")
	float TurnSpeed = 620;

	UPROPERTY(Config, EditAnywhere, Category = "Walking")
	float SprintTurnSpeed = 330;

	/** How high the feet get in a normal jump */
	UPROPERTY(Config, EditAnywhere, Category = "Jumping")
	float JumpHeight = 88;

	UPROPERTY(Config, EditAnywhere, Category = "Jumping")
	float Gravity = 1.35f;

	/** Obstacles between these heights are hopped over with the jump key. */
	UPROPERTY(Config, EditAnywhere, Category = "Jumping")
	float HopMinHeight = 35;

	UPROPERTY(Config, EditAnywhere, Category = "Jumping")
	float HopMaxHeight = 135;

	/** Falls higher than this hurt. */
	UPROPERTY(Config, EditAnywhere, Category = "Jumping")
	float SafeFall = 420;

	/** A fall this high takes all health. */
	UPROPERTY(Config, EditAnywhere, Category = "Jumping")
	float DeadlyFall = 1300;

	/** Seconds without damage until health comes back, and how much of it per second */
	UPROPERTY(Config, EditAnywhere, Category = "Health")
	float HealAfter = 6;

	UPROPERTY(Config, EditAnywhere, Category = "Health")
	float HealPerSecond = 0.16f;

	// Looking around

	/** Degrees for one step of the mouse at sensitivity 1 */
	UPROPERTY(Config, EditAnywhere, Category = "Looking")
	float MouseDegrees = 0.12f;

	/** Degrees per second with the stick fully pressed at sensitivity 1 */
	UPROPERTY(Config, EditAnywhere, Category = "Looking")
	FVector2D StickDegrees = FVector2D(190, 115);

	// Camera on foot

	UPROPERTY(Config, EditAnywhere, Category = "Camera")
	float CameraDistance = 350;

	/** To the right of the player, and above the feet */
	UPROPERTY(Config, EditAnywhere, Category = "Camera")
	float CameraShoulder = 52;

	UPROPERTY(Config, EditAnywhere, Category = "Camera")
	float CameraHeight = 152;

	UPROPERTY(Config, EditAnywhere, Category = "Camera")
	float FieldOfView = 78;

	/** Added while sprinting */
	UPROPERTY(Config, EditAnywhere, Category = "Camera")
	float SprintFieldOfView = 9;

	/** 0 keeps the camera perfectly still. */
	UPROPERTY(Config, EditAnywhere, Category = "Camera")
	float Handheld = 1;

	/** Radius of the ball that keeps the camera out of walls */
	UPROPERTY(Config, EditAnywhere, Category = "Camera")
	float CameraSize = 15;

	// Camera while driving

	UPROPERTY(Config, EditAnywhere, Category = "Driving camera")
	float DrivingFieldOfView = 80;

	/** Added at 180 km/h */
	UPROPERTY(Config, EditAnywhere, Category = "Driving camera")
	float FastFieldOfView = 18;

	/** Seconds the camera needs for half of a turn of the car */
	UPROPERTY(Config, EditAnywhere, Category = "Driving camera")
	float DrivingLag = 0.16f;

	/** Seconds without looking around until the camera goes back behind the car */
	UPROPERTY(Config, EditAnywhere, Category = "Driving camera")
	float LookReturnSeconds = 1.4f;

	// Driving with keys: how fast the steering wheel turns, in full turns to one side per second

	UPROPERTY(Config, EditAnywhere, Category = "Driving")
	float KeySteerSpeed = 3.4f;

	UPROPERTY(Config, EditAnywhere, Category = "Driving")
	float KeySteerSpeedFast = 1.9f;

	UPROPERTY(Config, EditAnywhere, Category = "Driving")
	float KeySteerReturn = 5.5f;

	/** Share of the full steering that keys reach at 160 km/h */
	UPROPERTY(Config, EditAnywhere, Category = "Driving")
	float KeySteerFastShare = 0.6f;

	/** Above this speed in km/h the car brakes before the player gets out. */
	UPROPERTY(Config, EditAnywhere, Category = "Driving")
	float GetOutSpeed = 28;

	// The start screen: a closed flight through these points, looking at the ones below

	UPROPERTY(Config, EditAnywhere, Category = "Start screen")
	TArray<FVector> FlightPoints = {FVector(-4200, -1300, 1500), FVector(-1700, -2100, 1150), FVector(500, -2700, 1300), FVector(1300, -500, 1500), FVector(400, 1300, 1200), FVector(-1900, 1500, 1050), FVector(-4000, 500, 1300)};

	UPROPERTY(Config, EditAnywhere, Category = "Start screen")
	TArray<FVector> FlightLooks = {FVector(2500, 0, 900), FVector(2600, 900, 900), FVector(500, 2600, 700), FVector(-3000, 600, 500), FVector(-900, -5000, 900), FVector(2700, -2600, 1100), FVector(3500, -300, 1100)};

	/** From one point to the next */
	UPROPERTY(Config, EditAnywhere, Category = "Start screen")
	float FlightSeconds = 19;

	// Game

	UPROPERTY(Config, EditAnywhere, Category = "Game")
	float AutosaveSeconds = 120;

	/** Yen that it costs to be caught or picked up from the street, at most what the player has */
	UPROPERTY(Config, EditAnywhere, Category = "Game")
	int32 ComeBackPrice = 3000;
};
