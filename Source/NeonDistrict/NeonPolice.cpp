#include "NeonPolice.h"

#include "Algo/Count.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "NeonAnimInstance.h"
#include "NeonAudio.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonCrowd.h"
#include "NeonDriver.h"
#include "NeonHudModel.h"
#include "NeonLooks.h"
#include "NeonTraffic.h"
#include "NeonVehicle.h"
#include "NeonWeather.h"

static constexpr int32 MostCars = 5;
static constexpr int32 MostOfficers = 6;
/** Where cars and officers wait while nobody needs them */
static const FVector Garage(0, 0, -20000);

static const UNeonPoliceSettings& Rules()
{
	return *GetDefault<UNeonPoliceSettings>();
}

static FVector RightOf(const FVector& Forward)
{
	return FVector(-Forward.Y, Forward.X, 0).GetSafeNormal();
}

template <typename T>
static T ForStar(const TArray<T>& List, int32 Star, T Otherwise)
{
	return List.Num() > 0 ? List[FMath::Clamp(Star, 0, List.Num() - 1)] : Otherwise;
}

// ---- Officers ----

ANeonOfficer::ANeonOfficer()
{
	PrimaryActorTick.bCanEverTick = true;
	AutoPossessAI = EAutoPossessAI::Disabled;
	AIControllerClass = nullptr;
	GetCapsuleComponent()->InitCapsuleSize(32, 88);
	GetMesh()->SetRelativeLocation(FVector(0, 0, -88));
	GetMesh()->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	UCharacterMovementComponent& Legs = *GetCharacterMovement();
	Legs.bRunPhysicsWithNoController = true;
	Legs.bOrientRotationToMovement = false;
	Legs.bEnablePhysicsInteraction = false;
	Legs.MaxAcceleration = 1500;
	Legs.BrakingDecelerationWalking = 1600;
	Legs.MaxStepHeight = 45;
	Legs.JumpZVelocity = 520;
	Legs.AirControl = 0.4f;
	bUseControllerRotationYaw = false;

	Flashlight = CreateDefaultSubobject<USpotLightComponent>(TEXT("Flashlight"));
	Flashlight->SetupAttachment(RootComponent);
	Flashlight->SetRelativeLocationAndRotation(FVector(38, 20, 30), FRotator(-8, 0, 0));
	Flashlight->SetIntensityUnits(ELightUnits::Candelas);
	Flashlight->SetIntensity(130);
	Flashlight->SetLightColor(FLinearColor(1, 0.96f, 0.9f));
	Flashlight->SetAttenuationRadius(1800);
	Flashlight->SetInnerConeAngle(9);
	Flashlight->SetOuterConeAngle(24);
	Flashlight->SetSourceRadius(3);
	Flashlight->SetVolumetricScatteringIntensity(1.5f);
	Flashlight->SetVisibility(false);
}

void ANeonOfficer::SetLook(int32 Index)
{
	const UNeonLooks* Looks = UNeonLooks::Get();
	const FName Look = Looks ? Looks->FindRole(ENeonRole::Police, Index) : NAME_None;
	if (Looks && Look != NAME_None)
	{
		Looks->Dress(GetMesh(), Look, Index * 7 + 3);
		Moves = Cast<UNeonAnimInstance>(GetMesh()->GetAnimInstance());
	}
}

void ANeonOfficer::Appear(const FTransform& Feet)
{
	bOut = true;
	Job = EJob::Wait;
	bArrived = true;
	WaitYaw = Feet.Rotator().Yaw;
	Way.Reset();
	NextPlan = 0;
	NextLook = 0;
	Bend = 0;
	StillFor = 0;
	LostFor = 0;
	DownFor = 0;
	Tipped = 0;
	GetMesh()->SetRelativeLocationAndRotation(FVector(0, 0, -88), FRotator::ZeroRotator);
	SetActorLocationAndRotation(Feet.GetLocation() + FVector(0, 0, 92), FRotator(0, WaitYaw, 0), false, nullptr, ETeleportType::ResetPhysics);
	Heading = GetActorForwardVector();
	GetCharacterMovement()->StopMovementImmediately();
	GetCharacterMovement()->SetMovementMode(MOVE_Falling);
	GetCharacterMovement()->SetComponentTickEnabled(true);
	SetActorEnableCollision(true);
	SetActorHiddenInGame(false);
	GetMesh()->SetComponentTickEnabled(true);
	SetActorTickEnabled(true);
}

void ANeonOfficer::Vanish()
{
	bOut = false;
	Target = nullptr;
	SetActorHiddenInGame(true);
	SetActorEnableCollision(false);
	SetActorTickEnabled(false);
	GetCharacterMovement()->StopMovementImmediately();
	GetCharacterMovement()->SetComponentTickEnabled(false);
	GetMesh()->SetComponentTickEnabled(false);
	SetFlashlight(false);
}

void ANeonOfficer::SetFlashlight(bool bOn)
{
	if (Flashlight->GetVisibleFlag() != bOn)
	{
		Flashlight->SetVisibility(bOn);
	}
}

void ANeonOfficer::Grasp()
{
	const double Now = GetWorld()->GetTimeSeconds();
	if (Moves && Now >= NextGrasp)
	{
		NextGrasp = Now + 1.6;
		Moves->PlayOnce(TEXT("Take"));
	}
}

