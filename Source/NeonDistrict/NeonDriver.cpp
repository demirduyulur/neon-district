#include "NeonDriver.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonCrowd.h"
#include "NeonTraffic.h"
#include "NeonVehicle.h"

static constexpr float CmPerKmh = 100 / 3.6f;
/** Between two points of the path */
static constexpr float Spacing = 200;

static FVector RightOf(const FVector& Forward)
{
	return FVector(-Forward.Y, Forward.X, 0).GetSafeNormal();
}

/** Radians from one direction to another, seen from above, positive to the right */
static float AngleTo(const FVector& From, const FVector& To)
{
	return static_cast<float>(FMath::Atan2(From.X * To.Y - From.Y * To.X, From.X * To.X + From.Y * To.Y));
}

static FVector Turn(const FVector& Direction, float Radians)
{
	return FQuat(FVector::UpVector, Radians).RotateVector(Direction);
}

// ---- What all drivers share ----

UNeonRoads* UNeonRoads::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UNeonRoads>() : nullptr;
}

bool UNeonRoads::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return Super::ShouldCreateSubsystem(Outer) && World && World->IsGameWorld();
}

void UNeonRoads::Prepare()
{
	const UNeonCity* City = UNeonCity::Get(this);
	if (bPrepared || !City || !City->IsReady())
	{
		return;
	}
	bPrepared = true;
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	const int32 Count = Lanes.Num();

	// The largest set of lanes where every lane leads to every other one
	TArray<TArray<int32>> After;
	TArray<TArray<int32>> Before;
	After.SetNum(Count);
	Before.SetNum(Count);
	for (const FNeonLane& Lane : Lanes)
	{
		After[Lane.Id] = Lane.Next;
		for (const int32 Beside : {Lane.Left, Lane.Right})
		{
			if (Lanes.IsValidIndex(Beside))
			{
				After[Lane.Id].Add(Beside);
			}
		}
		for (const int32 Next : After[Lane.Id])
		{
			Before[Next].Add(Lane.Id);
		}
	}
	const auto Flood = [Count](int32 Seed, const TArray<TArray<int32>>& Ways)
	{
		TBitArray<> Reached(false, Count);
		TArray<int32> Open = {Seed};
		Reached[Seed] = true;
		while (Open.Num() > 0)
		{
			for (const int32 Next : Ways[Open.Pop(EAllowShrinking::No)])
			{
				if (!Reached[Next])
				{
					Reached[Next] = true;
					Open.Add(Next);
				}
			}
		}
		return Reached;
	};
	Loops.Init(false, Count);
	TBitArray<> Done(false, Count);
	for (int32 Seed = 0; Seed < Count && Loops.CountSetBits() < Count / 2; ++Seed)
	{
		if (!Done[Seed])
		{
			TBitArray<> Both = Flood(Seed, After);
			Both.CombineWithBitwiseAND(Flood(Seed, Before), EBitwiseOperatorFlags::MaintainSize);
			Done.CombineWithBitwiseOR(Both, EBitwiseOperatorFlags::MaintainSize);
			if (Both.CountSetBits() > Loops.CountSetBits())
			{
				Loops = Both;
			}
		}
	}

	Sides.SetNum(Count);
	for (const FNeonLane& Lane : Lanes)
	{
		FNeonLaneSides& Free = Sides[Lane.Id];
		Free.Left = Free.OwnRight = Free.Right = Lane.Width / 2;
		if (Lane.bTurn)
		{
			// Crossings are wider than their lanes.
			Free.Left += 60;
			Free.OwnRight += 100;
			Free.Right += 200;
			continue;
		}
		int32 Last = Lane.Id;
		for (int32 Beside = Lane.Left, Guard = 0; Lanes.IsValidIndex(Beside) && Guard < 6; Beside = Lanes[Beside].Left, ++Guard)
		{
			Free.Left += Lanes[Beside].Width;
		}
		for (int32 Beside = Lane.Right, Guard = 0; Lanes.IsValidIndex(Beside) && Guard < 6; Beside = Lanes[Beside].Right, ++Guard)
		{
			Free.OwnRight += Lanes[Beside].Width;
			Last = Beside;
		}
		Free.Right = Free.OwnRight;

		// Cars drive on the left, so lanes of the other direction are on the right.
		FVector Direction;
		const FVector Middle = City->GetLanePoint(Last, Lanes[Last].Length / 2, &Direction);
		const FVector Back = -Direction;
		float OnOther = 0;
		const int32 Opposite = City->FindLane(Middle + RightOf(Direction) * Lanes[Last].Width, OnOther, &Back, 250);
		if (Lanes.IsValidIndex(Opposite))
		{
			FVector OtherWay;
			City->GetLanePoint(Opposite, OnOther, &OtherWay);
			if ((OtherWay | Back) > 0.85)
			{
				for (int32 Beside = Opposite, Guard = 0; Lanes.IsValidIndex(Beside) && Guard < 6; Beside = Lanes[Beside].Left, ++Guard)
				{
					Free.Right += Lanes[Beside].Width;
				}
			}
		}
	}
}

const FNeonLaneSides& UNeonRoads::GetSides(int32 Lane)
{
	Prepare();
	static const FNeonLaneSides Usual;
	return Sides.IsValidIndex(Lane) ? Sides[Lane] : Usual;
}

bool UNeonRoads::IsLoop(int32 Lane)
{
	Prepare();
	return Loops.IsValidIndex(Lane) && Loops[Lane];
}

const TArray<FNeonMover>& UNeonRoads::GetMovers()
{
	const double Time = GetWorld()->GetTimeSeconds();
	if (MoversAt >= 0 && Time - MoversAt < 0.1)
	{
		return Movers;
	}
	MoversAt = Time;
	Movers.Reset();
	const auto Add = [this](const AActor& Actor, const FVector& Velocity) -> FNeonMover&
	{
		FNeonMover& Mover = Movers.AddDefaulted_GetRef();
		Mover.Actor = &Actor;
		Mover.At = Actor.GetActorLocation();
		Mover.Forward = Actor.GetActorForwardVector();
		Mover.Velocity = Velocity;
		return Mover;
	};
	const auto SetSize = [](FNeonMover& Mover, const FNeonVehicleKind& Kind)
	{
		Mover.HalfLength = Kind.Outside.GetExtent().X;
		Mover.HalfWidth = Kind.Outside.GetExtent().Y;
	};
	for (TActorIterator<ANeonTrafficCar> It(GetWorld()); It; ++It)
	{
		if (!It->IsHidden())
		{
			const FVector Velocity = It->GetVelocity();
			SetSize(Add(**It, Velocity.IsNearlyZero(5) ? It->GetActorForwardVector() * It->Speed : Velocity), ANeonVehicle::FindKind(It->Kind));
		}
	}
	for (TActorIterator<ANeonVehicle> It(GetWorld()); It; ++It)
	{
		if (!It->IsHidden())
		{
			SetSize(Add(**It, It->GetVelocity()), It->GetKind());
		}
	}
	const auto AddPerson = [&Add](const AActor& Person)
	{
		FNeonMover& Mover = Add(Person, Person.GetVelocity());
		Mover.HalfLength = Mover.HalfWidth = 35;
		Mover.bPerson = true;
	};
	for (TActorIterator<ANeonPedestrian> It(GetWorld()); It; ++It)
	{
		if (!It->IsHidden())
		{
			AddPerson(**It);
		}
	}
	const ANeonCharacter* Player = ANeonCharacter::Get(this);
	if (Player && !Player->IsDriving())
	{
		AddPerson(*Player);
	}
	return Movers;
}

