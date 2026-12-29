#include "NeonCharacter.h"

#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "NeonAnimInstance.h"
#include "NeonAudio.h"
#include "NeonBody.h"
#include "NeonCamera.h"
#include "NeonCity.h"
#include "NeonDriver.h"
#include "NeonHudModel.h"
#include "NeonInteractions.h"
#include "NeonLooks.h"
#include "NeonPlayerSettings.h"
#include "NeonTraffic.h"
#include "NeonVehicle.h"

static constexpr float BodyRadius = 32;
static constexpr float BodyHalf = 88;
/** Getting in and out */
static constexpr float GetInSeconds = 0.55f;
static constexpr float GetOutSeconds = 0.45f;
static constexpr float RollSeconds = 0.7f;
static constexpr float FlipSeconds = 1.0f;

static const UNeonPlayerSettings& GetTuning()
{
	return *GetDefault<UNeonPlayerSettings>();
}

// ---- Walking ----

UNeonWalk::UNeonWalk()
{
	MaxStepHeight = 42;
	SetWalkableFloorAngle(48);
	GroundFriction = 8;
	AirControl = 0.22f;
	BrakingDecelerationFalling = 40;
	bOrientRotationToMovement = true;
	bCanWalkOffLedges = true;
	// Standing on the very edge of a curb looks like floating.
	PerchRadiusThreshold = 14;
	PerchAdditionalHeight = 20;
	MaxDepenetrationWithGeometry = 200;
	MaxDepenetrationWithPawn = 60;
	bEnablePhysicsInteraction = false;
	MaxSimulationIterations = 8;
	// Unreal would move the body before the character reads the keys, which costs a frame.
	bTickBeforeOwner = false;
}

float UNeonWalk::GetMaxSpeed() const
{
	return IsMovingOnGround() || IsFalling() ? WantedSpeed : Super::GetMaxSpeed();
}

void UNeonWalk::CalcVelocity(float DeltaTime, float Friction, bool bFluid, float BrakingDeceleration)
{
	if (!IsMovingOnGround() || DeltaTime < MIN_TICK_TIME)
	{
		Super::CalcVelocity(DeltaTime, Friction, bFluid, BrakingDeceleration);
		return;
	}

	// Speeding up, slowing down and turning have their own limits, so sprinting runs in arcs and still stops quickly.
	const UNeonPlayerSettings& Tuning = GetTuning();
	const bool bWants = !Acceleration.IsNearlyZero();
	const FVector Wanted = bWants ? Acceleration.GetSafeNormal2D() * WantedSpeed : FVector::ZeroVector;
	const double Speed = Velocity.Size2D();
	const FVector Change = (Wanted - Velocity) * FVector(1, 1, 0);
	if (Speed < 40)
	{
		Velocity += Change.GetClampedToMaxSize((bWants ? Tuning.Acceleration : Tuning.Braking) * DeltaTime);
		return;
	}
	const FVector Ahead = Velocity * FVector(1, 1, 0) / Speed;
	const double Along = Change | Ahead;
	const FVector Side = Change - Ahead * Along;
	const float Fast = FMath::GetMappedRangeValueClamped(FVector2f(Tuning.JogSpeed * 0.85f, Tuning.SprintSpeed), FVector2f(0, 1), static_cast<float>(Speed));
	const float SpeedUp = FMath::Lerp(Tuning.Acceleration, Tuning.SprintAcceleration, FMath::Min(1.0f, Fast * 4));
	// Turning around is a hard stop. Only going slower, for example after sprinting, is a soft one.
	const float SlowDown = !bWants ? Tuning.Braking : (Wanted | Ahead) < 0 ? Tuning.Braking * 1.7f : Tuning.Braking * 0.6f;
	const float Limit = (Along > 0 ? SpeedUp : SlowDown) * DeltaTime;
	const float Grip = FMath::Lerp(Tuning.Grip, Tuning.SprintGrip, Fast);
	Velocity += Ahead * FMath::Clamp(Along, -Limit, Limit) + Side.GetClampedToMaxSize(Grip * FMath::Max(Speed, 200.0) * DeltaTime);
}

void UNeonWalk::PhysicsRotation(float DeltaTime)
{
	if (!HasValidData() || DeltaTime <= 0)
	{
		return;
	}
	const UNeonPlayerSettings& Tuning = GetTuning();
	const double Now = UpdatedComponent->GetComponentRotation().Yaw;
	double Aim = Now;
	if (WantedYaw)
	{
		Aim = *WantedYaw;
	}
	else if (MovementMode == MOVE_Custom)
	{
		Aim = Velocity.Rotation().Yaw;
	}
	else if (!Acceleration.IsNearlyZero())
	{
		Aim = Acceleration.Rotation().Yaw;
	}
	const double Left = FRotator::NormalizeAxis(Aim - Now);
	const float Fast = FMath::Clamp(static_cast<float>(Velocity.Size2D()) / Tuning.SprintSpeed, 0.0f, 1.0f);
	const float Most = FMath::Lerp(Tuning.TurnSpeed, Tuning.SprintTurnSpeed, Fast);
	// Turns slower the less is left, so the body doesn't snap into place.
	const float Wish = FMath::Clamp(static_cast<float>(Left) * 9, -Most, Most);
	Turning = FMath::FInterpTo(Turning, Wish, DeltaTime, 16);
	double Turn = Turning * DeltaTime;
	if (Turn * Left > 0 && FMath::Abs(Turn) > FMath::Abs(Left))
	{
		Turn = Left;
	}
	if (FMath::Abs(Turn) > 0.001)
	{
		MoveUpdatedComponent(FVector::ZeroVector, FRotator(0, Now + Turn, 0), false);
	}
}