FVector ANeonOfficer::GetFeet() const
{
	return GetActorLocation() - FVector(0, 0, GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
}

void ANeonOfficer::Pursue(AActor* NewTarget, float Speed)
{
	if (Job != EJob::Pursue || Target != NewTarget)
	{
		Job = EJob::Pursue;
		Target = NewTarget;
		Way.Reset();
		NextPlan = 0;
		LostFor = 0;
	}
	GetCharacterMovement()->MaxWalkSpeed = Speed;
}

void ANeonOfficer::GoTo(const FVector& Place, float Speed)
{
	if (Job != EJob::Go || !Goal.Equals(Place, 60))
	{
		Job = EJob::Go;
		Goal = Place;
		bArrived = false;
		Way.Reset();
		NextPlan = 0;
		LostFor = 0;
	}
	GetCharacterMovement()->MaxWalkSpeed = Speed;
}

void ANeonOfficer::Wait(float Yaw)
{
	Job = EJob::Wait;
	WaitYaw = Yaw;
	bArrived = true;
	LostFor = 0;
}

void ANeonOfficer::Knock(const FVector& Push)
{
	if (bOut)
	{
		DownFor = 5;
		LaunchCharacter(Push.GetClampedToMaxSize(900), true, false);
	}
}

FVector ANeonOfficer::GetTargetPlace() const
{
	const AActor* Them = Target.Get();
	if (const ANeonCharacter* Person = Cast<ANeonCharacter>(Them); Person && Person->GetVehicle())
	{
		Them = Person->GetVehicle();
	}
	if (const ANeonVehicle* Car = Cast<ANeonVehicle>(Them))
	{
		// Beside the doors, on the side where the officer is already
		const FTransform& At = Car->GetActorTransform();
		const FVector Mine = At.InverseTransformPosition(GetFeet());
		const FBox& Outside = Car->GetKind().Outside;
		const float Side = Mine.Y >= 0 ? 1 : -1;
		if (FMath::Abs(Mine.Y) < Outside.GetExtent().Y + 20 && FMath::Abs(Mine.X) > Outside.GetExtent().X)
		{
			// In front of it or behind it: around the corner first
			return At.TransformPosition(FVector(FMath::Sign(Mine.X) * (Outside.GetExtent().X + 40), Side * (Outside.GetExtent().Y + 70), 0));
		}
		return At.TransformPosition(FVector(FMath::Clamp(Mine.X, -70.0, 90.0), Side * (Outside.GetExtent().Y + 62), 0));
	}
	return Them ? Them->GetActorLocation() - FVector(0, 0, Them->GetSimpleCollisionHalfHeight()) : GetFeet();
}

bool ANeonOfficer::HasFreeWay(const FVector& To) const
{
	const FVector Up(0, 0, 95);
	FCollisionQueryParams Ignore(SCENE_QUERY_STAT(NeonOfficerWay), false, this);
	return !GetWorld()->SweepTestByObjectType(GetFeet() + Up, To + Up, FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionShape::MakeSphere(26), Ignore);
}

FVector ANeonOfficer::FindNext(const FVector& To)
{
	const double Now = GetWorld()->GetTimeSeconds();
	const FVector Feet = GetFeet();
	if (FVector::DistSquared(Feet, To) < FMath::Square(4000.0) && HasFreeWay(To))
	{
		Way.Reset();
		LostFor = 0;
		return To;
	}
	if (Now >= NextPlan)
	{
		NextPlan = Now + FMath::FRandRange(1.8f, 2.6f);
		Way.Reset();
		const UNeonCity* City = UNeonCity::Get(this);
		if (City && City->IsReady())
		{
			for (const int32 Node : City->FindWalkRoute(City->FindWalkNode(Feet, 4000), City->FindWalkNode(To, 4000)))
			{
				Way.Add(City->GetWalkNodes()[Node].At);
			}
		}
	}
	// Shortcuts: a later corner that is already in sight
	for (int32 Guard = 0; Guard < 3 && Way.Num() > 0; ++Guard)
	{
		if (FVector::DistSquared2D(Feet, Way[0]) < FMath::Square(160.0) || (Way.Num() > 1 && HasFreeWay(Way[1])))
		{
			Way.RemoveAt(0);
			continue;
		}
		break;
	}
	return Way.Num() > 0 ? Way[0] : To;
}

FVector ANeonOfficer::Avoid(const FVector& Direction)
{
	const FVector Forward = Direction.GetSafeNormal2D();
	const FVector From = GetFeet() + FVector(0, 0, 85);
	FCollisionObjectQueryParams What(ECC_WorldStatic);
	What.AddObjectTypesToQuery(ECC_Vehicle);
	What.AddObjectTypesToQuery(ECC_WorldDynamic);
	FCollisionQueryParams Ignore(SCENE_QUERY_STAT(NeonOfficerAvoid), false, this);
	Ignore.AddIgnoredActor(Target.Get());
	const float Reach = FMath::Clamp(static_cast<float>(Direction.Size2D()), 60.0f, 170.0f);
	float Best = 0;
	float BestCost = BIG_NUMBER;
	for (const float Try : {0.0f, 0.6f, -0.6f, 1.2f, -1.2f, 1.9f, -1.9f})
	{
		const FVector Way_ = FQuat(FVector::UpVector, Try).RotateVector(Forward);
		FHitResult Hit;
		float Room = 1;
		if (GetWorld()->SweepSingleByObjectType(Hit, From, From + Way_ * Reach, FQuat::Identity, What, FCollisionShape::MakeSphere(30), Ignore))
		{
			// A low rail: over it
			const FVector High = From + FVector(0, 0, 55);
			if (Try == 0 && Hit.Distance < 90 && GetCharacterMovement()->IsMovingOnGround() && !Cast<APawn>(Hit.GetActor())
				&& !GetWorld()->SweepTestByObjectType(High, High + Way_ * Reach, FQuat::Identity, What, FCollisionShape::MakeSphere(30), Ignore))
			{
				Jump();
				Bend = 0;
				return Forward;
			}
			Room = Hit.Distance / Reach;
		}
		const float Cost = (1 - Room) * 4 + FMath::Abs(Try) * 0.8f + FMath::Abs(Try - Bend) * 0.35f;
		if (Cost < BestCost)
		{
			BestCost = Cost;
			Best = Try;
		}
		if (Try == 0 && Room >= 1)
		{
			break;
		}
	}
	Bend = Best;
	return FQuat(FVector::UpVector, Best).RotateVector(Forward);
}

void ANeonOfficer::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!bOut)
	{
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	if (DownFor > 0)
	{
		DownFor -= DeltaSeconds;
		ShowBody(DeltaSeconds);
		return;
	}
	if (Job == EJob::Pursue && !Target.IsValid())
	{
		Wait(GetActorRotation().Yaw);
	}

	float Yaw = WaitYaw;
	if (Job != EJob::Wait)
	{
		const FVector To = Job == EJob::Pursue ? GetTargetPlace() : Goal;
		const FVector Way_ = To - GetFeet();
		const bool bPerson = Job == EJob::Pursue && Cast<ANeonVehicle>(Target.Get()) == nullptr && !(Cast<ANeonCharacter>(Target.Get()) && Cast<ANeonCharacter>(Target.Get())->IsDriving());
		const float Reach = Job == EJob::Go ? 90 : bPerson ? 105 : 45;
		bArrived = Way_.SizeSquared2D() < FMath::Square(Reach) && FMath::Abs(Way_.Z) < 200;
		if (bArrived)
		{
			StillFor = 0;
			const FVector Look = Job == EJob::Pursue ? Target->GetActorLocation() - GetActorLocation() : GetActorForwardVector();
			Yaw = Look.ToOrientationRotator().Yaw;
		}
		else
		{
			if (Now >= NextLook)
			{
				NextLook = Now + 0.12;
				Heading = Avoid(FindNext(To) - GetFeet());
			}
			AddMovementInput(Heading, 1);
			Yaw = Heading.ToOrientationRotator().Yaw;
			const bool bStill = GetVelocity().SizeSquared2D() < FMath::Square(GetCharacterMovement()->MaxWalkSpeed * 0.2f);
			StillFor = bStill ? StillFor + DeltaSeconds : 0;
			LostFor = bStill ? LostFor + DeltaSeconds : FMath::Max(0.0f, LostFor - DeltaSeconds);
			if (StillFor > 0.7f)
			{
				// Something that the look ahead didn't show
				StillFor = 0;
				Bend = FMath::RandBool() ? 1.2f : -1.2f;
				Heading = FQuat(FVector::UpVector, Bend).RotateVector(Heading);
				NextLook = Now + 0.45;
				Jump();
			}
		}
	}
	const FRotator Turned = FMath::RInterpConstantTo(GetActorRotation(), FRotator(0, Yaw, 0), DeltaSeconds, 620);
	SetActorRotation(Turned);
	ShowBody(DeltaSeconds);
}

void ANeonOfficer::ShowBody(float DeltaSeconds)
{
	const float Before = Tipped;
	Tipped = FMath::FInterpConstantTo(Tipped, DownFor > 0.6f ? 1.0f : 0.0f, DeltaSeconds, DownFor > 0.6f ? 3.2f : 1.4f);
	if (Tipped != Before)
	{
		const float Share = FMath::SmoothStep(0.0f, 1.0f, Tipped);
		GetMesh()->SetRelativeLocationAndRotation(FVector(Share * 60, 0, -88 + Share * 14), FRotator(Share * 88, 0, 0));
	}
	if (Moves)
	{
		Moves->SetSpeed(DownFor > 0 ? 0 : GetVelocity().Size2D());
		if (Job == EJob::Pursue && Target.IsValid())
		{
			Moves->LookAtPoint(Target->GetActorLocation() + FVector(0, 0, 60));
		}
		else
		{
			Moves->SetLookAt(0, 0);
		}
	}
}

// ---- The police ----

UNeonPolice* UNeonPolice::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UNeonPolice>() : nullptr;
}

TStatId UNeonPolice::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UNeonPolice, STATGROUP_Tickables);
}

bool UNeonPolice::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return Super::ShouldCreateSubsystem(Outer) && World && World->IsGameWorld();
}

bool UNeonPolice::Start()
{
	// One car or officer per frame, so that nothing stutters later when they are needed.
	if (Units.Num() < MostCars)
	{
		const FVector At = Garage + FVector(Units.Num() * 800, 0, 0);
		ANeonVehicle* Car = ANeonVehicle::Spawn(GetWorld(), TEXT("Police"), FTransform(At));
		if (!Car)
		{
			return false;
		}
		FNeonPoliceUnit& Unit = Units.AddDefaulted_GetRef();
		Unit.Car = Car;
		Unit.Driver = UNeonDriver::Attach(Car);
		Unit.Driver->bMayReset = false;
		Unit.Siren = NewObject<UNeonSiren>(Car);
		Unit.Siren->SetupAttachment(Car->GetRootComponent());
		Unit.Siren->SetRelativeLocation(FVector(0, 0, 170));
		Unit.Siren->RegisterComponent();
		Unit.Engine = NewObject<UNeonEngineSound>(Car);
		Unit.Engine->SetupAttachment(Car->GetRootComponent());
		Unit.Engine->RegisterComponent();
		Car->OnHit.AddUObject(this, &UNeonPolice::OnPoliceCarHit);
		Car->OnHitPerson.AddUObject(this, &UNeonPolice::OnPoliceCarHitPerson);
		TakeOff(Unit);
		return false;
	}
	if (Officers.Num() < MostOfficers)
	{
		FActorSpawnParameters How;
		How.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		ANeonOfficer* Body = GetWorld()->SpawnActor<ANeonOfficer>(Garage + FVector(Officers.Num() * 200, 1000, 0), FRotator::ZeroRotator, How);
		if (Body)
		{
			Body->SetLook(Officers.Num());
			for (const FNeonPoliceOfficer& Other : Officers)
			{
				// They never block each other in a narrow place.
				Body->MoveIgnoreActorAdd(Other.Body);
				Other.Body->MoveIgnoreActorAdd(Body);
			}
			Body->Vanish();
			Officers.AddDefaulted_GetRef().Body = Body;
		}
		return false;
	}
	return true;
}

