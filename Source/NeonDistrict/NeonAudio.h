#pragma once

#include "Components/SceneComponent.h"
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Subsystems/WorldSubsystem.h"

#include "NeonAudio.generated.h"

class ANeonSoundSpot;
class UAudioComponent;
class UNeonEngineSound;
class UQuartzClockHandle;
class UReverbEffect;
class USoundSubmix;
class USoundWave;
class USubmixEffectDynamicsProcessorPreset;

/** Which piece of music plays. */
UENUM(BlueprintType)
enum class ENeonMusic : uint8
{
	None,
	Menu,
	Calm,
	Tension,
	Chase,
	Finale,
	Credits
};

/** Which engine a car has. */
UENUM(BlueprintType)
enum class ENeonEngine : uint8
{
	Sport,
	Taxi,
	Van
};

/** A flash in the clouds, from 0 (far away) to 1 (close). The thunder follows by itself. */
DECLARE_MULTICAST_DELEGATE_OneParam(FNeonLightning, float);

/** One sound with its numbered variants, for example Step1 to Step8. */
USTRUCT()
struct FNeonSound
{
	GENERATED_BODY()

	UPROPERTY()
	TArray<TObjectPtr<USoundWave>> Waves;

	int32 Last = INDEX_NONE;
	double LastTime = -1;
};

/** One loop that surrounds the player and follows its targets slowly. */
USTRUCT()
struct FNeonLayer
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<UAudioComponent> Part;

	float Volume = 0;
	float Target = 0;
	float Cutoff = 20000;
	float TargetCutoff = 20000;
};

/** Raises the pitch of things that come closer and lowers it when they drive away. */
struct FNeonDoppler
{
	float Update(const FVector& Source, const FVector& Listener, float DeltaSeconds);

private:
	double LastDistance = -1;
	float Speed = 0;
};

/**
 * Everything you hear. The sounds are the assets in /Game/Audio, made by Tools/sound and imported by Tools/unreal/sound.py.
 *
 *   UNeonAudio::Get(this)->Play("Accept");
 *   UNeonAudio::Get(this)->Play("Step", GetActorLocation());
 *
 * "Step" picks another one of Step1 to Step8 every time. The same sound twice within a quarter second and without a place counts once.
 * Without an audio device (-nosound) all functions do nothing.
 */
UCLASS()
class UNeonAudio : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Exists in every running game. */
	static UNeonAudio* Get(const UObject* WorldContext);

	/**
	 * Plays a sound at a place, or without a place in both ears. Loops play until you stop the component that this returns.
	 * It destroys itself when it stops, so keep it in a weak pointer. Null without an audio device.
	 */
	UAudioComponent* Play(FName Sound, const TOptional<FVector>& Location = {}, float Volume = 1, float Pitch = 1);

	/** Like Play, but the sound moves with something. */
	UAudioComponent* PlayOn(FName Sound, USceneComponent* Parent, float Volume = 1, float Pitch = 1);

	/** What surrounds the player, with shares from 0 to 1. Call it whenever something changes, or every frame. */
	void SetAmbience(float Rain, float Crowd, bool bInsideCar, bool bUnderRoof);

	/** Rain drums on an open umbrella. */
	void SetUmbrella(bool bOpen) { bUmbrella = bOpen; }

	/** The blackout: the district powers down, and everything that needs electricity falls silent until the power is back. */
	void SetPower(bool bOn);
	bool HasPower() const { return bPower; }

	/** Changes the music on the beat. */
	void SetMusic(ENeonMusic State);
	ENeonMusic GetMusic() const { return WantedMusic; }

	/** How dangerous it is, from 0 to 1. Pieces with a second layer bring it in: drums and lead in the chase, a pulse in the tension. */
	void SetIntensity(float Share) { Intensity = FMath::Clamp(Share, 0.0f, 1.0f); }

	/** From 0 to 1, as sliders show them. They start with the player's choices in UNeonUserSettings. */
	void SetMasterVolume(float Volume);
	void SetMusicVolume(float Volume);
	void SetEffectsVolume(float Volume);
	float GetMasterVolume() const { return MasterVolume; }
	float GetMusicVolume() const { return MusicVolume; }
	float GetEffectsVolume() const { return EffectsVolume; }

	/** Tells the sky when to flash. */
	FNeonLightning OnLightning;

	// For the components below
	bool IsSilent() const { return bSilent; }
	bool IsInsideCar() const { return bInsideCar; }
	FVector GetListener() const { return Listener; }
	UAudioComponent* MakeLoop(FName Sound, USceneComponent* Parent);
	static void DriveLoop(UAudioComponent* Loop, float Volume, float Pitch, float Cutoff = 20000);
	void AddCar(UNeonEngineSound* Car);
	void RemoveCar(UNeonEngineSound* Car);
	void AddSpot(ANeonSoundSpot* Spot);
	void RemoveSpot(ANeonSoundSpot* Spot);

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void OnWorldBeginPlay(UWorld& World) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableWhenPaused() const override { return true; }

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	USoundWave* Pick(FName Sound, float& Volume, float& Pitch);
	double GetClock() const;
	void UpdateAmbience(float DeltaSeconds);
	void UpdateThunder(float DeltaSeconds);
	void UpdateMusic(float DeltaSeconds);
	void StartMusic();
	void ChooseCars();
	void ApplyVolumes();

	UPROPERTY()
	TMap<FName, FNeonSound> Sounds;

	UPROPERTY()
	TObjectPtr<USoundSubmix> MusicSubmix;

	UPROPERTY()
	TObjectPtr<USoundSubmix> EffectsSubmix;

	UPROPERTY()
	TObjectPtr<USubmixEffectDynamicsProcessorPreset> Limiter;

	UPROPERTY()
	TObjectPtr<UReverbEffect> StreetEcho;

	enum ELayer { Rain, RainRoof, RainUmbrella, City, Crowd, LayerCount };

	UPROPERTY()
	FNeonLayer Layers[LayerCount];

	UPROPERTY()
	TObjectPtr<UAudioComponent> MusicBase;

	UPROPERTY()
	TObjectPtr<UAudioComponent> MusicHigh;

	UPROPERTY()
	TObjectPtr<UQuartzClockHandle> MusicClock;

	TArray<TWeakObjectPtr<UNeonEngineSound>> Cars;
	TArray<TWeakObjectPtr<ANeonSoundSpot>> Spots;

	FVector Listener = FVector::ZeroVector;
	double LastTick = 0;
	double NextCarChoice = 0;
	bool bSilent = true;

	float RainShare = 0;
	float CrowdShare = 0;
	bool bInsideCar = false;
	bool bUnderRoof = false;
	bool bUmbrella = false;
	bool bPower = true;

	float ThunderWait = 40;
	float ThunderStrength = 0;
	bool bFlashed = false;

	float MasterVolume = 0.8f;
	float MusicVolume = 0.7f;
	float EffectsVolume = 0.85f;

	ENeonMusic Music = ENeonMusic::None;
	ENeonMusic WantedMusic = ENeonMusic::None;
	double MusicStart = 0;
	double SwitchTime = 0;
	double DuckUntil = 0;
	float Duck = 1;
	float AppliedDuck = 1;
	float Intensity = 0;
	float HighVolume = 0;
	int32 ClockCount = 0;
};