bool UNeonRoads::IsInView(const FVector& At) const
{
	const APlayerController* Player = GetWorld()->GetFirstPlayerController();
	if (!Player)
	{
		return false;
	}
	FVector Eye;
	FRotator Look;
	Player->GetPlayerViewPoint(Eye, Look);
	const FVector Way = At + FVector(0, 0, 90) - Eye;
	const double Distance = Way.Size();
	if (Distance > 30000)
	{
		return false;
	}
	// Somewhat more than the picture shows, because the player can turn quickly.
	const float HalfView = FMath::DegreesToRadians((Player->PlayerCameraManager ? Player->PlayerCameraManager->GetFOVAngle() : 90) / 2 + 12);
	if (Distance > 1500 && (Way / Distance | Look.Vector()) < FMath::Cos(HalfView))
	{
		return false;
	}
	FCollisionQueryParams Ignore(SCENE_QUERY_STAT(NeonInView), false);
	return !GetWorld()->LineTraceTestByObjectType(Eye, At + FVector(0, 0, 90), FCollisionObjectQueryParams(ECC_WorldStatic), Ignore);
}

// ---- Orders ----

UNeonDriver::UNeonDriver()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

UNeonDriver* UNeonDriver::Attach(AActor* Car)
{
	if (!Car)
	{
		return nullptr;
	}
	UNeonDriver* Driver = Car->FindComponentByClass<UNeonDriver>();
	if (!Driver)
	{
		Driver = NewObject<UNeonDriver>(Car);
		Driver->RegisterComponent();
	}
	return Driver;
}

void UNeonDriver::Begin(ENeonDrive NewDrive)
{
	City = UNeonCity::Get(this);
	Roads = UNeonRoads::Get(this);
	if (Random.GetInitialSeed() == 0)
	{
		Random.Initialize(GetTypeHash(GetOwner() ? GetOwner()->GetFName() : NAME_None) + 1);
	}
	Drive = NewDrive;
	bArrived = false;
	bDirect = false;
	bTurning = false;
	BackUntil = 0;
	StuckCount = 0;
	StillFor = 0;
	WaitedBehind = 0;
	HopelessSince = -1;
	NextPlan = 0;
	Route.Reset();
	Path.Reset();
	Other = nullptr;
}

void UNeonDriver::Cruise(float SpeedShare)
{
	if (Drive != ENeonDrive::Cruise)
	{
		Begin(ENeonDrive::Cruise);
	}
	Hurry = SpeedShare;
	bLights = true;
	Skill = FMath::Clamp(0.15f + (SpeedShare - 0.8f) * 0.5f, 0.1f, 0.8f);
}

void UNeonDriver::DriveTo(const FVector& NewGoal, float SpeedShare, bool bObeyLights)
{
	if (Drive != ENeonDrive::Goto || !Goal.Equals(NewGoal, 100))
	{
		Begin(ENeonDrive::Goto);
		Goal = NewGoal;
		GoalLane = City && City->IsReady() ? City->FindLane(Goal, GoalAlong, nullptr, 6000) : INDEX_NONE;
	}
	Hurry = SpeedShare;
	bLights = bObeyLights;
	Skill = FMath::Clamp(0.2f + (SpeedShare - 0.8f) * 0.5f, 0.1f, 0.9f);
}

void UNeonDriver::Chase(AActor* Target, float NewSkill)
{
	if (Drive != ENeonDrive::Chase || Other != Target)
	{
		Begin(ENeonDrive::Chase);
		Other = Target;
		Style = NewSkill < 0.35f ? ENeonChaseStyle::Follow : ENeonChaseStyle::Ram;
	}
	Skill = FMath::Clamp(NewSkill, 0.0f, 1.0f);
	Hurry = 1;
	bLights = false;
}

void UNeonDriver::Flee(AActor* Pursuer, float NewSkill)
{
	if (Drive != ENeonDrive::Flee || Other != Pursuer)
	{
		Begin(ENeonDrive::Flee);
		Other = Pursuer;
	}
	Skill = FMath::Clamp(NewSkill, 0.0f, 1.0f);
	Hurry = 1;
	bLights = false;
}

void UNeonDriver::Stop()
{
	Begin(ENeonDrive::Stand);
}

float UNeonDriver::GetWayLeft() const
{
	if ((Drive != ENeonDrive::Goto && Drive != ENeonDrive::Chase) || !City || !Route.IsValidIndex(Step))
	{
		return 0;
	}
	float Way = GoalAlong - Along;
	for (int32 Index = Step; Index + 1 < Route.Num(); ++Index)
	{
		Way += IsSideStep(Index) ? 0 : City->GetLanes()[Route[Index]].Length;
	}
	return FMath::Max(Way, 0.0f);
}

// ---- The way over the lanes ----

bool UNeonDriver::IsSideStep(int32 Index) const
{
	if (!Route.IsValidIndex(Index) || !Route.IsValidIndex(Index + 1))
	{
		return false;
	}
	const FNeonLane& Lane = City->GetLanes()[Route[Index]];
	return !Lane.Next.Contains(Route[Index + 1]);
}

float UNeonDriver::Project(int32 LaneId, const FVector& At, float From, float To, float& OutAlong) const
{
	const FNeonLane& Lane = City->GetLanes()[LaneId];
	double BestDistance = BIG_NUMBER;
	float Lateral = 0;
	OutAlong = 0;
	for (int32 Piece = 0; Piece + 1 < Lane.Points.Num(); ++Piece)
	{
		if (Lane.Along[Piece + 1] < From || Lane.Along[Piece] > To)
		{
			continue;
		}
		const FVector Point = FMath::ClosestPointOnSegment(At, Lane.Points[Piece], Lane.Points[Piece + 1]);
		const double Distance = FVector::DistSquared2D(At, Point);
		if (Distance < BestDistance)
		{
			BestDistance = Distance;
			OutAlong = Lane.Along[Piece] + FVector::Dist(Lane.Points[Piece], Point);
			Lateral = (At - Point) | RightOf(Lane.Points[Piece + 1] - Lane.Points[Piece]);
			// Beyond the ends the sideways part alone would be too small.
			const float Whole = FMath::Sqrt(Distance);
			Lateral = FMath::Abs(Lateral) < Whole * 0.7f ? (Lateral < 0 ? -Whole : Whole) : Lateral;
		}
	}
	return Lateral;
}

TArray<int32> UNeonDriver::FindWay(int32 From, float FromAlong, int32 To, float ToAlong, float& OutLength) const
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	OutLength = BIG_NUMBER;
	TArray<int32> Way;
	if (From == To && ToAlong > FromAlong - 200)
	{
		OutLength = FMath::Max(ToAlong - FromAlong, 0.0f);
		return {From};
	}
	if (From == To)
	{
		// The goal is behind on the same lane: once around the block
		for (const int32 Next : Lanes[From].Next)
		{
			float Rest = 0;
			TArray<int32> Tail = FindWay(Next, 0, To, ToAlong, Rest);
			if (Tail.Num() > 0 && Rest + Lanes[From].Length - FromAlong < OutLength)
			{
				OutLength = Rest + Lanes[From].Length - FromAlong;
				Way = {From};
				Way.Append(Tail);
			}
		}
		return Way;
	}
	Way = City->FindRoute(From, To);
	if (Way.Num() > 0)
	{
		OutLength = ToAlong - FromAlong;
		for (int32 Index = 0; Index + 1 < Way.Num(); ++Index)
		{
			OutLength += Lanes[Way[Index]].Next.Contains(Way[Index + 1]) ? Lanes[Way[Index]].Length : 300;
		}
		OutLength = FMath::Max(OutLength, 0.0f);
	}
	return Way;
}