int32 UNeonPolice::CountCars() const
{
	return Algo::CountIf(Units, [](const FNeonPoliceUnit& Unit) { return Unit.Job != ENeonPoliceJob::Off; });
}

int32 UNeonPolice::CountOfficers() const
{
	return Algo::CountIf(Officers, [](const FNeonPoliceOfficer& Officer) { return Officer.Body && Officer.Body->IsOut(); });
}

bool UNeonPolice::ReadSuspect()
{
	Suspect = OtherSuspect.IsValid() ? OtherSuspect.Get() : ANeonCharacter::Get(this);
	const ANeonCharacter* Person = Cast<ANeonCharacter>(Suspect.Get());
	SuspectCar = Person ? Person->GetVehicle() : Cast<ANeonVehicle>(Suspect.Get());
	const AActor* Body = SuspectCar.IsValid() ? SuspectCar.Get() : Suspect.Get();
	if (!Body)
	{
		return false;
	}
	SuspectAt = Body->GetActorLocation() - FVector(0, 0, SuspectCar.IsValid() ? 0 : Body->GetSimpleCollisionHalfHeight());
	SuspectVelocity = Body->GetVelocity();
	const float Slow = Rules().GrabSpeed / 0.036f;
	if (SuspectVelocity.SizeSquared2D() > FMath::Square(Slow * 1.4f))
	{
		StandingSince = -1;
	}
	else if (StandingSince < 0)
	{
		StandingSince = Now;
	}
	return true;
}

bool UNeonPolice::KnowPlace() const
{
	return Now - SeenAt < Rules().MemorySeconds;
}

// ---- Crimes ----

void UNeonPolice::ReportCrime(ENeonCrime Crime, const FVector& At)
{
	double& Last = LastCrimeAt[static_cast<int32>(Crime)];
	if (!bActive || Now < QuietUntil || Now - Last < 1.2)
	{
		return;
	}
	Last = Now;
	// The police saw it themselves, or the crime happened to them.
	bool bPoliceSaw = Crime == ENeonCrime::HitPoliceCar || (Wanted > 0 && bSeen);
	const FVector Chest = At + FVector(0, 0, 90);
	const FCollisionObjectQueryParams Walls(ECC_WorldStatic);
	const auto Saw = [&](const FVector& Eye, float Reach)
	{
		return FVector::DistSquared(Eye, Chest) < FMath::Square(Reach) && !GetWorld()->LineTraceTestByObjectType(Eye, Chest, Walls);
	};
	for (const FNeonPoliceUnit& Unit : Units)
	{
		bPoliceSaw = bPoliceSaw || (Unit.Job != ENeonPoliceJob::Off && Unit.Crew > 0 && Saw(Unit.Car->GetActorLocation() + FVector(0, 0, 130), Rules().CarSight * 0.7f));
	}
	for (const FNeonPoliceOfficer& Officer : Officers)
	{
		bPoliceSaw = bPoliceSaw || (Officer.Body->IsOut() && Saw(Officer.Body->GetActorLocation() + FVector(0, 0, 70), Rules().OfficerSight));
	}
	if (bPoliceSaw)
	{
		AddHeat(Crime, At);
		return;
	}

	// People and other drivers call the police if enough of them saw it. Whoever lost a car always calls.
	int32 Witnesses = Crime == ENeonCrime::TookCar ? Rules().WitnessesNeeded : 0;
	if (const UNeonCrowd* Crowd = UNeonCrowd::Get(this))
	{
		TArray<ANeonPedestrian*> People;
		Crowd->GetPeople(At, Rules().WitnessReach, People);
		Witnesses += People.Num();
	}
	if (Witnesses < Rules().WitnessesNeeded && Roads)
	{
		for (const FNeonMover& Mover : Roads->GetMovers())
		{
			Witnesses += !Mover.bPerson && Mover.Actor.IsValid() && Mover.Actor->IsA<ANeonTrafficCar>() && Mover.Velocity.SizeSquared() > 100 && FVector::DistSquared(Mover.At, At) < FMath::Square(Rules().WitnessReach) ? 1 : 0;
		}
	}
	if (Witnesses >= Rules().WitnessesNeeded && Calls.Num() < 6)
	{
		Calls.Add({Crime, At, Now + Random.FRandRange(Rules().CallSeconds.X, Rules().CallSeconds.Y)});
	}
}

void UNeonPolice::UpdateCalls()
{
	for (int32 Index = Calls.Num() - 1; Index >= 0; --Index)
	{
		if (Now >= Calls[Index].Due)
		{
			const FCall Call = Calls[Index];
			Calls.RemoveAt(Index);
			AddHeat(Call.Crime, Call.At);
		}
	}
	if (Wanted == 0)
	{
		// Small things are forgotten after a while.
		Heat = FMath::Max(0.0f, Heat - GetWorld()->GetDeltaSeconds() * 0.015f);
	}
}

void UNeonPolice::AddHeat(ENeonCrime Crime, const FVector& At)
{
	const bool bNew = Wanted == 0;
	switch (Crime)
	{
	case ENeonCrime::HitPerson:
		Heat = bNew ? FMath::Max(Heat + 0.6f, 1.0f) : Heat + 0.4f;
		break;
	case ENeonCrime::HitCar:
		// A scratch happens. Three of them don't.
		Heat += bNew ? 0.4f : 0.15f;
		break;
	case ENeonCrime::HitPoliceCar:
		Heat = bNew ? FMath::Max(Heat + 0.5f, 1.0f) : Heat + 0.3f;
		break;
	case ENeonCrime::TookCar:
		Heat = bNew ? FMath::Max(Heat + 0.3f, 1.0f) : Heat + 0.25f;
		break;
	case ENeonCrime::Trespassing:
	case ENeonCrime::Reckless:
		Heat = bNew ? FMath::Max(Heat + 0.2f, 1.0f) : Heat + 0.1f;
		break;
	}
	Heat = FMath::Min(Heat, 3.0f);
	const int32 Stars = FMath::FloorToInt32(Heat + 0.001f);
	if (!KnowPlace())
	{
		// The call says where it was, not where the player is now.
		SearchPlace = At;
		SearchRadius = Rules().SearchRadiusFirst;
		Escape = FMath::Max(0.0f, Escape - 0.4f);
	}
	if (Stars > Wanted)
	{
		if (bNew)
		{
			bSomebodyArrived = false;
			bKnowsLook = false;
			bChangedCar = false;
			Escape = 0;
			NextCar = Now;
		}
		ChangeWanted(Stars);
	}
}

void UNeonPolice::ChangeWanted(int32 Stars)
{
	Stars = FMath::Clamp(Stars, 0, 3);
	if (Stars != Wanted)
	{
		if (Stars > Wanted && Stars == 3)
		{
			NextBlock = Now + 6;
		}
		Wanted = Stars;
		if (Wanted == 0)
		{
			Heat = 0;
			Escape = 0;
			bSeen = false;
			Calls.Reset();
			SeenAt = -100;
			NextPatrol = Now + Random.FRandRange(Rules().PatrolPause.X, Rules().PatrolPause.Y);
		}
		NextOrders = 0;
		OnWantedChanged.Broadcast();
	}
}

