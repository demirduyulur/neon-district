#include "NeonGuard.h"

#include "Components/SpotLightComponent.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "NeonCharacter.h"
#include "NeonCrowd.h"
#include "NeonHudModel.h"
#include "NeonMissionSettings.h"
#include "NeonMissions.h"
#include "NeonVehicle.h"

// People are measured from their feet.
static constexpr double EyeHeight = 160;
static constexpr double BeltHeight = 90;
/** Guards look and listen this often. */
static constexpr float SensePause = 0.1f;
/** How near a guard has to be for a blow */
static constexpr double ArmLength = 140;

static const UNeonMissionSettings& Settings()
{
	return *GetDefault<UNeonMissionSettings>();
}

UNeonGuard::UNeonGuard()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PostPhysics;
}

UNeonGuard* UNeonGuard::Make(ANeonPedestrian* Person, bool bLamp)
{
	if (!Person)
	{
		return nullptr;
	}
	UNeonGuard* Guard = NewObject<UNeonGuard>(Person);
	Guard->RegisterComponent();
	// Not all guards look at the same moment.
	Guard->NextSense = FMath::FRand() * SensePause;
	if (bLamp && Person->GetRootComponent())
	{
		USpotLightComponent* Lamp = NewObject<USpotLightComponent>(Person);
		Lamp->SetupAttachment(Person->GetRootComponent());
		Lamp->SetRelativeLocationAndRotation(FVector(32, 22, 118), FRotator(-7, 0, 0));
		Lamp->IntensityUnits = ELightUnits::Candelas;
		Lamp->Intensity = Settings().LampBrightness;
		Lamp->LightColor = FColor(235, 242, 255);
		Lamp->AttenuationRadius = Settings().LampReach * 1.15f;
		Lamp->InnerConeAngle = Settings().LampAngle * 0.45f;
		Lamp->OuterConeAngle = Settings().LampAngle;
		// The beam shows in the rain, so that the player can read it from the side.
		Lamp->VolumetricScatteringIntensity = 3;
		Lamp->RegisterComponent();
		Guard->Lamp = Lamp;
	}
	// The blackout doesn't turn off flashlights.
	Person->Tags.AddUnique(TEXT("KeepPower"));
	return Guard;
}

ANeonPedestrian* UNeonGuard::GetPerson() const
{
	return Cast<ANeonPedestrian>(GetOwner());
}

bool UNeonGuard::IsDown() const
{
	const ANeonPedestrian* Person = GetPerson();
	return !Person || Person->IsDown();
}

FVector UNeonGuard::GetPlace() const
{
	return GetOwner()->GetActorLocation() + FVector(0, 0, BeltHeight);
}

double UNeonGuard::GetDistanceToPlayer() const
{
	const ANeonCharacter* Player = ANeonCharacter::Get(this);
	return Player ? FVector::Dist(GetOwner()->GetActorLocation(), UNeonMissions::GetFeet(*Player)) : BIG_NUMBER;
}

void UNeonGuard::Rest()
{
	Mode = ENeonGuardMode::Rest;
	Suspicion = 0;
	bGoing = false;
}

void UNeonGuard::Patrol(const TArray<FVector>& NewRoute, float NewPeriod, float NewOffset)
{
	Route = NewRoute;
	Period = FMath::Max(NewPeriod, 8.0f);
	Offset = NewOffset;
	Mode = Route.Num() > 1 ? ENeonGuardMode::Patrol : ENeonGuardMode::Rest;
}

void UNeonGuard::Search(const FVector& At, float Speed, float Seconds)
{
	const bool bNew = Mode != ENeonGuardMode::Search || FVector::Dist2D(At, Clue) > 250;
	Clue = At;
	SearchSpeed = Speed;
	SearchLeft = Seconds;
	Mode = ENeonGuardMode::Search;
	if (bNew)
	{
		SearchSpot = At;
		SpotSeconds = 0;
	}
}

void UNeonGuard::Hunt()
{
	Mode = ENeonGuardMode::Hunt;
	Suspicion = 1;
	BlindSeconds = 0;
	NextStep = 0;
	NextBlow = 0.4f;
}

void UNeonGuard::Go(const FVector& To, float Speed)
{
	// The crowd plans a way for every order, so only give new ones.
	if (!bGoing || FVector::DistSquared2D(To, GoingTo) > FMath::Square(40.0) || FMath::Abs(Speed - GoingSpeed) > 25)
	{
		GoingTo = To;
		GoingSpeed = Speed;
		bGoing = true;
		GetPerson()->WalkTo(To, Speed);
	}
}

