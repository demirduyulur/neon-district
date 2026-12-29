#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "NeonBody.h"
#include "NeonGame.h"

#include "NeonCharacter.generated.h"

class ANeonCameraManager;
class ANeonTrafficCar;
class ANeonVehicle;
class UNeonAnimInstance;
class UNeonEngineSound;
class USpotLightComponent;

/** What the keys ask for right now. The player controller fills it in every frame. */
struct FNeonWish
{
	/** Direction in the world, length 0 to 1 */
	FVector Move = FVector::ZeroVector;
	bool bSprint = false;
	bool bStroll = false;

	float Gas = 0;
	float Brake = 0;
	/** -1 left to 1 right */
	float Steer = 0;
	/** The steering comes from keys, so it needs smoothing. */
	bool bKeySteer = true;
	bool bHandbrake = false;
	bool bHorn = false;

	/** The key for using things is down. */
	bool bUse = false;
	/** The extra button on the controller for getting in and out */
	bool bCar = false;
};

/** A way over an obstacle, worked out before the player leaves the ground. Points are where the feet are, lengths go along the way. */
struct FNeonHop
{
	FVector From = FVector::ZeroVector;
	FVector To = FVector::ZeroVector;
	/** Height of the feet above the obstacle */
	double Peak = 0;
	/** Top of its front edge */
	FVector Rail = FVector::ZeroVector;
	/** Where the obstacle begins and ends */
	double Begin = 0;
	double End = 0;
	float RiseSeconds = 0.25f;
	float OverSeconds = 0;
	float FallSeconds = 0.25f;
	/** Speeds over the ground */
	float SpeedBefore = 0;
	float SpeedOver = 0;
	float SpeedAfter = 0;
	/** 1 straight towards it, 0 along it */
	float Straight = 1;
	/** Lands on top of it. */
	bool bOnto = false;
};

/**
 * Unreal's walking with some weight: speeds up gradually, runs in arcs when it's fast, turns the body smoothly,
 * and hops over things that are in the way.
 */
UCLASS()
class UNeonWalk : public UCharacterMovementComponent
{
	GENERATED_BODY()

public:
	UNeonWalk();

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual float GetMaxSpeed() const override;
	virtual void CalcVelocity(float DeltaTime, float Friction, bool bFluid, float BrakingDeceleration) override;
	virtual void PhysicsRotation(float DeltaTime) override;
	virtual void PhysCustom(float DeltaTime, int32 Iterations) override;

	/** Looks for something to hop over in this direction. Reach is measured from the front of the body. */
	bool FindHop(const FVector& Direction, float Speed, float Reach, FNeonHop& Out) const;
	void StartHop(const FNeonHop& NewHop);
	bool IsHopping() const { return MovementMode == MOVE_Custom; }
	/** 0 to 1 */
	float GetHopShare() const { return FMath::Clamp(HopTime / FMath::Max(Hop.RiseSeconds + Hop.OverSeconds + Hop.FallSeconds, 0.01f), 0.0f, 1.0f); }

	/** Top of the obstacle where the hands go, and when the player is there, 0 to 1 */
	FVector GetHopRail() const;
	float GetHopRailShare() const { return Hop.RiseSeconds / FMath::Max(Hop.RiseSeconds + Hop.OverSeconds + Hop.FallSeconds, 0.01f); }

	/** How fast the player wants to go, in cm per second */
	float WantedSpeed = 380;
	/** If set, the body turns there instead of into the direction of movement. */
	TOptional<double> WantedYaw;

	/** Degrees per second, right is positive */
	float GetTurning() const { return Turning; }

private:
	FNeonHop Hop;
	float HopTime = 0;
	float Turning = 0;
};