void UNeonPolice::SetWanted(int32 Stars)
{
	if (Stars <= 0)
	{
		Heat = 0;
		Calls.Reset();
		ChangeWanted(0);
		return;
	}
	Heat = FMath::Clamp(Stars, 1, 3);
	if (ReadSuspect())
	{
		// Whoever sets the stars also tells the police where the player is.
		SeenAt = Now;
		SearchPlace = SuspectAt;
		SearchRadius = Rules().SearchRadiusFirst;
		KnownCar = SuspectCar;
		bKnowsLook = true;
		bChangedCar = false;
		Escape = 0;
	}
	if (Wanted == 0)
	{
		bSomebodyArrived = false;
		NextCar = Now;
	}
	ChangeWanted(Stars);
}

void UNeonPolice::SetActive(bool bNewActive)
{
	bActive = bNewActive;
	if (!bActive)
	{
		SetWanted(0);
	}
}

void UNeonPolice::OnPoliceCarHit(ANeonVehicle* Car, AActor* Other, float Strength, const FVector& Where)
{
	if (!Other || !SuspectCar.IsValid() || Other != SuspectCar.Get() || Strength < 8)
	{
		return;
	}
	// It's only the player's crime if the player drove into the police and not the other way round.
	const FVector Way = (Car->GetActorLocation() - Other->GetActorLocation()).GetSafeNormal2D();
	if ((Other->GetVelocity() | Way) > -(Car->GetVelocity() | Way) + 150)
	{
		ReportCrime(ENeonCrime::HitPoliceCar, Where);
	}
}

void UNeonPolice::OnPoliceCarHitPerson(ANeonVehicle* Car, AActor* Person, float Strength, const FVector& Where)
{
	ANeonOfficer* Officer = Cast<ANeonOfficer>(Person);
	if (Officer && Strength > 22 && !Officer->IsDown())
	{
		Officer->Knock(Car->GetVelocity() * 0.5 + FVector(0, 0, 200));
	}
}

void UNeonPolice::WatchSuspectCar()
{
	if (WatchedCar != SuspectCar)
	{
		if (WatchedCar.IsValid())
		{
			WatchedCar->OnHitPerson.RemoveAll(this);
		}
		WatchedCar = SuspectCar;
		if (WatchedCar.IsValid())
		{
			WatchedCar->OnHitPerson.AddUObject(this, &UNeonPolice::OnSuspectHitPerson);
		}
	}
}

void UNeonPolice::OnSuspectHitPerson(ANeonVehicle* Car, AActor* Person, float Strength, const FVector& Where)
{
	ANeonOfficer* Officer = Cast<ANeonOfficer>(Person);
	if (Officer && Strength > 14 && !Officer->IsDown())
	{
		Officer->Knock(Car->GetVelocity() * 0.7 + FVector(0, 0, FMath::Min(Strength * 5, 350.0f)));
		ReportCrime(ENeonCrime::HitPerson, Where);
	}
}

// ---- Sight ----

bool UNeonPolice::CanSee(const FVector& Eye, const FVector& Look, float Reach, float Behind) const
{
	const ANeonWeather* Weather = ANeonWeather::Get(this);
	if (Weather && Weather->GetPower() < 0.5f)
	{
		Reach *= Rules().BlackoutSight;
	}
	if (Wanted > 0 && bKnowsLook && !KnowPlace() && SuspectCar != KnownCar)
	{
		Reach = FMath::Min(Reach, Rules().UnknownSight);
	}
	const ANeonCharacter* Person = Cast<ANeonCharacter>(Suspect.Get());
	if (Person && !SuspectCar.IsValid() && Person->IsSneaking())
	{
		Reach *= 0.6f;
	}
	const FVector Chest = SuspectAt + FVector(0, 0, SuspectCar.IsValid() ? 85 : 115);
	const FVector Way = Chest - Eye;
	const double Distance = Way.Size();
	if (Distance > Reach || (Distance > Behind && (Way.GetSafeNormal2D() | Look.GetSafeNormal2D()) < -0.2))
	{
		return false;
	}
	return !GetWorld()->LineTraceTestByObjectType(Eye, Chest, FCollisionObjectQueryParams(ECC_WorldStatic));
}

void UNeonPolice::UpdateSight()
{
	bool bNow = false;
	const auto Watch = [this, &bNow](const AActor& From, float Height, float Reach, float Behind, double& LastSaw, double& NextSight)
	{
		if (Now >= NextSight)
		{
			NextSight = Now + Random.FRandRange(0.14f, 0.24f);
			if (CanSee(From.GetActorLocation() + FVector(0, 0, Height), From.GetActorForwardVector(), Reach, Behind))
			{
				LastSaw = Now;
			}
		}
		bNow |= Now - LastSaw < 0.3;
	};
	for (FNeonPoliceUnit& Unit : Units)
	{
		if (Unit.Job != ENeonPoliceJob::Off && Unit.Crew > 0)
		{
			Watch(*Unit.Car, 130, Rules().CarSight, 2500, Unit.LastSaw, Unit.NextSight); // Cars have mirrors.
		}
	}
	for (FNeonPoliceOfficer& Officer : Officers)
	{
		if (Officer.Body->IsOut() && !Officer.Body->IsDown())
		{
			Watch(*Officer.Body, 72, Rules().OfficerSight, 900, Officer.LastSaw, Officer.NextSight);
		}
	}

	if (IsHunting())
	{
		bSeen = bNow;
		if (bSeen)
		{
			if (!bSomebodyArrived)
			{
				bSomebodyArrived = true;
				if (Hud && !Hud->IsTalking())
				{
					Hud->Say(TEXT("Police"), SuspectCar.IsValid() ? TEXT("You in the car! Pull over!") : TEXT("Police! Stay where you are!"));
				}
			}
			SeenAt = Now;
			SearchPlace = SuspectAt;
			SearchRadius = Rules().SearchRadiusFirst;
			KnownCar = SuspectCar;
			bKnowsLook = true;
			bChangedCar = false;
		}
		return;
	}
	bSeen = false;
	// Racing past a patrol
	const bool bFast = bNow && bActive && SuspectCar.IsValid() && Now > QuietUntil && SuspectVelocity.Size2D() * 0.036f > Rules().RecklessSpeed;
	FastSince = !bFast ? -1 : FastSince < 0 ? Now : FastSince;
	if (bFast && Now - FastSince > 0.6)
	{
		ReportCrime(ENeonCrime::Reckless, SuspectAt);
	}
}

void UNeonPolice::UpdateEscape(float DeltaTime)
{
	if (!IsHunting() || KnowPlace())
	{
		Escape = 0;
		return;
	}
	SearchRadius = FMath::Min(SearchRadius + Rules().SearchGrowth * DeltaTime, Rules().SearchRadiusLast);
	// Until the first car is there, nobody searches and the time counts half.
	Escape = FMath::Min(1.0f, Escape + DeltaTime / FMath::Max(ForStar(Rules().EscapeSeconds, Star(), 25.0f), 1.0f) * (bSomebodyArrived ? 1.0f : 0.5f));

	if (bKnowsLook && !bChangedCar && SuspectCar.IsValid() && SuspectCar != KnownCar)
	{
		bChangedCar = true;
		Heat = Wanted - 1;
		if (Wanted > 1)
		{
			if (Hud)
			{
				Hud->Notify(TEXT("They look for another car"));
			}
			ChangeWanted(Wanted - 1);
		}
		else
		{
			Escape = 1;
		}
	}
	if (Escape >= 1)
	{
		SetWanted(0);
		if (Hud)
		{
			Hud->ShowTitle(TEXT("YOU LOST THEM"), TEXT("The police gave up."), 3.5f, FLinearColor(0.1f, 0.85f, 1));
		}
		OnEscaped.Broadcast();
	}
}

