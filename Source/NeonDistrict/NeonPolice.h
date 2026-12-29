#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "GameFramework/Character.h"
#include "NeonGame.h"
#include "Subsystems/WorldSubsystem.h"

#include "NeonPolice.generated.h"

class ANeonVehicle;
class UNeonAnimInstance;
class UNeonCity;
class UNeonDriver;
class UNeonEngineSound;
class UNeonHudModel;
class UNeonRoads;
class UNeonSiren;
class USpotLightComponent;

enum class ENeonCrime : uint8
{
	/** Drove into somebody */
	HitPerson,
	/** Rammed a car */
	HitCar,
	HitPoliceCar,
	TookCar,
	Trespassing,
	/** Drove away from an officer or much too fast past one */
	Reckless,
};

/** How strict, strong and clever the police are. Lists have one number for each star. cm, seconds. */
UCLASS(Config = Game, DefaultConfig)
class UNeonPoliceSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/** So many people or drivers have to see a crime before somebody calls the police. */
	UPROPERTY(Config, EditAnywhere, Category = "Witnesses")
	int32 WitnessesNeeded = 3;

	UPROPERTY(Config, EditAnywhere, Category = "Witnesses")
	float WitnessReach = 3000;

	/** Shortest and longest time until the call counts */
	UPROPERTY(Config, EditAnywhere, Category = "Witnesses")
	FVector2D CallSeconds = FVector2D(3, 6);

	/** How far officers in a car and on foot see */
	UPROPERTY(Config, EditAnywhere, Category = "Sight")
	float CarSight = 7000;

	UPROPERTY(Config, EditAnywhere, Category = "Sight")
	float OfficerSight = 4500;

	/** Without power they see this share of it. */
	UPROPERTY(Config, EditAnywhere, Category = "Sight")
	float BlackoutSight = 0.45f;

	/** They only recognize a car or clothes that they don't know yet from this near. */
	UPROPERTY(Config, EditAnywhere, Category = "Sight")
	float UnknownSight = 2200;

	/** For this long after the last look they still guess where the player went. */
	UPROPERTY(Config, EditAnywhere, Category = "Sight")
	float MemorySeconds = 2;

	/** Hidden for this long, and the chase is over. */
	UPROPERTY(Config, EditAnywhere, Category = "Escape")
	TArray<float> EscapeSeconds = {20, 27, 35};

	/** The search begins this wide and grows. */
	UPROPERTY(Config, EditAnywhere, Category = "Escape")
	float SearchRadiusFirst = 4000;

	UPROPERTY(Config, EditAnywhere, Category = "Escape")
	float SearchRadiusLast = 11000;

	UPROPERTY(Config, EditAnywhere, Category = "Escape")
	float SearchGrowth = 280;

	/** Police cars that hunt. The last ones of three stars stand as a road block. */
	UPROPERTY(Config, EditAnywhere, Category = "Strength")
	TArray<int32> Cars = {2, 3, 5};

	/** 0 to 1, see UNeonDriver::Chase */
	UPROPERTY(Config, EditAnywhere, Category = "Strength")
	TArray<float> DrivingSkill = {0.25f, 0.55f, 0.85f};

	/** The player sprints with 620. */
	UPROPERTY(Config, EditAnywhere, Category = "Strength")
	TArray<float> OfficerSpeed = {500, 550, 590};

	/** Between two new cars */
	UPROPERTY(Config, EditAnywhere, Category = "Strength")
	float CarPause = 3.5f;

	/** Cars come from this far away, out of sight. */
	UPROPERTY(Config, EditAnywhere, Category = "Strength")
	FVector2D ArrivalDistance = FVector2D(7000, 15000);

	/** Seconds between two road blocks */
	UPROPERTY(Config, EditAnywhere, Category = "Strength")
	float RoadBlockPause = 22;

	/** An officer this near to somebody who stands still gets them after GrabSeconds. */
	UPROPERTY(Config, EditAnywhere, Category = "Busted")
	float GrabReach = 180;

	UPROPERTY(Config, EditAnywhere, Category = "Busted")
	float GrabSeconds = 1.5f;

	/** km/h */
	UPROPERTY(Config, EditAnywhere, Category = "Busted")
	float GrabSpeed = 5;

	/** Shortest and longest time between two calm patrols, and how long one drives around */
	UPROPERTY(Config, EditAnywhere, Category = "Patrol")
	FVector2D PatrolPause = FVector2D(25, 70);

	UPROPERTY(Config, EditAnywhere, Category = "Patrol")
	float PatrolSeconds = 110;

	/** Faster than this past the police is a crime, in km/h. */
	UPROPERTY(Config, EditAnywhere, Category = "Patrol")
	float RecklessSpeed = 95;
};

