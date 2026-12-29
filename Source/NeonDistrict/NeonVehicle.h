#pragma once

#include "ChaosWheeledVehicleMovementComponent.h"
#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "GameFramework/Pawn.h"

#include "NeonVehicle.generated.h"

class ANeonVehicle;
class UBoxComponent;
class UPointLightComponent;
class USpotLightComponent;
class UStaticMesh;
class UStaticMeshComponent;

/** One kind of car: how it looks and how it drives. Lengths are in cm, measured from the ground in the middle between the axles. X is forward, Y right. */
USTRUCT(BlueprintType)
struct FNeonVehicleKind
{
	GENERATED_BODY()

	/** Kitsune, Taxi, Hako, Hatch, Police or Truck */
	UPROPERTY(EditAnywhere, Category = "Kind")
	FName Name = TEXT("Kitsune");

	/** What the screen shows */
	UPROPERTY(EditAnywhere, Category = "Kind")
	FString Title = TEXT("Kitsune GT");

	// Looks

	UPROPERTY(EditAnywhere, Category = "Looks")
	TSoftObjectPtr<UStaticMesh> Body;

	UPROPERTY(EditAnywhere, Category = "Looks")
	TSoftObjectPtr<UStaticMesh> FrontWheel;

	UPROPERTY(EditAnywhere, Category = "Looks")
	TSoftObjectPtr<UStaticMesh> RearWheel;

	/** Paint colors that suit this car, linear. The first is the usual one. */
	UPROPERTY(EditAnywhere, Category = "Looks")
	TArray<FLinearColor> Paints;

	UPROPERTY(EditAnywhere, Category = "Looks")
	bool bHasSiren = false;

	/** The right headlight. The left one is mirrored. */
	UPROPERTY(EditAnywhere, Category = "Looks")
	FVector Headlight = FVector(200, 65, 65);

	/** The right siren light */
	UPROPERTY(EditAnywhere, Category = "Looks")
	FVector SirenLight = FVector(0, 45, 165);

	// Size

	/** Middle of the right wheels while the car stands. The left ones are mirrored. */
	UPROPERTY(EditAnywhere, Category = "Size")
	FVector FrontWheelAt = FVector(140, 80, 34);

	UPROPERTY(EditAnywhere, Category = "Size")
	FVector RearWheelAt = FVector(-140, 80, 34);

	/** The outside of the car */
	UPROPERTY(EditAnywhere, Category = "Size")
	FBox Outside = FBox(FVector(-220, -100, 15), FVector(220, 100, 120));

	// People

	/** Hip of the driver, looking forward */
	UPROPERTY(EditAnywhere, Category = "People")
	FVector Seat = FVector(0, 35, 45);

	/** Feet of a person who just got out on the driver's side. The other side is mirrored. */
	UPROPERTY(EditAnywhere, Category = "People")
	FVector Exit = FVector(0, 165, 0);

	/** Behind and above the car, for the camera that follows */
	UPROPERTY(EditAnywhere, Category = "People")
	float CameraDistance = 560;

	UPROPERTY(EditAnywhere, Category = "People")
	float CameraHeight = 165;

	// Driving

	/** kg */
	UPROPERTY(EditAnywhere, Category = "Driving")
	float Mass = 1300;

	/** Height of the center of mass. Low cars lean less. */
	UPROPERTY(EditAnywhere, Category = "Driving")
	FVector MassCenter = FVector(0, 0, 38);

	/** Nm at the best speed of the engine */
	UPROPERTY(EditAnywhere, Category = "Driving")
	float Torque = 400;

	UPROPERTY(EditAnywhere, Category = "Driving")
	float MaxRpm = 7000;

	UPROPERTY(EditAnywhere, Category = "Driving")
	TArray<float> Gears = {3.6f, 2.3f, 1.6f, 1.2f, 0.95f};

	UPROPERTY(EditAnywhere, Category = "Driving")
	float FinalGear = 4.0f;