void UNeonPolice::UpdateGrab(float DeltaTime)
{
	bool bHolds = false;
	if (IsHunting() && SuspectVelocity.Size2D() * 0.036f < Rules().GrabSpeed)
	{
		for (const FNeonPoliceOfficer& Officer : Officers)
		{
			if (!Officer.Body->IsOut() || Officer.Body->IsDown())
			{
				continue;
			}
			const FVector Feet = Officer.Body->GetFeet();
			double Distance = FVector::Dist2D(Feet, SuspectAt);
			double Height = FMath::Abs(Feet.Z - SuspectAt.Z);
			if (SuspectCar.IsValid())
			{
				// From the outside of the car
				const FVector Mine = SuspectCar->GetActorTransform().InverseTransformPosition(Feet);
				const FBox& Outside = SuspectCar->GetKind().Outside;
				Distance = FVector2D(FMath::Max(0.0, FMath::Abs(Mine.X - Outside.GetCenter().X) - Outside.GetExtent().X), FMath::Max(0.0, FMath::Abs(Mine.Y) - Outside.GetExtent().Y)).Size();
				Height = FMath::Abs(Mine.Z);
			}
			if (Distance < Rules().GrabReach && Height < 160)
			{
				bHolds = true;
				Officer.Body->Grasp();
			}
		}
	}
	Grab = FMath::Clamp(Grab + (bHolds ? DeltaTime / FMath::Max(Rules().GrabSeconds, 0.1f) : -DeltaTime / 0.7f), 0.0f, 1.0f);
	if (Hud && (Grab > 0 || bBarShown))
	{
		bBarShown = Grab > 0;
		Hud->SetBar(TEXT("BUSTED"), bBarShown ? Grab : -1, FLinearColor(0.12f, 0.35f, 1));
	}
	if (Grab >= 1)
	{
		Grab = 0;
		bBarShown = false;
		if (Hud)
		{
			Hud->SetBar(FString(), -1);
		}
		QuietUntil = Now + 6;
		SetWanted(0);
		OnBusted.Broadcast();
	}
}

// ---- Cars and officers ----

void UNeonPolice::SetSiren(FNeonPoliceUnit& Unit, bool bLights, bool bSound)
{
	Unit.Car->SetLights(true, bLights);
	Unit.Siren->SetOn(bSound);
}

void UNeonPolice::SetJob(FNeonPoliceUnit& Unit, ENeonPoliceJob Job)
{
	Unit.Job = Job;
	Unit.Since = Now;
	Unit.NextExit = Now + 0.35;
	switch (Job)
	{
	case ENeonPoliceJob::Patrol:
	{
		SetSiren(Unit, false, false);
		// Past the player once, and then anywhere
		const FVector Beyond = SuspectAt + (SuspectAt - Unit.Car->GetActorLocation()).GetSafeNormal2D() * 3500;
		Unit.Driver->DriveTo(Beyond, 0.9f, true);
		break;
	}
	case ENeonPoliceJob::Chase:
		SetSiren(Unit, true, true);
		break;
	case ENeonPoliceJob::Search:
		SetSiren(Unit, true, false);
		Unit.Driver->DriveTo(FindSearchPlace(false), 1.6f, false);
		break;
	case ENeonPoliceJob::Halt:
	case ENeonPoliceJob::RoadBlock:
		SetSiren(Unit, true, false);
		Unit.Driver->Stop();
		break;
	case ENeonPoliceJob::Leave:
		SetSiren(Unit, false, false);
		Unit.Driver->Cruise(1);
		break;
	case ENeonPoliceJob::Off:
		break;
	}
}

void UNeonPolice::TakeOff(FNeonPoliceUnit& Unit)
{
	const int32 Index = UE_PTRDIFF_TO_INT32(&Unit - Units.GetData());
	for (FNeonPoliceOfficer& Officer : Officers)
	{
		if (Officer.Unit == Index)
		{
			// The next one to use this car is somebody else.
			Officer.Unit = INDEX_NONE;
			Officer.bReturning = false;
		}
	}
	Unit.Job = ENeonPoliceJob::Off;
	Unit.Driver->Stop();
	Unit.Driver->SetComponentTickEnabled(false);
	Unit.Siren->SetOn(false);
	Unit.Engine->SetRunning(false);
	Unit.Car->SetLights(false, false);
	Unit.Car->SetControls(0, 1, 0, true);
	Unit.Car->SetPhysics(false);
	Unit.Car->SetActorHiddenInGame(true);
	Unit.Car->SetActorEnableCollision(false);
	Unit.Car->SetActorTickEnabled(false);
	Unit.Car->SetActorLocation(Garage + FVector(Index * 800, 0, 0), false, nullptr, ETeleportType::TeleportPhysics);
}

bool UNeonPolice::FindArrival(FTransform& Out, float Near, float Far, bool bNeedsRoute)
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	// Where the player will be in some seconds
	const FVector Middle = SuspectAt + SuspectVelocity.GetClampedToMaxSize(2500) * 3;
	int32 Checked = 0;
	float Nothing = 0;
	const int32 Theirs = bNeedsRoute ? City->FindLane(Middle, Nothing, nullptr, 9000) : INDEX_NONE;
	for (int32 Try = 0; Try < 80 && Checked < 2; ++Try)
	{
		const FNeonLane& Lane = Lanes[Random.RandHelper(Lanes.Num())];
		if (Lane.bTurn || Lane.Length < 900)
		{
			continue;
		}
		const float Along = Random.FRandRange(300, Lane.Length - 500);
		FVector Direction;
		const FVector At = City->GetLanePoint(Lane.Id, Along, &Direction);
		const double Distance = FVector::Dist2D(At, Middle);
		if (Distance < Near || Distance > Far || FVector::DistSquared2D(At, SuspectAt) < FMath::Square(Near * 0.85) || !Roads->IsLoop(Lane.Id))
		{
			continue;
		}
		++Checked;
		const bool bTaken = Roads->GetMovers().ContainsByPredicate([&At](const FNeonMover& Mover) { return FVector::DistSquared2D(Mover.At, At) < FMath::Square(900.0); });
		if (bTaken || Roads->IsInView(At))
		{
			continue;
		}
		if (Theirs != INDEX_NONE)
		{
			float Length = 0;
			const TArray<int32> Way = City->FindRoute(Lane.Id, Theirs);
			for (const int32 Each : Way)
			{
				Length += Lanes[Each].Length;
			}
			if (Way.IsEmpty() || Length > Distance * 2.4 + 4000)
			{
				continue;
			}
		}
		Out = FTransform(FRotator(0, Direction.ToOrientationRotator().Yaw, 0), At);
		return true;
	}
	return false;
}

bool UNeonPolice::CallCar(ENeonPoliceJob Job)
{
	FNeonPoliceUnit* Free = Units.FindByPredicate([](const FNeonPoliceUnit& Unit) { return Unit.Job == ENeonPoliceJob::Off; });
	FTransform At;
	const bool bHunt = Job == ENeonPoliceJob::Chase;
	if (!Free || !FindArrival(At, Rules().ArrivalDistance.X, Rules().ArrivalDistance.Y, bHunt))
	{
		return false;
	}
	ANeonVehicle& Car = *Free->Car;
	Free->Crew = 2;
	Free->LastSaw = -100;
	Free->FarSince = -1;
	Car.SetActorHiddenInGame(false);
	Car.SetActorEnableCollision(true);
	Car.SetActorTickEnabled(true);
	Car.Repair();
	Car.SetDriverVisible(true);
	Car.SetPhysics(true);
	Car.PlaceAt(At);
	Car.GetBody()->SetPhysicsLinearVelocity(At.GetRotation().GetForwardVector() * (bHunt ? 1000 : 500));
	Free->Driver->SetComponentTickEnabled(true);
	Free->Engine->SetRunning(true);
	SetJob(*Free, Job);
	return true;
}

FVector UNeonPolice::FindSearchPlace(bool bOnFoot)
{
	const float Radius = bOnFoot ? FMath::Min(SearchRadius, 4500.0f) : SearchRadius;
	for (int32 Try = 0; Try < 12; ++Try)
	{
		const FVector2D Shift = FVector2D(Random.GetUnitVector()) * Radius * FMath::Sqrt(Random.FRand());
		const FVector At = SearchPlace + FVector(Shift, 0);
		if (bOnFoot)
		{
			const int32 Node = City->FindWalkNode(At, 2500);
			if (Node != INDEX_NONE)
			{
				return City->GetWalkNodes()[Node].At;
			}
		}
		else
		{
			float Along = 0;
			const int32 Lane = City->FindLane(At, Along, nullptr, 3000);
			if (Lane != INDEX_NONE && Roads->IsLoop(Lane))
			{
				return City->GetLanePoint(Lane, Along);
			}
		}
	}
	return SearchPlace;
}

bool UNeonPolice::HasOfficersOut(int32 Unit) const
{
	return Officers.ContainsByPredicate([Unit](const FNeonPoliceOfficer& Officer) { return Officer.Unit == Unit && Officer.Body->IsOut(); });
}

