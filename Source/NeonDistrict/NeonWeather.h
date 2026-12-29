#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Subsystems/WorldSubsystem.h"

#include "NeonWeather.generated.h"

class UDirectionalLightComponent;
class UExponentialHeightFogComponent;
class ULightComponent;
class UMaterialInstanceDynamic;
class UMaterialParameterCollection;
class UStaticMeshComponent;
class UTexture2D;

/** Lightning struck. The thunder should be heard after so many seconds, with this loudness from 0 to 1. */
DECLARE_MULTICAST_DELEGATE_TwoParams(FNeonThunder, float /*Seconds*/, float /*Loudness*/);

/**
 * Rain around the camera, lightning, and the numbers that all materials of the city share: power, wetness, rain and the
 * broadcast on the screens. Every map has exactly one, which appears by itself.
 */
UCLASS()
class ANeonWeather : public AActor
{
	GENERATED_BODY()

public:
	ANeonWeather();

	/** The one weather of this world. Null only outside of a running game. */
	static ANeonWeather* Get(const UObject* WorldContext);

	/** 1 is normal, 0 a blackout. Signs, windows and lamps flicker on the way. Lamps of actors with the tag KeepPower stay as they are. */
	void SetPower(float Target, float Seconds);
	float GetPower() const { return Power; }

	/** The big screens show the evidence. */
	void SetBroadcast(bool bOn);

	/** 0 stops the rain, 1 is the usual one. It changes slowly, and the ground dries or gets wet even slower. */
	void SetRain(float Target);
	float GetRain() const { return Rain; }

	/** How much of the sky above the camera is covered, 0 to 1. For the sound of the rain. */
	float GetShelter() const { return Shelter; }

	/** Lightning now, besides the one that comes every 40 to 120 seconds. */
	void Strike();
	FNeonThunder OnThunder;

	virtual void Tick(float DeltaSeconds) override;

protected:
	virtual void BeginPlay() override;

private:
	struct FLamp
	{
		TWeakObjectPtr<ULightComponent> Light;
		float Intensity = 0;
	};

	void LookAtRoofs(const FVector& Camera);
	void UpdatePower(float DeltaSeconds);
	void UpdateLightning(float DeltaSeconds);
	void FindLamps();
	void DimLamps(float Share);
	void Share(FName Name, float Value) const;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Streaks;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Splashes;

	UPROPERTY()
	TObjectPtr<UMaterialParameterCollection> Switches;

	/** The highest surface around the camera, one pixel for every half meter: height and slope in meters */
	UPROPERTY()
	TObjectPtr<UTexture2D> RoofPicture;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> Sky;

	TWeakObjectPtr<UDirectionalLightComponent> Flash;
	TWeakObjectPtr<UExponentialHeightFogComponent> Fog;
	float MistHeight = 0;

	TArray<FVector4f> Roofs;
	/** Which place of the world every pixel shows right now */
	TArray<FIntPoint> RoofPlaces;
	/** Pixels sorted by their distance from the middle, so that the nearest ones are looked at first */
	TArray<FIntPoint> Order;

	TArray<FLamp> Lamps;

	float Power = 1;
	float PowerFrom = 1;
	float PowerTarget = 1;
	float PowerSeconds = 0;
	float PowerTime = 0;
	float LampShare = 1;

	float Rain = 1;
	float RainTarget = 1;
	float Wet = 1;
	float Broadcast = 0;
	float BroadcastTarget = 0;
	float Shelter = 0;

	float NextStrike = 0;
	float StrikeTime = -1;
	FRandomStream Dice;
};

/** Puts the weather into every world that is played. */
UCLASS()
class UNeonWeatherStarter : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void OnWorldBeginPlay(UWorld& World) override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

	UPROPERTY()
	TObjectPtr<ANeonWeather> Weather;
};