bool UNeonWalk::FindHop(const FVector& Direction, float Speed, float Reach, FNeonHop& Out) const
{
	const UNeonPlayerSettings& Tuning = GetTuning();
	const FVector Ahead = Direction.GetSafeNormal2D();
	const UWorld* World = GetWorld();
	if (!World || !CharacterOwner || Ahead.IsNearlyZero())
	{
		return false;
	}
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(NeonHop), false, CharacterOwner);
	const FVector Feet = GetActorFeetLocation();
	double Floor = Feet.Z;
	if (!IsMovingOnGround())
	{
		// Heights count from the ground, also in the middle of a jump.
		FHitResult Below;
		if (!World->LineTraceSingleByChannel(Below, Feet + FVector(0, 0, 20), Feet - FVector(0, 0, 250), ECC_Pawn, Query))
		{
			return false;
		}
		Floor = Below.ImpactPoint.Z;
	}

	// Is something in the way between knees and chest? Rails can have gaps, so a tall box looks for them.
	const double Lowest = FMath::Max(Floor + Tuning.HopMinHeight, Feet.Z - 30);
	const double Highest = Floor + Tuning.HopMaxHeight;
	if (Highest - Lowest < 15)
	{
		return false;
	}
	const FVector Box(3, 14, (Highest - Lowest) / 2);
	const FVector Start(Feet.X, Feet.Y, Lowest + Box.Z);
	FHitResult Front;
	if (!World->SweepSingleByChannel(Front, Start, Start + Ahead * (BodyRadius + Reach), Ahead.ToOrientationQuat(), ECC_Pawn, FCollisionShape::MakeBox(Box), Query) || Front.bStartPenetrating)
	{
		return false;
	}
	const FVector Across = -Front.ImpactNormal.GetSafeNormal2D();
	Out.Straight = Across.IsNearlyZero() ? 1 : static_cast<float>(Ahead | Across);
	if (Out.Straight < 0.3f)
	{
		return false; // Runs along it, not over it.
	}
	// Bends the way towards the shortest one over the obstacle.
	const FVector Way = Across.IsNearlyZero() ? Ahead : (Ahead + Across * (1 - Out.Straight) * 1.5).GetSafeNormal2D();

	// Feels the shape of the obstacle from above, step by step.
	const FVector ToFront = Front.ImpactPoint - Feet;
	const double Edge = FMath::Max(Across.IsNearlyZero() ? ToFront.Size2D() : (ToFront | Across) / (Way | Across), 1.0);
	const FCollisionShape Finger = FCollisionShape::MakeSphere(5);
	double Top = -BIG_NUMBER;
	double End = -1;
	for (double Distance = Edge + 2; Distance < Edge + 150; Distance += 8)
	{
		const FVector Above = FVector(Feet.X, Feet.Y, Highest + 25) + Way * Distance;
		FHitResult Down;
		const bool bFound = World->SweepSingleByChannel(Down, Above, FVector(Above.X, Above.Y, Floor - 300), FQuat::Identity, ECC_Pawn, Finger, Query);
		if (bFound && (Down.bStartPenetrating || Down.ImpactPoint.Z > Highest))
		{
			return false; // Too high, a wall
		}
		const double Height = bFound ? Down.ImpactPoint.Z : -BIG_NUMBER;
		if (Height > Floor + Tuning.HopMinHeight - 8)
		{
			Top = FMath::Max(Top, Height);
		}
		else if (Top > Floor)
		{
			End = Distance;
			break;
		}
	}
	if (Top < Floor)
	{
		return false;
	}
	// Wide things, for example the hood of a car: land on top of them.
	Out.bOnto = End < 0;

	// The ground behind has to be near enough and free. A fast player lands further away, if there is room.
	const float Over = FMath::Clamp(Speed, 230.0f, 470.0f);
	const FVector Body(0, 0, BodyHalf);
	const FCollisionShape Capsule = FCollisionShape::MakeCapsule(BodyRadius - 4, BodyHalf - 8);
	double Land = 0;
	FHitResult Ground;
	bool bLands = false;
	for (const double Extra : {Over * 0.21, Over * 0.1, 0.0})
	{
		Land = Out.bOnto ? Edge + BodyRadius + 25 : End + BodyRadius + 12 + Extra;
		const FVector Above = FVector(Feet.X, Feet.Y, Top + 6) + Way * Land + Body;
		bLands = !World->OverlapBlockingTestByChannel(Above, FQuat::Identity, ECC_Pawn, Capsule, Query) &&
			World->SweepSingleByChannel(Ground, Above, Above - FVector(0, 0, 320 + Top - Floor), FQuat::Identity, ECC_Pawn, Capsule, Query) && !Ground.bStartPenetrating && IsWalkable(Ground);
		if (bLands || Out.bOnto)
		{
			break;
		}
	}
	if (!bLands)
	{
		return false;
	}
	// Nothing in the way up there, for example a sign
	const FCollisionShape Curled = FCollisionShape::MakeCapsule(20, 55);
	const double Middle = FMath::Max(Top, Feet.Z) + 12 + 55;
	if (World->SweepTestByChannel(FVector(Feet.X, Feet.Y, Middle), FVector(Feet.X, Feet.Y, Middle) + Way * Land, FQuat::Identity, ECC_Pawn, Curled, Query))
	{
		return false;
	}

	Out.From = Feet;
	Out.Rail = FVector(Feet.X, Feet.Y, Top + 3) + Way * (Edge + 3);
	Out.To = Ground.Location - Body + FVector(0, 0, 8);
	Out.Peak = FMath::Max(Top + 7, FMath::Min(Feet.Z, Top + 25));
	// The knees are up before the feet, so the highest point may come a little behind the edge. That keeps the speed.
	Out.Begin = Edge + FMath::GetMappedRangeValueClamped(FVector2f(100, 400), FVector2f(4, 22), Speed);
	Out.End = FMath::Max(Out.bOnto ? Land - 20 : End, Out.Begin + 1);
	Out.SpeedBefore = Speed;
	Out.SpeedOver = Over;
	Out.SpeedAfter = FMath::Clamp(Speed, 160.0f, Tuning.SprintSpeed * 0.9f);
	// Going up takes a moment even if the rail is right there. The higher, the longer.
	const float Lift = static_cast<float>(FMath::Clamp((Out.Peak - Feet.Z) / 90, 0.0, 1.4));
	Out.RiseSeconds = FMath::Clamp(static_cast<float>(2 * Out.Begin) / (Speed + Over), FMath::Max(0.08f, Lift * FMath::GetMappedRangeValueClamped(FVector2f(150, 600), FVector2f(0.31f, 0.2f), Speed)), 0.42f);
	Out.OverSeconds = static_cast<float>(Out.End - Out.Begin) / Over;
	const float Drop = static_cast<float>(FMath::Max(Out.Peak - Out.To.Z, 5.0));
	Out.FallSeconds = FMath::Clamp(static_cast<float>(2 * (Land - Out.End)) / (Over + Out.SpeedAfter), FMath::Sqrt(2 * Drop / 1500), 0.7f);
	return true;
}

FVector UNeonWalk::GetHopRail() const
{
	return Hop.Rail;
}

void UNeonWalk::StartHop(const FNeonHop& NewHop)
{
	Hop = NewHop;
	HopTime = 0;
	SetMovementMode(MOVE_Custom);
}

void UNeonWalk::PhysCustom(float DeltaTime, int32 Iterations)
{
	if (DeltaTime < MIN_TICK_TIME)
	{
		return;
	}
	HopTime += DeltaTime;

	// Up to the obstacle, over it and down again. The speed over the ground never jumps.
	const double Length = (Hop.To - Hop.From).Size2D();
	double Along;
	double Height;
	if (HopTime < Hop.RiseSeconds)
	{
		const double Share = HopTime / Hop.RiseSeconds;
		const double First = FMath::Min(Hop.SpeedBefore * Hop.RiseSeconds, 2.2 * Hop.Begin);
		const double Last = FMath::Min(Hop.SpeedOver * Hop.RiseSeconds, 1.8 * Hop.Begin);
		Along = FMath::CubicInterp(0.0, First, Hop.Begin, Last, Share);
		Height = FMath::Lerp(Hop.From.Z, Hop.Peak, FMath::Sin(Share * HALF_PI));
	}
	else if (HopTime < Hop.RiseSeconds + Hop.OverSeconds)
	{
		Along = Hop.Begin + (HopTime - Hop.RiseSeconds) * Hop.SpeedOver;
		Height = Hop.Peak;
	}
	else
	{
		const double Share = FMath::Min((HopTime - Hop.RiseSeconds - Hop.OverSeconds) / Hop.FallSeconds, 1.0f);
		const double Way = Length - Hop.End;
		const double First = FMath::Min(Hop.SpeedOver * Hop.FallSeconds, 2 * Way);
		const double Last = FMath::Min(Hop.SpeedAfter * Hop.FallSeconds, 2 * Way);
		Along = FMath::CubicInterp(Hop.End, First, Length, Last, Share);
		Height = FMath::Lerp(Hop.Peak, Hop.To.Z, Share * Share);
	}
	const FVector Direction = (Hop.To - Hop.From).GetSafeNormal2D();
	const FVector Feet = FVector(Hop.From.X, Hop.From.Y, Height) + Direction * Along;

	// Without collision: the way was checked before the hop, and the capsule would get stuck on the rail.
	const FVector Move = Feet + FVector(0, 0, CharacterOwner->GetCapsuleComponent()->GetScaledCapsuleHalfHeight()) - UpdatedComponent->GetComponentLocation();
	Velocity = Move / DeltaTime;
	MoveUpdatedComponent(Move, UpdatedComponent->GetComponentQuat(), false);
	if (GetHopShare() >= 1)
	{
		Velocity = Direction * Hop.SpeedAfter;
		SetMovementMode(MOVE_Falling);
	}
}

void UNeonWalk::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	const FVector Before = UpdatedComponent ? UpdatedComponent->GetComponentLocation() : FVector::ZeroVector;
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (ANeonCharacter* Player = Cast<ANeonCharacter>(CharacterOwner))
	{
		Player->AfterWalking(DeltaTime, Before);
	}
}

// ---- The player ----

ANeonCharacter::ANeonCharacter(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer.SetDefaultSubobjectClass<UNeonWalk>(CharacterMovementComponentName).SetDefaultSubobjectClass<UNeonBody>(MeshComponentName))
{
	PrimaryActorTick.bCanEverTick = true;
	bUseControllerRotationYaw = false;
	SpawnCollisionHandlingMethod = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	GetCapsuleComponent()->InitCapsuleSize(BodyRadius, BodyHalf);
	GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	GetCapsuleComponent()->SetGenerateOverlapEvents(true);

	GetMesh()->SetRelativeLocation(FVector(0, 0, -BodyHalf));
	GetMesh()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	// The player needs a shadow even if the camera is too close to show the body.
	GetMesh()->bCastHiddenShadow = true;

	Light = CreateDefaultSubobject<USpotLightComponent>(TEXT("PhoneLight"));
	Light->SetupAttachment(GetCapsuleComponent());
	Light->SetRelativeLocation(FVector(30, 18, 38));
	Light->SetIntensityUnits(ELightUnits::Candelas);
	Light->SetIntensity(28);
	Light->SetAttenuationRadius(1500);
	Light->SetInnerConeAngle(14);
	Light->SetOuterConeAngle(34);
	Light->SetSourceRadius(2);
	Light->SetLightColor(FLinearColor(0.88f, 0.94f, 1));
	Light->SetVisibility(false);
}