bool UNeonPolice::LetOut(int32 Index)
{
	FNeonPoliceUnit& Unit = Units[Index];
	FNeonPoliceOfficer* Free = Officers.FindByPredicate([](const FNeonPoliceOfficer& Officer) { return !Officer.Body->IsOut(); });
	if (!Free || Unit.Crew <= 0)
	{
		return false;
	}
	// The driver on one side, the other officer on the other side
	FTransform At = Unit.Car->GetExit(Unit.Crew == 1);
	FCollisionQueryParams Ignore(SCENE_QUERY_STAT(NeonOfficerExit), false, Unit.Car);
	if (GetWorld()->OverlapBlockingTestByChannel(At.GetLocation() + FVector(0, 0, 100), FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(28, 75), Ignore))
	{
		At = Unit.Car->GetExit(Unit.Crew != 1);
		if (GetWorld()->OverlapBlockingTestByChannel(At.GetLocation() + FVector(0, 0, 100), FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(28, 75), Ignore) && !Unit.Car->FindExit(At))
		{
			return false;
		}
	}
	FVector Ground;
	if (City->FindGround(At.GetLocation() + FVector(0, 0, 60), Ground, 250))
	{
		At.SetLocation(Ground);
	}
	Free->Body->Appear(At);
	Free->Unit = Index;
	Free->bAtBox = false;
	Free->bReturning = false;
	Free->Since = Now;
	Free->LastSaw = -100;
	Free->NextOrder = 0;
	--Unit.Crew;
	Unit.Car->SetDriverVisible(Unit.Crew > 0);
	if (UNeonAudio* Audio = UNeonAudio::Get(this))
	{
		Audio->Play(TEXT("DoorOpen"), At.GetLocation());
	}
	return true;
}

void UNeonPolice::Dismiss(FNeonPoliceOfficer& Officer)
{
	Officer.Body->Vanish();
	Officer.Body->SetActorLocation(Garage + FVector(0, 1000, 0), false, nullptr, ETeleportType::ResetPhysics);
	Officer.Unit = INDEX_NONE;
	Officer.bAtBox = false;
	Officer.bReturning = false;
}

void UNeonPolice::OrderUnit(int32 Index)
{
	FNeonPoliceUnit& Unit = Units[Index];
	if (Unit.Job == ENeonPoliceJob::Off)
	{
		return;
	}
	ANeonVehicle& Car = *Unit.Car;
	const FVector At = Car.GetActorLocation();
	const float Distance = FVector::Dist2D(At, SuspectAt);
	const bool bInView = Roads->IsInView(At);
	const bool bBroken = Car.IsWrecked() || Unit.Driver->IsHopeless();
	const bool bCrewOut = HasOfficersOut(Index);

	if (!IsHunting())
	{
		if (Hud && Hud->GetFade() > 0.95f)
		{
			// Nobody sees it, and the next scene should begin without them.
			TakeOff(Unit);
			return;
		}
		if (Unit.Job == ENeonPoliceJob::Patrol && Now - Unit.Since > Rules().PatrolSeconds)
		{
			SetJob(Unit, ENeonPoliceJob::Leave);
		}
		else if (Unit.Job == ENeonPoliceJob::Patrol && Unit.Driver->GetDrive() == ENeonDrive::Goto && (Unit.Driver->GetWayLeft() < 2500 || Unit.Driver->HasArrived()))
		{
			Unit.Driver->Cruise(0.9f);
		}
		else if (Unit.Job != ENeonPoliceJob::Patrol && Unit.Job != ENeonPoliceJob::Leave && Unit.Crew > 0 && (!bCrewOut || Now - Unit.Since > 12))
		{
			SetJob(Unit, ENeonPoliceJob::Leave);
		}
		else if (Unit.Job == ENeonPoliceJob::Chase || Unit.Job == ENeonPoliceJob::Search)
		{
			SetJob(Unit, ENeonPoliceJob::Halt);
		}
		const bool bUseless = Unit.Job == ENeonPoliceJob::Leave || bBroken || Unit.Crew == 0;
		if (!bInView && ((bUseless && Distance > 5000) || Distance > 24000))
		{
			TakeOff(Unit);
		}
		return;
	}

	const bool bKnow = KnowPlace();
	const bool bOnFoot = !SuspectCar.IsValid();
	const float Speed = SuspectVelocity.Size2D();
	const bool bStands = StandingSince >= 0 && Now - StandingSince > 0.8;
	if (bBroken && Unit.Crew > 0 && Distance < 5000 && bKnow && Car.GetSpeed() < 10 && Unit.Job != ENeonPoliceJob::Halt)
	{
		SetJob(Unit, ENeonPoliceJob::Halt);
	}

	// Cars that can't help anymore make room for a new one.
	const bool bFar = Distance > 17000 || (Distance > 6000 && (bBroken || Unit.Crew == 0));
	Unit.FarSince = !bFar ? -1 : Unit.FarSince < 0 ? Now : Unit.FarSince;
	if (bFar && !bInView && Now - Unit.FarSince > 2.5)
	{
		TakeOff(Unit);
		return;
	}

	switch (Unit.Job)
	{
	case ENeonPoliceJob::Patrol:
	case ENeonPoliceJob::Leave:
		SetJob(Unit, bKnow ? ENeonPoliceJob::Chase : ENeonPoliceJob::Search);
		break;

	case ENeonPoliceJob::Chase:
	{
		if (!bKnow)
		{
			SetJob(Unit, ENeonPoliceJob::Search);
			break;
		}
		Unit.Driver->Chase(Suspect.Get(), ForStar(Rules().DrivingSkill, Star(), 0.5f));
		const bool bNear = bOnFoot ? Distance < 2300 || (Unit.Driver->HasArrived() && Distance < 9000) : bStands && Distance < 1300;
		if (Unit.Crew > 0 && bNear && Car.GetSpeed() < 12)
		{
			SetJob(Unit, ENeonPoliceJob::Halt);
		}
		break;
	}

	case ENeonPoliceJob::Search:
		if (bKnow)
		{
			SetJob(Unit, ENeonPoliceJob::Chase);
		}
		else if (Unit.Driver->HasArrived() || Now - Unit.Since > 16)
		{
			SetJob(Unit, ENeonPoliceJob::Search);
		}
		break;

	case ENeonPoliceJob::Halt:
	{
		const bool bDrivesOff = !bOnFoot && (Speed > 450 || Distance > 2600);
		const bool bUseCar = bDrivesOff || Distance > 7000 || (!bKnow && Now - Unit.Since > 5);
		if (!bUseCar && Unit.Crew > 0 && Now >= Unit.NextExit && Car.GetSpeed() < 6)
		{
			Unit.NextExit = Now + 0.5;
			LetOut(Index);
		}
		else if (bUseCar)
		{
			bool bComing = false;
			for (FNeonPoliceOfficer& Officer : Officers)
			{
				if (Officer.Unit == Index && Officer.Body->IsOut() && !Officer.bReturning && !bBroken && FVector::DistSquared2D(Officer.Body->GetActorLocation(), At) < FMath::Square(2500.0))
				{
					Officer.bReturning = true;
					Officer.Since = Now;
				}
				bComing |= Officer.Unit == Index && Officer.bReturning && Now - Officer.Since < 3.5;
			}
			if (Unit.Crew > 0 && !bComing && !bBroken)
			{
				SetJob(Unit, bKnow ? ENeonPoliceJob::Chase : ENeonPoliceJob::Search);
			}
		}
		break;
	}

	case ENeonPoliceJob::RoadBlock:
	{
		// Around or through it, or it stands in the wrong street
		const bool bPassed = Distance < 5000 && ((SuspectAt - Unit.Place) | Car.GetActorRightVector()) * ((SuspectVelocity | Car.GetActorRightVector()) >= 0 ? 1 : -1) > 900;
		if (bPassed || Now - Unit.Since > 24 || (Now - Unit.Since > 8 && Distance > 14000))
		{
			if (!bInView && Distance > 6000)
			{
				TakeOff(Unit);
			}
			else
			{
				SetJob(Unit, bCrewOut ? ENeonPoliceJob::Halt : ENeonPoliceJob::Chase);
			}
		}
		else if (Unit.Crew > 1 && Now - Unit.Since > 0.8)
		{
			LetOut(Index);
		}
		break;
	}

	case ENeonPoliceJob::Off:
		break;
	}
}