/** A police officer on foot. The police subsystem keeps a few of them and tells them what to do. */
UCLASS()
class ANeonOfficer : public ACharacter
{
	GENERATED_BODY()

public:
	ANeonOfficer();

	/** Picks one of the officers of the cast. */
	void SetLook(int32 Index);
	/** Stands there from now on. The place is where the feet are. */
	void Appear(const FTransform& Feet);
	void Vanish();
	bool IsOut() const { return bOut; }

	/** Runs after somebody, around corners too. */
	void Pursue(AActor* NewTarget, float Speed);
	void GoTo(const FVector& Place, float Speed);
	/** Stands and looks that way. */
	void Wait(float Yaw);
	/** Reaches for somebody right in front. */
	void Grasp();
	void SetFlashlight(bool bOn);
	bool HasArrived() const { return bArrived; }
	/** Nothing works anymore: no way there */
	bool IsLost() const { return LostFor > 6; }

	/** Falls over, pushed this way. Gets up again after some seconds. */
	void Knock(const FVector& Push);
	bool IsDown() const { return DownFor > 0; }

	FVector GetFeet() const;

	virtual void Tick(float DeltaSeconds) override;

private:
	FVector GetTargetPlace() const;
	bool HasFreeWay(const FVector& To) const;
	/** The next place on the way over the sidewalks, or the goal itself if it's in sight */
	FVector FindNext(const FVector& To);
	/** Around cars, poles and walls */
	FVector Avoid(const FVector& Direction);
	void ShowBody(float DeltaSeconds);

	enum class EJob : uint8
	{
		Wait,
		Go,
		Pursue
	};

	UPROPERTY(Transient)
	TObjectPtr<UNeonAnimInstance> Moves;

	UPROPERTY()
	TObjectPtr<USpotLightComponent> Flashlight;

	EJob Job = EJob::Wait;
	bool bOut = false;
	bool bArrived = true;
	TWeakObjectPtr<AActor> Target;
	FVector Goal = FVector::ZeroVector;
	float WaitYaw = 0;
	TArray<FVector> Way;
	double NextPlan = 0;
	double NextLook = 0;
	double NextGrasp = 0;
	FVector Heading = FVector::ForwardVector;
	float Bend = 0;
	float StillFor = 0;
	float LostFor = 0;
	float DownFor = 0;
	float Tipped = 0;
};

enum class ENeonPoliceJob : uint8
{
	/** Hidden, waits for the next time */
	Off,
	/** Calm, no hurry */
	Patrol,
	Chase,
	/** Lost the player and looks around */
	Search,
	/** Stands, the officers are out */
	Halt,
	RoadBlock,
	/** Drives away until nobody sees it anymore */
	Leave,
};

/** One police car with its two officers */
USTRUCT()
struct FNeonPoliceUnit
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<ANeonVehicle> Car;

	UPROPERTY()
	TObjectPtr<UNeonDriver> Driver;

	UPROPERTY()
	TObjectPtr<UNeonSiren> Siren;

	UPROPERTY()
	TObjectPtr<UNeonEngineSound> Engine;

	ENeonPoliceJob Job = ENeonPoliceJob::Off;
	/** Officers who sit in the car */
	int32 Crew = 2;
	double Since = 0;
	double LastSaw = -100;
	double NextSight = 0;
	double NextExit = 0;
	double FarSince = -1;
	/** Middle of the road block */
	FVector Place = FVector::ZeroVector;
};

USTRUCT()
struct FNeonPoliceOfficer
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<ANeonOfficer> Body;

	/** The car this officer belongs to, or -1 */
	int32 Unit = INDEX_NONE;
	bool bAtBox = false;
	bool bReturning = false;
	double Since = 0;
	double LastSaw = -100;
	double NextSight = 0;
	double NextOrder = 0;
};

/** Wanted level 0 to 3, police cars and officers that chase the player, and getting away from them. */
UCLASS()
class UNeonPolice : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UNeonPolice* Get(const UObject* WorldContext);
	virtual TStatId GetStatId() const override;
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;

	/** Something illegal happened. Whether it counts depends on who saw it. */
	void ReportCrime(ENeonCrime Crime, const FVector& At);

	int32 GetWanted() const { return Wanted; }
	/** 0 to 3 stars. 0 ends the chase at once. */
	void SetWanted(int32 Stars);
	/** The police see the player right now. */
	bool IsSeen() const { return bSeen; }
	/** While hidden: 0 to 1 until the chase is over. */
	float GetEscapeShare() const { return Escape; }
	/** While hidden, the police search around this place. */
	FVector GetSearchPlace() const { return SearchPlace; }
	float GetSearchRadius() const { return SearchRadius; }

	/** Off: no crimes count and nobody chases, for example in a scene. */
	void SetActive(bool bNewActive);

	/** The player was caught. The game mode brings the player back. */
	FNeonEvent OnBusted;
	FNeonEvent OnEscaped;
	FNeonEvent OnWantedChanged;

	/** 0 to 1: how far an officer is with catching the player */
	float GetGrabShare() const { return Grab; }
	int32 CountCars() const;
	int32 CountOfficers() const;
	/** Hunts somebody else, for tests. Null means the player again. */
	void SetSuspect(AActor* NewSuspect) { OtherSuspect = NewSuspect; }
	FString Describe() const;

