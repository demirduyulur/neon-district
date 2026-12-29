#pragma once

#include "CoreMinimal.h"
#include "NeonGame.h"
#include "Subsystems/WorldSubsystem.h"

#include "NeonMissions.generated.h"

class ANeonCharacter;
class ANeonVehicle;
class FNeonCourier;
class FNeonMission;
class UNeonSave;

/** What the menus and the map need to know about a mission. */
struct FNeonMissionInfo
{
	/** For the save file, for example "RedUmbrella" */
	FName Id;
	FString Title;
	/** One or two sentences for the menu */
	FString Summary;
	/** What the key does at the start, for example "Answer the phone" */
	FString Prompt;
	/** Where it starts in the open city */
	FVector Start = FVector::ZeroVector;
	bool bDone = false;
	/** All missions before it are done. */
	bool bOpen = false;
};

/** The three missions: where they start, which one runs, checkpoints, failing and trying again. */
UCLASS()
class UNeonMissions : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UNeonMissions* Get(const UObject* WorldContext);
	virtual TStatId GetStatId() const override;
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;

	TArray<FNeonMissionInfo> GetMissions() const;
	bool IsRunning() const { return Running != NAME_None; }
	FName GetRunning() const { return Running; }
	/** Starts from the beginning. */
	void Start(FName Mission) { StartAt(Mission, 0); }
	/** Starts at a checkpoint, 0 is the beginning. Command line: -NeonMission=Blackout -NeonStage=3 */
	void StartAt(FName Mission, int32 Stage);
	/** After failing or being caught */
	void RestartFromCheckpoint();
	void Abort();
	/** The mission failed and the screen asks: try again or leave? */
	bool HasFailed() const { return bFailed; }
	FString GetFailReason() const { return FailReason; }
	/** The running mission shows a scene: the player can't act, but may skip it. */
	bool IsInScene() const;
	/** The stage of the running mission, or -1 */
	int32 GetStage() const;

	/** Places from the city plan and a few that only missions need, on the ground */
	static FTransform FindPlace(const UObject* WorldContext, FName Name);
	/** The ground below the player, on foot or in the car */
	static FVector GetFeet(const ANeonCharacter& Player);
	/** The car that waits for the player in the garage. A mission can hand over its own. */
	void SetOwnCar(ANeonVehicle* Car) { OwnCar = Car; }
	/** Where the player walked lately, oldest first. Whoever runs after the player follows it around corners. */
	const TArray<FVector>& GetTrail() const { return Trail; }

#if !UE_BUILD_SHIPPING
	/** For tests: ends the current stage as if the player had done it. */
	void SkipStage();
	FNeonMission* GetMission() const { return Active.Get(); }
#endif

private:
	TSharedPtr<FNeonMission> Find(FName Mission) const;
	void TickOpenCity(float DeltaTime);
	void TickOwnCar();
	void TickTrail();
	void FinishMission();
	void ShowFailure();
	void HideStarts();
	void ReadCommandLine();
	void WatchPlayer();
	void OnPlayerDown() { bPlayerDown = true; }
	void OnPlayerBusted() { bPlayerBusted = true; }

	/** In the order in which they open */
	TArray<TSharedRef<FNeonMission>> Missions;
	TSharedPtr<FNeonMission> Active;
	TSharedPtr<FNeonCourier> Courier;
	FName Running;
	int32 Checkpoint = 0;
	bool bFailed = false;
	FString FailReason;
	/** Seconds until the menu asks what to do after a failure, or below 0 */
	float FailMenuIn = -1;

	bool bPlayerDown = false;
	bool bPlayerBusted = false;
	TWeakObjectPtr<AActor> Watched;

	/** Markers and prompts in the open city */
	TMap<FName, int32> Starts;
	float NextLook = 0;
	TArray<FVector> Trail;
	TWeakObjectPtr<ANeonVehicle> OwnCar;
	/** After the last mission the screens and the sky need a moment until everything is as usual. */
	float CalmDownIn = -1;
	bool bCommandLineRead = false;
};