bool UNeonDriver::PlanRoute()
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	float Here = 0;
	const int32 Mine = City->FindLane(Me.At, Here, &Me.Forward, 5000);
	if (Mine == INDEX_NONE)
	{
		Route.Reset();
		return false;
	}

	TArray<int32> Best = {Mine};
	float Start = Here;
	int32 Target = Drive == ENeonDrive::Goto ? GoalLane : INDEX_NONE;
	if (Drive == ENeonDrive::Chase)
	{
		// Where the target will be when this car gets there, but not too far away because nobody can know that
		const float Lead = FMath::Clamp(FVector::Dist2D(Me.At, OtherAt) / 1800, 0.0f, 2.5f);
		const bool bMoving = OtherVelocity.SizeSquared2D() > FMath::Square(300.0);
		Target = City->FindLane(OtherAt + OtherVelocity * Lead, GoalAlong, bMoving ? &OtherVelocity : nullptr, 9000);
		GoalLane = Target;
	}
	if (Target != INDEX_NONE)
	{
		float Length = 0;
		Best = FindWay(Mine, Here, Target, GoalAlong, Length);
		// Turning round can be much shorter than once around the block.
		const FVector Back = -Me.Forward;
		float OnBack = 0;
		const int32 Opposite = City->FindLane(Me.At, OnBack, &Back, 1300);
		FVector Direction = Me.Forward;
		if (Opposite != INDEX_NONE)
		{
			City->GetLanePoint(Opposite, OnBack, &Direction);
		}
		if ((Direction | Me.Forward) < -0.3)
		{
			float Turned = 0;
			TArray<int32> Way = FindWay(Opposite, OnBack, Target, GoalAlong, Turned);
			const float Price = Drive == ENeonDrive::Chase ? 3500 : 20000;
			if (Way.Num() > 0 && Turned + Price < Length)
			{
				Best = MoveTemp(Way);
				Start = OnBack;
			}
		}
		if (Best.IsEmpty())
		{
			Best = {Mine};
		}
	}

	const FVector Before = Route.IsValidIndex(Step) ? City->GetLanePoint(Route[Step], Along) : Me.At;
	const bool bSame = Route.IsValidIndex(Step) && Route[Step] == Best[0];
	Route = MoveTemp(Best);
	Step = 0;
	Along = Start;
	if (!bSame)
	{
		FVector Direction;
		const FVector At = City->GetLanePoint(Route[0], Along, &Direction);
		Side = FMath::Clamp(static_cast<float>((Me.At - At) | RightOf(Direction)), -400.0f, 400.0f);
	}
	return true;
}

bool UNeonDriver::TrackRoute()
{
	if (!Route.IsValidIndex(Step))
	{
		return false;
	}
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	for (int32 Guard = 0; Guard < 8; ++Guard)
	{
		float NewAlong = 0;
		const float Lateral = Project(Route[Step], Me.At, Along - 400, Along + 2500, NewAlong);
		Along = NewAlong;
		Report.OffLane = Lateral;
		if (!Route.IsValidIndex(Step + 1))
		{
			break;
		}
		const FNeonLane& Lane = Lanes[Route[Step]];
		if (IsSideStep(Step))
		{
			// Changing lanes only means to follow the other one: the car is then beside its path and comes over.
			float Beside = 0;
			Project(Route[Step + 1], Me.At, -BIG_NUMBER, BIG_NUMBER, Beside);
			if ((Beside > 1 && Beside < Lanes[Route[Step + 1]].Length - 1) || Along > Lane.Length - 200)
			{
				FVector Direction;
				const FVector Old = City->GetLanePoint(Route[Step], Along);
				const FVector New = City->GetLanePoint(Route[Step + 1], Beside, &Direction);
				Side += (Old - New) | RightOf(Direction);
				Along = Beside;
				++Step;
				continue;
			}
			break;
		}
		float OnNext = 0;
		const float NextLateral = Project(Route[Step + 1], Me.At, 0, 2500, OnNext);
		if (Along >= Lane.Length - 1 || (OnNext > 60 && FMath::Abs(NextLateral) < FMath::Abs(Lateral) - 10))
		{
			++Step;
			Along = OnNext;
			continue;
		}
		break;
	}
	// Two lanes behind the car are enough.
	while (Step > 2)
	{
		Visited.Add(Route[0]);
		Route.RemoveAt(0);
		--Step;
	}
	if (Visited.Num() > 40)
	{
		Visited.RemoveAt(0, 20);
	}
	return FMath::Abs(Report.OffLane) < 1500;
}

float UNeonDriver::RateEscape(int32 LaneId, int32 Depth) const
{
	// How far away from the pursuer this way leads within the next lanes
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	const FNeonLane& Lane = Lanes[LaneId];
	const float Gain = FVector::Dist2D(Lane.Points.Last(), OtherAt) - FVector::Dist2D(Lane.Points[0], OtherAt);
	const bool bThroughThem = FMath::PointDistToSegment(OtherAt, Lane.Points[0], Lane.Points.Last()) < 1200;
	float Best = Lane.Next.IsEmpty() ? -20000 : -BIG_NUMBER;
	for (const int32 Next : Lane.Next)
	{
		Best = FMath::Max(Best, Depth > 0 ? RateEscape(Next, Depth - 1) : 0);
	}
	return Gain + Lane.Speed * 1.5f + Best * 0.8f - (bThroughThem ? 15000 : 0);
}

int32 UNeonDriver::PickNext(int32 LaneId)
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	const FNeonLane& Lane = Lanes[LaneId];
	int32 Best = INDEX_NONE;
	float BestScore = -BIG_NUMBER;
	const auto Rate = [&](int32 Next, float Score)
	{
		Score += Roads->IsLoop(Next) ? 0 : -100000;
		if (Drive == ENeonDrive::Flee && Other.IsValid())
		{
			Score += RateEscape(Next, 3) + Random.FRandRange(0, 1500);
		}
		else
		{
			// Somewhere new, more often straight on than around a corner
			const int32 Seen = Visited.FindLast(Next);
			Score += Random.FRandRange(0, 100) + (Lanes[Next].bTurn ? 0 : 15) - (Seen == INDEX_NONE ? 0 : 60);
		}
		if (Score > BestScore)
		{
			BestScore = Score;
			Best = Next;
		}
	};
	for (const int32 Next : Lane.Next)
	{
		Rate(Next, 0);
	}
	if (Best == INDEX_NONE || !Roads->IsLoop(Best))
	{
		for (const int32 Beside : {Lane.Left, Lane.Right})
		{
			if (Lanes.IsValidIndex(Beside) && Beside != LaneId && !Route.Contains(Beside))
			{
				Rate(Beside, -500);
			}
		}
	}
	return Best;
}

void UNeonDriver::ExtendRoute(float Reach)
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	float Ahead = -Along;
	for (int32 Index = Step; Index < Route.Num(); ++Index)
	{
		Ahead += IsSideStep(Index) ? 0 : Lanes[Route[Index]].Length;
	}
	for (int32 Guard = 0; Ahead < Reach && Guard < 30; ++Guard)
	{
		const int32 Next = PickNext(Route.Last());
		if (Next == INDEX_NONE)
		{
			break;
		}
		Ahead += Lanes[Route.Last()].Next.Contains(Next) ? Lanes[Next].Length : 0;
		Route.Add(Next);
	}
}

float UNeonDriver::GetLaneSpeed(const FNeonLane& Lane) const
{
	const UNeonDriverSettings& Settings = *GetDefault<UNeonDriverSettings>();
	if (Drive == ENeonDrive::Cruise || Drive == ENeonDrive::Goto)
	{
		return Lane.Speed * Hurry;
	}
	const float Usual = FMath::Max(Lane.Speed, 700.0f) * Mix(Settings.ChaseHurryLow, Settings.ChaseHurryHigh);
	float Top = Mix(Settings.ChaseSpeedLow, Settings.ChaseSpeedHigh) * CmPerKmh;
	if (Drive == ENeonDrive::Flee)
	{
		// A chase is only exciting while both see each other.
		const float Gap = Other.IsValid() ? FVector::Dist2D(Me.At, OtherAt) : Settings.FleeFarAway;
		Top *= FMath::GetMappedRangeValueClamped(FVector2f(1500, Settings.FleeFarAway), FVector2f(Settings.FleeHurryNear, Settings.FleeHurryFar), Gap);
	}
	return FMath::Min(Usual, Top);
}

