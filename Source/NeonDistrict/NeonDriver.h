#pragma once

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "Subsystems/WorldSubsystem.h"

#include "NeonDriver.generated.h"

class ANeonVehicle;
class UNeonCity;
struct FCollisionObjectQueryParams;
struct FNeonLane;

/** How computer drivers handle their cars. */
UCLASS(Config = Game, DefaultConfig)
class UNeonDriverSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/** Push to the side in curves that drivers with skill 0 and 1 accept, in cm/s². More is faster and slides more. */
	UPROPERTY(Config, EditAnywhere, Category = "Curves")
	float CurveGripLow = 420;

	UPROPERTY(Config, EditAnywhere, Category = "Curves")
	float CurveGripHigh = 900;

	/** How hard they plan to brake, in cm/s² */
	UPROPERTY(Config, EditAnywhere, Category = "Speed")
	float BrakingLow = 450;

	UPROPERTY(Config, EditAnywhere, Category = "Speed")
	float BrakingHigh = 800;

	/** Top speed in a chase, in km/h, for skill 0 and 1 */
	UPROPERTY(Config, EditAnywhere, Category = "Speed")
	float ChaseSpeedLow = 60;

	UPROPERTY(Config, EditAnywhere, Category = "Speed")
	float ChaseSpeedHigh = 118;

	/** In a chase, times the usual speed of the street, for skill 0 and 1 */
	UPROPERTY(Config, EditAnywhere, Category = "Speed")
	float ChaseHurryLow = 1.5f;

	UPROPERTY(Config, EditAnywhere, Category = "Speed")
	float ChaseHurryHigh = 2.6f;

	/** Drivers look this many seconds ahead when they steer. Less is nervous, more cuts corners. */
	UPROPERTY(Config, EditAnywhere, Category = "Steering")
	float LookAheadSeconds = 0.5f;

	/** How strongly they correct when the car turns less or more than they want */
	UPROPERTY(Config, EditAnywhere, Category = "Steering")
	float SteeringFeedback = 0.7f;

	/** Somebody who flees is this fast compared to the pursuer's own chase speed when the pursuer is right behind, and when it is FarAway */
	UPROPERTY(Config, EditAnywhere, Category = "Flee")
	float FleeHurryNear = 1.1f;

	UPROPERTY(Config, EditAnywhere, Category = "Flee")
	float FleeHurryFar = 0.62f;

	/** cm */
	UPROPERTY(Config, EditAnywhere, Category = "Flee")
	float FleeFarAway = 9000;
};

/** Somebody or something on the streets that a driver has to look out for */
struct FNeonMover
{
	TWeakObjectPtr<const AActor> Actor;
	FVector At = FVector::ZeroVector;
	FVector Velocity = FVector::ZeroVector;
	FVector Forward = FVector::ForwardVector;
	float HalfLength = 230;
	float HalfWidth = 95;
	bool bPerson = false;
};

/** Free road beside the middle of a lane, in cm */
struct FNeonLaneSides
{
	float Left = 150;
	/** Up to the last lane of the same direction */
	float OwnRight = 150;
	/** With the lanes of the other direction */
	float Right = 150;
};

/** What all drivers share: who is on the streets right now, how wide they are, and which lanes lead somewhere. */
UCLASS()
class UNeonRoads : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	static UNeonRoads* Get(const UObject* WorldContext);
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;

	/** Cars and people. Refreshed at most ten times a second, for all drivers together. */
	const TArray<FNeonMover>& GetMovers();
	const FNeonLaneSides& GetSides(int32 Lane);
	/** False for lanes that end at the edge of the city or never lead back to the others. */
	bool IsLoop(int32 Lane);
	/** The player's camera can see this place now. */
	bool IsInView(const FVector& At) const;

private:
	void Prepare();

	TArray<FNeonMover> Movers;
	TArray<FNeonLaneSides> Sides;
	TBitArray<> Loops;
	double MoversAt = -1;
	bool bPrepared = false;
};

