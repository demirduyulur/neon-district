#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"

#include "NeonSettings.generated.h"

/** A screen mode the player can pick, with the frame rates it has to reach. */
USTRUCT()
struct FNeonMode
{
	GENERATED_BODY()

	/** No spaces: the benchmark's result line uses it. */
	UPROPERTY(EditAnywhere, Category = "Mode")
	FString Name;

	/** The upscaler delivers this many pixels. A screen with more pixels stretches them. */
	UPROPERTY(EditAnywhere, Category = "Mode")
	int32 Width = 0;

	UPROPERTY(EditAnywhere, Category = "Mode")
	int32 Height = 0;

	/** Rendered share of the width and height. The rest is upscaled. TAAU can't go below 50. */
	UPROPERTY(EditAnywhere, Category = "Mode")
	float ScreenPercentage = 0;

	/** Highest frame rate while playing, or 0 for no limit. Benchmarks ignore it. */
	UPROPERTY(EditAnywhere, Category = "Mode")
	float FrameCap = 0;

	/** Hard limit: with a lower 1% low the benchmark fails. */
	UPROPERTY(EditAnywhere, Category = "Mode")
	float MinLowFps = 0;

	/** What we aim for. The overlay turns red below it, but the benchmark doesn't fail. */
	UPROPERTY(EditAnywhere, Category = "Mode")
	float TargetAverageFps = 0;
};

/** A place on the way of the benchmark's camera. */
USTRUCT()
struct FNeonRoutePoint
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Route")
	FVector At = FVector::ZeroVector;

	/** How fast the camera is here, in cm per second. In between, the speed changes smoothly. */
	UPROPERTY(EditAnywhere, Category = "Route")
	float Speed = 500;
};

/** Everything that can be tuned without compiling. The values are in Config/DefaultGame.ini. */
UCLASS(Config = Game, DefaultConfig)
class UNeonSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/** The first one is the default. */
	UPROPERTY(Config, EditAnywhere, Category = "Screen")
	TArray<FNeonMode> Modes;

	UPROPERTY(Config, EditAnywhere, Category = "Benchmark")
	float MemoryLimitGB = 0;

	/** How far the highest memory of a flight's last lap may be above that of the first lap. More counts as a leak. */
	UPROPERTY(Config, EditAnywhere, Category = "Benchmark")
	float MemoryGrowthLimitGB = 0;

	/** The camera goes through these points in a closed loop. */
	UPROPERTY(Config, EditAnywhere, Category = "Benchmark")
	TArray<FNeonRoutePoint> Route;

	/** How long the camera waits at the start, so that loading doesn't count. Then it waits for green at the crossing. */
	UPROPERTY(Config, EditAnywhere, Category = "Benchmark")
	float WarmUpSeconds = 0;
};