void UNeonGuard::Stand()
{
	if (bGoing)
	{
		bGoing = false;
		GetPerson()->StopWalking();
	}
}

void UNeonGuard::LookAround(const FVector& Middle)
{
	if (LookSeconds <= 0)
	{
		LookSeconds = FMath::FRandRange(1.3f, 2.1f);
		LookSide = -LookSide;
		const FVector Here = GetOwner()->GetActorLocation();
		const FVector Way = FVector::Dist2D(Middle, Here) > 60 ? (Middle - Here).GetSafeNormal2D() : GetOwner()->GetActorForwardVector();
		GetPerson()->Face(Here + Way.RotateAngleAxis(LookSide * FMath::FRandRange(25.0f, 70.0f), FVector::UpVector) * 500);
	}
}

void UNeonGuard::Exclaim(std::initializer_list<const TCHAR*> Lines) const
{
	UNeonHudModel* Hud = UNeonHudModel::Get(this);
	// Guards don't talk over the story, and nobody hears them from far away.
	if (Hud && !Hud->IsTalking() && GetDistanceToPlayer() < 3500)
	{
		Hud->Say(TEXT("Guard"), Lines.begin()[FMath::RandHelper(Lines.size())]);
	}
}

bool UNeonGuard::IsFree(const FVector& From, const FVector& To) const
{
	const FVector Up(0, 0, BeltHeight);
	return !GetWorld()->SweepTestByObjectType(From + Up, To + Up, FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionShape::MakeSphere(28));
}

bool UNeonGuard::IsInSight(const ANeonCharacter& Player, float& OutClearness) const
{
	const FVector Eyes = GetOwner()->GetActorLocation() + FVector(0, 0, EyeHeight);
	const FVector Feet = UNeonMissions::GetFeet(Player);
	const bool bInCar = Player.IsDriving();
	const FVector Chest = Feet + FVector(0, 0, Player.IsSneaking() ? 70 : 115);
	const double Distance = FVector::Dist(Eyes, Chest);
	const bool bLampOnly = bDark && Lamp;
	float Reach = (bLampOnly ? Settings().LampReach : Settings().GuardSight) * Senses;
	if (!bLampOnly && Player.IsSneaking())
	{
		Reach *= 0.7f;
	}
	if (bDark && bInCar)
	{
		Reach = FMath::Max(Reach, 2500.0f); // Headlights
	}
	const float HalfAngle = bLampOnly ? Settings().LampAngle + 4 : Settings().GuardAngle;
	const bool bClose = Distance < 230 && (GetOwner()->GetActorForwardVector() | (Chest - Eyes).GetSafeNormal2D()) > -0.2f;
	const FVector Look = Lamp ? Lamp->GetForwardVector().GetSafeNormal2D() : GetOwner()->GetActorForwardVector();
	const bool bInCone = (Look | (Chest - Eyes).GetSafeNormal2D()) > FMath::Cos(FMath::DegreesToRadians(HalfAngle));
	if (!bClose && (!bInCone || Distance > Reach))
	{
		return false;
	}
	FCollisionObjectQueryParams Solid(ECC_WorldStatic);
	Solid.AddObjectTypesToQuery(ECC_WorldDynamic);
	Solid.AddObjectTypesToQuery(ECC_Vehicle);
	FCollisionQueryParams Ignore(SCENE_QUERY_STAT(NeonGuardSight), false, GetOwner());
	Ignore.AddIgnoredActor(&Player);
	Ignore.AddIgnoredActor(Player.GetVehicle());
	if (GetWorld()->LineTraceTestByObjectType(Eyes, Chest, Solid, Ignore) && GetWorld()->LineTraceTestByObjectType(Eyes, Feet + FVector(0, 0, 30), Solid, Ignore))
	{
		return false;
	}
	OutClearness = 1 - FMath::Clamp(Distance / Reach, 0.0, 1.0);
	return true;
}

