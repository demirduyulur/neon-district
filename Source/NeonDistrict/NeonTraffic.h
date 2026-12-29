#pragma once

#include "Components/PrimitiveComponent.h"
#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "GameFramework/Actor.h"
#include "NeonTrafficPlan.h"
#include "Subsystems/WorldSubsystem.h"
#include "Tasks/Task.h"

#include "NeonTraffic.generated.h"

class ANeonPedestrian;
class ANeonVehicle;
class UBodySetup;
class UInstancedStaticMeshComponent;
class UNeonCity;
class UNeonEngineSound;
class UPhysicalMaterial;
class USpotLightComponent;
class UStaticMeshComponent;
struct FNeonVehicleKind;

/** Numbers for the traffic. Lengths are in cm, speeds in cm per second. */
UCLASS(Config = Game, DefaultConfig)
class UNeonTrafficSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UNeonTrafficSettings();

	/** Moving cars around the player at density 1 */
	UPROPERTY(Config, EditAnywhere, Category = "Amount")
	int32 Cars = 50;

	/** Cars drive up to this far from the player. */
	UPROPERTY(Config, EditAnywhere, Category = "Amount")
	float Reach = 23000;

	/** Nearer than this, cars only appear and vanish where the player can't see it. */
	UPROPERTY(Config, EditAnywhere, Category = "Amount")
	float SeenDistance = 12000;

	UPROPERTY(Config, EditAnywhere, Category = "Amount")
	int32 ParkedCars = 40;

	UPROPERTY(Config, EditAnywhere, Category = "Amount")
	float ParkedReach = 15000;

	/** How many of the parking places are taken, 0 to 1 */
	UPROPERTY(Config, EditAnywhere, Category = "Amount")
	float ParkedShare = 0.7f;

	/** How often each kind of car drives around, and how often it parks */
	UPROPERTY(Config, EditAnywhere, Category = "Amount")
	TMap<FName, float> DrivingMix;

	UPROPERTY(Config, EditAnywhere, Category = "Amount")
	TMap<FName, float> ParkedMix;

	/** cm/s² */
	UPROPERTY(Config, EditAnywhere, Category = "Driving")
	float Acceleration = 200;

	/** Usual braking in cm/s². In an emergency cars brake up to three times as hard. */
	UPROPERTY(Config, EditAnywhere, Category = "Driving")
	float Braking = 240;

	/** Seconds to the car in front */
	UPROPERTY(Config, EditAnywhere, Category = "Driving")
	float Headway = 1.1f;

	/** Space between two standing cars */
	UPROPERTY(Config, EditAnywhere, Category = "Driving")
	float Gap = 190;

	/** Seconds until a driver honks at something that doesn't move */
	UPROPERTY(Config, EditAnywhere, Category = "Driving")
	float Patience = 4;

	/** Cars that stand this long without a reason vanish when nobody looks. */
	UPROPERTY(Config, EditAnywhere, Category = "Driving")
	float StuckSeconds = 40;

	/** Crashed cars vanish after this time when nobody looks. */
	UPROPERTY(Config, EditAnywhere, Category = "Driving")
	float WreckSeconds = 25;

	/** So many cars near the camera light the street with real headlights. */
	UPROPERTY(Config, EditAnywhere, Category = "Looks")
	int32 Beams = 6;

	UPROPERTY(Config, EditAnywhere, Category = "Looks")
	float BeamCandela = 220;
};

/** What real cars, players and rays bump into: two boxes for the body and four balls as wheels, so that a pushed car slides over curbs. */
UCLASS()
class UNeonCarShape : public UPrimitiveComponent
{
	GENERATED_BODY()

public:
	UNeonCarShape();

	void SetShape(UBodySetup* NewShape, const FBox& NewOutside);
	virtual UBodySetup* GetBodySetup() override { return Shape; }
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;

private:
	UPROPERTY()
	TObjectPtr<UBodySetup> Shape;

	FBox Outside = FBox(FVector(-200, -90, 0), FVector(200, 90, 140));
};