void UNeonPolice::OrderOfficer(int32 Index)
{
	FNeonPoliceOfficer& Officer = Officers[Index];
	ANeonOfficer& Body = *Officer.Body;
	if (!Body.IsOut() || Body.IsDown())
	{
		return;
	}
	const FVector At = Body.GetFeet();
	const float Distance = FVector::Dist2D(At, SuspectAt);
	const bool bInView = Roads->IsInView(At);
	FNeonPoliceUnit* Unit = Units.IsValidIndex(Officer.Unit) && Units[Officer.Unit].Job != ENeonPoliceJob::Off ? &Units[Officer.Unit] : nullptr;

	Body.SetFlashlight(IsHunting() && !bSeen);
	if (Officer.bReturning)
	{
		if (!Unit || Now - Officer.Since > 9)
		{
			Officer.bReturning = false;
			Officer.Unit = Unit ? Officer.Unit : INDEX_NONE;
			return;
		}
		const FTransform Doors[2] = {Unit->Car->GetExit(false), Unit->Car->GetExit(true)};
		const FVector Door = FVector::DistSquared2D(Doors[0].GetLocation(), At) < FVector::DistSquared2D(Doors[1].GetLocation(), At) ? Doors[0].GetLocation() : Doors[1].GetLocation();
		Body.GoTo(Door, 540);
		if (FVector::DistSquared2D(Door, At) < FMath::Square(130.0) && Unit->Car->GetSpeed() < 12)
		{
			++Unit->Crew;
			Unit->Car->SetDriverVisible(true);
			Dismiss(Officer);
		}
		return;
	}

	if (IsHunting() && (!Officer.bAtBox || Distance < 4000))
	{
		const bool bBlock = Unit && Unit->Job == ENeonPoliceJob::RoadBlock;
		const bool bTooFast = SuspectCar.IsValid() && SuspectVelocity.SizeSquared2D() > FMath::Square(450.0);
		if (KnowPlace())
		{
			if ((bBlock || bTooFast) && Distance > 700)
			{
				Body.Wait((SuspectAt - At).ToOrientationRotator().Yaw);
			}
			else
			{
				Body.Pursue(Suspect.Get(), ForStar(Rules().OfficerSpeed, Star(), 540.0f));
			}
		}
		else if (!bBlock && (Body.HasArrived() || Body.IsLost() || Now >= Officer.NextOrder))
		{
			Officer.NextOrder = Now + 14;
			Body.GoTo(FindSearchPlace(true), 330);
		}
		if (!bInView && Distance > 7500 && !Officer.bAtBox)
		{
			Dismiss(Officer);
		}
		return;
	}

	if (Officer.bAtBox)
	{
		FTransform Box;
		if (Distance > 11000 && !bInView)
		{
			Dismiss(Officer);
		}
		else if (City->FindPlace(TEXT("PoliceBox"), Box))
		{
			const FVector Post = Box.TransformPosition(FVector(150, 170, 0));
			if (FVector::DistSquared2D(At, Post) > FMath::Square(150.0))
			{
				Body.GoTo(Post, 150);
			}
			else
			{
				// Watches whoever comes near
				Body.Wait(Distance < 700 ? (SuspectAt - At).ToOrientationRotator().Yaw : Box.Rotator().Yaw);
			}
		}
		return;
	}
	// It's over: back to the car, or just away
	if (Hud && Hud->GetFade() > 0.95f)
	{
		Dismiss(Officer);
		return;
	}
	if (Unit && !Unit->Car->IsWrecked() && FVector::DistSquared2D(Unit->Car->GetActorLocation(), At) < FMath::Square(3500.0) && Now - Officer.Since > 1.5)
	{
		Officer.bReturning = true;
		Officer.Since = Now;
	}
	else if (!bInView && Distance > 1500)
	{
		Dismiss(Officer);
	}
	else if (Body.HasArrived() || Now >= Officer.NextOrder)
	{
		Officer.NextOrder = Now + 12;
		const int32 Node = City->FindWalkNode(At + (At - SuspectAt).GetSafeNormal2D() * 4000, 4000);
		if (Node != INDEX_NONE)
		{
			Body.GoTo(City->GetWalkNodes()[Node].At, 160);
		}
	}
}

void UNeonPolice::SetRoadBlock()
{
	TArray<int32> Free;
	for (int32 Index = 0; Index < Units.Num(); ++Index)
	{
		if (Units[Index].Job == ENeonPoliceJob::Off)
		{
			Free.Add(Index);
		}
	}
	float Along = 0;
	const FVector Heading = SuspectVelocity.GetSafeNormal2D();
	int32 Lane = City->FindLane(SuspectAt, Along, &Heading, 1500);
	if (Free.Num() < 2 || Lane == INDEX_NONE)
	{
		return;
	}
	// Straight on along the most likely way
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	float Way = -Along;
	float LastExit = -1;
	for (int32 Guard = 0; Guard < 24 && Way < 17000; ++Guard)
	{
		const FNeonLane& Here = Lanes[Lane];
		for (float At = 1500; !Here.bTurn && At < Here.Length - 1500; At += 700)
		{
			const float Ahead = Way + At;
			// There has to be a street to turn into before the player reaches the block.
			if (Ahead < 8500 || LastExit < 0 || Ahead - LastExit < 2500)
			{
				continue;
			}
			FVector Direction;
			const FVector Middle = City->GetLanePoint(Lane, At, &Direction);
			if (FVector::DistSquared2D(Middle, SuspectAt) < FMath::Square(6000.0) || Roads->IsInView(Middle))
			{
				continue;
			}
			const FNeonLaneSides& Sides = Roads->GetSides(Lane);
			const FVector Right = RightOf(Direction);
			const FVector Center = Middle + Right * (Sides.Right - Sides.Left) / 2;
			const float Width = Sides.Left + Sides.Right;
			if (UNeonTraffic* Traffic = UNeonTraffic::Get(this))
			{
				Traffic->ClearAround(Center, 1100);
			}
			for (int32 Each = 0; Each < 2; ++Each)
			{
				FNeonPoliceUnit& Unit = Units[Free[Each]];
				const float Side = Each == 0 ? -1 : 1;
				// Side by side on a wide street, one behind the other on a narrow one
				const FVector Place = Width > 900 ? Center + Right * Side * FMath::Min(Width / 4, 290.0f) : Center + Direction * Side * 260;
				FTransform Where(FRotator(0, Direction.ToOrientationRotator().Yaw + 90 + Side * 14, 0), Place);
				FVector Ground;
				if (City->FindGround(Place + FVector(0, 0, 100), Ground, 500))
				{
					Where.SetLocation(Ground);
				}
				ANeonVehicle& Car = *Unit.Car;
				Unit.Crew = 2;
				Unit.LastSaw = -100;
				Unit.FarSince = -1;
				Unit.Place = Center;
				Car.SetActorHiddenInGame(false);
				Car.SetActorEnableCollision(true);
				Car.SetActorTickEnabled(true);
				Car.Repair();
				Car.SetDriverVisible(true);
				Car.SetPhysics(true);
				Car.PlaceAt(Where);
				Unit.Driver->SetComponentTickEnabled(true);
				Unit.Engine->SetRunning(true);
				SetJob(Unit, ENeonPoliceJob::RoadBlock);
			}
			NextBlock = Now + Rules().RoadBlockPause;
			return;
		}
		if (Here.Next.IsEmpty())
		{
			return;
		}
		if (Here.Next.Num() > 1)
		{
			LastExit = Way + Here.Length;
		}
		FVector End;
		City->GetLanePoint(Lane, Here.Length, &End);
		int32 Best = Here.Next[0];
		double BestScore = -BIG_NUMBER;
		for (const int32 Next : Here.Next)
		{
			const double Score = ((Lanes[Next].Points.Last() - Lanes[Next].Points[0]).GetSafeNormal2D() | End) + (Roads->IsLoop(Next) ? 0 : -5);
			if (Score > BestScore)
			{
				BestScore = Score;
				Best = Next;
			}
		}
		Way += Here.Length;
		Lane = Best;
	}
}