ANeonCharacter* ANeonCharacter::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	const APlayerController* Player = World ? World->GetFirstPlayerController() : nullptr;
	return Player ? Cast<ANeonCharacter>(Player->GetPawn()) : nullptr;
}

void ANeonCharacter::BeginPlay()
{
	Super::BeginPlay();

	const UNeonPlayerSettings& Tuning = GetTuning();
	UNeonWalk* Walk = GetWalk();
	Walk->GravityScale = Tuning.Gravity;
	Walk->MaxAcceleration = Tuning.Acceleration;
	Walk->WantedSpeed = Tuning.JogSpeed;
	// Keys first, then the body moves, then it is drawn.
	Walk->PrimaryComponentTick.AddPrerequisite(this, PrimaryActorTick);

	DressUp();
	SafePlace = FTransform(GetActorRotation(), GetFeet());
	HighestPoint = GetActorLocation().Z;

	// Every car that will ever hit the player reports it.
	for (ANeonVehicle* Car : TActorRange<ANeonVehicle>(GetWorld()))
	{
		WatchCar(Car);
	}
	SpawnHandle = GetWorld()->AddOnActorSpawnedHandler(FOnActorSpawned::FDelegate::CreateUObject(this, &ANeonCharacter::WatchCar));
}

void ANeonCharacter::EndPlay(const EEndPlayReason::Type Reason)
{
	GetWorld()->RemoveOnActorSpawnedHandler(SpawnHandle);
	Super::EndPlay(Reason);
}

void ANeonCharacter::DressUp()
{
	if (const UNeonLooks* Looks = UNeonLooks::Get())
	{
		Looks->Dress(GetMesh(), Looks->FindRole(ENeonRole::Hero));
		Looks->Give(GetMesh(), ENeonThing::CourierBag);
	}
}

ANeonCameraManager* ANeonCharacter::GetCamera() const
{
	const APlayerController* Player = GetController<APlayerController>();
	return Player ? Cast<ANeonCameraManager>(Player->PlayerCameraManager) : nullptr;
}

void ANeonCharacter::PlaySound(FName Name, float Volume, float Pitch) const
{
	if (UNeonAudio* Audio = UNeonAudio::Get(this))
	{
		Audio->Play(Name, GetActorLocation(), Volume, Pitch);
	}
}

void ANeonCharacter::SetPrompt(const FString& Text, float Hold)
{
	if (UNeonHudModel* Hud = UNeonHudModel::Get(this); Hud && (bHasPrompt || !Text.IsEmpty()))
	{
		Hud->SetPrompt(Text, Hold);
		bHasPrompt = !Text.IsEmpty();
	}
}

FVector ANeonCharacter::GetFeet() const
{
	if (const ANeonVehicle* Car = Vehicle.Get())
	{
		return Car->GetActorLocation();
	}
	return GetActorLocation() - FVector(0, 0, GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
}

FVector ANeonCharacter::GetMovement() const
{
	const ANeonVehicle* Car = Vehicle.Get();
	return Car ? Car->GetVelocity() : GetVelocity();
}

bool ANeonCharacter::IsHopping() const
{
	return GetWalk()->IsHopping();
}

bool ANeonCharacter::IsInAir() const
{
	return !IsDriving() && (GetWalk()->IsHopping() || GetWalk()->IsFalling());
}

bool ANeonCharacter::IsSprinting() const
{
	return !IsDriving() && GetVelocity().Size2D() > GetTuning().JogSpeed * 1.12;
}

float ANeonCharacter::GetHurry() const
{
	return IsDriving() ? 0 : FMath::Clamp(static_cast<float>(GetVelocity().Size2D()) / GetTuning().SprintSpeed, 0.0f, 1.0f);
}

float ANeonCharacter::GetNoiseReach() const
{
	if (IsDriving())
	{
		return 2500;
	}
	const float Speed = static_cast<float>(GetVelocity().Size2D());
	if (Speed < 20)
	{
		return 40;
	}
	// Sneaking is nearly silent, sprinting echoes through the street.
	return bSneaking ? 130 : FMath::GetMappedRangeValueClamped(FVector2f(100, GetTuning().SprintSpeed), FVector2f(260, 1300), Speed);
}

void ANeonCharacter::PlayMove(FName Move)
{
	if (UNeonAnimInstance* Moves = Cast<UNeonAnimInstance>(GetMesh()->GetAnimInstance()))
	{
		Moves->PlayOnce(Move);
	}
}

void ANeonCharacter::SetFrozen(bool bNewFrozen)
{
	bFrozen = bNewFrozen;
	if (bFrozen)
	{
		Wish = FNeonWish();
		bLeaveWhenSlow = false;
	}
}

void ANeonCharacter::SetSneaking(bool bNewSneaking)
{
	bSneaking = bNewSneaking && !IsDriving() && !bDown;
}

void ANeonCharacter::ToggleLight()
{
	if (ANeonVehicle* Car = Vehicle.Get())
	{
		Car->SetLights(!Car->HasHeadlightsOn(), Car->HasSirenOn());
	}
	else if (!bDown)
	{
		Light->SetVisibility(!Light->IsVisible());
	}
	PlaySound(TEXT("Move"), 0.5f);
}

void ANeonCharacter::SetBodyHidden(bool bNewHidden)
{
	if (bBodyHidden != bNewHidden)
	{
		bBodyHidden = bNewHidden;
		GetMesh()->SetHiddenInGame(bNewHidden, true);
	}
}

void ANeonCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	Clock += DeltaSeconds;

	// The car under the player is gone, for example because a mission removed it.
	if (bSettled && !Vehicle.IsValid())
	{
		SetInCar(false);
		MoveTo(FTransform(GetActorRotation(), GetActorLocation()));
	}
	UpdateSteps(DeltaSeconds);
	if (IsDriving())
	{
		UpdateDriving(DeltaSeconds);
	}
	else
	{
		UpdateWalking(DeltaSeconds);
	}
	UpdateUse(DeltaSeconds);
	UpdateLeftCar(DeltaSeconds);
	UpdateHealth(DeltaSeconds);
	UpdateSafety(DeltaSeconds);
	if (Vehicle.IsValid())
	{
		// UNeonWalk doesn't move the player now, so nobody else would do it.
		UpdateBody(DeltaSeconds);
	}
}

// ---- On foot ----

void ANeonCharacter::UpdateWalking(float DeltaSeconds)
{
	const UNeonPlayerSettings& Tuning = GetTuning();
	UNeonWalk* Walk = GetWalk();
	if (Step != EStep::None)
	{
		return; // On the way to a car
	}
	const bool bCanMove = !bFrozen && !bDown;
	const float Stick = bCanMove ? static_cast<float>(FMath::Min(Wish.Move.Size2D(), 1.0)) : 0;

	// Holding a key to use something means standing still.
	const bool bStand = Using != 0;
	bBusy = bDown || (Walk->IsFalling() && HighestPoint - GetActorLocation().Z > Tuning.SafeFall);

	if (Wish.bSprint && Stick > 0.5f && bSneaking)
	{
		bSneaking = false;
	}
	float Speed = 0;
	if (bSneaking)
	{
		Speed = Tuning.SneakSpeed * FMath::Max(Stick, 0.4f);
	}
	else if (Wish.bSprint && Stick > 0.5f)
	{
		Speed = Tuning.SprintSpeed;
	}
	else if (Wish.bStroll)
	{
		Speed = Tuning.WalkSpeed;
	}
	else
	{
		// Half of the stick walks, all of it jogs.
		Speed = Stick < 0.55f ? FMath::GetMappedRangeValueClamped(FVector2f(0, 0.55f), FVector2f(70, Tuning.WalkSpeed), Stick)
							  : FMath::GetMappedRangeValueClamped(FVector2f(0.55f, 0.95f), FVector2f(Tuning.WalkSpeed, Tuning.JogSpeed), Stick);
	}
	Walk->WantedSpeed = Speed;
	Walk->WantedYaw.Reset();
	if (Stick > 0.02f && !bStand)
	{
		AddMovementInput(Wish.Move.GetSafeNormal2D());
	}

	// Jumping. The key counts a little before landing and a little after walking off an edge.
	const bool bOnGround = Walk->IsMovingOnGround();
	if (bOnGround)
	{
		LastOnGround = Clock;
	}
	const FVector Direction = Stick > 0.1f ? Wish.Move : GetActorForwardVector();
	const float Now = static_cast<float>(GetVelocity().Size2D());
	if (bCanMove && !bStand && !Walk->IsHopping())
	{
		const bool bJump = Clock - JumpPressed < 0.15 && Clock - LastOnGround < 0.1;
		FNeonHop Hop;
		if (bJump && Walk->FindHop(Direction, Now, 40 + Now * 0.27f, Hop))
		{
			Hopped(Hop);
		}
		else if (bJump)
		{
			JumpPressed = -10;
			LastOnGround = -10;
			HopUntil = Clock + 1.3;
			bSneaking = false;
			LaunchCharacter(FVector(0, 0, FMath::Sqrt(2 * -Walk->GetGravityZ() * Tuning.JumpHeight)), false, true);
			PlaySound(TEXT("Run"), 0.5f, 0.9f);
		}
		else if (Stick > 0.4f && Clock < HopUntil && (bOnGround || GetVelocity().Z < 260) && Walk->FindHop(Direction, Now, 14 + Now * 0.1f, Hop))
		{
			// Jumped too early for the rail: takes it anyway.
			Hopped(Hop);
		}
		else if (Stick > 0.4f && Wish.bSprint && bOnGround && Now > Tuning.JogSpeed * 1.2f && Walk->FindHop(Direction, Now, 12 + Now * 0.17f, Hop) && !Hop.bOnto && Hop.Straight > 0.55f)
		{
			// Nobody sprints straight into a rail to stop there.
			Hopped(Hop);
		}
	}
	if (!Walk->IsFalling())
	{
		HighestPoint = GetActorLocation().Z;
	}
	HighestPoint = FMath::Max(HighestPoint, GetActorLocation().Z);
}

