#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "GameFramework/Actor.h"
#include "NeonLooks.h"
#include "Subsystems/WorldSubsystem.h"

#include "NeonCrowd.generated.h"

class ANeonVehicle;
class UNeonCity;
class UPhysicsAsset;
class USkeletalMeshComponent;
class USpotLightComponent;

/** Everything about the crowd that can be tuned without compiling. */
UCLASS(Config = Game, DefaultConfig)
class UNeonCrowdSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/** The most people around the player at density 1. The crossing reaches this number. */
	UPROPERTY(Config, EditAnywhere, Category = "Crowd")
	int32 MostPeople = 130;

	/** People on 100 square meters of an ordinary sidewalk at density 1. The crossing gets several times as many, back alleys fewer. */
	UPROPERTY(Config, EditAnywhere, Category = "Crowd")
	float PeoplePer100 = 1.4f;

	/** They live this near the camera, in cm. */
	UPROPERTY(Config, EditAnywhere, Category = "Crowd")
	float Reach = 9000;

	/** From this distance on they may come and go in plain view, small and in the rain. Nearer they only do it out of sight. */
	UPROPERTY(Config, EditAnywhere, Category = "Crowd")
	float PopDistance = 7500;

	UPROPERTY(Config, EditAnywhere, Category = "Crowd")
	float UmbrellaShare = 0.45f;

	/** How many walk with somebody else */
	UPROPERTY(Config, EditAnywhere, Category = "Crowd")
	float PairShare = 0.3f;

	/** cm per second */
	UPROPERTY(Config, EditAnywhere, Category = "Walking")
	float SlowWalk = 112;

	UPROPERTY(Config, EditAnywhere, Category = "Walking")
	float FastWalk = 164;

	/** The fastest that somebody hurries over a crosswalk */
	UPROPERTY(Config, EditAnywhere, Category = "Walking")
	float Hurry = 330;

	/** The slowest and fastest that people run from danger */
	UPROPERTY(Config, EditAnywhere, Category = "Danger")
	FVector2D PanicSpeed = FVector2D(360, 520);

	/** After this many seconds without danger they walk on. */
	UPROPERTY(Config, EditAnywhere, Category = "Danger")
	float PanicSeconds = 15;

	/** Share of people who don't jump away in time */
	UPROPERTY(Config, EditAnywhere, Category = "Danger")
	float SlowShare = 0.15f;

	/** A car that is faster than this throws people, a slower one pushes them aside. cm per second */
	UPROPERTY(Config, EditAnywhere, Category = "Danger")
	float KnockSpeed = 300;

	/** Seconds that somebody lies on the ground */
	UPROPERTY(Config, EditAnywhere, Category = "Danger")
	float DownSeconds = 9;

	/** Beyond this, people are left out of ray tracing and cast no shadows, in cm. */
	UPROPERTY(Config, EditAnywhere, Category = "Cost")
	float ShadowReach = 2600;
};

/** One corner of the way that somebody walks. */
struct FNeonWayPoint
{
	FVector At = FVector::ZeroVector;
	/** Free space to each side on the way here, in cm */
	float Room = 60;
	/** The node and the edge of the sidewalks in UNeonCity that lead here, or -1 */
	int32 Node = INDEX_NONE;
	int32 Edge = INDEX_NONE;
};

enum class ENeonDoing : uint8
{
	/** Stands without a task */
	Standing,
	/** Follows its way */
	Walking,
	/** At a red light */
	Waiting,
	/** Looks at a shop window, takes a picture, talks */
	Busy,
	/** Behind or beside somebody */
	Following,
	/** Runs after somebody */
	Chasing,
	/** Runs from danger */
	Fleeing,
	/** Jumps out of a car's way */
	Dodging,
	/** Lies on the ground */
	Down,
	GettingUp,
};

/** A person in the street. The crowd walks by itself. Missions can spawn people and tell them what to do. */
UCLASS()
class ANeonPedestrian : public AActor
{
	GENERATED_BODY()

public:
	ANeonPedestrian();