void UNeonGuard::Sense(float DeltaTime)
{
	const ANeonCharacter* Player = ANeonCharacter::Get(this);
	bSees = false;
	if (!Player || !bWatches || IsDown())
	{
		return;
	}
	float Clearness = 0;
	bSees = IsInSight(*Player, Clearness);
	const FVector Feet = UNeonMissions::GetFeet(*Player);
	if (bSees)
	{
		const float SureSeconds = FMath::Lerp(Settings().SureSecondsFar, Settings().SureSecondsNear, FMath::Sqrt(Clearness)) * (Player->IsSneaking() ? 1.5f : 1);
		Suspicion = FMath::Min(1.0f, Suspicion + DeltaTime / SureSeconds);
		Clue = Feet;
	}
	else if (Mode != ENeonGuardMode::Hunt)
	{
		const double Distance = FVector::Dist(Feet, GetOwner()->GetActorLocation());
		// Noise makes a guard curious but never sure.
		if (Distance < Player->GetNoiseReach() * Senses && FMath::Abs(Feet.Z - GetOwner()->GetActorLocation().Z) < 500)
		{
			Suspicion = FMath::Max(Suspicion, FMath::Min(0.7f, Suspicion + DeltaTime * 0.45f));
			Clue = Feet;
		}
		else
		{
			Suspicion = FMath::Max(0.0f, Suspicion - DeltaTime * Settings().Forget);
		}
	}

	if (Mode == ENeonGuardMode::Patrol || Mode == ENeonGuardMode::Search || Mode == ENeonGuardMode::Rest)
	{
		if (Suspicion >= 1)
		{
			Exclaim({TEXT("You there! Stop!"), TEXT("Over here! Somebody's over here!"), TEXT("Hey! Hands where I can see them!")});
			Hunt();
			if (OnAlarm)
			{
				const TFunction<void()> Alarm = OnAlarm;
				Alarm();
			}
		}
		else if (Suspicion > 0.45f && FVector::Dist2D(Clue, SearchSpot) > 300)
		{
			if (Mode != ENeonGuardMode::Search)
			{
				Exclaim({TEXT("Hm? Who's there?"), TEXT("Did you hear that?"), TEXT("If that's a cat again, I quit."), TEXT("Hello? ...Hello?")});
			}
			Search(Clue);
		}
	}
}

void UNeonGuard::TickPatrol()
{
	// Four parts: look at the near end, walk out, look around at the far end, walk back.
	const float Now = FMath::Fmod(GetWorld()->GetTimeSeconds() + Offset, Period);
	const float Pause = Period * 0.1f;
	const float Walk = Period * 0.4f;
	const int32 Leg = Now < Pause ? 0 : Now < Pause + Walk ? 1 : Now < 2 * Pause + Walk ? 2 : 3;
	const FVector Here = GetOwner()->GetActorLocation();
	if (Leg == 0 || Leg == 2)
	{
		const FVector& End = Leg == 0 ? Route[0] : Route.Last();
		const FVector& Before = Leg == 0 ? Route[1] : Route.Last(1);
		if (FVector::Dist2D(Here, End) > 200)
		{
			Go(End, 170); // Late, for example after a search
		}
		else
		{
			Stand();
			LookAround(Here + (End - Before));
		}
	}
	else
	{
		// Where on the route somebody with an even pace is right now
		float Length = 0;
		for (int32 Index = 1; Index < Route.Num(); ++Index)
		{
			Length += FVector::Dist2D(Route[Index - 1], Route[Index]);
		}
		const float Share = (Now - (Leg == 1 ? Pause : 2 * Pause + Walk)) / Walk;
		const float Speed = FMath::Clamp(Length / Walk, 70.0f, 190.0f);
		float Ahead = (Leg == 1 ? Share : 1 - Share) * Length;
		int32 Next = Leg == 1 ? Route.Num() - 1 : 0;
		for (int32 Index = 1; Index < Route.Num(); ++Index)
		{
			const float Piece = FVector::Dist2D(Route[Index - 1], Route[Index]);
			if (Ahead <= Piece)
			{
				Next = Leg == 1 ? Index : Index - 1;
				break;
			}
			Ahead -= Piece;
		}
		Go(Route[Next], Speed);
	}
}