void ANeonCharacter::Hopped(const FNeonHop& Hop)
{
	JumpPressed = -10;
	LastOnGround = -10;
	HopUntil = -10;
	bSneaking = false;
	GetWalk()->StartHop(Hop);
	PlaySound(TEXT("Run"), 0.5f, 0.9f);
}

void ANeonCharacter::PressJump()
{
	if (!IsDriving() && !bBusy)
	{
		JumpPressed = Clock;
	}
}

void ANeonCharacter::Landed(const FHitResult& Hit)
{
	Super::Landed(Hit);
	const UNeonPlayerSettings& Tuning = GetTuning();
	const double Fall = HighestPoint - GetActorLocation().Z;
	const float Hard = FMath::Clamp(static_cast<float>(-LastVelocity.Z) / 900, 0.0f, 1.0f);
	Squat = FMath::Max(Squat, Hard);
	PlaySound(TEXT("Run"), 0.45f + Hard * 0.55f, 0.85f);
	if (ANeonCameraManager* Camera = GetCamera())
	{
		Camera->Dip(Hard);
	}
	if (Fall > Tuning.SafeFall)
	{
		Hurt(static_cast<float>(0.12 + 0.88 * (Fall - Tuning.SafeFall) / (Tuning.DeadlyFall - Tuning.SafeFall)), GetActorLocation());
		GetWalk()->Velocity *= FVector(0.25, 0.25, 1);
	}
	HighestPoint = GetActorLocation().Z;
}

void ANeonCharacter::AfterWalking(float DeltaSeconds, const FVector& Before)
{
	if (DeltaSeconds <= 0 || Vehicle.IsValid())
	{
		return;
	}
	const UNeonWalk* Walk = GetWalk();
	const FVector Moved = GetActorLocation() - Before;

	// Over a curb the capsule jumps up within one frame. The body and the camera take a moment for it.
	if (Walk->IsMovingOnGround() && Moved.Size() < 120)
	{
		const FVector Floor = Walk->CurrentFloor.bBlockingHit ? Walk->CurrentFloor.HitResult.ImpactNormal : FVector::UpVector;
		const double Slope = Floor.Z > 0.7 ? -(Floor.X * Moved.X + Floor.Y * Moved.Y) / Floor.Z : 0;
		const double Pop = Moved.Z - Slope;
		if (FMath::Abs(Pop) > 1.2)
		{
			StepOffset = FMath::Clamp(StepOffset - Pop, -45.0, 45.0);
		}
	}
	// Fades out over about a fifth of a second, faster when running.
	StepOffset *= FMath::Exp(-DeltaSeconds * FMath::Lerp(11.0, 17.0, static_cast<double>(GetHurry())));
	LastVelocity = GetVelocity();

	// Steps
	if (Walk->IsMovingOnGround() && Step == EStep::None)
	{
		const float Speed = static_cast<float>(GetVelocity().Size2D());
		StepsWalked += static_cast<float>(Moved.Size2D()) / FMath::GetMappedRangeValueClamped(FVector2f(120, 620), FVector2f(62, 150), Speed);
		if (StepsWalked >= 1)
		{
			StepsWalked = FMath::Frac(StepsWalked);
			PlaySound(Speed > 260 ? TEXT("Run") : TEXT("Step"), bSneaking ? 0.12f : FMath::GetMappedRangeValueClamped(FVector2f(120, 620), FVector2f(0.35f, 0.9f), Speed));
		}
	}
	UpdateBody(DeltaSeconds);
}

void ANeonCharacter::UpdateBody(float DeltaSeconds)
{
	UNeonBody* Body = CastChecked<UNeonBody>(GetMesh());
	const UNeonWalk* Walk = GetWalk();
	const FVector Speed = GetVelocity();
	const float Hurry = GetHurry();
	const bool bInCar = Vehicle.IsValid() || Step == EStep::GetIn || Step == EStep::GetOut;
	const bool bInAir = !bInCar && IsInAir();

	// The animation leans into curves by itself. This adds the weight of the whole body to it.
	Lean = FMath::FInterpTo(Lean, bInCar || bInAir ? 0.0 : FMath::Clamp(Walk->GetTurning() * Hurry * 0.012, -4.0, 4.0), DeltaSeconds, 7.0);
	Squat = FMath::FInterpTo(Squat, 0.0f, DeltaSeconds, 5.5f);

	// Knees, hips and back
	FNeonBend Goal;
	float Quick = 9;
	if (bInCar || bDown)
	{
		Quick = 14;
	}
	else if (Step == EStep::RollOut)
	{
		Goal.Squat = 1;
		Goal.Bow = 62;
		Quick = 26;
	}
	else if (Walk->IsHopping())
	{
		// Hands on the rail, knees up to the chest, and the legs stretch again for the landing.
		const float Share = Walk->GetHopShare();
		const float Curled = FMath::Pow(FMath::Sin(FMath::Clamp(Share * 1.08f, 0.0f, 1.0f) * PI), 0.7f);
		Goal.Squat = 0.9f * Curled;
		Goal.Bow = 26 * Curled;
		const float ToRail = FMath::Clamp(Walk->GetHopRailShare(), 0.05f, 1.0f);
		Goal.Reach = Share < ToRail * 1.35f ? FMath::Clamp(Share / (ToRail * 0.45f), 0.0f, 1.0f) : 0;
		Bend.Hands = Walk->GetHopRail();
		Quick = 24;
	}
	else if (bInAir)
	{
		// Stepping down a curb is no jump: the pose grows with the time in the air.
		const float Push = FMath::Sqrt(2 * -Walk->GetGravityZ() * GetTuning().JumpHeight);
		const float Rise = static_cast<float>(Speed.Z) / Push;
		Goal.Air = Bend.AirSeconds > 0.09f || Rise > 0.3f ? 1 : 0;
		Goal.Bow = FMath::Lerp(5.0f, 15.0f, 1 - FMath::Clamp(FMath::Abs(Rise), 0.0f, 1.0f)) + 3 * Hurry;
		Quick = 12;
		Bend.Flight = FMath::Clamp(-Rise, -1.0f, 1.0f);
		Bend.Stride = FMath::FInterpTo(Bend.Stride, FMath::GetMappedRangeValueClamped(FVector2f(120, 380), FVector2f(0, 1), static_cast<float>(Speed.Size2D())), DeltaSeconds, Bend.Air < 0.1f ? 60.0f : 6.0f);
	}
	else
	{
		Goal.Squat = bSneaking ? 0.5f : 0;
		Goal.Bow = bSneaking ? 27 : 0;
	}
	if (!bInCar && !bDown)
	{
		// Knees take the landing.
		Goal.Squat = FMath::Max(Goal.Squat, Squat * 0.75f);
		Goal.Bow = FMath::Max(Goal.Bow, Squat * 24);
		Quick = FMath::Max(Quick, Squat * 26);
	}
	Bend.AirSeconds = bInAir ? Bend.AirSeconds + DeltaSeconds : 0;
	Bend.Air = FMath::FInterpTo(Bend.Air, Goal.Air, DeltaSeconds, Goal.Air > Bend.Air ? 18.0f : 15.0f);
	Bend.Squat = FMath::FInterpTo(Bend.Squat, Goal.Squat, DeltaSeconds, Quick);
	Bend.Bow = FMath::FInterpTo(Bend.Bow, Goal.Bow, DeltaSeconds, Quick);
	Bend.Reach = FMath::FInterpTo(Bend.Reach, Goal.Reach, DeltaSeconds, Goal.Reach > Bend.Reach ? 24.0f : 12.0f);
	Body->Bend = Bend;

	FVector Place(0, 0, -BodyHalf + StepOffset);
	FRotator Turn(0, 0, Lean);
	if (bDown)
	{
		// Falls on the back and stays there. Turning around the heels keeps the feet on the ground.
		const float Share = FMath::InterpEaseIn(0.0f, 1.0f, FMath::Clamp(static_cast<float>(Clock - DownSince) / 0.6f, 0.0f, 1.0f), 2.0f);
		Turn = FRotator(Share * 88, 0, 0);
		Place.Z += Share * 13;
	}
	else if (Step == EStep::RollOut)
	{
		// One roll over the shoulder, around the middle of the curled-up body
		const float Share = FMath::Clamp(StepSeconds / RollSeconds, 0.0f, 1.0f);
		Turn = FRotator(-360 * FMath::InterpEaseOut(0.0f, 1.0f, Share, 1.6f), 0, 0);
		const FVector Middle(0, 0, 44);
		Place += Middle - Turn.RotateVector(Middle);
	}

	if (UNeonAnimInstance* Moves = Cast<UNeonAnimInstance>(Body->GetAnimInstance()))
	{
		Moves->SetPose(bInCar ? ENeonPose::Sit : ENeonPose::Stand);
		// In the air the legs almost stop.
		Moves->SetSpeed(bInCar || bDown || Step == EStep::RollOut ? 0 : static_cast<float>(Speed.Size2D()) * (bInAir ? 0.35f : 1.0f));

		// The head follows the view a little while standing around.
		const FRotator View = (GetControlRotation() - GetActorRotation()).GetNormalized();
		const bool bLook = !bInCar && !bInAir && !bDown && Hurry < 0.4f && FMath::Abs(View.Yaw) < 100;
		Moves->SetLookAt(bLook ? static_cast<float>(FMath::Clamp(View.Yaw, -65.0, 65.0)) : 0, bLook ? static_cast<float>(FMath::Clamp(View.Pitch, -30.0, 30.0)) : 0);
	}
	if (bInCar)
	{
		// The seat says where the hip is, and the pose knows where its hip is.
		static const FName Hip(TEXT("Pelvis"));
		const float Share = Vehicle.IsValid() ? 1 : FMath::Clamp(Step == EStep::GetIn ? StepSeconds / GetInSeconds : 1 - StepSeconds / GetOutSeconds, 0.0f, 1.0f);
		const FVector At = Body->DoesSocketExist(Hip) ? Body->GetSocketTransform(Hip, RTS_Component).GetLocation() : FVector::ZeroVector;
		Place = FMath::Lerp(Place, FVector(-At.X, 0, -At.Z), static_cast<double>(FMath::SmoothStep(0.0f, 1.0f, Share)));
		Turn = FRotator::ZeroRotator;
	}
	Body->SetRelativeLocationAndRotation(Place, Turn);
}

