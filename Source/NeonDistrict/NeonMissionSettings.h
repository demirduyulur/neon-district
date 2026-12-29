#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"

#include "NeonMissionSettings.generated.h"

/** Everything about the missions that somebody may want to tune. Config/DefaultGame.ini can change every number. cm, seconds, degrees. */
UCLASS(Config = Game, DefaultConfig)
class UNeonMissionSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	// Yen

	UPROPERTY(Config, EditAnywhere, Category = "Rewards")
	int32 UmbrellaReward = 80000;

	UPROPERTY(Config, EditAnywhere, Category = "Rewards")
	int32 BlackoutReward = 150000;

	UPROPERTY(Config, EditAnywhere, Category = "Rewards")
	int32 TailLightsReward = 500000;

	/** A courier job pays this much plus the second number for every 100 m. */
	UPROPERTY(Config, EditAnywhere, Category = "Rewards")
	int32 CourierBase = 1500;

	UPROPERTY(Config, EditAnywhere, Category = "Rewards")
	int32 CourierPer100Meters = 900;

	// Guards

	/** How far a guard sees with the city lights on */
	UPROPERTY(Config, EditAnywhere, Category = "Guards")
	float GuardSight = 1900;

	/** Half of the view cone */
	UPROPERTY(Config, EditAnywhere, Category = "Guards")
	float GuardAngle = 42;

	/** The same for the flashlight in the dark */
	UPROPERTY(Config, EditAnywhere, Category = "Guards")
	float LampReach = 1500;

	UPROPERTY(Config, EditAnywhere, Category = "Guards")
	float LampAngle = 23;

	/** Until a guard is sure: at arm's length and at the end of its sight */
	UPROPERTY(Config, EditAnywhere, Category = "Guards")
	float SureSecondsNear = 0.5f;

	UPROPERTY(Config, EditAnywhere, Category = "Guards")
	float SureSecondsFar = 3.2f;

	/** Suspicion that goes away per second */
	UPROPERTY(Config, EditAnywhere, Category = "Guards")
	float Forget = 0.14f;

	/** Candela */
	UPROPERTY(Config, EditAnywhere, Category = "Guards")
	float LampBrightness = 220;

	// Red Umbrella

	/** Mio waits this long. */
	UPROPERTY(Config, EditAnywhere, Category = "Red Umbrella")
	float FindSeconds = 330;

	/** Speed of the men in suits: while the player runs, and while the player stands around */
	UPROPERTY(Config, EditAnywhere, Category = "Red Umbrella")
	float SuitSpeed = 455;

	UPROPERTY(Config, EditAnywhere, Category = "Red Umbrella")
	float SuitSpeedFast = 590;

	/** 0 to 1, how hard the vans ram */
	UPROPERTY(Config, EditAnywhere, Category = "Red Umbrella")
	float VanSkill = 0.5f;

	/** Seconds to deliver: a base, and the length of the way divided by this speed */
	UPROPERTY(Config, EditAnywhere, Category = "Red Umbrella")
	float DeliverBase = 90;

	UPROPERTY(Config, EditAnywhere, Category = "Red Umbrella")
	float DeliverSpeed = 850;

	// Blackout

	UPROPERTY(Config, EditAnywhere, Category = "Blackout")
	float CutSeconds = 6;

	/** Radius around the network node, and how long the copy takes */
	UPROPERTY(Config, EditAnywhere, Category = "Blackout")
	float LinkRadius = 1600;

	UPROPERTY(Config, EditAnywhere, Category = "Blackout")
	float LinkSeconds = 60;

	// Tail Lights

	UPROPERTY(Config, EditAnywhere, Category = "Tail Lights")
	float FollowNear = 2500;

	UPROPERTY(Config, EditAnywhere, Category = "Tail Lights")
	float FollowFar = 9000;

	/** Speed of the silver car compared to the usual one of each street */
	UPROPERTY(Config, EditAnywhere, Category = "Tail Lights")
	float FollowSpeed = 0.8f;

	/** 0 to 1, how well the silver car flees and the vans ram */
	UPROPERTY(Config, EditAnywhere, Category = "Tail Lights")
	float FleeSkill = 0.45f;

	UPROPERTY(Config, EditAnywhere, Category = "Tail Lights")
	float FleeVanSkill = 0.4f;

	UPROPERTY(Config, EditAnywhere, Category = "Tail Lights")
	float RaceSeconds = 100;
};