void UNeonGuard::TickSearch(float DeltaTime)
{
	SearchLeft -= bSees ? 0 : DeltaTime;
	SpotSeconds += DeltaTime;
	const FVector Here = GetOwner()->GetActorLocation();
	const bool bThere = FVector::Dist2D(Here, SearchSpot) < 130;
	if (!bThere && SpotSeconds < 7)
	{
		Go(SearchSpot, SearchSpeed);
	}
	else if (bThere && SpotSeconds < 7)
	{
		Stand();
		LookAround(Clue);
		if (LookSeconds < 0.3f && FMath::FRand() < 0.5f)
		{
			SpotSeconds = 7;
		}
	}
	else
	{
		// Somewhere else near the clue, but never through a wall
		SpotSeconds = 0;
		SearchSpot = Here;
		for (int32 Try = 0; Try < 6; ++Try)
		{
			const FVector Spot = Clue + FRotator(0, FMath::FRand() * 360, 0).Vector() * FMath::FRandRange(250.0f, 800.0f);
			if (IsFree(Here, Spot))
			{
				SearchSpot = Spot;
				break;
			}
		}
	}
	if (SearchLeft <= 0)
	{
		Suspicion = FMath::Min(Suspicion, 0.2f);
		SearchSpot = FVector::ZeroVector;
		Stand();
		Exclaim({TEXT("Nothing. As always."), TEXT("I need a job with a roof."), TEXT("Must have been the rain.")});
		Mode = Route.Num() > 1 ? ENeonGuardMode::Patrol : ENeonGuardMode::Rest;
	}
}

FVector UNeonGuard::FindWayToPlayer(const ANeonCharacter& Player) const
{
	const FVector Here = GetOwner()->GetActorLocation();
	const FVector Feet = UNeonMissions::GetFeet(Player);
	if (IsFree(Here, Feet))
	{
		return Feet;
	}
	const UNeonMissions* Missions = UNeonMissions::Get(this);
	const TArray<FVector> Trail = Missions ? Missions->GetTrail() : TArray<FVector>();
	// The newest place on the player's way that can be reached in a straight line
	for (int32 Index = Trail.Num() - 1; Index >= 0; Index -= 2)
	{
		if (FVector::DistSquared2D(Trail[Index], Here) < FMath::Square(3000.0) && IsFree(Here, Trail[Index]))
		{
			return Trail[Index];
		}
	}
	return Feet;
}

void UNeonGuard::TickHunt(float DeltaTime)
{
	ANeonCharacter* Player = ANeonCharacter::Get(this);
	if (!Player)
	{
		return;
	}
	const double Distance = GetDistanceToPlayer();
	BlindSeconds = bSees || Distance < 500 ? 0 : BlindSeconds + DeltaTime;
	if (BlindSeconds > GiveUpSeconds)
	{
		if (OnLost)
		{
			const TFunction<void()> Lost = OnLost;
			Lost();
		}
		if (Mode == ENeonGuardMode::Hunt)
		{
			Suspicion = 0.5f;
			Search(Clue, 260, 12);
		}
		return;
	}
	NextBlow -= DeltaTime;
	NextStep -= DeltaTime;
	if (!Player->IsDriving() && Distance < ArmLength)
	{
		Stand();
		GetPerson()->Face(UNeonMissions::GetFeet(*Player));
		if (NextBlow <= 0 && Blow > 0)
		{
			NextBlow = 1.15f;
			Player->Hurt(Blow, GetPlace());
			if (OnBlow)
			{
				const TFunction<void()> Hit = OnBlow;
				Hit();
			}
		}
	}
	else if (NextStep <= 0)
	{
		NextStep = Distance < 800 ? 0.12f : 0.3f;
		Go(FindWayToPlayer(*Player), RunSpeed);
	}
}

void UNeonGuard::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (IsDown())
	{
		bSees = false;
		bGoing = false;
		return;
	}
	LookSeconds -= DeltaTime;
	NextSense -= DeltaTime;
	SenseSeconds += DeltaTime;
	if (NextSense <= 0)
	{
		NextSense = SensePause;
		Sense(SenseSeconds);
		SenseSeconds = 0;
	}
	if (Lamp)
	{
		// The hand is never quite still.
		const double Time = GetWorld()->GetTimeSeconds() + Offset;
		Lamp->SetRelativeRotation(FRotator(-7 + FMath::Sin(Time * 1.7) * 2, FMath::Sin(Time * 0.9) * (Mode == ENeonGuardMode::Search ? 16 : 7), 0));
	}
	switch (Mode)
	{
	case ENeonGuardMode::Patrol:
		TickPatrol();
		break;
	case ENeonGuardMode::Search:
		TickSearch(DeltaTime);
		break;
	case ENeonGuardMode::Hunt:
		TickHunt(DeltaTime);
		break;
	default:
		break;
	}
}