protected:
	int32 Wanted = 0;
	bool bSeen = false;
	bool bActive = true;
	float Escape = 0;
	FVector SearchPlace = FVector::ZeroVector;
	float SearchRadius = 0;

private:
	struct FCall
	{
		ENeonCrime Crime;
		FVector At;
		double Due;
	};

	bool Start();
	bool ReadSuspect();
	void AddHeat(ENeonCrime Crime, const FVector& At);
	void ChangeWanted(int32 Stars);
	void UpdateCalls();
	void UpdateSight();
	/** Behind: how far they see to the back */
	bool CanSee(const FVector& Eye, const FVector& Look, float Reach, float Behind) const;
	void UpdateEscape(float DeltaTime);
	void UpdateGrab(float DeltaTime);

	void Order();
	void OrderUnit(int32 Index);
	void OrderOfficer(int32 Index);
	void UpdateUnit(FNeonPoliceUnit& Unit);
	void SetJob(FNeonPoliceUnit& Unit, ENeonPoliceJob Job);
	void SetSiren(FNeonPoliceUnit& Unit, bool bLights, bool bSound);
	bool CallCar(ENeonPoliceJob Job);
	void SetRoadBlock();
	/** A lane out of sight near the player. Tries a few and may find nothing in this frame. */
	bool FindArrival(FTransform& Out, float Near, float Far, bool bNeedsRoute);
	void TakeOff(FNeonPoliceUnit& Unit);
	bool LetOut(int32 Index);
	void Dismiss(FNeonPoliceOfficer& Officer);
	bool HasOfficersOut(int32 Unit) const;
	FVector FindSearchPlace(bool bOnFoot);
	void ShowMarkers();
	void UpdateMusic();

	void OnPoliceCarHit(ANeonVehicle* Car, AActor* Other, float Strength, const FVector& Where);
	void OnPoliceCarHitPerson(ANeonVehicle* Car, AActor* Person, float Strength, const FVector& Where);
	void WatchSuspectCar();
	void OnSuspectHitPerson(ANeonVehicle* Car, AActor* Person, float Strength, const FVector& Where);

	int32 Star() const { return FMath::Clamp(Wanted, 1, 3) - 1; }
	bool IsHunting() const { return bActive && Wanted > 0; }
	/** They see the suspect or can guess where it is. */
	bool KnowPlace() const;

	UPROPERTY()
	TArray<FNeonPoliceUnit> Units;

	UPROPERTY()
	TArray<FNeonPoliceOfficer> Officers;

	UPROPERTY(Transient)
	TObjectPtr<UNeonCity> City;

	UPROPERTY(Transient)
	TObjectPtr<UNeonRoads> Roads;

	UPROPERTY(Transient)
	TObjectPtr<UNeonHudModel> Hud;

	// The suspect, normally the player
	TWeakObjectPtr<AActor> OtherSuspect;
	TWeakObjectPtr<AActor> Suspect;
	TWeakObjectPtr<ANeonVehicle> SuspectCar;
	TWeakObjectPtr<ANeonVehicle> WatchedCar;
	FVector SuspectAt = FVector::ZeroVector;
	FVector SuspectVelocity = FVector::ZeroVector;

	// What the police know
	float Heat = 0;
	TArray<FCall> Calls;
	double LastCrimeAt[6] = {-100, -100, -100, -100, -100, -100};
	double SeenAt = -100;
	/** The car or the clothes that they look for. Null: on foot */
	TWeakObjectPtr<ANeonVehicle> KnownCar;
	bool bKnowsLook = false;
	bool bChangedCar = false;
	bool bSomebodyArrived = false;
	double FastSince = -1;

	double Now = 0;
	double NextOrders = 0;
	double NextCar = 0;
	double NextBlock = 0;
	double NextPatrol = 0;
	double QuietUntil = 0;
	double StandingSince = -1;
	float Grab = 0;
	bool bBarShown = false;
	bool bMusic = false;
	FRandomStream Random;
};