void UNeonDriver::BuildPath()
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	const UNeonDriverSettings& Settings = *GetDefault<UNeonDriverSettings>();
	const float Reach = FMath::Clamp(FMath::Max(Me.Speed, 0.0f) * 2.6f + 2600, 3000.0f, 9500.0f);
	const float Braking = Mix(Settings.BrakingLow, Settings.BrakingHigh);
	Path.Reset();

	// It begins behind the car, so that smoothing doesn't move it where the car is now.
	int32 Index = Step;
	float At = Along - 1600;
	while (At < 0 && Index > 0 && !IsSideStep(Index - 1))
	{
		--Index;
		At += Lanes[Route[Index]].Length;
	}
	PathBehind = 1600;
	if (At < 0)
	{
		PathBehind += At;
		At = 0;
	}

	const bool bHasGoal = Drive == ENeonDrive::Goto || (Drive == ENeonDrive::Chase && bOtherOnFoot);
	FVector Shift = FVector::ZeroVector;
	float ShiftLeft = 0;
	float ShiftLength = 1;
	float StopAt = BIG_NUMBER;
	float Way = -PathBehind;
	bool bEnd = false;
	while (Way < Reach && !bEnd)
	{
		const FNeonLane& Lane = Lanes[Route[Index]];
		FPathPoint& Point = Path.AddDefaulted_GetRef();
		Point.At = City->GetLanePoint(Route[Index], At, &Point.Direction);
		if (ShiftLeft > 0)
		{
			Point.At += Shift * FMath::SmoothStep(0.0f, 1.0f, ShiftLeft / ShiftLength);
			ShiftLeft -= Spacing;
		}
		Point.Speed = GetLaneSpeed(Lane);
		Point.Sides = Roads->GetSides(Route[Index]);
		if (bHasGoal && Index == Route.Num() - 1 && At + Spacing > GoalAlong)
		{
			StopAt = Way + GoalAlong - At;
			break;
		}

		At += Spacing;
		Way += Spacing;
		while (At > Lanes[Route[Index]].Length)
		{
			const FNeonLane& Old = Lanes[Route[Index]];
			const float LaneEnd = Way - (At - Old.Length);
			if (bLights && Old.Signal != INDEX_NONE && LaneEnd > 0)
			{
				const ENeonLight Light = City->GetLight(Old.Signal);
				const float Line = LaneEnd - Me.HalfLength - 90;
				// Who can't stop anymore drives through the yellow light.
				const bool bCanStop = Line > FMath::Square(FMath::Max(Me.Speed, 0.0f)) / (2 * Braking * 1.4f);
				if ((Light == ENeonLight::Red && Line > -150) || (Light == ENeonLight::Yellow && bCanStop))
				{
					StopAt = FMath::Max(Line, 0.0f);
					bEnd = true;
					break;
				}
			}
			if (!Route.IsValidIndex(Index + 1))
			{
				// A dead end. Only a chase goes on without lanes.
				if (Drive != ENeonDrive::Chase || bOtherOnFoot)
				{
					StopAt = LaneEnd - Me.HalfLength;
				}
				bEnd = true;
				break;
			}
			At -= Old.Length;
			if (IsSideStep(Index))
			{
				At = 0;
			}
			++Index;
			if (IsSideStep(Index))
			{
				// The change to the lane beside begins at once.
				const FVector Before = City->GetLanePoint(Route[Index], At);
				float Beside = 0;
				Project(Route[Index + 1], Before, -BIG_NUMBER, BIG_NUMBER, Beside);
				++Index;
				At = Beside;
				Shift = Before - City->GetLanePoint(Route[Index], At);
				ShiftLength = FMath::Clamp(FMath::Max(Me.Speed, 0.0f) * 1.6f, 1500.0f, 3500.0f);
				ShiftLeft = ShiftLength;
			}
		}
	}
	const int32 Count = Path.Num();
	if (Count < 3)
	{
		return;
	}

	// Real drivers cut corners, on the left only until the curb.
	TArray<FVector, TInlineAllocator<80>> Smooth;
	for (const FPathPoint& Point : Path)
	{
		Smooth.Add(Point.At);
	}
	for (int32 Round = FMath::RoundToInt32(Mix(3, 14)); Round > 0; --Round)
	{
		FVector Before = Smooth[0];
		for (int32 Each = 1; Each + 1 < Count; ++Each)
		{
			const FVector Old = Smooth[Each];
			Smooth[Each] = Old * 0.5 + (Before + Smooth[Each + 1]) * 0.25;
			Before = Old;
		}
	}
	for (int32 Each = 0; Each < Count; ++Each)
	{
		FPathPoint& Point = Path[Each];
		const FVector Right = RightOf(Point.Direction);
		const float RoomLeft = FMath::Max(0.0f, Point.Sides.Left - Me.HalfWidth - 25);
		const float RoomRight = FMath::Max(0.0f, FMath::Min(Point.Sides.OwnRight + 60, 330.0f) - Me.HalfWidth - 25);
		Point.At += Right * FMath::Clamp(static_cast<float>((Smooth[Each] - Point.At) | Right), -RoomLeft, RoomRight);
	}

	// Curves limit the speed, and so does the braking way before them.
	const float Grip = Mix(Settings.CurveGripLow, Settings.CurveGripHigh);
	for (int32 Each = 0; Each < Count; ++Each)
	{
		const int32 From = FMath::Max(Each - 2, 0);
		const int32 To = FMath::Min(Each + 2, Count - 1);
		const FVector In = Path[FMath::Min(From + 1, Count - 1)].At - Path[From].At;
		const FVector OutOf = Path[To].At - Path[FMath::Max(To - 1, 0)].At;
		const float Length = FMath::Max((To - From - 1) * Spacing, Spacing);
		const float Curve = FMath::Abs(AngleTo(In, OutOf)) / Length;
		if (Curve > 0.00002f)
		{
			Path[Each].Speed = FMath::Min(Path[Each].Speed, FMath::Sqrt(Grip / Curve));
		}
		const float Left = StopAt - (Each * Spacing - PathBehind);
		if (StopAt < BIG_NUMBER / 2)
		{
			Path[Each].Speed = FMath::Min(Path[Each].Speed, FMath::Sqrt(2 * Braking * 0.7f * FMath::Max(Left, 0.0f)));
		}
	}
	for (int32 Each = Count - 2; Each >= 0; --Each)
	{
		Path[Each].Speed = FMath::Min(Path[Each].Speed, FMath::Sqrt(FMath::Square(Path[Each + 1].Speed) + 2 * Braking * Spacing));
	}
}

FVector UNeonDriver::GetPathPoint(float Ahead, FVector* OutDirection) const
{
	const float Place = FMath::Clamp((Ahead + PathBehind) / Spacing, 0.0f, Path.Num() - 1.001f);
	const int32 Index = FMath::FloorToInt32(Place);
	const FPathPoint& A = Path[Index];
	const FPathPoint& B = Path[FMath::Min(Index + 1, Path.Num() - 1)];
	const FVector Direction = (B.At - A.At).GetSafeNormal2D(1e-4, A.Direction);
	if (OutDirection)
	{
		*OutDirection = Direction;
	}
	return FMath::Lerp(A.At, B.At, static_cast<double>(Place - Index));
}

float UNeonDriver::GetPlannedSpeed() const
{
	// A moment ahead, because pedals need time
	const float Ahead = FMath::Max(Me.Speed, 0.0f) * 0.15f;
	const float Place = FMath::Clamp((Ahead + PathBehind) / Spacing, 0.0f, Path.Num() - 1.001f);
	const int32 Index = FMath::FloorToInt32(Place);
	return FMath::Min(FMath::Lerp(Path[Index].Speed, Path[FMath::Min(Index + 1, Path.Num() - 1)].Speed, Place - Index), TrafficSpeed);
}