void ANeonCharacter::MoveTo(const FTransform& Where)
{
	if (IsDriving() || Step != EStep::None)
	{
		if (ANeonVehicle* Car = Vehicle.Get())
		{
			Car->SetControls(0, 1, 0, true);
			LastVehicle = Car;
		}
		Vehicle.Reset();
		Target.Reset();
		Step = EStep::None;
		SetInCar(false);
		OnLeftVehicle.Broadcast();
	}

	// The place itself, or the nearest free one around it
	FVector Feet = Where.GetLocation();
	const UNeonCity* City = UNeonCity::Get(this);
	for (int32 Try = 0; Try < 33; ++Try)
	{
		const int32 Ring = (Try + 7) / 8;
		const FVector Around = FVector(Ring * 90, 0, 0).RotateAngleAxis(Try * 45 + Ring * 20, FVector::UpVector);
		FHitResult Ground;
		const FVector Above = Where.GetLocation() + Around + FVector(0, 0, 110);
		const FCollisionQueryParams Query(SCENE_QUERY_STAT(NeonMoveTo), false, this);
		if (GetWorld()->LineTraceSingleByChannel(Ground, Above, Above - FVector(0, 0, 900), ECC_Pawn, Query) && !Ground.bStartPenetrating && Ground.ImpactNormal.Z > 0.6)
		{
			if (Try == 0)
			{
				Feet = Ground.ImpactPoint;
			}
			if (IsFree(Ground.ImpactPoint))
			{
				Feet = Ground.ImpactPoint;
				break;
			}
		}
		else if (Try == 0 && City && City->FindGround(Where.GetLocation(), Ground.ImpactPoint))
		{
			Feet = Ground.ImpactPoint; // The place is far above or below the ground.
		}
	}

	const double Yaw = Where.Rotator().Yaw;
	UNeonWalk* Walk = GetWalk();
	Walk->StopMovementImmediately();
	SetActorLocationAndRotation(Feet + FVector(0, 0, BodyHalf + 2), FRotator(0, Yaw, 0), false, nullptr, ETeleportType::TeleportPhysics);
	Walk->SetMovementMode(MOVE_Walking);
	Walk->WantedYaw.Reset();
	if (Controller)
	{
		Controller->SetControlRotation(FRotator(-8, Yaw, 0));
	}
	StepOffset = 0;
	Lean = 0;
	Bend = FNeonBend();
	Squat = 0;
	HighestPoint = GetActorLocation().Z;
	LastVelocity = FVector::ZeroVector;
	FallingSince = Clock;
	JumpPressed = -10;
	bSneaking = false;
	bBusy = bDown;
	SafePlace = FTransform(FRotator(0, Yaw, 0), Feet);
	if (ANeonCameraManager* Camera = GetCamera())
	{
		Camera->Cut();
	}
}

bool ANeonCharacter::IsFree(const FVector& Feet) const
{
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(NeonFree), false, this);
	return !GetWorld()->OverlapBlockingTestByChannel(Feet + FVector(0, 0, BodyHalf + 6), FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(BodyRadius, BodyHalf), Query);
}

// ---- Health ----

void ANeonCharacter::Hurt(float Amount, const FVector& From)
{
	if (bDown || Amount <= 0)
	{
		return;
	}
	Health = FMath::Max(0.0f, Health - Amount);
	HurtAt = Clock;
	if (UNeonHudModel* Hud = UNeonHudModel::Get(this))
	{
		Hud->FlashHurt(FMath::Clamp(0.35f + Amount, 0.0f, 1.0f));
	}
	if (ANeonCameraManager* Camera = GetCamera())
	{
		Camera->AddShake(FMath::Clamp(0.25f + Amount, 0.0f, 0.8f));
	}
	if (Health <= 0)
	{
		LieDown();
		OnDown.Broadcast();
	}
	else if (Amount > 0.05f && !IsDriving() && GetWalk()->IsMovingOnGround())
	{
		PlayMove(TEXT("Stumble"));
	}
}

void ANeonCharacter::LieDown()
{
	if (!bDown)
	{
		bDown = true;
		bBusy = true;
		bSneaking = false;
		DownSince = Clock;
		Using = 0;
		bLeaveWhenSlow = false;
	}
}

void ANeonCharacter::StandUp()
{
	bDown = false;
	bBusy = false;
	Health = 1;
	HurtAt = -100;
}

void ANeonCharacter::UpdateHealth(float DeltaSeconds)
{
	if (!bDown && Health < 1 && Clock - HurtAt > GetTuning().HealAfter)
	{
		Health = FMath::Min(1.0f, Health + GetTuning().HealPerSecond * DeltaSeconds);
	}
}

void ANeonCharacter::WatchCar(AActor* Actor)
{
	if (ANeonVehicle* Car = Cast<ANeonVehicle>(Actor))
	{
		Car->OnHitPerson.AddUObject(this, &ANeonCharacter::OnCarHitPerson);
		Car->OnHit.AddUObject(this, &ANeonCharacter::OnCrash);
	}
}

void ANeonCharacter::OnCrash(ANeonVehicle* Car, AActor* Other, float Speed, const FVector& Where)
{
	UNeonAudio* Audio = UNeonAudio::Get(this);
	if (Audio && Speed > 5 && FVector::DistSquared(Where, GetActorLocation()) < FMath::Square(9000.0))
	{
		const FName Sound = Speed > 48 ? TEXT("CrashHeavy") : Speed > 20 ? TEXT("CrashMedium") : TEXT("CrashSmall");
		Audio->Play(Sound, Where, FMath::GetMappedRangeValueClamped(FVector2f(5, 60), FVector2f(0.35f, 1), Speed), FMath::FRandRange(0.94f, 1.06f));
	}
	if (Car == Vehicle)
	{
		OnCarHit(Speed, Where);
	}
}