	/** Walks there over sidewalks and crosswalks, or straight if it's near. Speed in cm per second, 140 is normal, above 300 runs. */
	void WalkTo(const FVector& Goal, float Speed = 140);
	/** Walks behind somebody, for example the player. Null stops it. */
	void Follow(AActor* NewLeader, float Distance = 200);
	/** Runs after somebody at this speed and stays close. Null stops it. The caller decides what happens when they meet. */
	void Chase(AActor* Target, float Speed = 460);
	void StopWalking();
	bool HasArrived() const { return bArrived; }
	/** Turns towards a place or an actor while standing. */
	void Face(const FVector& At);
	/** Turns only the head, for some seconds. */
	void LookAt(const AActor* Who, float Seconds = 2);
	/** What somebody does while standing. Umbrella and Phone also work while walking. */
	void SetPose(ENeonPose NewPose) { Pose = NewPose; }
	/** One short move, see UNeonAnimInstance::PlayOnce. */
	void PlayMove(FName Move, float Rate = 1);
	/** Something in the hand. */
	void Give(ENeonThing Thing, int32 Variant = 0);
	/** Lies on the ground after a hit. */
	bool IsDown() const { return bDown; }
	/** Falls over, pushed this way. */
	void Knock(const FVector& Push);
	/** Stands up again. The crowd does that by itself, scripted people only when told. */
	void GetUp();

	/** A lamp in the hand, for guards. */
	void SetFlashlight(bool bOn);
	/** True if somebody is within reach, inside the view cone (degrees to each side) and not behind a wall. */
	bool CanSee(const AActor* Who, float Reach, float HalfAngle) const;

	/** cm per second */
	FVector GetMovement() const { return FVector(Moving, 0); }
	virtual FVector GetVelocity() const override { return GetMovement(); }
	ENeonDoing GetDoing() const { return Doing; }
	USkeletalMeshComponent* GetBody() const { return Body; }

	/** Scripted people belong to a mission: the crowd never moves or removes them. */
	bool bScripted = false;
	/** Scripted people who walk wait at red lights too. Turn it off for somebody in a hurry. Above 200 cm per second nobody waits. */
	bool bObeysLights = true;
	/** Turn it off for people that a mission can't lose: cars then only push them aside. */
	bool bCanFall = true;

protected:
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	bool bArrived = true;
	bool bDown = false;

private:
	friend class UNeonCrowd;
	friend class FNeonCrowdTest;

	UPROPERTY()
	TObjectPtr<USceneComponent> Feet;

	UPROPERTY()
	TObjectPtr<USkeletalMeshComponent> Body;

	UPROPERTY()
	TObjectPtr<UNeonAnimInstance> Moves;

	UPROPERTY()
	TObjectPtr<USpotLightComponent> Flashlight;

	// Where and how fast. Yaw in degrees.
	FVector Place = FVector::ZeroVector;
	FVector2D Moving = FVector2D::ZeroVector;
	FVector2D Wish = FVector2D::ZeroVector;
	float Yaw = 0;
	float StandingYaw = 0;
	float Ground = 0;
	float SinceGround = 1000;

	// The task
	ENeonDoing Doing = ENeonDoing::Standing;
	/** What to go on with after a dodge or a fall */
	ENeonDoing Before = ENeonDoing::Standing;
	TArray<FNeonWayPoint> Way;
	int32 Next = 1;
	float Usual = 140;
	/** -1 left edge of the sidewalk, 1 right edge */
	float Lane = 0;
	TWeakObjectPtr<AActor> Leader;
	float LeaderDistance = 200;
	/** Walks next to the leader instead of behind: -1 left, 1 right, 0 behind */
	float Beside = 0;
	FVector Spot = FVector::ZeroVector;
	float Until = 0;
	float StartDelay = 0;
	bool bHasSpot = false;

	// Danger
	FVector Danger = FVector::ZeroVector;
	float CalmAt = 0;
	float ReactAt = 0;
	float FleeSpeed = 400;
	bool bSlow = false;

	// A fall. Limp bodies move by physics. Without that: 0 upright, 1 flat, over which side, and how fast up.
	bool bLimp = false;
	float LimpSince = 0;
	float Tipped = 0;
	float Rise = 0;
	FVector2D FallWay = FVector2D(1, 0);

	// Head
	TWeakObjectPtr<const AActor> Seen;
	float SeenUntil = 0;
	float NextGlance = 0;

	// Standing around
	/** The direction that somebody comes back to after shifting */
	float RestYaw = 0;
	float NextStop = 0;
	/** People who talk with each other: how many, and which one this is */
	int32 Talkers = 0;
	int32 Talker = 0;
	int32 Talk = 0;
	FVector2D TalkMiddle = FVector2D::ZeroVector;
	bool bTakesPicture = false;

