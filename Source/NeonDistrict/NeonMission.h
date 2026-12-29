#pragma once

#include "CoreMinimal.h"
#include "NeonAnimInstance.h"
#include "NeonAudio.h"
#include "NeonHudModel.h"
#include "NeonInteractions.h"
#include "NeonLooks.h"
#include "NeonMissions.h"
#include "NeonScene.h"

class ANeonCharacter;
class ANeonPedestrian;
class ANeonVehicle;
class UNeonCity;
class UNeonDriver;
class UNeonGuard;
class UNeonMissionSettings;

/** A car that hunts the player. It comes back from behind when it gets lost or stuck, until somebody beats it. */
struct FNeonHunter
{
	TWeakObjectPtr<ANeonVehicle> Car;
	float Skill = 0.5f;
	/** Seconds that it was far away */
	float AwaySeconds = 0;
	float StuckSeconds = 0;
	bool bBeaten = false;
};

/**
 * One mission: a row of stages. Every stage is a checkpoint and can start from nothing: EnterStage builds up what is
 * missing, CleanUp takes everything away again. Things that a stage makes go through the functions below, so that nothing stays behind.
 */
class FNeonMission
{
public:
	FNeonMission() = default;
	virtual ~FNeonMission() = default;
	UE_NONCOPYABLE(FNeonMission)

	/** What the map and the menus show. Money and what is done comes from the save file. */
	virtual FNeonMissionInfo Describe(const UObject* WorldContext) const = 0;
	virtual int32 GetStageCount() const = 0;
	virtual int32 GetReward() const = 0;

	/** From stage 0 or a checkpoint. The player is brought there. */
	void Begin(UWorld* InWorld, int32 FirstStage);
	void Tick(float DeltaTime);
	/** Takes away everything the mission made, in any state. */
	void CleanUp();
	void Fail(const FString& Reason);
	/** No health left. */
	virtual FString GetDownReason() const { return TEXT("You are down."); }

	enum class EState : uint8
	{
		Waiting,
		Running,
		Failed,
		Done
	};
	EState GetState() const { return State; }
	const FString& GetFailReason() const { return FailReason; }
	int32 GetStage() const { return Stage; }
	bool IsInScene() const { return Scene.IsValid(); }
	/** Things in the world that belong to the mission */
	int32 CountThings() const;

#if !UE_BUILD_SHIPPING
	/** For tests: does at once what the player has to do in this stage. */
	virtual void SkipStage() = 0;
	void SkipScene();
#endif

protected:
	/** bFresh: the player comes from a checkpoint or the map, and nothing of the stages before exists. */
	virtual void EnterStage(bool bFresh) = 0;
	virtual void TickStage(float DeltaTime) = 0;
	/** Every frame, also during scenes */
	virtual void TickAlways(float DeltaTime) {}
	/** Where the player stands when this stage starts from a checkpoint */
	virtual FTransform GetStagePlace(int32 ForStage) const = 0;
	/** Forgets things of its own. What it remembers for checkpoints stays. */
	virtual void OnCleanUp() {}

	// The way through the mission
	/** To this stage at the end of the frame */
	void GoTo(int32 NextStage);
	void Next() { GoTo(Stage + 1); }
	void Complete();
	/** Does something later in this stage. It is forgotten when the stage ends, and waits during scenes. */
	void After(float Seconds, TFunction<void()> Action);
	void PlayScene(TArray<FNeonShot>&& Shots, TFunction<void()> OnDone);

	// Camera moves
	/** Two people talk, both given by their feet: the camera looks over the shoulder of whoever listens. Aki's lines belong to the first one. */
	TArray<FNeonShot> FilmTalk(const FVector& Aki, const FVector& Other, std::initializer_list<FNeonLine> Lines) const;
	/** The camera moves around somebody at this distance and height, from one direction to another. Degrees, seen from the person. */
	static FNeonShot FilmAround(const FVector& Feet, double YawFrom, double YawTo, double Distance, double Height, std::initializer_list<FNeonLine> Lines, float Seconds = 3);
	/** The camera goes from here to there and looks from this point to that one. */
	static FNeonShot Film(const FVector& From, const FVector& To, const FVector& LookFrom, const FVector& LookTo, std::initializer_list<FNeonLine> Lines, float Seconds = 3, float ViewFrom = 55, float ViewTo = 55);

	// The world
	UWorld* World = nullptr;
	const UNeonMissionSettings& Settings() const;
	ANeonCharacter* GetPlayer() const;
	/** Feet, or the car */
	FVector GetPlayerPlace() const;
	ANeonVehicle* GetPlayerCar() const;
	bool IsNear(const FVector& At, float Radius) const;
	UNeonHudModel& Hud() const;
	UNeonCity& City() const;
	/** A named place on the ground */
	FTransform GetPlace(FName Name) const;
	/** Ground below or above a point, in meters like the plans in Tools/city */
	FVector GetSpot(double X, double Y) const;
	FVector PutOnGround(const FVector& At) const;
	/** The nearest free piece of sidewalk that isn't a crosswalk */
	FVector FindSidewalk(const FVector& At, float MinRadius = 150) const;