enum class ENeonTrafficState : uint8
{
	/** Invisible, waits for its next trip */
	Away,
	Driving,
	Parked,
	/** Something hit it, and the physics moves it. */
	Loose
};

/** Why a car stands */
enum class ENeonWait : uint8
{
	None,
	Light,
	People,
	/** Another car of the traffic */
	Car,
	/** Other cars have the right of way, or there's no room behind the junction. */
	Junction,
	/** The player, a real car or a wreck */
	Thing,
	RoadEnd
};

/** A car of the traffic. It follows lanes without physics until something hits it hard. */
UCLASS()
class ANeonTrafficCar : public AActor
{
	GENERATED_BODY()

public:
	ANeonTrafficCar();

	/** A name from the vehicle kinds, for example "Taxi". */
	FName Kind;
	FLinearColor Paint = FLinearColor::White;
	int32 Lane = INDEX_NONE;
	float Along = 0;
	/** cm per second */
	float Speed = 0;

	ENeonTrafficState GetState() const { return State; }
	bool IsParked() const { return State == ENeonTrafficState::Parked; }
	bool HasDriver() const { return bDriver; }
	/** The size of the car in its own space, with the origin on the ground between the axles */
	const FBox& GetOutside() const { return Outside; }
	virtual FVector GetVelocity() const override;

private:
	friend class UNeonTraffic;
	friend class FNeonTrafficTest;

	/** A part of a lane plan that only this car may use now */
	struct FGrant
	{
		int32 Lane = INDEX_NONE;
		int32 Block = 0;
	};

	void Setup(const FNeonVehicleKind& NewKind, UBodySetup* NewShape, UPhysicalMaterial* Rubber);
	void SetPaint(const FLinearColor& Color);
	/** Side: -1 left indicator, 1 right, 2 both, 0 none */
	void SetLights(bool bHead, bool bBrake, int32 Side);
	void SetSolid(bool bSolid);
	bool HasGrant(int32 InLane, int32 Block) const;
	/** Sideways distance from the middle of the lane at a point of its way, positive to the right */
	float GetShift(double At) const;

	UPROPERTY()
	TObjectPtr<UNeonCarShape> Shape;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Body;

	UPROPERTY()
	TObjectPtr<UNeonEngineSound> Sound;

	ENeonTrafficState State = ENeonTrafficState::Away;
	FBox Outside = FBox(ForceInit);
	/** From the origin to the bumpers and from the middle to the side */
	float Front = 0;
	float Rear = 0;
	float Side = 0;
	/** Half the distance between the axles */
	float Axle = 0;
	FVector WheelAt[2];
	FVector Seat = FVector::ZeroVector;
	FVector Lamp = FVector::ZeroVector;
	float Mass = 1300;
	/** Index into the shared wheel meshes, front and rear */
	int32 WheelMesh[2] = {INDEX_NONE, INDEX_NONE};
	/** The first of its two copies in each of them */
	int32 WheelCopy[2] = {0, 0};
	bool bWheelsShown = false;

	// The way
	/** Lanes ahead, the first one is Lane */
	TArray<int32, TInlineAllocator<16>> Path;
	/** Lanes behind, the last one first */
	TArray<int32, TInlineAllocator<6>> Trail;
	TArray<FGrant, TInlineAllocator<4>> Grants;
	/** The whole way driven so far. Wheels and lane changes use it. */
	double Rolled = 0;
	float ShiftFrom = 0;
	float ShiftTo = 0;
	double ShiftStart = 0;
	float ShiftLength = 1;
	/** While it changes lanes, the car still blocks the old one. */
	int32 OldLane = INDEX_NONE;
	float OldAlong = 0;