void UNeonPolice::Order()
{
	for (int32 Index = 0; Index < Units.Num(); ++Index)
	{
		OrderUnit(Index);
	}
	for (int32 Index = 0; Index < Officers.Num(); ++Index)
	{
		OrderOfficer(Index);
	}

	if (IsHunting())
	{
		// The nearest car rams, the next one tries to get in front.
		TArray<int32, TInlineAllocator<MostCars>> Chasers;
		int32 OnDuty = 0;
		for (int32 Index = 0; Index < Units.Num(); ++Index)
		{
			const FNeonPoliceUnit& Unit = Units[Index];
			OnDuty += Unit.Job != ENeonPoliceJob::Off && Unit.Crew + (HasOfficersOut(Index) ? 1 : 0) > 0 ? 1 : 0;
			if (Unit.Job == ENeonPoliceJob::Chase)
			{
				Chasers.Add(Index);
			}
		}
		Chasers.Sort([this](int32 A, int32 B) { return FVector::DistSquared2D(Units[A].Car->GetActorLocation(), SuspectAt) < FVector::DistSquared2D(Units[B].Car->GetActorLocation(), SuspectAt); });
		for (int32 Place = 0; Place < Chasers.Num(); ++Place)
		{
			const ENeonChaseStyle Style = Wanted < 2 ? ENeonChaseStyle::Follow : Place == 0 ? ENeonChaseStyle::Ram : Place == 1 ? ENeonChaseStyle::Block : Wanted > 2 ? ENeonChaseStyle::Ram : ENeonChaseStyle::Follow;
			Units[Chasers[Place]].Driver->SetChaseStyle(Style);
		}

		const bool bInCar = SuspectCar.IsValid();
		const int32 All = FMath::Min(ForStar(Rules().Cars, Star(), 2), MostCars);
		// Two of three stars' cars are for the road block, as long as the player drives.
		const int32 Hunters = Wanted == 3 && bInCar ? FMath::Max(All - 2, 1) : FMath::Min(All, 4);
		const int32 Blocks = Algo::CountIf(Units, [](const FNeonPoliceUnit& Unit) { return Unit.Job == ENeonPoliceJob::RoadBlock; });
		if (OnDuty - Blocks < Hunters && Now >= NextCar && CallCar(ENeonPoliceJob::Chase))
		{
			NextCar = Now + Rules().CarPause;
		}
		if (Wanted == 3 && bInCar && Blocks == 0 && KnowPlace() && Now >= NextBlock && SuspectVelocity.SizeSquared2D() > FMath::Square(700.0))
		{
			SetRoadBlock();
		}
	}
	else if (bActive)
	{
		if (Now >= NextPatrol && CountCars() == 0 && CallCar(ENeonPoliceJob::Patrol))
		{
			NextPatrol = Now + Rules().PatrolSeconds + Random.FRandRange(Rules().PatrolPause.X, Rules().PatrolPause.Y);
		}
		// Somebody always stands at the police box when the player comes by.
		FTransform Box;
		const bool bGuarded = Officers.ContainsByPredicate([](const FNeonPoliceOfficer& Officer) { return Officer.bAtBox && Officer.Body->IsOut(); });
		if (!bGuarded && City->FindPlace(TEXT("PoliceBox"), Box))
		{
			const FTransform Post(Box.GetRotation(), Box.TransformPosition(FVector(150, 170, 0)));
			const double Distance = FVector::Dist2D(Post.GetLocation(), SuspectAt);
			const bool bDark = Hud && Hud->GetFade() > 0.8f;
			FNeonPoliceOfficer* Free = Officers.FindByPredicate([](const FNeonPoliceOfficer& Officer) { return !Officer.Body->IsOut(); });
			if (Free && Distance < 9000 && (bDark || !Roads->IsInView(Post.GetLocation())))
			{
				FVector Ground = Post.GetLocation();
				City->FindGround(Post.GetLocation() + FVector(0, 0, 100), Ground, 400);
				Free->Body->Appear(FTransform(Post.GetRotation(), Ground));
				Free->Unit = INDEX_NONE;
				Free->bAtBox = true;
				Free->bReturning = false;
				Free->Since = Now;
			}
		}
	}
	ShowMarkers();
}

void UNeonPolice::ShowMarkers()
{
	if (!Hud)
	{
		return;
	}
	const auto Show = [this](FName Id, const AActor* Body, bool bShow)
	{
		if (bShow)
		{
			Hud->SetMarker(Id, ENeonMarker::Enemy, Body);
		}
		else
		{
			Hud->RemoveMarker(Id);
		}
	};
	for (int32 Index = 0; Index < Units.Num(); ++Index)
	{
		Show(FName(TEXT("PoliceCar"), Index + 1), Units[Index].Car, IsHunting() && Units[Index].Job != ENeonPoliceJob::Off);
	}
	for (int32 Index = 0; Index < Officers.Num(); ++Index)
	{
		Show(FName(TEXT("Officer"), Index + 1), Officers[Index].Body, IsHunting() && Officers[Index].Body->IsOut());
	}
}

void UNeonPolice::UpdateMusic()
{
	UNeonAudio* Audio = UNeonAudio::Get(this);
	if (!Audio)
	{
		return;
	}
	// Missions choose their own music. This only takes over from the calm one.
	if (IsHunting() && Audio->GetMusic() == ENeonMusic::Calm)
	{
		bMusic = true;
		Audio->SetMusic(ENeonMusic::Chase);
	}
	else if (bMusic && Audio->GetMusic() != ENeonMusic::Chase)
	{
		bMusic = false;
	}
	else if (bMusic && !IsHunting())
	{
		bMusic = false;
		Audio->SetMusic(ENeonMusic::Calm);
	}
	if (bMusic)
	{
		Audio->SetIntensity(!KnowPlace() ? 0.15f : 0.35f + Wanted * 0.2f);
	}
}

void UNeonPolice::UpdateUnit(FNeonPoliceUnit& Unit)
{
	if (Unit.Job != ENeonPoliceJob::Off)
	{
		Unit.Engine->SetState(Unit.Car->GetRpmShare(), Unit.Car->GetThrottle(), Unit.Car->GetSpeed(), Unit.Car->GetSlip());
	}
}

void UNeonPolice::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	Now = GetWorld()->GetTimeSeconds();
	if (!City)
	{
		City = UNeonCity::Get(this);
		Roads = UNeonRoads::Get(this);
		Hud = UNeonHudModel::Get(this);
		Random.Initialize(static_cast<int32>(FPlatformTime::Cycles()));
		NextPatrol = Now + 12;
	}
	if (!City || !City->IsReady() || !Roads || !Start() || !ReadSuspect())
	{
		return;
	}
	WatchSuspectCar();
	UpdateCalls();
	UpdateSight();
	UpdateEscape(DeltaTime);
	if (Now >= NextOrders)
	{
		NextOrders = Now + 0.25;
		Order();
		UpdateMusic();
	}
	for (FNeonPoliceUnit& Unit : Units)
	{
		UpdateUnit(Unit);
	}
	UpdateGrab(DeltaTime);
}

FString UNeonPolice::Describe() const
{
	static const TCHAR* Jobs[] = {TEXT("off"), TEXT("patrol"), TEXT("chase"), TEXT("search"), TEXT("halt"), TEXT("block"), TEXT("leave")};
	FString Text = FString::Printf(TEXT("%d stars, heat %.1f, %s, escape %.0f%%, grab %.0f%%, cars"), Wanted, Heat, bSeen ? TEXT("seen") : KnowPlace() ? TEXT("guessed") : TEXT("hidden"), Escape * 100, Grab * 100);
	for (const FNeonPoliceUnit& Unit : Units)
	{
		if (Unit.Job != ENeonPoliceJob::Off)
		{
			Text += FString::Printf(TEXT(" [%s %.0f m %.0f km/h crew %d]"), Jobs[static_cast<int32>(Unit.Job)], FVector::Dist2D(Unit.Car->GetActorLocation(), SuspectAt) / 100, Unit.Car->GetSpeed(), Unit.Crew);
		}
	}
	Text += TEXT(", officers");
	for (const FNeonPoliceOfficer& Officer : Officers)
	{
		if (Officer.Body->IsOut())
		{
			Text += FString::Printf(TEXT(" %.0f m%s"), FVector::Dist2D(Officer.Body->GetActorLocation(), SuspectAt) / 100, Officer.bAtBox ? TEXT(" (box)") : Officer.bReturning ? TEXT(" (back)") : TEXT(""));
		}
	}
	return Text;
}