/**
 * The sound of one car: engine loops that fade into each other, tires on wet asphalt, horn and gears.
 * Attach it to the car, call SetRunning(true), then SetState or SetSpeed every frame. Only the cars closest to the player are heard.
 */
UCLASS(ClassGroup = Neon, meta = (BlueprintSpawnableComponent))
class UNeonEngineSound : public USceneComponent
{
	GENERATED_BODY()

public:
	UNeonEngineSound();

	/** Choose it before the engine starts. */
	UPROPERTY(EditAnywhere, Category = "Neon")
	ENeonEngine Engine = ENeonEngine::Taxi;

	/** The car the player drives. It is always heard, and louder than the others. */
	UPROPERTY(EditAnywhere, Category = "Neon")
	bool bPlayerCar = false;

	void SetRunning(bool bOn);
	bool IsRunning() const { return bRunning; }

	/** For cars with a real engine. RpmShare: 0 idles, 1 is the red line. Throttle: 0 to 1. Slip: 0 the tires roll, 1 they slide. */
	void SetState(float RpmShare, float Throttle, float SpeedKmh, float Slip = 0);

	/** For traffic without gears: works out the revs from the speed. */
	void SetSpeed(float SpeedKmh, float Throttle, float Slip = 0);

	void PlayGearChange();
	void PlayHorn();

	/** The audio system decides which cars are close enough. */
	void SetAudible(bool bOn);

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	UPROPERTY()
	TArray<TObjectPtr<UAudioComponent>> Loops;

	UPROPERTY()
	TObjectPtr<UAudioComponent> Spray;

	UPROPERTY()
	TObjectPtr<UAudioComponent> Squeal;

	FNeonDoppler Doppler;
	float TargetRpm = 0;
	float Rpm = 0;
	float TargetThrottle = 0;
	float Load = 0;
	float Speed = 0;
	float TargetSlip = 0;
	float Slide = 0;
	float Level = 0;
	float GearDip = 0;
	float PopWait = 0;
	int32 PopsLeft = 0;
	int32 Gear = 0;
	bool bRunning = false;
	bool bAudible = false;
};

/** A siren on the roof of a car. */
UCLASS(ClassGroup = Neon, meta = (BlueprintSpawnableComponent))
class UNeonSiren : public USceneComponent
{
	GENERATED_BODY()

public:
	UNeonSiren();

	void SetOn(bool bNewOn);
	bool IsOn() const { return bOn; }

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

protected:
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	UPROPERTY()
	TObjectPtr<UAudioComponent> Loop;

	FNeonDoppler Doppler;
	float Detune = 1;
	float Level = 0;
	bool bOn = false;
};

/** A place in the city that makes a sound, for example an arcade or a crossing signal. Tools/unreal/sound.py puts them into the map. */
UCLASS()
class ANeonSoundSpot : public AActor
{
	GENERATED_BODY()

public:
	ANeonSoundSpot();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Neon")
	FName Sound;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Neon")
	float Volume = 1;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Neon")
	float Pitch = 1;

	/** Seconds of silence between two plays, or 0 for loops. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Neon")
	float Pause = 0;

	/** Falls silent in a blackout. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Neon")
	bool bNeedsPower = true;

	void SetOn(bool bNewOn);

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	void PlayOnce();

	UPROPERTY()
	TObjectPtr<USceneComponent> Place;

	TWeakObjectPtr<UAudioComponent> Playing;
	FTimerHandle Timer;
	bool bOn = false;
};