// ---- Others on the road ----

void UNeonDriver::ChooseSide()
{
	struct FOther
	{
		float Ahead;
		float Right;
		float AheadSpeed;
		float RightSpeed;
		float HalfAhead;
		float HalfRight;
		bool bPerson;
	};
	const UNeonDriverSettings& Settings = *GetDefault<UNeonDriverSettings>();
	const bool bCalm = Drive == ENeonDrive::Cruise || Drive == ENeonDrive::Goto;
	const float Speed = FMath::Max(Me.Speed, 0.0f);
	const float Reach = FMath::Min(Path.Num() * Spacing - PathBehind, Speed * 3 + 1500);
	const AActor* Target = Other.Get();
	if (const ANeonCharacter* Person = Cast<ANeonCharacter>(Target); Person && Person->GetVehicle())
	{
		Target = Person->GetVehicle();
	}

	// Everybody near the way, measured along it and to its right
	TArray<FOther, TInlineAllocator<32>> Others;
	for (const FNeonMover& Mover : Roads->GetMovers())
	{
		const FVector Way = Mover.At - Me.At;
		if (Mover.Actor == GetOwner() || (Drive == ENeonDrive::Chase && Mover.Actor == Target && !bOtherOnFoot)
			|| Way.SizeSquared2D() > FMath::Square(Reach + 600) || FMath::Abs(Way.Z) > 500 || Others.Num() >= 32)
		{
			continue;
		}
		int32 Nearest = 0;
		double NearestDistance = BIG_NUMBER;
		for (int32 Index = 0; Index < Path.Num(); ++Index)
		{
			const double Distance = FVector::DistSquared2D(Path[Index].At, Mover.At);
			if (Distance < NearestDistance)
			{
				NearestDistance = Distance;
				Nearest = Index;
			}
		}
		const FVector Direction = Path[Nearest].Direction;
		const FVector Right = RightOf(Direction);
		const FVector From = Mover.At - Path[Nearest].At;
		FOther Each;
		Each.Ahead = Nearest * Spacing - PathBehind + (From | Direction);
		Each.Right = From | Right;
		Each.AheadSpeed = Mover.Velocity | Direction;
		Each.RightSpeed = Mover.Velocity | Right;
		const float Cos = FMath::Abs(Mover.Forward | Direction);
		const float Sin = FMath::Abs(Mover.Forward | Right);
		Each.HalfAhead = Mover.HalfLength * Cos + Mover.HalfWidth * Sin;
		Each.HalfRight = Mover.HalfLength * Sin + Mover.HalfWidth * Cos;
		Each.bPerson = Mover.bPerson;
		if (Each.Ahead + Each.HalfAhead > -Me.HalfLength && FMath::Abs(Each.Right) < 1100)
		{
			Others.Add(Each);
		}
	}

	const float Planned = FMath::Max(FMath::Min(Speed + 300, GetPlannedSpeed() + 100), 400.0f);
	const float SideSpeed = 130 + Speed * Mix(0.1f, 0.22f);
	const auto Hits = [&](const FOther& Each, float Time, float At, float Margin)
	{
		const float Ahead = Each.Ahead + Each.AheadSpeed * Time - Planned * Time;
		const float Right = Each.Right + Each.RightSpeed * Time - At;
		return FMath::Abs(Ahead) < Me.HalfLength + Each.HalfAhead + 50 && FMath::Abs(Right) < Me.HalfWidth + Each.HalfRight + Margin;
	};

	const FNeonLaneSides& Sides = Path[FMath::Clamp(FMath::RoundToInt32((PathBehind + Speed * 0.7f) / Spacing), 0, Path.Num() - 1)].Sides;
	// Calm drivers only leave their lane when something has been standing in the way for some time.
	const bool bMayPass = !bCalm || WaitedBehind > 4;
	const float Left = -(bMayPass ? Sides.Left : 150) + Me.HalfWidth + 10;
	const float Right = (bMayPass ? Sides.Right : 150) - Me.HalfWidth - 10;
	float Best = 0;
	float BestCost = BIG_NUMBER;
	for (int32 Try = -6; Try <= 6; ++Try)
	{
		const float At = Try * 95;
		if (Try != 0 && (At < Left || At > Right))
		{
			continue;
		}
		float Cost = FMath::Abs(At) / 350 + FMath::Abs(At - SideWanted) / 400;
		Cost += At + Me.HalfWidth > Sides.OwnRight + 20 ? (bCalm ? 2.0f : 0.7f) : 0;
		float Crash = 0;
		for (const FOther& Each : Others)
		{
			for (float Time = 0; Time <= 3; Time += 0.2f)
			{
				const float Now_ = Side + FMath::Clamp(At - Side, -SideSpeed * Time, SideSpeed * Time);
				if (Hits(Each, Time, Now_, Each.bPerson ? 60 : 25))
				{
					Crash = FMath::Max(Crash, (Each.bPerson ? 9 : 6) * (1.2f - Time / 3));
					break;
				}
			}
		}
		Cost += Crash;
		if (Cost < BestCost)
		{
			BestCost = Cost;
			Best = At;
		}
	}
	SideWanted = Best;

	// Behind whoever is still in the way, the car brakes.
	const float Braking = Mix(Settings.BrakingLow, Settings.BrakingHigh);
	const float KeepAway = Mix(300, 120);
	TrafficSpeed = BIG_NUMBER;
	bool bBehindSomebody = false;
	for (const FOther& Each : Others)
	{
		const float Gap = Each.Ahead - Each.HalfAhead - Me.HalfLength;
		if (Each.Ahead < 0 || Gap > Reach)
		{
			continue;
		}
		const float Time = FMath::Clamp(FMath::Max(Gap, 0.0f) / FMath::Max(Speed - Each.AheadSpeed, 300.0f), 0.0f, 3.0f);
		const float Later = Side + FMath::Clamp(SideWanted - Side, -SideSpeed * Time, SideSpeed * Time);
		const float TheirPlace = Each.Right + Each.RightSpeed * Time;
		const float Need = Me.HalfWidth + Each.HalfRight + (Each.bPerson ? 45 : 12);
		if (FMath::Abs(TheirPlace - Later) < Need || (Gap < 250 && FMath::Abs(Each.Right - Side) < Need - 10))
		{
			const float Their = FMath::Max(Each.AheadSpeed, 0.0f);
			const float Room = FMath::Max(Gap - (Each.bPerson ? 250 : KeepAway), 0.0f);
			TrafficSpeed = FMath::Min(TrafficSpeed, FMath::Sqrt(Their * Their + 2 * Braking * Room));
			bBehindSomebody |= !Each.bPerson && Their < 100 && Gap < 1200;
		}
	}
	// At a red light everybody waits, so that doesn't count.
	const FNeonLane& Lane = City->GetLanes()[Route[Step]];
	const bool bRedLight = Lane.Signal != INDEX_NONE && City->GetLight(Lane.Signal) != ENeonLight::Green && Lane.Length - Along < 5000;
	WaitedBehind = bBehindSomebody && !bRedLight ? WaitedBehind + 0.1f : FMath::Max(0.0f, WaitedBehind - 0.05f);
}

// ---- Hands and feet ----

void UNeonDriver::SteerTo(const FVector& Aim, FNeonCarControls& Out)
{
	const FVector Rear = Me.At - Me.Forward * (Me.WheelBase / 2);
	const FVector Way = Aim - Rear;
	const float Distance = FMath::Max(static_cast<float>(Way.Size2D()), 250.0f);
	const float Angle = AngleTo(Me.Forward, Way);
	// The circle that leads from the rear axle through the aim
	const float Curve = (FMath::Abs(Angle) > UE_HALF_PI ? FMath::Sign(Angle) : FMath::Sin(Angle)) * 2 / Distance;
	// On wet roads a car turns less than its wheels, so the driver watches how much it really turns.
	const float Real = FMath::Abs(Me.Speed) > 250 ? Me.Turning / Me.Speed : Curve;
	const float Correction = FMath::Clamp(Curve - Real, -0.0012f, 0.0012f) * GetDefault<UNeonDriverSettings>()->SteeringFeedback;
	Out.Steer = FMath::Clamp(FMath::Atan(Me.WheelBase * (Curve + Correction)) / FMath::Max(Me.Steering, 0.03f), -1.0f, 1.0f);
	Report.Curve = Curve;
}