	UPROPERTY(EditAnywhere, Category = "Driving")
	float ShiftSeconds = 0.25f;

	/** Share of the power that goes to the rear wheels: 0 front, 1 rear */
	UPROPERTY(EditAnywhere, Category = "Driving")
	float RearDrive = 1;

	/** How much the tires hold on the wet road, front and rear. Less at the rear means more drifting. */
	UPROPERTY(EditAnywhere, Category = "Driving")
	float FrontGrip = 2.4f;

	UPROPERTY(EditAnywhere, Category = "Driving")
	float RearGrip = 2.4f;

	/** How much of its side grip a sliding rear tire keeps, 0 to 1 */
	UPROPERTY(EditAnywhere, Category = "Driving")
	float SlideGrip = 0.7f;

	/** Degrees at low speed. It gets less when the car is fast. */
	UPROPERTY(EditAnywhere, Category = "Driving")
	float Steering = 36;

	/** How fast the front wheels follow the steering wheel, full turns per second */
	UPROPERTY(EditAnywhere, Category = "Driving")
	float SteeringSpeed = 3;

	/** Nm for each wheel */
	UPROPERTY(EditAnywhere, Category = "Driving")
	float Brakes = 2800;

	/** Newton per cm for each wheel, and 0 to 1 how fast it calms down */
	UPROPERTY(EditAnywhere, Category = "Driving")
	float Spring = 350;

	UPROPERTY(EditAnywhere, Category = "Driving")
	float Damping = 0.6f;

	/** How far a wheel can move up and down */
	UPROPERTY(EditAnywhere, Category = "Driving")
	float Travel = 10;

	/** Air resistance, sets the top speed together with the engine */
	UPROPERTY(EditAnywhere, Category = "Driving")
	float Drag = 0.4f;

	UPROPERTY(EditAnywhere, Category = "Driving")
	float Downforce = 0.6f;

	/** Help for the driver: keeps the car in line at speed (0 none, 1 much) */
	UPROPERTY(EditAnywhere, Category = "Driving")
	float Stability = 0.6f;

	/** How fast the handbrake turns the car, in degrees per second each second */
	UPROPERTY(EditAnywhere, Category = "Driving")
	float DriftTurn = 130;

	/** Damage it takes until it breaks down */
	UPROPERTY(EditAnywhere, Category = "Driving")
	float Toughness = 100;
};

/** All kinds of cars, from Config/DefaultNeonVehicles.ini */
UCLASS(Config = NeonVehicles, DefaultConfig)
class UNeonVehicleKinds : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UPROPERTY(Config, EditAnywhere, Category = "Cars")
	TArray<FNeonVehicleKind> Kinds;
};

/**
 * The visible car: body, wheels, driver, lights, and the numbers that its materials read. ANeonVehicle uses it, and any
 * other actor can show a car with it too, for example the traffic: call Create in its constructor, then SetKind.
 */
USTRUCT()
struct FNeonVehicleLook
{
	GENERATED_BODY()

	/** Only in the constructor of the actor. The body becomes the root, with its origin on the ground between the axles. */
	void Create(AActor& Owner);

	void SetKind(const FNeonVehicleKind& Kind);
	void SetPaint(const FLinearColor& Color);
	/** Side: -1 left indicator, 1 right, 2 both, 0 none. They blink by themselves. */
	void SetLights(bool bHead, bool bBrake, bool bReverse, int32 Side, bool bSiren);
	/** Real light from the headlights: 0 none, 1 one wide beam for cars in the traffic, 2 two beams with shadows for the player. Only shines while the headlights are on. */
	void SetBeams(int32 Count);
	/** Turns the wheels for a car without physics. Steer in degrees, Rolled is the way it has driven so far, in cm. */
	void SetWheels(float Steer, double Rolled);
	void SetWheel(int32 Wheel, float Steer, float RollDegrees, float Drop);
	void SetDriverVisible(bool bVisible);
	/** Call it every frame while the siren is on. */
	void FlashSiren(double Seconds);

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Body;