	// The driver
	bool bDriver = false;
	float Accel = 0;
	/** How fast compared to others, and how close to the car in front */
	float Hurry = 1;
	float Distance = 1;
	ENeonWait Wait = ENeonWait::None;
	TWeakObjectPtr<const AActor> WaitFor;
	/** Nothing nearer than this is in the way, in cm from the nose */
	float Clear = 0;
	float Standing = 0;
	/** Seconds of standing without a good reason */
	float Stuck = 0;
	float NextHonk = 0;
	float NextLaneChange = 0;
	int32 Turning = 0;
	/** Waited all the green time for a gap, and may still go at yellow */
	bool bLastChance = false;
	/** Why it may not enter a junction, for the tests: 1 no room behind it, 2 no room before the next light, 3 people, 4 another car */
	int32 Denied = 0;
	bool bUnwanted = false;

	// Looks
	float Steer = 0;
	FVector2f Lean = FVector2f::ZeroVector;
	FVector2f LeanSpeed = FVector2f::ZeroVector;
	float LastYaw = 0;
	float YawSpeed = 0;
	FVector4f Lights = FVector4f(-1, -1, -1, -1);
	/** Left over from a push, fades while the car drives on */
	FVector NudgeAt = FVector::ZeroVector;
	float NudgeYaw = 0;
	bool bSolid = false;
	bool bMoved = false;

	// Hits
	float PushSeconds = 0;
	float LooseSeconds = 0;
	float RestSeconds = 0;
	float Damage = 0;
	FVector LastVelocity = FVector::ZeroVector;
	TWeakObjectPtr<AActor> HitBy;
	bool bReported = false;

	int32 ParkingSpot = INDEX_NONE;
};

/** The traffic around the player: cars that keep their distance, stop at red lights and for people. */
UCLASS()
class UNeonTraffic : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UNeonTraffic* Get(const UObject* WorldContext);
	virtual TStatId GetStatId() const override;
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& World) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;

	/** 1 is normal, 0 none, up to 2. */
	void SetDensity(float Share) { Density = FMath::Clamp(Share, 0.0f, 2.0f); }
	float GetDensity() const { return Density; }
	/** Removes cars, for example before a scene. */
	void ClearAround(const FVector& At, float Radius);
	/** The nearest traffic car, or null. */
	ANeonTrafficCar* FindCar(const FVector& At, float Radius) const;
	/** The driver gets out and the car becomes a drivable one in the same place. */
	ANeonVehicle* TakeCar(ANeonTrafficCar* Car);
	/** All cars that are out there: driving, parked or crashed */
	const TArray<ANeonTrafficCar*>& GetCars() const { return Active; }

protected:
	float Density = 1;