/** The player: Aki Moran, night courier. Stays the controlled pawn while driving and then sits in the car. */
UCLASS()
class ANeonCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	ANeonCharacter(const FObjectInitializer& ObjectInitializer);

	/** The player in this world, or null. */
	static ANeonCharacter* Get(const UObject* WorldContext);

	/** The car the player sits in, or null on foot. */
	ANeonVehicle* GetVehicle() const { return Vehicle.Get(); }
	bool IsDriving() const { return Vehicle.IsValid(); }
	/** Walks to the door and gets in, or sits there at once. */
	void EnterVehicle(ANeonVehicle* NewVehicle, bool bAtOnce = false);
	void LeaveVehicle(bool bAtOnce = false);
	/** Entering, leaving, falling: the player can't do anything else right now. */
	bool IsBusy() const { return bBusy; }

	/** Speed in cm per second and direction, on foot or in the car. */
	FVector GetMovement() const;
	/** Puts the player somewhere else, on foot. A car stays behind. The place is on the ground, and if it's taken, one next to it. */
	void MoveTo(const FTransform& Where);
	/** Ignores the keys, for scenes. */
	void SetFrozen(bool bNewFrozen);
	bool IsFrozen() const { return bFrozen; }

	/** Health is 0 to 1 and comes back after a few seconds without damage. */
	void Hurt(float Amount, const FVector& From);
	float GetHealth() const { return Health; }
	/** Healthy again. Somebody who is down gets up. */
	void Heal() { StandUp(); }
	/** No health left. The game mode brings the player back. */
	FNeonEvent OnDown;
	FNeonEvent OnEnteredVehicle;
	FNeonEvent OnLeftVehicle;

	/** Sneaking is slow and quiet. */
	bool IsSneaking() const { return bSneaking; }
	/** How far guards hear the player, in cm. */
	float GetNoiseReach() const;
	/** A short move from NeonAnimInstance, for example KnockDoor. */
	void PlayMove(FName Move);

	// For the player controller
	void SetWish(const FNeonWish& NewWish) { Wish = NewWish; }
	void PressJump();
	void SetSneaking(bool bNewSneaking);
	void ToggleLight();

	// For the game mode and the camera
	/** No health left, until StandUp */
	bool IsDown() const { return bDown; }
	/** Lies on the ground from now on, for example when the police catches the player. */
	void LieDown();
	/** Healthy again, on the feet and able to move. */
	void StandUp();
	bool IsHopping() const;
	/** Jumps, falls or hops. */
	bool IsInAir() const;
	bool IsSprinting() const;
	/** Between 0 (standing) and 1 (sprinting) */
	float GetHurry() const;
	/** Where the feet are. In a car: on the ground below it. */
	FVector GetFeet() const;
	/** The body moves smoothly over curbs and steps, although the capsule jumps. Add this to the capsule's place. */
	double GetStepOffset() const { return StepOffset; }
	/** Hides the body when the camera is too close to it. */
	void SetBodyHidden(bool bNewHidden);
	/** The last place on foot or in the car with ground below */
	const FTransform& GetSafePlace() const { return SafePlace; }
	/** The car the player left last, if it still exists */
	ANeonVehicle* GetLastVehicle() const { return LastVehicle.Get(); }

	virtual void Tick(float DeltaSeconds) override;
	virtual void Landed(const FHitResult& Hit) override;
	virtual void FellOutOfWorld(const UDamageType& DamageType) override;

	/** Called by UNeonWalk after the capsule moved. */
	void AfterWalking(float DeltaSeconds, const FVector& Before);

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	/** Getting in and out of cars, step by step */
	enum class EStep : uint8
	{
		None,
		WalkToDoor,
		GetIn,
		GetOut,
		RollOut,
	};

	const UNeonWalk* GetWalk() const { return CastChecked<UNeonWalk>(GetCharacterMovement()); }
	UNeonWalk* GetWalk() { return CastChecked<UNeonWalk>(GetCharacterMovement()); }
	ANeonCameraManager* GetCamera() const;
	void DressUp();

	void UpdateWalking(float DeltaSeconds);
	void Hopped(const FNeonHop& Hop);
	void UpdateUse(float DeltaSeconds);
	void UpdateHealth(float DeltaSeconds);
	void UpdateSafety(float DeltaSeconds);
	void UpdateBody(float DeltaSeconds);

	// Cars
	/** What the use key would do with cars from here */
	void FindCar(ANeonVehicle*& OutVehicle, ANeonTrafficCar*& OutTraffic) const;
	bool CanEnter(const ANeonVehicle& Car) const;
	void UpdateSteps(float DeltaSeconds);
	void UpdateDriving(float DeltaSeconds);
	void UpdateLeftCar(float DeltaSeconds);
	void SitDown();
	void StartGetOut();
	bool FindWayOut(FTransform& OutFeet) const;
	bool IsFree(const FVector& Feet) const;
	bool IsCarStuck(const ANeonVehicle& Car) const;
	void SetInCar(bool bIn);
	/** Any car that hits something */
	void OnCrash(ANeonVehicle* Car, AActor* Other, float Speed, const FVector& Where);
	/** The player's car hits something. */
	void OnCarHit(float Speed, const FVector& Where);
	void OnCarHitPerson(ANeonVehicle* Car, AActor* Other, float Speed, const FVector& Where);
	void WatchCar(AActor* Actor);

	void PlaySound(FName Name, float Volume = 1, float Pitch = 1) const;
	void SetPrompt(const FString& Text, float Hold = 0);

protected:
	TWeakObjectPtr<ANeonVehicle> Vehicle;
	float Health = 1;
	bool bBusy = false;
	bool bFrozen = false;
	bool bSneaking = false;

private:
	/** Light of the phone */
	UPROPERTY()
	TObjectPtr<USpotLightComponent> Light;

	UPROPERTY()
	TObjectPtr<UNeonEngineSound> EngineSound;

	FNeonWish Wish;
	double Clock = 0;

	// On foot
	double StepOffset = 0;
	double JumpPressed = -10;
	double LastOnGround = -10;
	/** Until then the player hops over whatever is in the way. */
	double HopUntil = -10;
	double HighestPoint = 0;
	double Lean = 0;
	FNeonBend Bend;
	float Squat = 0;
	float StepsWalked = 0;
	bool bBodyHidden = false;
	bool bDown = false;
	double DownSince = 0;
	FVector LastVelocity = FVector::ZeroVector;
	FTransform SafePlace;
	double FallingSince = 0;
	double HurtAt = -100;

	// Using things
	int32 Using = 0;
	float UseSeconds = 0;
	bool bUseWasDown = false;
	bool bUseSpent = false;
	bool bHasPrompt = false;
	double NextCarSearch = 0;
	TWeakObjectPtr<ANeonVehicle> NearCar;
	TWeakObjectPtr<ANeonTrafficCar> NearTraffic;

	// Cars
	EStep Step = EStep::None;
	float StepSeconds = 0;
	bool bOtherSide = false;
	FTransform StepFrom;
	FTransform StepTo;
	TWeakObjectPtr<ANeonVehicle> Target;
	TWeakObjectPtr<ANeonVehicle> LastVehicle;
	/** Cars that still roll after the player got out */
	TArray<TWeakObjectPtr<ANeonVehicle>> RollingCars;
	bool bLeaveWhenSlow = false;
	float Steering = 0;
	float StuckSeconds = 0;
	float LeaveHold = 0;
	bool bHornDown = false;
	bool bSettled = false;
	FDelegateHandle SpawnHandle;
};