	/** Front left, front right, rear left, rear right */
	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Wheels[4];

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Driver;

	UPROPERTY()
	TObjectPtr<USpotLightComponent> Beams[2];

	UPROPERTY()
	TObjectPtr<UPointLightComponent> Sirens[2];

private:
	void UpdateBeams();

	FVector WheelAt[4];
	FVector BeamAt = FVector::ZeroVector;
	FVector4f Lights = FVector4f(-1, -1, -1, -1);
	int32 BeamCount = 0;
	bool bBeamsOn = false;
};

/** Unreal's wheeled vehicle with the numbers of one kind of car, and help that keeps it on its wheels. */
UCLASS()
class UNeonVehicleMovement : public UChaosWheeledVehicleMovementComponent
{
	GENERATED_BODY()

public:
	UNeonVehicleMovement(const FObjectInitializer& ObjectInitializer);

	void Configure(const FNeonVehicleKind& NewKind);
	virtual bool ShouldCreatePhysicsState() const override;

protected:
	virtual void CreateWheels() override;
	virtual void SetupVehicle(TUniquePtr<Chaos::FSimpleWheeledVehicle>& PVehicle) override;
	void ConfigureWheel(UChaosVehicleWheel& Wheel, bool bFront) const;
	virtual FVector GetWheelRestingPosition(const FChaosWheelSetup& WheelSetup) override;
	virtual TUniquePtr<Chaos::FSimpleWheeledVehicle> CreatePhysicsVehicle() override;

private:
	FNeonVehicleKind Kind;
	bool bConfigured = false;
};

/** Vehicle, the other actor (can be null), how hard in km/h of lost speed, and where */
DECLARE_MULTICAST_DELEGATE_FourParams(FNeonVehicleHit, ANeonVehicle*, AActor*, float, const FVector&);
DECLARE_MULTICAST_DELEGATE_OneParam(FNeonVehicleEvent, ANeonVehicle*);

/**
 * A car with real physics. Whoever drives calls SetControls every frame: the player, the police, a mission.
 * The actor's location is on the ground in the middle between the axles.
 */
UCLASS()
class ANeonVehicle : public APawn
{
	GENERATED_BODY()

public:
	ANeonVehicle();

	/** Puts a car into the world. Without a color it gets the usual paint of its kind. */
	static ANeonVehicle* Spawn(UWorld* World, FName Kind, const FTransform& Where, const FLinearColor* Paint = nullptr);

	static TConstArrayView<FNeonVehicleKind> GetKinds();
	/** Unknown names give the first kind. */
	static const FNeonVehicleKind& FindKind(FName Name);

	const FNeonVehicleKind& GetKind() const { return Kind; }
	/** Changes the whole car, also while it exists. */
	void SetKind(FName Name);

	/**
	 * Throttle -1 to 1: below 0 the car brakes and then drives backwards. Brake 0 to 1. Steer -1 left to 1 right.
	 * While the player sits in this car, holding the brake also drives backwards after a stop. Other drivers just stand.
	 * The car keeps these until the next call.
	 */
	void SetControls(float Throttle, float Brake, float Steer, bool bHandbrake);

	void SetLights(bool bHead, bool bNewSiren);
	bool HasHeadlightsOn() const { return bHeadlights; }
	bool HasSirenOn() const { return bSiren; }
	/** -1 left, 1 right, 2 both, 0 off */
	void SetIndicator(int32 Side) { Indicator = Side; }

	/** km/h, always positive */
	float GetSpeed() const;
	/** km/h, negative when it rolls backwards */
	float GetForwardSpeed() const;
	/** 0 standing engine, 1 red line */
	float GetRpmShare() const;
	/** -1 backwards, 0 neutral, 1 and up forwards */
	int32 GetGear() const;
	/** 0 the tires hold, 1 they slide a lot. For sound, smoke and spray. */
	float GetSlip() const { return Slip; }
	/** How far the gas pedal is pressed, 0 to 1 */
	float GetThrottle() const { return FMath::Abs(Throttle); }
	bool IsBraking() const { return bBraking; }
	bool IsOnGround() const;
	/** Contact points of the wheels that slide, for skid marks and spray */
	void GetSlidingWheels(TArray<FVector>& Out) const;