void UNeonDriver::SetPedals(float Wanted, FNeonCarControls& Out) const
{
	const float Error = Wanted - Me.Speed;
	if (Wanted < 25 && Me.Speed < 120)
	{
		Out.Brake = 1;
	}
	else if (Error > -40)
	{
		// Full gas in a tight curve would only spin the wheels.
		const float Most = 1 - 0.55f * FMath::Square(FMath::Abs(Out.Steer)) * FMath::Clamp(Me.Speed / 900, 0.0f, 1.0f);
		Out.Throttle = FMath::Clamp(0.18f + Error / 320, 0.0f, Most);
	}
	else if (Error < -110)
	{
		Out.Brake = FMath::Clamp((-Error - 60) / 450, 0.08f, 1.0f);
	}
}

float UNeonDriver::GetRoom(bool bBehind, float Bend_, float Reach, bool bStaticOnly) const
{
	const FVector Ahead = Turn(bBehind ? -Me.Forward : Me.Forward, Bend_);
	const FVector From = Me.At + FVector(0, 0, 85);
	const FVector To = From + Ahead * (Me.HalfLength + Reach);
	FCollisionObjectQueryParams What(ECC_WorldStatic);
	if (!bStaticOnly)
	{
		What.AddObjectTypesToQuery(ECC_Vehicle);
		What.AddObjectTypesToQuery(ECC_PhysicsBody);
	}
	FCollisionQueryParams Ignore(SCENE_QUERY_STAT(NeonDriver), false, GetOwner());
	if (Drive == ENeonDrive::Chase && Other.IsValid())
	{
		Ignore.AddIgnoredActor(Other.Get());
		if (const ANeonCharacter* Person = Cast<ANeonCharacter>(Other.Get()); Person && Person->GetVehicle())
		{
			Ignore.AddIgnoredActor(Person->GetVehicle());
		}
	}
	FHitResult Hit;
	const FCollisionShape Shape = FCollisionShape::MakeBox(FVector(10, Me.HalfWidth * 0.85f, 28));
	if (GetWorld()->SweepSingleByObjectType(Hit, From, To, Ahead.ToOrientationQuat(), What, Shape, Ignore))
	{
		return FMath::Max(Hit.Distance - Me.HalfLength, 0.0f);
	}
	return Reach;
}

bool UNeonDriver::TurnRound(const FVector& Wanted, FNeonCarControls& Out)
{
	const float Angle = AngleTo(Me.Forward, Wanted);
	if (!bTurning)
	{
		if (FMath::Abs(Angle) < FMath::DegreesToRadians(105.0f))
		{
			return false;
		}
		bTurning = true;
		bTurnBack = false;
		TurnSide = FMath::Sign(Angle);
		// With the other direction right beside, there is more room on the right.
		if (FMath::Abs(Angle) > FMath::DegreesToRadians(165.0f))
		{
			TurnSide = GetRoom(false, 0.7f, 900, true) + 50 >= GetRoom(false, -0.7f, 900, true) ? 1 : -1;
		}
		TurnSince = Now;
		TurnFrom = Me.At;
		StillFor = 0;
		NextMove = Now + 0.7;
		++Report.Turns;
	}
	if (FMath::Abs(Angle) < FMath::DegreesToRadians(55.0f))
	{
		bTurning = false;
		return false;
	}
	if (Now - TurnSince > 14)
	{
		// No room to turn here
		bTurning = false;
		StuckCount += 2;
		HopelessSince = IsHopeless() && HopelessSince < 0 ? Now : HopelessSince;
		return false;
	}
	if (Me.Speed > 700)
	{
		// Skilled drivers throw the tail around, others brake first.
		Out.Steer = TurnSide;
		Out.bHandbrake = Skill > 0.5f && Me.Speed < 1700;
		Out.Brake = Out.bHandbrake ? 0 : 1;
		TurnFrom = Me.At;
		return true;
	}
	const bool bStill = FMath::Abs(Me.Speed) < 40;
	StillFor = bStill ? StillFor + Frame : 0;
	const bool bBlocked = StillFor > 0.8f;
	if (!bTurnBack)
	{
		Out.Steer = TurnSide;
		SetPedals(480, Out);
		if (bBlocked || (Now > NextMove && GetRoom(false, TurnSide * 0.25f, 260) < 90 + Me.Speed * 0.25f))
		{
			bTurnBack = true;
			TurnFrom = Me.At;
			StillFor = 0;
			NextMove = Now + 0.7;
		}
	}
	else
	{
		Out.Steer = -TurnSide;
		Out.Throttle = Me.Speed > -380 ? -0.8f : 0;
		if (bBlocked || FVector::DistSquared2D(Me.At, TurnFrom) > FMath::Square(480.0) || (Now > NextMove && GetRoom(true, 0, 200) < 60 - Me.Speed * 0.25f))
		{
			bTurnBack = false;
			TurnFrom = Me.At;
			StillFor = 0;
			NextMove = Now + 0.7;
		}
	}
	return true;
}

bool UNeonDriver::BackUp(FNeonCarControls& Out)
{
	if (Now >= BackUntil)
	{
		return false;
	}
	const bool bFarEnough = FVector::DistSquared2D(Me.At, BackFrom) > FMath::Square(350.0 + 120 * StuckCount);
	if (bFarEnough || (Me.Speed < -20 && GetRoom(true, 0, 200) < 40 - Me.Speed * 0.2f))
	{
		BackUntil = 0;
		return false;
	}
	Out.Steer = BackSteer;
	Out.Throttle = Me.Speed > -420 ? -0.85f : 0;
	return true;
}

void UNeonDriver::WatchProgress(const FNeonCarControls& Out, const FVector& Wanted, float DeltaTime)
{
	if (FVector::DistSquared2D(Me.At, FreeAt) > FMath::Square(1800.0))
	{
		FreeAt = Me.At;
		StuckCount = FMath::Max(0, StuckCount - 1);
		HopelessSince = -1;
	}
	StillFor = Out.Throttle > 0.1f && FMath::Abs(Me.Speed) < 70 ? StillFor + DeltaTime : 0;
	if (StillFor > 1.1f)
	{
		StillFor = 0;
		++StuckCount;
		++Report.Stuck;
		// Backwards, with the nose towards the freer side
		const float Angle = AngleTo(Me.Forward, Wanted);
		float Nose = FMath::Abs(Angle) > 0.2f ? FMath::Sign(Angle) : (GetRoom(false, 0.45f, 500) >= GetRoom(false, -0.45f, 500) ? 1.0f : -1.0f);
		if (StuckCount % 3 == 0)
		{
			Nose = -Nose;
		}
		BackSteer = -Nose * (StuckCount == 1 ? 0.6f : 1.0f);
		BackFrom = Me.At;
		BackUntil = Now + 1.6 + 0.4 * FMath::Min(StuckCount, 4);
		SideWanted = FMath::Clamp(Side + Nose * 200, -300.0f, 300.0f);
		NextPlan = 0;
		if (IsHopeless() && HopelessSince < 0)
		{
			HopelessSince = Now;
		}
	}
}