	// Bookkeeping of the crowd
	bool bActive = false;
	bool bHasUmbrella = false;
	bool bHasPhone = false;
	bool bNear = true;
	ENeonPose Pose = ENeonPose::Stand;
	int32 Turn = 0;
	float Rested = 0;
	int32 StuckTimes = 0;
	float StuckSince = 0;
	FVector StuckAt = FVector::ZeroVector;
	float NextPlan = 0;
	float NextThought = 0;
	bool bFreeView = true;
	FIntPoint Square = FIntPoint::ZeroValue;
	int32 NextInSquare = INDEX_NONE;
};

/** The people around the player. They wait at red lights, cross in crowds, carry umbrellas and run from danger. */
UCLASS()
class UNeonCrowd : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UNeonCrowd* Get(const UObject* WorldContext);
	virtual TStatId GetStatId() const override;
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& World) override;
	virtual void Tick(float DeltaTime) override;

	/** 1 is normal, 0 none, up to 2. */
	void SetDensity(float Share) { Density = FMath::Clamp(Share, 0.0f, 2.0f); }
	/** Look is a name from NeonLooks (for example "Female_Adult_03") or None for anybody. The caller removes the person with Destroy. */
	ANeonPedestrian* SpawnPerson(FName Look, const FTransform& At);
	/** Everybody near runs away from there. */
	void Scare(const FVector& At, float Radius);
	void GetPeople(const FVector& At, float Radius, TArray<ANeonPedestrian*>& Out) const;
	/** How crowded it is around the camera, 0 to 1. For the murmur of the crowd. */
	float GetBustle() const { return Bustle; }

protected:
	float Density = 1;