	/** 1 like new, 0 broken down */
	float GetHealth() const { return Health; }
	bool IsWrecked() const { return Health <= 0; }
	/** Damage in points: a car breaks down after its Toughness, usually 100. */
	void TakeHit(float Damage, const FVector& Where);
	void Repair();

	void SetDriverVisible(bool bVisible);
	bool IsPlayerDriving() const;

	/** In the world: hip of the driver, looking forward */
	FTransform GetSeat() const;
	/** In the world: feet of a person beside the driver's door, or on the other side, looking away from the car */
	FTransform GetExit(bool bOtherSide = false) const;
	/** The first exit with free space for a person: driver's side, other side, behind, in front. False if all are blocked. */
	bool FindExit(FTransform& Out) const;

	void SetPaint(const FLinearColor& Color);
	FLinearColor GetPaint() const { return Paint; }

	/** Off: the car keeps its place or follows SetActorTransform, and costs almost nothing. For parked cars far away. */
	void SetPhysics(bool bOn);
	bool HasPhysics() const { return bPhysics; }
	/** Puts the car somewhere else, standing still, on its wheels. */
	void PlaceAt(const FTransform& Where);
	/** Turns a car over or puts a stuck one back where it last stood well. */
	void Rescue();

	/** Something hit the car or the car hit something. At most four times a second. People: see OnHitPerson. */
	FNeonVehicleHit OnHit;
	/** The car drove into a pawn. It doesn't stop the car. How hard is the speed of the car against the person in km/h. */
	FNeonVehicleHit OnHitPerson;
	FNeonVehicleEvent OnWrecked;

	virtual void Tick(float DeltaSeconds) override;
	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void PostInitializeComponents() override;
	virtual FVector GetVelocity() const override;

	UNeonVehicleMovement* GetMovement() const { return Movement; }
	UStaticMeshComponent* GetBody() const { return Look.Body; }

	/** For cars that a script puts into a map */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Car")
	FName KindName = TEXT("Kitsune");

	/** Black takes the usual paint of the kind. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Car")
	FLinearColor Paint = FLinearColor::Black;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Car")
	bool bHeadlights = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Car")
	bool bSiren = false;

	/** -1 left, 1 right, 2 both, 0 off */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Car")
	int32 Indicator = 0;

private:
	UFUNCTION()
	void OnBodyHit(UPrimitiveComponent* HitComponent, AActor* Other, UPrimitiveComponent* OtherComponent, FVector NormalImpulse, const FHitResult& Hit);

	UFUNCTION()
	void OnPersonOverlap(UPrimitiveComponent* Overlapped, AActor* Other, UPrimitiveComponent* OtherComponent, int32 OtherIndex, bool bFromSweep, const FHitResult& Hit);

	void ApplyControls(float DeltaSeconds);
	void UpdateWheels();
	void UpdateSlip(float DeltaSeconds);
	void KeepUpright(float DeltaSeconds);

	UPROPERTY()
	FNeonVehicleLook Look;

	/** What people bump into. The body itself lets them pass, because a person must never stop a car like a wall. */
	UPROPERTY()
	TObjectPtr<UBoxComponent> Shell;

	UPROPERTY()
	TObjectPtr<UNeonVehicleMovement> Movement;

	FNeonVehicleKind Kind;
	FName LoadedKind;

	float Throttle = 0;
	float Brake = 0;
	float Steer = 0;
	bool bHandbrake = false;
	bool bBraking = false;
	bool bReversing = false;
	bool bPhysics = true;
	float Slip = 0;
	float Health = 1;
	float StandingSeconds = 0;
	float LyingSeconds = 0;
	double LastHit = -1;
	FTransform LastGoodPlace;
	FVector VelocityBefore = FVector::ZeroVector;
};