	// What the player reads and hears
	void SetObjective(const FString& Text);
	/** Sets the task and points there. */
	void SetGoal(const FString& Text, const FVector& At, const FString& Label = FString(), float Radius = 0);
	void MoveGoal(const FVector& At, const FString& Label = FString(), float Radius = 0);
	void ClearGoal();
	void SetMarker(FName Id, ENeonMarker Kind, const AActor* Actor, const FString& Label = FString());
	void SetMarker(FName Id, ENeonMarker Kind, const FVector& At, const FString& Label = FString(), float Radius = 0);
	void RemoveMarker(FName Id);
	/** Lines one after the other. Urgent ones cut off what is being said. */
	void Talk(std::initializer_list<FNeonLine> Lines, bool bUrgent = false);
	/** Says a line only once in a stage. */
	void TalkOnce(FName Id, std::initializer_list<FNeonLine> Lines, bool bUrgent = false);
	/** Off: no crimes count and nobody chases. Scenes turn it off by themselves and on again. */
	void SetPolice(bool bActive) const;
	void SetMusic(ENeonMusic Music, float Intensity = 0) const;
	void PlaySound(FName Name, const TOptional<FVector>& At = {}, float Volume = 1) const;

	// Things. The mission removes them at the end.
	void Keep(AActor* Thing);
	void Remove(AActor* Thing);
	/** It stays in the city after the mission. */
	void Release(AActor* Thing);
	ANeonPedestrian* SpawnPerson(FName Look, const FVector& Feet, double Yaw);
	UNeonGuard* SpawnGuard(FName Look, const FVector& Feet, double Yaw, bool bLamp);
	ANeonVehicle* SpawnCar(FName Kind, const FTransform& Where, const FLinearColor* Paint = nullptr);
	AActor* SpawnProp(const TCHAR* Mesh, const FTransform& Where);
	static void SetPose(const AActor* Person, ENeonPose Pose);
	/** A short move, for example Take */
	static void PlayGesture(const AActor* Person, FName Move);
	static void Give(const AActor* Person, ENeonThing Thing, int32 Variant = 0);
	/** Stops people of the crowd near a place, up to a number in all. Change gets each new one once. */
	void HoldPeople(const FVector& Center, float Radius, int32 Most, TFunctionRef<void(ANeonPedestrian& Person, int32 Number)> Change);
	/** They walk on. */
	void ReleasePeople();
	/** The variant for Give with this word in its name, for example Red */
	static int32 FindUmbrella(const TCHAR* Color);
	/** Something the player can do. The action runs in the next frame, so that it may change everything. */
	void AddUse(FName Id, const FNeonInteraction& Use, TFunction<void()> Action);
	void RemoveUse(FName Id);

	// Cars
	/** The place on the nearest lane, where a car can stop */
	FVector FindCarStop(const FVector& At) const;
	/** Length of the way by car, in cm */
	double MeasureDrive(const FVector& From, const FVector& To) const;
	/** Seats the player in this car at once. */
	void PutIntoCar(ANeonVehicle* Car);
	/** A place on a lane at this distance, looking towards the point. Hidden: the player can't see it now. */
	bool FindLanePlace(const FVector& Near, double MinDistance, double MaxDistance, bool bHidden, FTransform& Out) const;
	/** The side of the nearest street */
	bool FindParking(const FVector& Near, FTransform& Out) const;
	/** Puts a hunter behind the player, out of sight. False if there is no place right now. */
	bool StartHunter(FNeonHunter& Hunter, FName Kind, const FLinearColor& Paint, float Skill, double Distance = 7500);
	/** Keeps the hunt going and says whether it was lost (1) or wrecked (2) just now, otherwise 0. */
	int32 TickHunter(FNeonHunter& Hunter, float DeltaTime, float LostDistance, float LostSeconds);

	/** Warns when the player walks away from the task, and fails after a while. */
	void KeepNear(const FVector& Center, float Radius, float DeltaTime, const TCHAR* Warning, const TCHAR* Reason, float Patience = 15);

	int32 Stage = 0;
	/** Seconds in this stage, without scenes */
	float StageSeconds = 0;

private:
	void Enter(int32 NewStage, bool bFresh);
	void ShowObjective();

	EState State = EState::Waiting;
	FString FailReason;
	int32 NextStage = INDEX_NONE;

	struct FLater
	{
		float At = 0;
		TFunction<void()> Action;
	};
	TArray<FLater> Later;
	/** What the player just did */
	TArray<TFunction<void()>> Actions;
	TSet<FName> Said;

	TWeakObjectPtr<ANeonScene> Scene;
	TArray<TWeakObjectPtr<ANeonPedestrian>> Held;
	TArray<TWeakObjectPtr<AActor>> Things;
	TMap<FName, int32> Uses;
	TSet<FName> MarkerIds;
	FString Objective;
	FString Warned;
	float AwaySeconds = 0;
};

TSharedRef<FNeonMission> MakeUmbrellaMission();
TSharedRef<FNeonMission> MakeBlackoutMission();
TSharedRef<FNeonMission> MakeTailLightsMission();