/** What a driver knows about its car. Lengths in cm, speeds in cm per second. */
struct FNeonCarState
{
	/** On the ground in the middle between the axles */
	FVector At = FVector::ZeroVector;
	FVector Forward = FVector::ForwardVector;
	FVector Velocity = FVector::ZeroVector;
	/** Negative backwards */
	float Speed = 0;
	/** Radians per second, positive to the right */
	float Turning = 0;
	float HalfLength = 230;
	float HalfWidth = 95;
	float WheelBase = 270;
	/** Radians that the front wheels can turn at this speed */
	float Steering = 0.6f;
};

/** The same as ANeonVehicle::SetControls */
struct FNeonCarControls
{
	float Throttle = 0;
	float Brake = 0;
	float Steer = 0;
	bool bHandbrake = false;
};

enum class ENeonDrive : uint8
{
	Stand,
	Cruise,
	Goto,
	Chase,
	Flee,
};

/** What a chasing driver tries once it is near its target */
enum class ENeonChaseStyle : uint8
{
	/** Stays close behind and never hits on purpose */
	Follow,
	/** Pushes into the side behind the middle, so that the other car spins */
	Ram,
	/** Overtakes and brakes in front */
	Block,
};

/** Drives a real car (ANeonVehicle) like a person would: for police, the ambush van and cars that the player follows. */
UCLASS()
class UNeonDriver : public UActorComponent
{
	GENERATED_BODY()

public:
	UNeonDriver();

	/** The driver of this car. Adds one if there is none yet. */
	static UNeonDriver* Attach(AActor* Car);

	/** Along the lanes forever, with traffic lights. Speed 1 is the usual one of each street. */
	void Cruise(float SpeedShare = 1);
	/** Over the lanes to a place and stops there. */
	void DriveTo(const FVector& Goal, float SpeedShare = 1, bool bObeyLights = true);
	/** Follows and tries to stop somebody. Skill 0 to 1: speed, cutting corners, ramming. */
	void Chase(AActor* Target, float Skill);
	/** Races away over the lanes and avoids the pursuer. */
	void Flee(AActor* Pursuer, float Skill);
	void Stop();
	/** DriveTo: stands at the goal. Chase: stands as near as a car can get. */
	bool HasArrived() const { return bArrived; }

	ENeonDrive GetDrive() const { return Drive; }
	/** The chase begins with Follow for skills below 0.35 and Ram above. */
	void SetChaseStyle(ENeonChaseStyle NewStyle) { Style = NewStyle; }
	/** Whom it chases or flees from */
	AActor* GetOther() const { return Other.Get(); }
	/** Way that is left to the goal over the lanes, in cm. 0 without a goal. */
	float GetWayLeft() const;
	/** It tried everything and can't get out. If the player doesn't look, the car soon continues on a free lane nearby. */
	bool IsHopeless() const { return StuckCount >= 4; }
	/** Off: the driver never puts a hopeless car somewhere else, for example because a mission or the police does it. */
	bool bMayReset = true;

	/** Decides for one frame. The component does it for its car every frame, and tests do it for a simple model. */
	FNeonCarControls Think(const FNeonCarState& Car, float DeltaTime);

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** How it went so far, for tests */
	struct FReport
	{
		int32 Stuck = 0;
		int32 Resets = 0;
		int32 Turns = 0;
		/** Distance to the middle of the lane it follows, now, in cm */
		float OffLane = 0;
		float Curve = 0;
		float Wanted = 0;
	};
	const FReport& GetReport() const { return Report; }
	/** What it does right now, for tests */
	FString Describe() const;

private:
	struct FPathPoint
	{
		FVector At;
		FVector Direction;
		/** How fast it may be here, in cm per second */
		float Speed = 0;
		FNeonLaneSides Sides;
	};

	void Begin(ENeonDrive NewDrive);
	void ReadOther();