bool UNeonDriver::TryReset()
{
	ANeonVehicle* Car = Cast<ANeonVehicle>(GetOwner());
	if (!Car || !bMayReset || Roads->IsInView(Me.At))
	{
		return false;
	}
	// The nearest free place on a lane that the player doesn't see either
	float Here = 0;
	const int32 Start = City->FindLane(Me.At, Here, &Me.Forward, 8000);
	if (Start == INDEX_NONE)
	{
		return false;
	}
	TArray<int32> Try = {Start};
	Try.Append(City->GetLanes()[Start].Next);
	for (const int32 LaneId : Try)
	{
		const FNeonLane& Lane = City->GetLanes()[LaneId];
		for (float At = LaneId == Start ? Here : 300; At < Lane.Length - 200; At += 600)
		{
			FVector Direction;
			const FVector Place = City->GetLanePoint(LaneId, At, &Direction);
			const bool bTaken = Roads->GetMovers().ContainsByPredicate([&](const FNeonMover& Mover) { return Mover.Actor != GetOwner() && FVector::DistSquared2D(Mover.At, Place) < FMath::Square(700.0); });
			if (Roads->IsLoop(LaneId) && !bTaken && !Roads->IsInView(Place))
			{
				Car->PlaceAt(FTransform(Direction.ToOrientationQuat(), Place));
				Route.Reset();
				StuckCount = 0;
				HopelessSince = -1;
				BackUntil = 0;
				bTurning = false;
				Side = SideWanted = 0;
				++Report.Resets;
				return true;
			}
		}
	}
	return false;
}

void UNeonDriver::DriveRoute(FNeonCarControls& Out, float DeltaTime)
{
	const bool bNewPlan = Drive == ENeonDrive::Chase && Now >= NextPlan;
	if (bNewPlan || (!TrackRoute() && (Route.IsEmpty() || Now >= NextPlan)))
	{
		NextPlan = Now + Random.FRandRange(0.8f, 1.2f);
		if (!PlanRoute())
		{
			Out.Brake = 1;
			return;
		}
		// The lane can be some way off, for example after a chase over a square. The car then drives over to it.
		TrackRoute();
	}
	if (Drive == ENeonDrive::Cruise || Drive == ENeonDrive::Flee)
	{
		ExtendRoute(Drive == ENeonDrive::Flee ? 6500 : 10000);
	}
	BuildPath();
	if (Path.Num() < 3)
	{
		// The end of the way
		Out.Brake = 1;
		bArrived = Me.Speed < 80;
		NextPlan = FMath::Min(NextPlan, Now + 0.5);
		return;
	}
	if (Now >= NextLook)
	{
		NextLook = Now + 0.1;
		ChooseSide();
	}
	const float SideSpeed = 130 + FMath::Max(Me.Speed, 0.0f) * Mix(0.1f, 0.22f);
	Side = FMath::FInterpConstantTo(Side, SideWanted, DeltaTime, SideSpeed);

	FVector Direction;
	const float Look = FMath::Clamp(FMath::Max(Me.Speed, 0.0f) * GetDefault<UNeonDriverSettings>()->LookAheadSeconds + 420, 520.0f, 2400.0f);
	const FVector Ahead = GetPathPoint(Look - Me.WheelBase / 2, &Direction);
	const FVector Aim = Ahead + RightOf(Direction) * Side;
	FVector HereDirection;
	GetPathPoint(200, &HereDirection);
	if (BackUp(Out) || TurnRound(HereDirection, Out))
	{
		return;
	}
	SteerTo(Aim, Out);
	const float Wanted = GetPlannedSpeed();
	Report.Wanted = Wanted;
	SetPedals(Wanted, Out);
	WatchProgress(Out, Aim - Me.At, DeltaTime);

	if (Drive == ENeonDrive::Goto || (Drive == ENeonDrive::Chase && bOtherOnFoot))
	{
		const bool bThere = Step == Route.Num() - 1 && GoalAlong - Along < 260;
		bArrived = bThere && FMath::Abs(Me.Speed) < 60;
		if (bThere && GoalAlong - Along < 60)
		{
			Out.Throttle = 0;
			Out.Brake = 1;
		}
	}
	else
	{
		bArrived = false;
	}
}

void UNeonDriver::DecideDirect()
{
	if (Now < NextDirect)
	{
		return;
	}
	NextDirect = Now + 0.15;
	const FVector Way = OtherAt - Me.At;
	const float Distance = Way.Size2D();
	const float Range = Mix(2600, 4500) * (bDirect ? 1.25f : 1.0f);
	bDirect = false;
	if (Distance < Range && FMath::Abs(Way.Z) < 500)
	{
		// Room for the whole car on the straight line, or it stays on the lanes
		const FVector From = Me.At + FVector(0, 0, 95);
		const FVector To = OtherAt + FVector(0, 0, 95);
		const FCollisionShape Shape = FCollisionShape::MakeBox(FVector(10, Me.HalfWidth + 15, 30));
		FCollisionQueryParams Ignore(SCENE_QUERY_STAT(NeonDriverDirect), false, GetOwner());
		bDirect = Distance < 300 || !GetWorld()->SweepTestByObjectType(From, To, Way.ToOrientationQuat(), FCollisionObjectQueryParams(ECC_WorldStatic), Shape, Ignore);
	}
}

FVector UNeonDriver::FindRoom(const FVector& Wanted, float Reach)
{
	const FVector Direction = Wanted.GetSafeNormal2D();
	if (Now >= NextBend)
	{
		NextBend = Now + 0.1;
		// The smallest bend around whatever stands in the way
		const float Base = AngleTo(Me.Forward, Direction);
		float BestCost = BIG_NUMBER;
		float Best = 0;
		for (const float Try : {0.0f, 0.18f, -0.18f, 0.4f, -0.4f, 0.7f, -0.7f})
		{
			const float Room = GetRoom(false, Base + Try, Reach);
			const float Cost = (1 - Room / Reach) * 3 + FMath::Abs(Try) * 1.4f + FMath::Abs(Try - Bend) * 0.5f;
			if (Cost < BestCost)
			{
				BestCost = Cost;
				Best = Try;
			}
			if (Try == 0 && Room >= Reach)
			{
				break;
			}
		}
		Bend = Best;
	}
	return Turn(Direction, Bend);
}