private:
	friend class ANeonPedestrian;
	friend class FNeonCrowdTest;

	/** A car near the people, seen as a box that moves. */
	struct FCar
	{
		TWeakObjectPtr<AActor> Actor;
		FBox Outside = FBox(ForceInit);
		FVector Origin = FVector::ZeroVector;
		FVector2D Middle = FVector2D::ZeroVector;
		FVector2D Forward = FVector2D(1, 0);
		FVector2D Moving = FVector2D::ZeroVector;
		float Speed = 0;
		bool bPlayer = false;
		bool bKnown = false;
	};

	/** One end of a crosswalk with places to wait. */
	struct FCurb
	{
		FVector2D Out = FVector2D(1, 0);
		TArray<FVector> Spots;
	};

	/** Something round that people walk around. */
	struct FThing
	{
		FVector2D At;
		FVector2D Moving;
		double Radius;
	};

	struct FDanger
	{
		FVector At;
		float Radius;
		float Since;
		float Until;
	};

	// Setup
	void MeasureCity();
	void MakePeople();

	// Every frame
	void LookAround();
	void UpdateCars(float DeltaTime);
	void UpdateGrid();
	void UpdateNumbers();
	void Think(ANeonPedestrian& Person);
	void Move(ANeonPedestrian& Person, float Seconds);
	void Fall(ANeonPedestrian& Person, float Seconds);
	/** Lets physics move the body. False if too many lie around already or the asset is missing. */
	bool GoLimp(ANeonPedestrian& Person, const FVector& Push);
	void EndLimp(ANeonPedestrian& Person);
	void ShowBody(ANeonPedestrian& Person);

	// Noticing things
	void WatchCars(ANeonPedestrian& Person);
	void WatchPlayer(ANeonPedestrian& Person);
	void NoticeDanger(ANeonPedestrian& Person);
	void Flee(ANeonPedestrian& Person, const FVector& From, float Delay);
	void Shout(const ANeonPedestrian& Person);

	// Tasks
	void ThinkWalk(ANeonPedestrian& Person);
	void ThinkWait(ANeonPedestrian& Person);
	void ThinkBeside(ANeonPedestrian& Person);
	void ThinkPursue(ANeonPedestrian& Person);
	void StartWalking(ANeonPedestrian& Person);
	void StayAtSpot(ANeonPedestrian& Person);
	bool FindSpot(ANeonPedestrian& Person);
	void LeaveSpot(ANeonPedestrian& Person);
	/** Finds something to look at here: the statue or a shop window. */
	bool BeBusy(ANeonPedestrian& Person);
	/** Small things that people do while they stand or walk with a friend. */
	void Fidget(ANeonPedestrian& Person);
	/** Stands here for a while. */
	void Stay(ANeonPedestrian& Person, const FVector& At, float FaceYaw, float Seconds);
	ENeonPose ChoosePose(const ANeonPedestrian& Person) const;

	// Ways
	/** A walk to some busy place. From is the node behind, First the one to go to, Second the one after it if that's certain. */
	bool PlanWalk(ANeonPedestrian& Person, int32 From, int32 First, int32 Second);
	void PlanTo(ANeonPedestrian& Person, const FVector& Goal);
	void PlanEscape(ANeonPedestrian& Person);
	/** One step along the way. False at the end. */
	bool FollowWay(ANeonPedestrian& Person, float Speed, bool bObeysLights);
	void AddNodes(ANeonPedestrian& Person, TConstArrayView<int32> Route, int32 Before) const;
	int32 FindEdge(int32 A, int32 B) const;
	/** Any edge near the camera, busy ones more often */
	int32 PickEdge() const;
	/** Free space to each side of the middle */
	float GetRoom(int32 Edge) const;
	bool IsCrosswalk(int32 Edge) const { return Crossings.IsValidIndex(Edge) && Crossings[Edge]; }
	/** The light is green for long enough, or no car comes. */
	bool MayCross(const ANeonPedestrian& Person, int32 Edge, const FVector& Far) const;
	const FCurb& GetCurb(int32 Edge, int32 Node);

	// Steering
	/** The free direction that costs the least, with a speed that leaves time to stop. */
	FVector2D Steer(const ANeonPedestrian& Person, const FVector2D& Aim, float Speed, bool bFeel) const;
	template <typename FVisit>
	void ForNear(const FVector2D& At, double Radius, FVisit Visit) const;
	bool IsWayFree(const FVector& From, const FVector& To, float Radius) const;
	void SlideAlongWalls(const ANeonPedestrian& Person, FVector2D& Step) const;
	/** The ground within a step up from there, or lower */
	bool FindGround(const FVector& At, float& OutHeight, float Up = 45) const;
	/** Somebody stands there or is on the way there. */
	bool IsTaken(const FVector& At, float Radius) const;

	// Coming and going
	bool IsHidden(const FVector& At) const;
	bool IsInView(const FVector& At, float Margin) const;
	/** Tries to put somebody into the street. Returns how many came. */
	int32 Appear(bool bAnywhere);
	/** A few people who stand together and talk */
	int32 AppearGroup(bool bAnywhere);
	/** Free ground that is out of sight. Corrects the height. */
	bool MayAppear(FVector& At, bool bAnywhere) const;
	void Enter(ANeonPedestrian& Person);
	void Vanish(ANeonPedestrian& Person);
	ANeonPedestrian* TakeFree();
	void Dress(ANeonPedestrian& Person, FName Look, int32 Seed) const;

	UPROPERTY()
	TArray<TObjectPtr<ANeonPedestrian>> Crowd;

	UPROPERTY()
	TArray<TObjectPtr<ANeonPedestrian>> Scripted;

	/** The bodies and joints of a person, for falls */
	UPROPERTY()
	TObjectPtr<UPhysicsAsset> Limbs;

	/** Everybody in the world right now */
	TArray<ANeonPedestrian*> People;

	TArray<FCar> Cars;
	float NextCarSearch = 0;
	TMap<FIntPoint, FCurb> Curbs;
	TArray<FDanger> Dangers;

	// The city, measured once
	TWeakObjectPtr<UNeonCity> City;
	TArray<bool> Crossings;
	/** How many people an edge attracts */
	TArray<float> Pulls;
	TArray<FVector> Middles;
	/** Edges around the camera, each with the sum of all pulls up to it */
	TArray<int32> NearEdges;
	TArray<float> NearSums;
	float NextEdgeSearch = 0;
	int32 Wanted = 0;
	FVector Statue = FVector::ZeroVector;
	bool bHasStatue = false;

	// The player and the camera
	FVector Eye = FVector::ZeroVector;
	FVector2D EyeForward = FVector2D(1, 0);
	float HalfView = 45;
	FVector Player = FVector::ZeroVector;
	FVector2D PlayerMoving = FVector2D::ZeroVector;
	TWeakObjectPtr<AActor> PlayerActor;
	bool bPlayerWalks = false;
	bool bFilled = false;
	int32 FramesToFill = 0;
	int32 NextCheck = 0;
	uint32 RouteFrame = 0;

	TArray<int32> Squares;
	FRandomStream Random;
	uint32 Frame = 0;
	float Now = 0;
	float Bustle = 0;
	float NextShout = 0;
	double Milliseconds = 0;
};