	// The way over the lanes
	bool PlanRoute();
	/** Lanes from here to there with the length of the way, or nothing */
	TArray<int32> FindWay(int32 From, float FromAlong, int32 To, float ToAlong, float& OutLength) const;
	bool TrackRoute();
	void ExtendRoute(float Reach);
	int32 PickNext(int32 Lane);
	float RateEscape(int32 Lane, int32 Depth) const;
	bool IsSideStep(int32 Index) const;
	/** Nearest place on a lane between two distances from its start. Returns how far it is to the right of the lane. */
	float Project(int32 Lane, const FVector& At, float From, float To, float& OutAlong) const;
	void BuildPath();
	FVector GetPathPoint(float Ahead, FVector* OutDirection = nullptr) const;

	// Others on the road
	void ChooseSide();
	float GetLaneSpeed(const FNeonLane& Lane) const;
	float GetPlannedSpeed() const;

	// Hands and feet
	void DriveRoute(FNeonCarControls& Out, float DeltaTime);
	void DriveDirect(FNeonCarControls& Out, float DeltaTime);
	void DecideDirect();
	/** Direction near the wanted one with room for the car */
	FVector FindRoom(const FVector& Wanted, float Reach);
	void SteerTo(const FVector& Aim, FNeonCarControls& Out);
	void SetPedals(float Wanted, FNeonCarControls& Out) const;
	/** Turns round on the spot, in several moves if the street is narrow. False if the direction is fine. */
	bool TurnRound(const FVector& Wanted, FNeonCarControls& Out);
	bool BackUp(FNeonCarControls& Out);
	void WatchProgress(const FNeonCarControls& Out, const FVector& Wanted, float DeltaTime);
	/** Free way in front of the bumper, or behind the car, in cm. Bend turns the direction, in radians. */
	float GetRoom(bool bBehind, float Bend, float Reach, bool bStaticOnly = false) const;
	bool TryReset();

	float Mix(float Low, float High) const { return FMath::Lerp(Low, High, Skill); }

	UPROPERTY(Transient)
	TObjectPtr<UNeonCity> City;

	UPROPERTY(Transient)
	TObjectPtr<UNeonRoads> Roads;

	FNeonCarState Me;
	FReport Report;
	FRandomStream Random;
	double Now = 0;
	float Frame = 0;

	// The order
	ENeonDrive Drive = ENeonDrive::Stand;
	ENeonChaseStyle Style = ENeonChaseStyle::Follow;
	float Skill = 0.3f;
	float Hurry = 1;
	bool bLights = true;
	bool bArrived = false;
	FVector Goal = FVector::ZeroVector;
	int32 GoalLane = INDEX_NONE;
	float GoalAlong = 0;

	// The target or the pursuer
	TWeakObjectPtr<AActor> Other;
	FVector OtherAt = FVector::ZeroVector;
	FVector OtherVelocity = FVector::ZeroVector;
	FVector OtherForward = FVector::ForwardVector;
	float OtherHalfLength = 230;
	float OtherHalfWidth = 95;
	bool bOtherOnFoot = false;

	// The way
	TArray<int32> Route;
	int32 Step = 0;
	float Along = 0;
	TArray<int32> Visited;
	TArray<FPathPoint> Path;
	/** The path begins this far behind the car. */
	float PathBehind = 0;
	double NextPlan = 0;

	/** How far to the right of the path the car drives, now and soon */
	float Side = 0;
	float SideWanted = 0;
	/** What the traffic ahead allows */
	float TrafficSpeed = BIG_NUMBER;
	float WaitedBehind = 0;
	double NextLook = 0;

	// Straight to the target
	bool bDirect = false;
	double NextDirect = 0;
	float Bend = 0;
	double NextBend = 0;
	double NextRam = 0;

	// Getting free
	bool bTurning = false;
	bool bTurnBack = false;
	float TurnSide = 1;
	double TurnSince = 0;
	FVector TurnFrom = FVector::ZeroVector;
	double NextMove = 0;
	double BackUntil = 0;
	float BackSteer = 0;
	FVector BackFrom = FVector::ZeroVector;
	float StillFor = 0;
	int32 StuckCount = 0;
	FVector FreeAt = FVector::ZeroVector;
	double HopelessSince = -1;
};