void ANeonCharacter::OnCarHitPerson(ANeonVehicle* Car, AActor* Other, float Speed, const FVector& Where)
{
	if (Other != this || IsDriving() || Step == EStep::GetIn || Step == EStep::GetOut || Step == EStep::RollOut)
	{
		return;
	}
	// A touch only pushes. 50 km/h take about half of the health.
	const FVector Push = Car->GetVelocity() - GetVelocity();
	if (Speed > 9)
	{
		Step = EStep::None;
		LaunchCharacter(Push.GetSafeNormal2D() * FMath::Min(Push.Size2D() * 0.75, 1300.0) + FVector(0, 0, FMath::Min(Speed * 7, 420.0f)), true, true);
		HighestPoint = GetActorLocation().Z;
	}
	if (Speed > 14)
	{
		Hurt((Speed - 10) / 85, Car->GetActorLocation());
	}
}

// ---- Not getting lost ----

void ANeonCharacter::UpdateSafety(float DeltaSeconds)
{
	const FVector Feet = GetFeet();
	const ANeonVehicle* Car = Vehicle.Get();
	if (!Car && GetWalk()->MovementMode == MOVE_None)
	{
		FallingSince = Clock; // The benchmark, pictures or a car door move the player now.
		return;
	}
	const bool bGood = Car ? Car->IsOnGround() && Car->GetActorUpVector().Z > 0.8 : GetWalk()->IsMovingOnGround() && !bDown;
	if (bGood)
	{
		FallingSince = Clock;
		if (FVector::DistSquared(Feet, SafePlace.GetLocation()) > FMath::Square(100.0))
		{
			SafePlace = FTransform(FRotator(0, GetActorRotation().Yaw, 0), Feet);
		}
		return;
	}
	// Below the streets, or falling for so long that there can't be a street anymore
	if (Feet.Z < SafePlace.GetLocation().Z - 4500 || (!Car && GetWalk()->IsFalling() && Clock - FallingSince > 6))
	{
		FellOutOfWorld(*GetDefault<UDamageType>());
	}
}

void ANeonCharacter::FellOutOfWorld(const UDamageType& DamageType)
{
	// Back onto the nearest sidewalk
	FTransform Back = SafePlace;
	const UNeonCity* City = UNeonCity::Get(this);
	const int32 Node = City ? City->FindWalkNode(SafePlace.GetLocation(), 30000) : INDEX_NONE;
	if (Node != INDEX_NONE)
	{
		Back.SetLocation(City->GetWalkNodes()[Node].At);
	}
	MoveTo(Back);
	if (UNeonHudModel* Hud = UNeonHudModel::Get(this))
	{
		Hud->Fade(1, 0);
		Hud->Fade(0, 1.2f);
	}
}

// ---- Using things ----

void ANeonCharacter::UpdateUse(float DeltaSeconds)
{
	const bool bPressed = Wish.bUse && !bUseWasDown;
	const bool bReleased = !Wish.bUse && bUseWasDown;
	bUseWasDown = Wish.bUse;
	if (!Wish.bUse)
	{
		bUseSpent = false;
	}
	UNeonInteractions* Things = UNeonInteractions::Get(this);
	ANeonVehicle* Car = Vehicle.Get();
	if (bBusy || bFrozen || !Things || Step != EStep::None || GetWalk()->IsHopping())
	{
		Using = 0;
		SetPrompt(FString());
		return;
	}

	// A thing that the player already uses wins over a nearer one.
	const FNeonInteraction* Thing = Using != 0 ? Things->Find(Using) : nullptr;
	if (Thing && (FVector::Dist2D(Thing->GetPlace(), GetActorLocation()) > Thing->Radius * 1.2 || (Thing->IsPossible && !Thing->IsPossible())))
	{
		Thing = nullptr;
	}
	if (!Thing)
	{
		Using = 0;
		const int32 Best = Things->FindBest(GetActorLocation(), GetControlRotation().Vector(), Car != nullptr);
		Thing = Best != 0 ? Things->Find(Best) : nullptr;
		if (Thing && bPressed && Thing->HoldSeconds > 0)
		{
			Using = Best;
			UseSeconds = 0;
			// Copies, because the thing may remove itself while it runs.
			if (const TFunction<void()> OnStart = Thing->OnStart)
			{
				OnStart();
			}
			Thing = Things->Find(Best);
		}
	}
	if (Thing)
	{
		if (Thing->HoldSeconds <= 0)
		{
			SetPrompt(Thing->Prompt);
			if (bPressed)
			{
				bUseSpent = true;
				SetPrompt(FString());
				const TFunction<void()> OnStart = Thing->OnStart;
				const TFunction<void()> OnDone = Thing->OnDone;
				if (OnStart)
				{
					OnStart();
				}
				if (OnDone)
				{
					OnDone();
				}
			}
			return;
		}
		if (Using == 0 || !Wish.bUse)
		{
			Using = 0;
			SetPrompt(Thing->Prompt);
			return;
		}
		UseSeconds += DeltaSeconds;
		SetPrompt(Thing->Prompt, FMath::Clamp(UseSeconds / Thing->HoldSeconds, 0.01f, 1.0f));
		// Looks at it while working.
		if (!Car)
		{
			GetWalk()->WantedYaw = (Thing->GetPlace() - GetActorLocation()).Rotation().Yaw;
		}
		if (UseSeconds >= Thing->HoldSeconds)
		{
			Using = 0;
			bUseSpent = true;
			SetPrompt(FString());
			if (const TFunction<void()> OnDone = Thing->OnDone)
			{
				OnDone();
			}
		}
		return;
	}

	// Cars
	const ANeonVehicle* Lying = Car ? Car : NearCar.Get();
	if (Lying && IsCarStuck(*Lying))
	{
		// Holding turns the car over. A short press gets out.
		LeaveHold = Wish.bUse && !bUseSpent ? LeaveHold + DeltaSeconds : 0;
		SetPrompt(TEXT("Hold: turn the car over"), FMath::Clamp(LeaveHold / FlipSeconds, 0.0f, 1.0f));
		if (LeaveHold >= FlipSeconds)
		{
			LeaveHold = 0;
			bUseSpent = true;
			StuckSeconds = 0;
			const_cast<ANeonVehicle*>(Lying)->Rescue();
			if (ANeonCameraManager* Camera = GetCamera(); Camera && Car)
			{
				Camera->Cut();
			}
		}
		else if (Car && (bReleased || Wish.bCar))
		{
			LeaveVehicle();
		}
		return;
	}
	LeaveHold = 0;
	if (Car)
	{
		SetPrompt(Car->IsWrecked() ? TEXT("Get out") : TEXT(""));
		if (bPressed || Wish.bCar)
		{
			LeaveVehicle();
		}
		return;
	}

	if (Clock >= NextCarSearch || bPressed || Wish.bCar)
	{
		NextCarSearch = Clock + 0.12;
		ANeonVehicle* FoundCar = nullptr;
		ANeonTrafficCar* FoundTraffic = nullptr;
		if (GetWalk()->IsMovingOnGround())
		{
			FindCar(FoundCar, FoundTraffic);
		}
		NearCar = FoundCar;
		NearTraffic = FoundTraffic;
	}
	const FName Kind = NearCar.IsValid() ? NearCar->GetKind().Name : NearTraffic.IsValid() ? NearTraffic->Kind : NAME_None;
	if (Kind == NAME_None)
	{
		SetPrompt(FString());
		return;
	}
	const FString& Title = ANeonVehicle::FindKind(Kind).Title;
	SetPrompt((NearCar.IsValid() ? TEXT("Drive the ") : TEXT("Take the ")) + Title);
	if (bPressed || Wish.bCar)
	{
		SetPrompt(FString());
		bUseSpent = true;
		ANeonVehicle* Car2 = NearCar.Get();
		if (!Car2 && NearTraffic.IsValid())
		{
			Car2 = UNeonTraffic::Get(this)->TakeCar(NearTraffic.Get());
		}
		EnterVehicle(Car2);
	}
}

// ---- Cars ----

bool ANeonCharacter::CanEnter(const ANeonVehicle& Car) const
{
	// Somebody else drives it: police, or a car in a mission
	return !Car.IsWrecked() && Car.GetSpeed() < 14 && !Car.FindComponentByClass<UNeonDriver>() && !Car.IsPlayerDriving();
}