private:
	friend class FNeonTrafficTest;

	/** A part of a lane that a car covers */
	struct FCover
	{
		ANeonTrafficCar* Car = nullptr;
		float From = 0;
		float To = 0;
		float Middle = 0;
	};

	/** Something that doesn't belong to the traffic but is in its way */
	struct FThing
	{
		AActor* Actor = nullptr;
		FVector At = FVector::ZeroVector;
		FVector2D Forward = FVector2D(1, 0);
		FVector2D Velocity = FVector2D::ZeroVector;
		float HalfLength = 0;
		float HalfWidth = 0;
		bool bPlayer = false;
	};

	struct FWalker
	{
		FVector At = FVector::ZeroVector;
		FVector2D Velocity = FVector2D::ZeroVector;
	};

	struct FThought;
	struct FDriver
	{
		TWeakObjectPtr<ANeonPedestrian> Person;
		float Age = 0;
	};

	bool Start();
	void MakeStage();
	ANeonTrafficCar* GetFree(const TMap<FName, float>& Mix, float Roll, float Width);
	ANeonTrafficCar* MakeCar(const FNeonVehicleKind& Kind);
	UBodySetup* GetShape(const FNeonVehicleKind& Kind);

	// What is where
	void LookAround(float DeltaTime);
	void FindThings();
	void FindPeople();
	void CoverLanes();
	FVector GetPoint(const ANeonTrafficCar& Car, float Ahead, FVector& OutDirection) const;
	FTransform GetPlace(const ANeonTrafficCar& Car) const;

	// Driving
	void Simulate(float DeltaTime);
	void Think(ANeonTrafficCar& Car, float DeltaTime);
	void ThinkAboutCars(ANeonTrafficCar& Car, FThought& Thought);
	void ThinkAboutLane(ANeonTrafficCar& Car, FThought& Thought, int32 Index, float Base);
	void ThinkAboutThings(ANeonTrafficCar& Car, FThought& Thought);
	/** May the car drive into this block now? If not, OutWho is the car that is in the way. */
	bool Ask(ANeonTrafficCar& Car, const FThought& Thought, int32 Index, float Base, int32 Block, const AActor*& OutWho) const;
	bool IsZebraBusy(const FNeonZebra& Zebra, int32 Lane) const;
	/** Nobody comes along this lane, because its lights are red or will be soon. */
	bool IsHeldBack(int32 Lane) const;
	void Roll(ANeonTrafficCar& Car, float DeltaTime);
	void ExtendPath(ANeonTrafficCar& Car);
	int32 ChooseNext(const ANeonTrafficCar& Car, int32 Lane) const;
	void TryLaneChange(ANeonTrafficCar& Car);
	void Honk(ANeonTrafficCar& Car);

	// Hits
	void FindHits(float DeltaTime);
	void MakeLoose(ANeonTrafficCar& Car, AActor* Cause);
	void UpdateLoose(ANeonTrafficCar& Car, float DeltaTime);
	bool Rejoin(ANeonTrafficCar& Car);
	void HitPlayer(ANeonTrafficCar& Car);

	// Looks
	void ShowCars(float DeltaTime);
	void ShowWheels();
	void ShowBeams(float DeltaTime);

	// Coming and going
	void Populate(float DeltaTime);
	bool Enter(int32 Lane, float Along);
	void Leave(ANeonTrafficCar& Car);
	bool IsUnseen(const FVector& At, float Behind, float Hidden) const;
	void Park();
	void UpdateDrivers(float DeltaTime);

	UPROPERTY()
	TObjectPtr<AActor> Stage;

	UPROPERTY()
	TArray<TObjectPtr<ANeonTrafficCar>> Pool;

	UPROPERTY()
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> WheelParts;

	UPROPERTY()
	TObjectPtr<UInstancedStaticMeshComponent> DriverPart;

	UPROPERTY()
	TArray<TObjectPtr<USpotLightComponent>> Beams;

	UPROPERTY()
	TMap<FName, TObjectPtr<UBodySetup>> Shapes;

	UPROPERTY()
	TObjectPtr<UPhysicalMaterial> Rubber;

	TArray<ANeonTrafficCar*> Active;
	TArray<TWeakObjectPtr<ANeonTrafficCar>> BeamCars;
	TArray<float> BeamShares;
	TArray<TArray<FTransform>> WheelsBefore;
	TArray<FTransform> DriversBefore;

	FNeonTrafficPlan Plan;
	UE::Tasks::FTask Planning;
	bool bReady = false;
	UNeonCity* City = nullptr;

	TArray<TArray<FCover, TInlineAllocator<4>>> Covers;
	TArray<int32> Covered;
	TArray<FThing> Things;
	TArray<TWeakObjectPtr<ANeonVehicle>> Vehicles;
	TMap<int32, TArray<FWalker>> OnZebras;
	TMap<FIntPoint, TArray<FWalker, TInlineAllocator<4>>> Walkers;
	TArray<FDriver> Drivers;

	FVector Center = FVector::ZeroVector;
	FVector CenterSpeed = FVector::ZeroVector;
	FVector Eye = FVector::ZeroVector;
	FVector Look = FVector::ForwardVector;
	/** Fills the streets at once, at the start and after the player was moved. */
	bool bFill = true;
	bool bFillParking = true;
	bool bOnFoot = true;
	float NextVehicles = 0;
	float NextPeople = 0;
	float NextParking = 0;
	double LastHonk = 0;
	double LastPlayerHit = -10;
	TSet<int32> EmptySpots;
	FRandomStream Dice;
	/** How long the last frame took, for the tests */
	double Milliseconds = 0;
};