void UNeonDriver::DriveDirect(FNeonCarControls& Out, float DeltaTime)
{
	const UNeonDriverSettings& Settings = *GetDefault<UNeonDriverSettings>();
	const float Braking = Mix(Settings.BrakingLow, Settings.BrakingHigh);
	const float Top = Mix(Settings.ChaseSpeedLow, Settings.ChaseSpeedHigh) * CmPerKmh;
	const float Their = OtherVelocity.Size2D();
	const float Distance = FVector::Dist2D(Me.At, OtherAt);
	const float Touch = Me.HalfLength + OtherHalfLength;
	FVector Aim = OtherAt;
	float Wanted = Top;
	float StandOff = 0;

	if (bOtherOnFoot || Their < 250)
	{
		// Nobody drives over people, and a standing car is only boxed in: the rest is the officers' job.
		StandOff = bOtherOnFoot ? Me.HalfLength + 450 : Touch + (Style == ENeonChaseStyle::Follow ? 350 : 60);
		Wanted = FMath::Min(Top, Their + FMath::Sqrt(2 * Braking * 0.7f * FMath::Max(Distance - StandOff, 0.0f)));
	}
	else
	{
		const float Time = FMath::Clamp(Distance / FMath::Max3(Me.Speed, Their, 700.0f), 0.0f, 1.2f) * 0.8f;
		const FVector Ahead = OtherAt + OtherVelocity * Time;
		const FVector Forward = OtherVelocity.GetSafeNormal2D();
		const FVector Right = RightOf(Forward);
		const FVector From = Me.At - OtherAt;
		const float InFront = From | Forward;
		const float Beside = From | Right;
		const float MySide = Beside >= 0 ? 1 : -1;
		const bool bPause = Now < NextRam;
		if (Style == ENeonChaseStyle::Follow || bPause)
		{
			Aim = Ahead - Forward * (Touch + 200);
			Wanted = Their + (Distance - Touch - (bPause ? 500 : 650)) * 0.9f;
		}
		else if (Style == ENeonChaseStyle::Block)
		{
			if (InFront < Touch * 0.8f)
			{
				Aim = Ahead + Forward * (Touch + 350) + Right * MySide * (OtherHalfWidth + Me.HalfWidth + 110);
				Wanted = Their + Mix(450, 1100);
			}
			else
			{
				// In front of it now: in its way, and slower and slower
				Aim = Me.At + Forward * 1500 - Right * Beside * 0.9f;
				Wanted = InFront > Touch + 900 ? Their * 0.55f : Their * 0.8f;
			}
		}
		else
		{
			const bool bBesideIt = InFront > -Touch * 1.05f && InFront < Touch * 0.5f && FMath::Abs(Beside) < 420;
			if (bBesideIt)
			{
				Aim = OtherAt + OtherVelocity * 0.3 - Forward * OtherHalfLength * 0.55;
				Wanted = Their + Mix(120, 260);
				if (FMath::Abs(Beside) < OtherHalfWidth + Me.HalfWidth + 25)
				{
					// One push, then the other driver gets a moment to recover.
					NextRam = Now + Mix(5, 2.2f);
				}
			}
			else
			{
				Aim = Ahead - Forward * OtherHalfLength * 0.6 + Right * MySide * (OtherHalfWidth + Me.HalfWidth * 0.6f);
				Wanted = Their + Mix(300, 800) + FMath::Max(Distance - Touch, 0.0f) * 0.6f;
			}
		}
		Wanted = FMath::Clamp(Wanted, 0.0f, Top * 1.05f);
	}

	const FVector Way = Aim - Me.At;
	if (BackUp(Out) || (Distance > 900 && TurnRound(Way, Out)))
	{
		return;
	}
	const float Reach = FMath::Clamp(FMath::Max(Me.Speed, 0.0f) * 0.9f + 300, 500.0f, FMath::Max(static_cast<float>(Way.Size2D()), 500.0f));
	const FVector Free = FindRoom(Way, Reach);
	SteerTo(Me.At + Free * FMath::Clamp(static_cast<float>(Way.Size2D()), 500.0f, 2200.0f), Out);
	const float Curve = FMath::Abs(Report.Curve);
	if (Curve > 0.00003f)
	{
		Wanted = FMath::Min(Wanted, FMath::Max(FMath::Sqrt(Mix(Settings.CurveGripLow, Settings.CurveGripHigh) * 1.15f / Curve), 420.0f));
	}
	if (Distance > StandOff + 200)
	{
		const float Room = GetRoom(false, FMath::Clamp(AngleTo(Me.Forward, Free), -0.35f, 0.35f), Reach);
		if (Room < Reach)
		{
			Wanted = FMath::Min(Wanted, FMath::Sqrt(2 * Braking * FMath::Max(Room - 60, 0.0f)) + 150);
		}
	}
	Report.Wanted = Wanted;
	Report.OffLane = 0;
	SetPedals(Wanted, Out);
	bArrived = StandOff > 0 && Distance < StandOff + 250 && FMath::Abs(Me.Speed) < 100;
	if (!bArrived)
	{
		WatchProgress(Out, Way, DeltaTime);
	}
}

void UNeonDriver::ReadOther()
{
	const AActor* Them = Other.Get();
	if (const ANeonCharacter* Person = Cast<ANeonCharacter>(Them); Person && Person->GetVehicle())
	{
		Them = Person->GetVehicle();
	}
	if (!Them)
	{
		return;
	}
	OtherAt = Them->GetActorLocation();
	OtherVelocity = Them->GetVelocity();
	OtherForward = Them->GetActorForwardVector();
	const ANeonVehicle* Car = Cast<ANeonVehicle>(Them);
	bOtherOnFoot = !Car && Them->IsA<APawn>();
	if (bOtherOnFoot)
	{
		OtherAt.Z -= Them->GetSimpleCollisionHalfHeight();
	}
	OtherHalfLength = Car ? Car->GetKind().Outside.GetExtent().X : 230;
	OtherHalfWidth = Car ? Car->GetKind().Outside.GetExtent().Y : 95;
}

FNeonCarControls UNeonDriver::Think(const FNeonCarState& Car, float DeltaTime)
{
	FNeonCarControls Out;
	Me = Car;
	Frame = DeltaTime;
	Now += DeltaTime;
	const bool bNeedsOther = Drive == ENeonDrive::Chase || Drive == ENeonDrive::Flee;
	if (Drive == ENeonDrive::Stand || !City || !City->IsReady() || !Roads || (Drive == ENeonDrive::Chase && !Other.IsValid()))
	{
		Out.Brake = 1;
		Out.bHandbrake = FMath::Abs(Me.Speed) < 50;
		return Out;
	}
	if (bNeedsOther)
	{
		ReadOther();
	}
	if (IsHopeless() && Now - HopelessSince > 2 && TryReset())
	{
		Out.Brake = 1;
		return Out;
	}
	if (Drive == ENeonDrive::Chase)
	{
		DecideDirect();
	}
	if (bDirect)
	{
		DriveDirect(Out, DeltaTime);
		// The lanes have to be planned again afterwards.
		NextPlan = 0;
	}
	else
	{
		DriveRoute(Out, DeltaTime);
	}
	return Out;
}

FString UNeonDriver::Describe() const
{
	static const TCHAR* Names[] = {TEXT("stand"), TEXT("cruise"), TEXT("goto"), TEXT("chase"), TEXT("flee")};
	return FString::Printf(TEXT("%s%s%s%s%s at %.0f %.0f, %.0f km/h, wants %.0f, traffic %.0f, lane %d (%d of %d, %.0f), %.0f cm off, side %.0f to %.0f, path %d, bend %.2f, stuck %d, still %.1f"), Names[static_cast<int32>(Drive)], bDirect ? TEXT(" direct") : TEXT(""),
		bTurning ? TEXT(" turning") : TEXT(""), Now < BackUntil ? TEXT(" backing") : TEXT(""), bArrived ? TEXT(" arrived") : TEXT(""), Me.At.X, Me.At.Y, Me.Speed / CmPerKmh, Report.Wanted / CmPerKmh,
		FMath::Min(TrafficSpeed / CmPerKmh, 999.0f), Route.IsValidIndex(Step) ? Route[Step] : -1, Step, Route.Num(), Along, Report.OffLane, Side, SideWanted, Path.Num(), Bend, StuckCount, StillFor);
}

void UNeonDriver::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	ANeonVehicle* Car = Cast<ANeonVehicle>(GetOwner());
	if (!Car || !Car->HasPhysics() || Car->IsPlayerDriving())
	{
		return;
	}
	const FNeonVehicleKind& Kind = Car->GetKind();
	FNeonCarState State;
	State.At = Car->GetActorLocation();
	State.Forward = Car->GetActorForwardVector();
	State.Velocity = Car->GetVelocity();
	State.Speed = State.Velocity | State.Forward;
	State.Turning = Car->GetBody()->GetPhysicsAngularVelocityInRadians().Z;
	State.HalfLength = Kind.Outside.GetExtent().X;
	State.HalfWidth = Kind.Outside.GetExtent().Y;
	State.WheelBase = Kind.FrontWheelAt.X - Kind.RearWheelAt.X;
	// The wheels turn less at speed. The curve counts in miles per hour.
	const float Share = Car->GetMovement()->SteeringSetup.SteeringCurve.GetRichCurveConst()->Eval(FMath::Abs(State.Speed) / 44.704f, 1);
	State.Steering = FMath::DegreesToRadians(Kind.Steering) * Share * 0.875f;
	const FNeonCarControls Controls = Think(State, DeltaTime);
	Car->SetControls(Controls.Throttle, Controls.Brake, Controls.Steer, Controls.bHandbrake);
}