void ANeonCharacter::FindCar(ANeonVehicle*& OutVehicle, ANeonTrafficCar*& OutTraffic) const
{
	const FVector At = GetActorLocation();
	const FVector View = GetControlRotation().Vector().GetSafeNormal2D();
	double Best = 230;
	for (ANeonVehicle* Car : TActorRange<ANeonVehicle>(GetWorld()))
	{
		if (FVector::DistSquared(Car->GetActorLocation(), At) > FMath::Square(900.0) || !CanEnter(*Car))
		{
			continue;
		}
		// From the player to the outside of the car
		const FBox& Outside = Car->GetKind().Outside;
		const FVector Local = Car->GetActorTransform().InverseTransformPosition(At);
		const FVector Near = Car->GetActorTransform().TransformPosition(Outside.GetClosestPointTo(Local));
		const FVector Way = Near - At;
		const double Score = Way.Size2D() - (Way.GetSafeNormal2D() | View) * 40;
		if (FMath::Abs(Way.Z) < 200 && Score < Best)
		{
			Best = Score;
			OutVehicle = Car;
		}
	}
	const UNeonTraffic* Traffic = UNeonTraffic::Get(this);
	ANeonTrafficCar* Other = Traffic && !OutVehicle ? Traffic->FindCar(At, 420) : nullptr;
	if (Other && Other->Speed < 350)
	{
		OutTraffic = Other;
	}
}

bool ANeonCharacter::IsCarStuck(const ANeonVehicle& Car) const
{
	return Car.GetSpeed() < 6 && (Car.GetActorUpVector().Z < 0.45 || StuckSeconds > 2.5f);
}

void ANeonCharacter::EnterVehicle(ANeonVehicle* NewVehicle, bool bAtOnce)
{
	if (!NewVehicle || NewVehicle == Vehicle || (!bAtOnce && (Step != EStep::None || bDown)))
	{
		return;
	}
	if (IsDriving())
	{
		LeaveVehicle(true);
	}
	Using = 0;
	bSneaking = false;
	bLeaveWhenSlow = false;
	Target = NewVehicle;
	RollingCars.Remove(NewVehicle);
	NewVehicle->SetControls(0, 1, 0, true);
	if (bAtOnce)
	{
		SitDown();
		if (ANeonCameraManager* Camera = GetCamera())
		{
			Camera->Cut();
		}
		return;
	}

	// The nearer door, unless a wall is in the way
	bOtherSide = NewVehicle->GetActorTransform().InverseTransformPosition(GetActorLocation()).Y * NewVehicle->GetKind().Exit.Y < 0;
	if (!IsFree(NewVehicle->GetExit(bOtherSide).GetLocation() + FVector(0, 0, 12)) && IsFree(NewVehicle->GetExit(!bOtherSide).GetLocation() + FVector(0, 0, 12)))
	{
		bOtherSide = !bOtherSide;
	}
	Step = EStep::WalkToDoor;
	StepSeconds = 0;
	bBusy = true;
}

void ANeonCharacter::UpdateSteps(float DeltaSeconds)
{
	if (Step == EStep::None)
	{
		return;
	}
	StepSeconds += DeltaSeconds;
	UNeonWalk* Walk = GetWalk();
	ANeonVehicle* Car = Target.Get();
	if (Step != EStep::RollOut && !Car)
	{
		// The car disappeared.
		Step = EStep::None;
		bBusy = bDown;
		SetInCar(false);
		MoveTo(FTransform(GetActorRotation(), GetActorLocation()));
		return;
	}

	if (Step == EStep::WalkToDoor)
	{
		const FTransform At = Car->GetActorTransform();
		const FTransform Door = Car->GetExit(bOtherSide);
		const FVector Me = At.InverseTransformPosition(GetFeet());
		FVector Goal = At.InverseTransformPosition(Door.GetLocation());
		const double Left = (Goal - Me).Size2D();
		// Coming from the front or the back: around the corner of the car first
		const FBox& Outside = Car->GetKind().Outside;
		const double Corner = Me.X > 0 ? Outside.Max.X + BodyRadius + 12 : Outside.Min.X - BodyRadius - 12;
		if (FMath::Abs(Me.Y) < Outside.Max.Y + BodyRadius && FMath::Abs(Me.X) > FMath::Abs(Goal.X) + 40)
		{
			Goal.X = Corner;
		}
		if (Left < 26 || (StepSeconds > 1.6f && Left < 160))
		{
			Step = EStep::GetIn;
			StepSeconds = 0;
			PlaySound(TEXT("DoorOpen"));
			SetInCar(true);
			AttachToActor(Car, FAttachmentTransformRules::KeepWorldTransform);
			StepFrom = GetRootComponent()->GetRelativeTransform();
			return;
		}
		if (StepSeconds > 2.6f || Car->GetSpeed() > 16 || bDown || (StepSeconds > 0.4f && Wish.bUse && !bUseSpent))
		{
			Step = EStep::None; // Something is in the way, or the player changed their mind.
			bBusy = bDown;
			return;
		}
		const FVector Way = At.TransformVectorNoScale((Goal - Me) * FVector(1, 1, 0)).GetSafeNormal2D();
		Walk->WantedSpeed = FMath::Clamp(static_cast<float>(Left) * 3.4f, 170.0f, GetTuning().JogSpeed);
		Walk->WantedYaw.Reset();
		if (Left < 70)
		{
			Walk->WantedYaw = Door.Rotator().Yaw + 180; // towards the car
		}
		AddMovementInput(Way);
	}
	else if (Step == EStep::GetIn)
	{
		const float Share = FMath::Clamp(StepSeconds / GetInSeconds, 0.0f, 1.0f);
		const FTransform Seat(Car->GetKind().Seat);
		const float Smooth = FMath::SmoothStep(0.0f, 1.0f, Share);
		FTransform Now;
		Now.Blend(StepFrom, Seat, Smooth);
		SetActorRelativeTransform(Now);
		if (Share >= 1)
		{
			PlaySound(TEXT("DoorClose"));
			SitDown();
		}
	}
	else if (Step == EStep::GetOut)
	{
		const float Share = FMath::Clamp(StepSeconds / GetOutSeconds, 0.0f, 1.0f);
		FTransform Now;
		Now.Blend(StepFrom, StepTo, FMath::SmoothStep(0.0f, 1.0f, Share));
		SetActorLocationAndRotation(Now.GetLocation(), FRotator(0, Now.Rotator().Yaw, 0));
		if (Share >= 1)
		{
			PlaySound(TEXT("DoorClose"), 0.8f);
			Step = EStep::None;
			Target.Reset();
			bBusy = bDown;
			SetInCar(false);
			OnLeftVehicle.Broadcast();
		}
	}
	else if (Step == EStep::RollOut && StepSeconds >= RollSeconds)
	{
		Step = EStep::None;
		bBusy = bDown;
	}
}

void ANeonCharacter::SetInCar(bool bIn)
{
	UNeonWalk* Walk = GetWalk();
	bSettled = false;
	GetCapsuleComponent()->SetCollisionEnabled(bIn ? ECollisionEnabled::NoCollision : ECollisionEnabled::QueryAndPhysics);
	Walk->StopMovementImmediately();
	Walk->WantedYaw.Reset();
	StepOffset = 0;
	if (bIn)
	{
		Walk->DisableMovement();
		Light->SetVisibility(false);
	}
	else
	{
		DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
		SetActorRotation(FRotator(0, GetActorRotation().Yaw, 0));
		Walk->SetMovementMode(MOVE_Falling);
		HighestPoint = GetActorLocation().Z;
		if (EngineSound)
		{
			EngineSound->SetRunning(false);
			EngineSound->DestroyComponent();
			EngineSound = nullptr;
		}
	}
}

void ANeonCharacter::SitDown()
{
	ANeonVehicle* Car = Target.Get();
	Step = EStep::None;
	Target.Reset();
	if (!Car)
	{
		return;
	}
	SetInCar(true);
	AttachToActor(Car, FAttachmentTransformRules::KeepWorldTransform);
	SetActorRelativeTransform(FTransform(Car->GetKind().Seat));
	Vehicle = Car;
	LastVehicle = Car;
	bSettled = true;
	bBusy = bDown;
	Steering = 0;
	StuckSeconds = 0;
	Car->SetPhysics(true);
	Car->SetDriverVisible(false);
	Car->SetLights(true, Car->HasSirenOn());
	Car->SetControls(0, 0, 0, false);

	const FName Kind = Car->GetKind().Name;
	EngineSound = NewObject<UNeonEngineSound>(this);
	EngineSound->Engine = Kind == TEXT("Hako") || Kind == TEXT("Truck") ? ENeonEngine::Van : Kind == TEXT("Taxi") || Kind == TEXT("Hatch") ? ENeonEngine::Taxi : ENeonEngine::Sport;
	EngineSound->bPlayerCar = true;
	EngineSound->SetupAttachment(GetRootComponent());
	EngineSound->RegisterComponent();
	EngineSound->SetRunning(true);
	OnEnteredVehicle.Broadcast();
}

void ANeonCharacter::UpdateDriving(float DeltaSeconds)
{
	const UNeonPlayerSettings& Tuning = GetTuning();
	ANeonVehicle* Car = Vehicle.Get();
	if (Step != EStep::None)
	{
		return;
	}
	const bool bKeys = !bFrozen && !bDown;
	const float Speed = Car->GetSpeed();

	// Keys turn the wheel gradually, less when the car is fast, and it comes back quicker than it goes.
	const float Fast = FMath::Clamp(Speed / 160, 0.0f, 1.0f);
	if (!bKeys)
	{
		Steering = FMath::FInterpTo(Steering, 0.0f, DeltaSeconds, 5.0f);
	}
	else if (Wish.bKeySteer)
	{
		const float Goal = Wish.Steer * FMath::Lerp(1.0f, Tuning.KeySteerFastShare, Fast);
		const bool bBack = Goal * Steering < 0 || FMath::Abs(Goal) < FMath::Abs(Steering);
		Steering = FMath::FInterpConstantTo(Steering, Goal, DeltaSeconds, bBack ? Tuning.KeySteerReturn : FMath::Lerp(Tuning.KeySteerSpeed, Tuning.KeySteerSpeedFast, Fast));
	}
	else
	{
		// The stick is exact around the middle and full at the edge.
		const float Goal = FMath::Sign(Wish.Steer) * FMath::Pow(FMath::Abs(Wish.Steer), 1.5f);
		Steering = FMath::FInterpTo(Steering, Goal, DeltaSeconds, 14.0f);
	}

	if (bLeaveWhenSlow)
	{
		Car->SetControls(0, 1, Steering, false);
		if (Speed < Tuning.GetOutSpeed)
		{
			StartGetOut();
			return;
		}
	}
	else if (!bKeys)
	{
		Car->SetControls(0, bDown ? 0.4f : 0.7f, Steering, false);
	}
	else
	{
		Car->SetControls(Wish.Gas, Wish.Brake, Steering, Wish.bHandbrake);
	}

	if (EngineSound)
	{
		EngineSound->SetState(Car->GetRpmShare(), Car->GetThrottle(), Speed, Car->GetSlip());
		if (Wish.bHorn && !bHornDown && bKeys)
		{
			EngineSound->PlayHorn();
		}
	}
	bHornDown = Wish.bHorn;

	// Gas without getting anywhere: on the roof, on a rail or wedged in
	const bool bTrying = bKeys && Wish.Gas + Wish.Brake > 0.4f && !Wish.bHandbrake;
	StuckSeconds = Speed < 3 && (bTrying || !Car->IsOnGround()) ? StuckSeconds + DeltaSeconds : Speed > 6 ? 0 : StuckSeconds;
}

void ANeonCharacter::OnCarHit(float Speed, const FVector& Where)
{
	if (ANeonCameraManager* Camera = GetCamera())
	{
		Camera->AddShake(FMath::GetMappedRangeValueClamped(FVector2f(4, 60), FVector2f(0.15f, 0.9f), Speed));
	}
	if (Speed > 45)
	{
		Hurt((Speed - 38) / 160, Where);
	}
}

void ANeonCharacter::LeaveVehicle(bool bAtOnce)
{
	ANeonVehicle* Car = Vehicle.Get();
	if (!Car || (Step != EStep::None && !bAtOnce))
	{
		return;
	}
	if (bAtOnce)
	{
		FTransform Out;
		if (!FindWayOut(Out))
		{
			Out = FTransform(GetActorRotation(), Car->GetActorTransform().TransformPosition(FVector(0, 0, Car->GetKind().Outside.Max.Z + 10)));
		}
		MoveTo(Out);
		return;
	}
	// Second press: stay after all.
	if (bLeaveWhenSlow)
	{
		bLeaveWhenSlow = false;
		return;
	}
	if (Car->GetSpeed() < GetTuning().GetOutSpeed)
	{
		StartGetOut();
	}
	else
	{
		bLeaveWhenSlow = true;
	}
}

bool ANeonCharacter::FindWayOut(FTransform& OutFeet) const
{
	const ANeonVehicle* Car = Vehicle.Get();
	if (!Car)
	{
		return false;
	}
	if (Car->GetActorUpVector().Z > 0.6 && Car->FindExit(OutFeet))
	{
		return true;
	}
	// Lying on the side or squeezed in: any free ground around the car that can be seen from its roof
	FCollisionQueryParams Query(SCENE_QUERY_STAT(NeonWayOut), false, this);
	Query.AddIgnoredActor(Car);
	const FBox Outside = Car->GetComponentsBoundingBox();
	const FVector Middle = Outside.GetCenter();
	const FVector Roof(Middle.X, Middle.Y, Outside.Max.Z + 25);
	for (const float Distance : {30.0f, 110.0f, 220.0f})
	{
		for (int32 Side = 0; Side < 12; ++Side)
		{
			const FVector Way = FVector::ForwardVector.RotateAngleAxis(Car->GetActorRotation().Yaw + 90 + Side * 30, FVector::UpVector);
			const double Edge = FMath::Min(Outside.GetExtent().X / FMath::Max(FMath::Abs(Way.X), 0.01), Outside.GetExtent().Y / FMath::Max(FMath::Abs(Way.Y), 0.01));
			const FVector Above = Roof + Way * (Edge + BodyRadius + Distance);
			FHitResult Ground;
			if (!GetWorld()->LineTraceTestByChannel(Roof, Above, ECC_Pawn, Query) && GetWorld()->LineTraceSingleByChannel(Ground, Above, Above - FVector(0, 0, 700), ECC_Pawn, Query) && !Ground.bStartPenetrating &&
				Ground.ImpactNormal.Z > 0.6 && IsFree(Ground.ImpactPoint))
			{
				OutFeet = FTransform(Way.Rotation(), Ground.ImpactPoint);
				return true;
			}
		}
	}
	return false;
}

void ANeonCharacter::StartGetOut()
{
	ANeonVehicle* Car = Vehicle.Get();
	FTransform Out;
	bLeaveWhenSlow = false;
	if (!FindWayOut(Out))
	{
		if (UNeonHudModel* Hud = UNeonHudModel::Get(this))
		{
			Hud->Notify(TEXT("No room to get out"));
		}
		return;
	}
	const FVector Momentum = Car->GetVelocity();
	const float Speed = Car->GetSpeed();
	RollingCars.AddUnique(Car);
	Target = Car;
	Vehicle.Reset();
	bBusy = true;
	StepSeconds = 0;
	SetInCar(true);
	DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
	PlaySound(TEXT("DoorOpen"));
	StepFrom = FTransform(FRotator(0, GetActorRotation().Yaw, 0), GetActorLocation());
	StepTo = FTransform(Out.GetRotation(), Out.GetLocation() + FVector(0, 0, BodyHalf + 2));
	if (Speed < 9)
	{
		Step = EStep::GetOut;
		return;
	}

	// The car still rolls: out of the door and over the shoulder
	Step = EStep::RollOut;
	Target.Reset();
	SetActorLocationAndRotation(StepTo.GetLocation(), FRotator(0, Momentum.Rotation().Yaw, 0), false, nullptr, ETeleportType::TeleportPhysics);
	SetInCar(false);
	GetWalk()->Velocity = Momentum * 0.8 + Out.GetRotation().Vector() * 120;
	bBusy = true;
	OnLeftVehicle.Broadcast();
	Hurt((Speed - 9) / 260, Car->GetActorLocation());
}

void ANeonCharacter::UpdateLeftCar(float DeltaSeconds)
{
	for (int32 Index = RollingCars.Num() - 1; Index >= 0; --Index)
	{
		ANeonVehicle* Car = RollingCars[Index].Get();
		if (!Car || Car->IsPlayerDriving() || Car->FindComponentByClass<UNeonDriver>())
		{
			RollingCars.RemoveAtSwap(Index);
		}
		else if (Car->GetSpeed() < 2)
		{
			Car->SetControls(0, 1, 0, true);
			RollingCars.RemoveAtSwap(Index);
		}
		else
		{
			Car->SetControls(0, 0.3f, 0, false);
		}
	}
}
