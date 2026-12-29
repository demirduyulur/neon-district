#include "NeonCrowd.h"

#include "Algo/BinarySearch.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"
#include "NeonAudio.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonPolice.h"
#include "NeonTraffic.h"
#include "NeonVehicle.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/PhysicsAsset.h"

// Lengths in cm, times in seconds

/** Half the width of a person */
static constexpr float Shoulder = 24;
/** The squares for finding neighbors */
static constexpr double SquareSize = 300;
static constexpr int32 SquareCount = 1024;
/** People feel for walls, poles and benches with a capsule from above the curb to the shoulders. */
static constexpr float TrunkMiddle = 90;
static constexpr float TrunkHalf = 62;
/** The highest step that people take, in cm */
static constexpr float HighestStep = 38;

static FVector2D RightOf(const FVector2D& Direction)
{
	return FVector2D(-Direction.Y, Direction.X);
}

static float YawOf(const FVector2D& Direction)
{
	return FMath::RadiansToDegrees(FMath::Atan2(Direction.Y, Direction.X));
}

static FIntPoint GetSquare(const FVector2D& At)
{
	return FIntPoint(FMath::FloorToInt32(At.X / SquareSize), FMath::FloorToInt32(At.Y / SquareSize));
}

static int32 GetSquareIndex(const FIntPoint& Square)
{
	return static_cast<int32>((static_cast<uint32>(Square.X) * 73856093u ^ static_cast<uint32>(Square.Y) * 19349663u) & (SquareCount - 1));
}

static const UNeonCrowdSettings& Settings()
{
	return *GetDefault<UNeonCrowdSettings>();
}

static FCollisionQueryParams GetQuery()
{
	return FCollisionQueryParams(SCENE_QUERY_STAT(NeonCrowd), false);
}

/** The place where somebody stands. Characters have their origin in the middle, people of the crowd at the feet. */
static FVector GetFeet(const AActor& Who, double* OutTall = nullptr)
{
	const ACharacter* Character = Cast<ACharacter>(&Who);
	const double Half = Character ? Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 0;
	if (OutTall && Character)
	{
		*OutTall = Half * 2;
	}
	return Who.GetActorLocation() - FVector(0, 0, Half);
}

// ---- One person ----

ANeonPedestrian::ANeonPedestrian()
{
	// The crowd moves everybody in one go. That costs less than a tick for each.
	PrimaryActorTick.bCanEverTick = false;

	Feet = CreateDefaultSubobject<USceneComponent>(TEXT("Feet"));
	RootComponent = Feet;

	Body = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("Body"));
	Body->SetupAttachment(Feet);
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Body->SetGenerateOverlapEvents(false);
	Body->SetCanEverAffectNavigation(false);
	Body->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
	Body->bEnableUpdateRateOptimizations = true;
}

void ANeonPedestrian::EndPlay(const EEndPlayReason::Type Reason)
{
	if (UNeonCrowd* Crowd = UNeonCrowd::Get(this))
	{
		Crowd->Scripted.Remove(this);
		Crowd->Crowd.Remove(this);
		Crowd->People.Remove(this);
	}
	Super::EndPlay(Reason);
}

void ANeonPedestrian::WalkTo(const FVector& Goal, float Speed)
{
	UNeonCrowd* Crowd = UNeonCrowd::Get(this);
	if (!Crowd)
	{
		return;
	}
	Usual = FMath::Max(Speed, 20);
	Leader = nullptr;
	bHasSpot = false;
	bArrived = false;
	Crowd->PlanTo(*this, Goal);
	(bDown ? Before : Doing) = ENeonDoing::Walking;
}

void ANeonPedestrian::Follow(AActor* NewLeader, float Distance)
{
	Leader = NewLeader;
	LeaderDistance = Distance;
	Beside = 0;
	Usual = 140;
	bHasSpot = false;
	bArrived = true;
	Way.Reset();
	NextPlan = 0;
	(bDown ? Before : Doing) = NewLeader ? ENeonDoing::Following : ENeonDoing::Standing;
	StandingYaw = Yaw;
}

void ANeonPedestrian::Chase(AActor* Target, float Speed)
{
	Follow(Target, 90);
	Usual = Speed;
	if (Target)
	{
		(bDown ? Before : Doing) = ENeonDoing::Chasing;
	}
}

void ANeonPedestrian::StopWalking()
{
	Follow(nullptr);
	Wish = FVector2D::ZeroVector;
}

void ANeonPedestrian::Face(const FVector& At)
{
	const FVector2D To(At - Place);
	if (To.SizeSquared() > 1)
	{
		StandingYaw = YawOf(To);
	}
}

void ANeonPedestrian::LookAt(const AActor* Who, float Seconds)
{
	Seen = Who;
	SeenUntil = GetWorld()->GetTimeSeconds() + Seconds;
}

void ANeonPedestrian::PlayMove(FName Move, float Rate)
{
	if (Moves)
	{
		Moves->PlayOnce(Move, Rate);
	}
}

void ANeonPedestrian::Give(ENeonThing Thing, int32 Variant)
{
	if (const UNeonLooks* Looks = UNeonLooks::Get())
	{
		Looks->Give(Body, Thing, Variant);
	}
	bHasUmbrella = Thing == ENeonThing::Umbrella || Thing == ENeonThing::ClearUmbrella;
	bHasPhone = Thing == ENeonThing::Phone;
	UNeonLooks::SetWet(Body, bHasUmbrella ? 0.15f : 1);
}

void ANeonPedestrian::Knock(const FVector& Push)
{
	if (bDown || !bCanFall)
	{
		return;
	}
	bDown = true;
	Tipped = 0;
	Rise = static_cast<float>(Push.Z);
	FallWay = FVector2D(Push).GetSafeNormal();
	if (FallWay.IsNearlyZero())
	{
		FallWay = -FVector2D(FRotator(0, Yaw, 0).Vector());
	}
	Before = Doing;
	Doing = ENeonDoing::Down;
	Moving = FVector2D(Push);
	Wish = FVector2D::ZeroVector;
	Until = GetWorld()->GetTimeSeconds() + Settings().DownSeconds * FMath::FRandRange(0.8f, 1.4f);
	if (UNeonCrowd* Crowd = UNeonCrowd::Get(this))
	{
		Crowd->GoLimp(*this, Push);
	}
}

void ANeonPedestrian::GetUp()
{
	if (Doing == ENeonDoing::Down)
	{
		Doing = ENeonDoing::GettingUp;
		Until = GetWorld()->GetTimeSeconds() + 1.4f;
		if (bLimp)
		{
			// Stands up towards the side where the head lies.
			const FVector2D Along(Body->GetBoneLocation(TEXT("Head")) - Body->GetBoneLocation(TEXT("Pelvis")));
			Yaw = StandingYaw = RestYaw = Along.SizeSquared() > 100 ? YawOf(Along) : Yaw;
		}
	}
}

void ANeonPedestrian::SetFlashlight(bool bOn)
{
	if (bOn && !Flashlight)
	{
		Flashlight = NewObject<USpotLightComponent>(this, TEXT("Flashlight"));
		Flashlight->SetupAttachment(Feet);
		Flashlight->SetRelativeLocationAndRotation(FVector(38, 20, 118), FRotator(-9, 0, 0));
		Flashlight->SetIntensityUnits(ELightUnits::Candelas);
		Flashlight->SetIntensity(130);
		Flashlight->SetLightColor(FLinearColor(1, 0.95f, 0.86f));
		Flashlight->SetAttenuationRadius(1800);
		Flashlight->SetInnerConeAngle(9);
		Flashlight->SetOuterConeAngle(24);
		Flashlight->SetSourceRadius(3);
		Flashlight->SetVolumetricScatteringIntensity(1.5f);
		Flashlight->RegisterComponent();
	}
	if (Flashlight)
	{
		Flashlight->SetVisibility(bOn);
	}
}

bool ANeonPedestrian::CanSee(const AActor* Who, float Reach, float HalfAngle) const
{
	if (!Who || bDown)
	{
		return false;
	}
	const FVector Eyes = Place + FVector(0, 0, 160);
	double Tall = 180;
	const FVector Bottom = GetFeet(*Who, &Tall);
	const FVector2D To(Bottom - Eyes);
	const FVector2D Forward(FRotator(0, Yaw, 0).Vector());
	if (To.SizeSquared() > FMath::Square(Reach) || (To.GetSafeNormal() | Forward) < FMath::Cos(FMath::DegreesToRadians(HalfAngle)))
	{
		return false;
	}
	FCollisionQueryParams Query = GetQuery();
	Query.AddIgnoredActor(this);
	Query.AddIgnoredActor(Who);
	Query.AddIgnoredActor(Who->GetAttachParentActor());
	// Seeing the head or the chest is enough.
	for (const double Share : {0.85, 0.55})
	{
		if (!GetWorld()->LineTraceTestByChannel(Eyes, Bottom + FVector(0, 0, Tall * Share), ECC_Visibility, Query))
		{
			return true;
		}
	}
	return false;
}

// ---- The crowd: setup ----

UNeonCrowd* UNeonCrowd::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UNeonCrowd>() : nullptr;
}

TStatId UNeonCrowd::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UNeonCrowd, STATGROUP_Tickables);
}

bool UNeonCrowd::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return Super::ShouldCreateSubsystem(Outer) && World && World->IsGameWorld();
}

void UNeonCrowd::OnWorldBeginPlay(UWorld& World)
{
	Super::OnWorldBeginPlay(World);
	Random.GenerateNewSeed();
	City = UNeonCity::Get(this);
	if (City.IsValid() && City->IsReady() && City->GetWalkEdges().Num() > 0)
	{
		MeasureCity();
		MakePeople();
	}
}

void UNeonCrowd::MeasureCity()
{
	const TArray<FNeonWalkNode>& Nodes = City->GetWalkNodes();
	const TArray<FNeonWalkEdge>& Edges = City->GetWalkEdges();

	// Places where people gather: middle, how many more than usual, how far
	struct FMagnet
	{
		FVector2D At;
		double More;
		double Reach;
	};
	TArray<FMagnet> Magnets = {{FVector2D::ZeroVector, 5, 3800}, {FVector2D::ZeroVector, 1.2, 10000}};
	for (const auto& [Name, Where] : City->GetPlaces())
	{
		const FString Text = Name.ToString();
		const FVector2D At(Where.GetLocation());
		if (Text.Contains(TEXT("Fox")) || Text.Contains(TEXT("Statue")))
		{
			Statue = Where.GetLocation();
			bHasStatue = true;
			Magnets.Add({At, 4, 2200});
		}
		else if (Text.Contains(TEXT("Shopping")) || Text.Contains(TEXT("Station")) || Text.Contains(TEXT("Square")))
		{
			Magnets.Add({At, 3, 3500});
		}
	}

	Crossings.SetNumZeroed(Edges.Num());
	Pulls.SetNumZeroed(Edges.Num());
	Middles.SetNumZeroed(Edges.Num());
	for (int32 Index = 0; Index < Edges.Num(); ++Index)
	{
		const FNeonWalkEdge& Edge = Edges[Index];
		const FVector& A = Nodes[Edge.A].At;
		const FVector& B = Nodes[Edge.B].At;
		Middles[Index] = (A + B) / 2;
		Crossings[Index] = Edge.Signal != INDEX_NONE;
		for (const FNeonCrosswalk& Crosswalk : City->GetCrosswalks())
		{
			if (!Crossings[Index] && FVector::DistSquared2D(Crosswalk.Corners[0], Middles[Index]) < FMath::Square(4000))
			{
				// Inside, if the middle is on the same side of all four borders
				int32 Sides = 0;
				for (int32 Corner = 0; Corner < 4; ++Corner)
				{
					const FVector2D From(Crosswalk.Corners[Corner]);
					const FVector2D To(Crosswalk.Corners[(Corner + 1) % 4]);
					Sides += FVector2D::CrossProduct(To - From, FVector2D(Middles[Index]) - From) > 0 ? 1 : -1;
				}
				Crossings[Index] = FMath::Abs(Sides) == 4;
			}
		}

		double Busy = Edge.Width < 260 ? 0.3 : 1;
		for (const FMagnet& Magnet : Magnets)
		{
			Busy += Magnet.More * FMath::Exp(-FVector2D::DistSquared(Magnet.At, FVector2D(Middles[Index])) / FMath::Square(Magnet.Reach));
		}
		Pulls[Index] = static_cast<float>(FVector::Dist(A, B) / 100 * FMath::Clamp(Edge.Width / 100, 1.0f, 8.0f) * Busy / 100);
	}
}

void UNeonCrowd::MakePeople()
{
	Crowd.Reserve(Settings().MostPeople * 2);
	Limbs = LoadObject<UPhysicsAsset>(nullptr, TEXT("/Game/People/PA_Person.PA_Person"));
	if (UNeonLooks* Looks = UNeonLooks::Get())
	{
		Looks->LoadEverybody();
	}
	for (int32 Index = 0; Index < Settings().MostPeople; ++Index)
	{
		TakeFree();
	}
}

ANeonPedestrian* UNeonCrowd::TakeFree()
{
	// A random start, so that the same faces don't come back all the time
	const int32 Start = Crowd.Num() > 0 ? Random.RandHelper(Crowd.Num()) : 0;
	if (bFilled)
	{
		for (int32 Step = 0; Step < Crowd.Num(); ++Step)
		{
			ANeonPedestrian* Person = Crowd[(Start + Step) % Crowd.Num()];
			if (IsValid(Person) && !Person->bActive)
			{
				return Person;
			}
		}
		if (Crowd.Num() >= Settings().MostPeople * FMath::Max(Density, 1.0f) * 1.1f)
		{
			return nullptr;
		}
	}
	ANeonPedestrian* Person = GetWorld()->SpawnActor<ANeonPedestrian>(FVector(0, 0, -20000), FRotator::ZeroRotator);
	if (Person)
	{
		Person->Turn = Crowd.Num();
		const UNeonLooks* Looks = UNeonLooks::Get();
		Dress(*Person, Looks ? Looks->PickCrowd(Random) : NAME_None, Random.RandHelper(10000));
		// One in three umbrellas is see-through.
		const float Luck = Random.FRand();
		const float Share = Settings().UmbrellaShare;
		Person->Give(Luck < Share * 0.67f ? ENeonThing::Umbrella : Luck < Share ? ENeonThing::ClearUmbrella : Luck < Share + 0.17f ? ENeonThing::Phone : Luck < Share + 0.3f ? ENeonThing::ShoppingBag : ENeonThing::None, Random.RandHelper(1000));
		Person->SetActorHiddenInGame(true);
		Person->Body->SetComponentTickEnabled(false);
		Crowd.Add(Person);
	}
	return Person;
}

void UNeonCrowd::Dress(ANeonPedestrian& Person, FName Look, int32 Seed) const
{
	if (const UNeonLooks* Looks = UNeonLooks::Get())
	{
		Looks->Dress(Person.Body, Looks->Find(Look) ? Look : Looks->PickCrowd(Random), Seed);
		Person.Moves = Cast<UNeonAnimInstance>(Person.Body->GetAnimInstance());
	}
}

ANeonPedestrian* UNeonCrowd::SpawnPerson(FName Look, const FTransform& At)
{
	ANeonPedestrian* Person = GetWorld()->SpawnActor<ANeonPedestrian>(At.GetLocation(), FRotator(0, At.Rotator().Yaw, 0));
	if (Person)
	{
		Person->bScripted = true;
		Person->bActive = true;
		Person->Place = At.GetLocation();
		Person->Ground = At.GetLocation().Z;
		Person->Yaw = At.Rotator().Yaw;
		Person->StandingYaw = Person->Yaw;
		Person->Turn = Scripted.Num();
		Dress(*Person, Look, Random.RandHelper(10000));
		Person->Give(ENeonThing::None);
		Scripted.Add(Person);
	}
	return Person;
}

// ---- Every frame ----

void UNeonCrowd::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	TRACE_CPUPROFILER_EVENT_SCOPE(UNeonCrowd::Tick);
	const double Started = FPlatformTime::Seconds();

	++Frame;
	Now = GetWorld()->GetTimeSeconds();
	// After a hitch people don't jump.
	const float Seconds = FMath::Min(DeltaTime, 0.1f);
	LookAround();
	UpdateCars(DeltaTime);
	if (City.IsValid() && Crossings.Num() > 0)
	{
		UpdateNumbers();
	}
	UpdateGrid();

	for (ANeonPedestrian* Person : People)
	{
		if (Now >= Person->NextThought)
		{
			Think(*Person);
			const double Distance = FVector::DistSquared2D(Person->Place, Eye);
			const bool bAlert = Person->Doing == ENeonDoing::Fleeing || Person->Doing == ENeonDoing::Dodging || Person->Doing == ENeonDoing::Chasing || Person->ReactAt > 0;
			const float Pause = bAlert ? 0.05f : Distance < FMath::Square(2000) ? 0.07f : Distance < FMath::Square(4500) ? 0.11f : 0.2f;
			Person->NextThought = Now + Pause * Random.FRandRange(0.85f, 1.15f);
		}
	}
	for (ANeonPedestrian* Person : People)
	{
		// Far away or behind the camera, nobody sees every single step.
		const double Distance = FVector::DistSquared2D(Person->Place, Eye);
		const int32 Every = Distance < FMath::Square(1500) ? 1 : !IsInView(Person->Place, 10) ? 4 : Distance < FMath::Square(3500) ? 1 : Distance < FMath::Square(6000) ? 2 : 3;
		Person->Rested += Seconds;
		if ((Frame + Person->Turn) % Every == 0)
		{
			Move(*Person, Person->Rested);
			Person->Rested = 0;
		}
	}
	Milliseconds = (FPlatformTime::Seconds() - Started) * 1000;
}

void UNeonCrowd::LookAround()
{
	const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	if (!Controller || !Controller->PlayerCameraManager)
	{
		return;
	}
	const FVector NewEye = Controller->PlayerCameraManager->GetCameraLocation();
	if (!bFilled || FVector::DistSquared2D(NewEye, Eye) > FMath::Square(4000))
	{
		// The game starts or the player was moved: people are everywhere at once.
		FramesToFill = 6;
		NextEdgeSearch = 0;
		if (!bFilled && City.IsValid())
		{
			// All curbs at once behind the loading screen. Later, each one would cost a millisecond or two.
			for (int32 Edge = 0; Edge < Crossings.Num(); ++Edge)
			{
				if (Crossings[Edge])
				{
					GetCurb(Edge, City->GetWalkEdges()[Edge].A);
					GetCurb(Edge, City->GetWalkEdges()[Edge].B);
				}
			}
		}
		bFilled = true;
	}
	Eye = NewEye;
	const FVector2D Forward(Controller->PlayerCameraManager->GetCameraRotation().Vector());
	EyeForward = Forward.IsNearlyZero() ? EyeForward : Forward.GetSafeNormal();
	HalfView = Controller->PlayerCameraManager->GetFOVAngle() / 2;

	const ANeonCharacter* Hero = ANeonCharacter::Get(this);
	APawn* Pawn = Controller->GetPawn();
	PlayerActor = Pawn;
	Player = Pawn ? Pawn->GetActorLocation() : FVector(0, 0, -100000);
	PlayerMoving = Hero ? FVector2D(Hero->GetMovement()) : FVector2D::ZeroVector;
	bPlayerWalks = Hero && !Hero->IsDriving();
}

void UNeonCrowd::UpdateGrid()
{
	People.Reset();
	for (const TArray<TObjectPtr<ANeonPedestrian>>* List : {&Crowd, &Scripted})
	{
		for (ANeonPedestrian* Person : *List)
		{
			if (IsValid(Person) && Person->bActive)
			{
				People.Add(Person);
			}
		}
	}
	Squares.Init(INDEX_NONE, SquareCount);
	int32 Around = 0;
	for (int32 Index = 0; Index < People.Num(); ++Index)
	{
		ANeonPedestrian& Person = *People[Index];
		Person.Square = GetSquare(FVector2D(Person.Place));
		int32& First = Squares[GetSquareIndex(Person.Square)];
		Person.NextInSquare = First;
		First = Index;
		Around += FVector::DistSquared2D(Person.Place, Eye) < FMath::Square(3000) ? 1 : 0;
	}
	Bustle = FMath::FInterpTo(Bustle, FMath::Clamp(Around / 45.0f, 0.0f, 1.0f), 0.05f, 1);
}

template <typename FVisit>
void UNeonCrowd::ForNear(const FVector2D& At, double Radius, FVisit Visit) const
{
	if (Squares.Num() != SquareCount)
	{
		return;
	}
	const FIntPoint Low = GetSquare(At - FVector2D(Radius));
	const FIntPoint High = GetSquare(At + FVector2D(Radius));
	const double Reach = FMath::Square(Radius);
	for (int32 X = Low.X; X <= High.X; ++X)
	{
		for (int32 Y = Low.Y; Y <= High.Y; ++Y)
		{
			const FIntPoint Square(X, Y);
			for (int32 Index = Squares[GetSquareIndex(Square)]; Index != INDEX_NONE; Index = People[Index]->NextInSquare)
			{
				ANeonPedestrian& Person = *People[Index];
				// Two squares can share one list.
				if (Person.Square == Square && FVector2D::DistSquared(At, FVector2D(Person.Place)) < Reach)
				{
					Visit(Person);
				}
			}
		}
	}
}

// ---- Cars ----

void UNeonCrowd::UpdateCars(float DeltaTime)
{
	if (Now >= NextCarSearch)
	{
		NextCarSearch = Now + 0.4f;
		const auto Add = [this](AActor* Actor, const FBox& Outside)
		{
			if (FVector::DistSquared2D(Actor->GetActorLocation(), Eye) < FMath::Square(Settings().Reach + 3000) && !Actor->IsHidden())
			{
				FCar* Car = Cars.FindByPredicate([Actor](const FCar& Other) { return Other.Actor == Actor; });
				if (!Car)
				{
					Car = &Cars.AddDefaulted_GetRef();
					Car->Actor = Actor;
				}
				Car->Outside = Outside;
			}
		};
		for (TActorIterator<ANeonVehicle> It(GetWorld()); It; ++It)
		{
			Add(*It, It->GetKind().Outside);
		}
		for (TActorIterator<ANeonTrafficCar> It(GetWorld()); It; ++It)
		{
			Add(*It, ANeonVehicle::FindKind(It->Kind).Outside);
		}
	}

	const ANeonCharacter* Hero = ANeonCharacter::Get(this);
	const AActor* PlayerCar = Hero ? Hero->GetVehicle() : nullptr;
	for (int32 Index = Cars.Num() - 1; Index >= 0; --Index)
	{
		FCar& Car = Cars[Index];
		const AActor* Actor = Car.Actor.Get();
		if (!Actor || Actor->IsHidden() || FVector::DistSquared2D(Actor->GetActorLocation(), Eye) > FMath::Square(Settings().Reach + 5000))
		{
			Cars.RemoveAtSwap(Index);
			continue;
		}
		const FTransform& Where = Actor->GetActorTransform();
		const FVector2D Way(Where.GetLocation() - Car.Origin);
		// Differences work for cars with and without physics. A jump is a car that was put somewhere else.
		const bool bJumped = !Car.bKnown || Way.SizeSquared() > FMath::Square(9000 * FMath::Max(DeltaTime, 0.01f));
		const FVector2D Speed = bJumped || DeltaTime <= 0 ? FVector2D::ZeroVector : Way / DeltaTime;
		Car.Moving = bJumped ? Speed : FMath::Lerp(Car.Moving, Speed, 0.5);
		Car.Speed = Car.Moving.Size();
		Car.Origin = Where.GetLocation();
		Car.bKnown = true;
		Car.Middle = FVector2D(Where.TransformPosition(Car.Outside.GetCenter()));
		Car.Forward = FVector2D(Where.GetUnitAxis(EAxis::X)).GetSafeNormal();
		Car.bPlayer = Actor == PlayerCar;
	}

	// Who gets hit?
	for (const FCar& Car : Cars)
	{
		if (Car.Speed < 60)
		{
			continue;
		}
		const FVector2D Half(Car.Outside.GetExtent().X + 12, Car.Outside.GetExtent().Y + 14);
		ForNear(Car.Middle, Half.X + 60, [&](ANeonPedestrian& Person)
		{
			const FVector2D From = FVector2D(Person.Place) - Car.Middle;
			const double Along = From | Car.Forward;
			const double Side = From | RightOf(Car.Forward);
			if (Person.bDown || FMath::Abs(Along) > Half.X || FMath::Abs(Side) > Half.Y || FMath::Abs(Person.Place.Z - Car.Origin.Z) > 150)
			{
				return;
			}
			const double Impact = ((Car.Moving - Person.Moving) | (Car.Moving / Car.Speed));
			if (Impact > Settings().KnockSpeed)
			{
				// Up and a bit to the side that is nearer
				const FVector2D Push = Car.Moving * 0.8 + RightOf(Car.Forward) * (FMath::Sign(Side) * Impact * 0.25);
				Person.Knock(FVector(Push, FMath::Min(Impact * 0.35, 520.0)));
				Shout(Person);
				Scare(Person.Place, 2200);
				if (Car.bPlayer)
				{
					if (UNeonPolice* Police = UNeonPolice::Get(this))
					{
						Police->ReportCrime(ENeonCrime::HitPerson, Person.Place);
					}
				}
			}
		});
	}
}

void UNeonCrowd::WatchCars(ANeonPedestrian& Person)
{
	for (const FCar& Car : Cars)
	{
		if (Car.Speed < 280)
		{
			continue;
		}
		const FVector2D From = FVector2D(Person.Place) - Car.Middle;
		const FVector2D Way = Car.Moving / Car.Speed;
		const double Ahead = (From | Way) - Car.Outside.GetExtent().X;
		const double Side = From | RightOf(Way);
		const double Half = Car.Outside.GetExtent().Y + Shoulder + 35;
		if (Ahead < -200 || Ahead > Car.Speed * 1.6 || FMath::Abs(Side) > Half || FMath::Abs(Person.Place.Z - Car.Origin.Z) > 250)
		{
			continue;
		}
		// Drivers brake for people. Only a car that would have to brake very hard is dangerous.
		const double Braking = FMath::Square(Car.Speed) / (2 * FMath::Max(Ahead - 80, 40.0));
		if (Braking < (Car.bPlayer ? 380 : 750))
		{
			continue;
		}
		const float Arrives = static_cast<float>(FMath::Max(Ahead, 0.0) / Car.Speed);
		if (Person.bSlow && Arrives > 0.25f)
		{
			continue; // Notices it too late
		}
		// To the nearer side, away from the path
		const FVector2D Away = RightOf(Way) * (Side >= 0 ? 1 : -1);
		Person.Doing = ENeonDoing::Dodging;
		Person.Until = Now + 0.55f;
		Person.Wish = Away * FMath::Clamp((Half - FMath::Abs(Side) + 60) / 0.35, 260.0, 520.0) + Way * 40;
		Person.Danger = FVector(Car.Middle, Person.Place.Z);
		Person.bHasSpot = false;
		Person.ReactAt = 0;
		Shout(Person);
		Scare(Person.Place, 700);
		return;
	}
}

void UNeonCrowd::Shout(const ANeonPedestrian& Person)
{
	// Many at once would only be noise.
	if (Now < NextShout || FVector::DistSquared2D(Person.Place, Eye) > FMath::Square(6000))
	{
		return;
	}
	NextShout = Now + Random.FRandRange(0.12f, 0.35f);
	if (UNeonAudio* Audio = UNeonAudio::Get(this))
	{
		Audio->Play(TEXT("Scream"), Person.Place + FVector(0, 0, 160), Random.FRandRange(0.7f, 1.0f), Random.FRandRange(0.9f, 1.12f));
	}
}

void UNeonCrowd::Scare(const FVector& At, float Radius)
{
	// Many hits in one place are one danger.
	for (FDanger& Danger : Dangers)
	{
		if (FVector::DistSquared2D(Danger.At, At) < FMath::Square(300))
		{
			Danger.Radius = FMath::Max(Danger.Radius, Radius);
			Danger.Until = Now + 0.6f;
			return;
		}
	}
	Dangers.Add({At, Radius, Now, Now + 0.6f});
}

void UNeonCrowd::GetPeople(const FVector& At, float Radius, TArray<ANeonPedestrian*>& Out) const
{
	ForNear(FVector2D(At), Radius, [&Out](ANeonPedestrian& Person) { Out.Add(&Person); });
}

// ---- Coming and going ----

bool UNeonCrowd::IsInView(const FVector& At, float Margin) const
{
	const FVector2D To(At - Eye);
	const double Distance = To.Size();
	return Distance < 150 || (To | EyeForward) > Distance * FMath::Cos(FMath::DegreesToRadians(FMath::Min(HalfView + Margin, 175.0f)));
}

bool UNeonCrowd::IsHidden(const FVector& At) const
{
	if (!IsInView(At, 10))
	{
		// Not so near that somebody stands there after a quick turn
		return FVector::DistSquared2D(At, Eye) > FMath::Square(1300);
	}
	// Behind a building: neither the head nor the knees can be seen.
	const FCollisionObjectQueryParams Walls(ECC_WorldStatic);
	return GetWorld()->LineTraceTestByObjectType(Eye, At + FVector(0, 0, 185), Walls, GetQuery()) && GetWorld()->LineTraceTestByObjectType(Eye, At + FVector(0, 0, 60), Walls, GetQuery());
}

void UNeonCrowd::UpdateNumbers()
{
	const UNeonCrowdSettings& Set = Settings();
	if (Now >= NextEdgeSearch)
	{
		NextEdgeSearch = Now + 0.5f;
		NearEdges.Reset();
		NearSums.Reset();
		float Sum = 0;
		for (int32 Edge = 0; Edge < Middles.Num(); ++Edge)
		{
			if (Pulls[Edge] > 0 && FVector::DistSquared2D(Middles[Edge], Eye) < FMath::Square(Set.Reach))
			{
				Sum += Pulls[Edge];
				NearEdges.Add(Edge);
				NearSums.Add(Sum);
			}
		}
		Wanted = FMath::RoundToInt32(FMath::Min(Sum * Set.PeoplePer100, static_cast<float>(Set.MostPeople)) * Density);
	}

	int32 Count = 0;
	for (const ANeonPedestrian* Person : Crowd)
	{
		Count += IsValid(Person) && Person->bActive ? 1 : 0;
	}
	const bool bFilling = FramesToFill > 0;
	FramesToFill = FMath::Max(0, FramesToFill - 1);

	// Those who are too far away go. If there are too many, also those that nobody sees.
	int32 Looks = bFilling ? Crowd.Num() : 4;
	for (int32 Step = 0; Step < Crowd.Num() && Looks > 0; ++Step)
	{
		NextCheck = (NextCheck + 1) % Crowd.Num();
		ANeonPedestrian* Person = Crowd[NextCheck];
		if (!IsValid(Person) || !Person->bActive)
		{
			continue;
		}
		const double Distance = FVector::Dist2D(Person->Place, Eye);
		const bool bFar = Distance > Set.Reach + 800;
		const bool bLost = Person->StuckTimes > 3 || Person->Place.Z < -15000;
		if (bFar || bLost || Count > Wanted + 4)
		{
			--Looks;
			if (bFar || IsHidden(Person->Place))
			{
				Vanish(*Person);
				--Count;
			}
		}
	}

	int32 Tries = bFilling ? 60 : 3;
	while (Count < Wanted && Tries-- > 0)
	{
		Count += Appear(bFilling);
	}
}

bool UNeonCrowd::IsTaken(const FVector& At, float Radius) const
{
	for (const TArray<TObjectPtr<ANeonPedestrian>>* List : {&Crowd, &Scripted})
	{
		for (const ANeonPedestrian* Other : *List)
		{
			if (IsValid(Other) && Other->bActive && (FVector::DistSquared2D(Other->Place, At) < FMath::Square(Radius) || (Other->bHasSpot && FVector::DistSquared2D(Other->Spot, At) < FMath::Square(Radius))))
			{
				return true;
			}
		}
	}
	return false;
}

bool UNeonCrowd::MayAppear(FVector& At, bool bAnywhere) const
{
	const double Distance = FVector::Dist2D(At, Eye);
	if (Distance > Settings().Reach || Distance < (bAnywhere ? 250 : 1300) || (!bAnywhere && Distance < Settings().PopDistance && !IsHidden(At)))
	{
		return false;
	}
	// The plan of the sidewalks is only roughly right between two corners, so look for the ground from further up.
	float Height = 0;
	if (!FindGround(At, Height, 130) || GetWorld()->OverlapAnyTestByObjectType(FVector(At.X, At.Y, Height + 100), FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionShape::MakeCapsule(Shoulder, 70), GetQuery()))
	{
		return false;
	}
	// Not on a bench or a wall
	for (const FVector2D& Aside : {FVector2D(70, 0), FVector2D(-70, 0), FVector2D(0, 70), FVector2D(0, -70)})
	{
		float Beside = 0;
		if (FindGround(FVector(At.X + Aside.X, At.Y + Aside.Y, Height), Beside, 130) && Beside < Height - 30)
		{
			return false;
		}
	}
	At.Z = Height;
	return true;
}

int32 UNeonCrowd::Appear(bool bAnywhere)
{
	if (NearSums.IsEmpty())
	{
		return 0;
	}
	if (Random.FRand() < 0.06f)
	{
		return AppearGroup(bAnywhere);
	}
	const int32 EdgeIndex = PickEdge();
	const FNeonWalkEdge& Edge = City->GetWalkEdges()[EdgeIndex];
	const bool bForward = Random.FRand() < 0.5f;
	const int32 From = bForward ? Edge.A : Edge.B;
	const int32 To = bForward ? Edge.B : Edge.A;
	const FVector Start = City->GetWalkNodes()[From].At;
	const FVector End = City->GetWalkNodes()[To].At;
	const bool bCrosswalk = IsCrosswalk(EdgeIndex);
	if (bCrosswalk && !bAnywhere)
	{
		return 0;
	}

	// Most people keep to the left, like the cars.
	const float Lane = Random.FRand() < 0.72f ? Random.FRandRange(-1.0f, -0.05f) : Random.FRandRange(0.0f, 1.0f);
	const FVector2D Side = RightOf(FVector2D(End - Start).GetSafeNormal());
	const float Room = GetRoom(EdgeIndex) - Shoulder - 12;
	FVector At = bCrosswalk ? Start : FMath::Lerp(Start, End, Random.FRandRange(0.05, 0.95)) + FVector(Side * (Lane * FMath::Max(Room, 0.0f)), 0);
	if ((!bCrosswalk && IsTaken(At, 85)) || !MayAppear(At, bAnywhere))
	{
		return 0;
	}
	ANeonPedestrian* Free = TakeFree();
	if (!Free)
	{
		return 0;
	}
	ANeonPedestrian& Person = *Free;
	Person.Lane = Lane;
	Person.Place = At;
	Person.Usual = Random.FRandRange(Settings().SlowWalk, Settings().FastWalk) * (Person.bHasUmbrella ? 0.97f : 1.05f) * (Person.bHasPhone ? 0.88f : 1.0f);
	if (!PlanWalk(Person, bCrosswalk ? INDEX_NONE : From, bCrosswalk ? From : To, bCrosswalk ? To : INDEX_NONE))
	{
		return 0;
	}
	const FVector2D Way(Person.Way[Person.Next].At - At);
	Person.Yaw = Way.SizeSquared() > 100 ? YawOf(Way) : YawOf(FVector2D(End - Start));
	Enter(Person);
	Person.Doing = ENeonDoing::Walking;
	if (bCrosswalk)
	{
		// Waits at the curb already, or crosses if there is time.
		ThinkWalk(Person);
		if (Person.bHasSpot)
		{
			Person.Place = Person.Spot;
			Person.Ground = static_cast<float>(Person.Spot.Z);
			Person.Yaw = Person.StandingYaw;
			ShowBody(Person);
		}
		return 1;
	}
	Person.Moving = FVector2D(FRotator(0, Person.Yaw, 0).Vector()) * Person.Usual;

	if (Random.FRand() < Settings().PairShare / 2)
	{
		// Somebody at the side, who does what the first one does
		const float Left = Random.FRand() < 0.5f ? -1 : 1;
		FVector Near = At + FVector(RightOf(FVector2D(FRotator(0, Person.Yaw, 0).Vector())) * (Left * 72), 0);
		ANeonPedestrian* Friend = IsTaken(Near, 50) || !MayAppear(Near, bAnywhere) || FMath::Abs(Near.Z - At.Z) > 12 || !IsWayFree(At, Near, Shoulder) ? nullptr : TakeFree();
		if (Friend)
		{
			Person.Usual *= 0.92f;
			Friend->Place = Near;
			Friend->Usual = Person.Usual;
			Friend->Lane = Person.Lane;
			Friend->Yaw = Person.Yaw;
			Friend->Way.Reset();
			Enter(*Friend);
			Friend->Moving = Person.Moving;
			Friend->Leader = &Person;
			Friend->Beside = Left;
			Friend->Doing = ENeonDoing::Following;
			Friend->Talker = 1;
			Person.Talkers = Friend->Talkers = 2;
			Person.Talk = Friend->Talk = Random.RandHelper(1000);
			return 2;
		}
	}
	return 1;
}

int32 UNeonCrowd::AppearGroup(bool bAnywhere)
{
	const int32 EdgeIndex = PickEdge();
	const FNeonWalkEdge& Edge = City->GetWalkEdges()[EdgeIndex];
	const FVector Start = City->GetWalkNodes()[Edge.A].At;
	const FVector End = City->GetWalkNodes()[Edge.B].At;
	if (IsCrosswalk(EdgeIndex) || Edge.Width < 380 || FVector::DistSquared2D(Start, End) < FMath::Square(500))
	{
		return 0;
	}
	// At the side, so that others can pass
	const FVector2D Side = RightOf(FVector2D(End - Start).GetSafeNormal()) * (Random.FRand() < 0.5f ? -1 : 1);
	const FVector Middle = FMath::Lerp(Start, End, Random.FRandRange(0.25, 0.75)) + FVector(Side * (GetRoom(EdgeIndex) - 90), 0);
	const int32 Count = 2 + Random.RandHelper(3);
	const double Radius = 30 + Count * 11;
	const double First = Random.FRand() * 360;
	TArray<FVector, TInlineAllocator<4>> Places;
	for (int32 Index = 0; Index < Count; ++Index)
	{
		FVector At = Middle + FRotator(0, First + 360.0 * Index / Count, 0).Vector() * Radius;
		if (IsTaken(At, 90) || !MayAppear(At, bAnywhere) || (Index > 0 && FMath::Abs(At.Z - Places[0].Z) > 10))
		{
			return 0;
		}
		Places.Add(At);
	}
	const float Seconds = Random.FRandRange(25.0f, 120.0f);
	const int32 Talk = Random.RandHelper(1000);
	int32 Came = 0;
	for (const FVector& At : Places)
	{
		ANeonPedestrian* Person = TakeFree();
		if (!Person)
		{
			break;
		}
		Person->Place = At;
		Person->Yaw = YawOf(FVector2D(Middle - At));
		Person->Usual = Random.FRandRange(Settings().SlowWalk, Settings().FastWalk);
		Person->Way.Reset();
		Enter(*Person);
		Stay(*Person, At, Person->Yaw, Seconds + Random.FRand() * 1.5f);
		Person->Talkers = Count;
		Person->Talker = Came++;
		Person->Talk = Talk;
		Person->TalkMiddle = FVector2D(Middle);
	}
	return Came;
}

void UNeonCrowd::Enter(ANeonPedestrian& Person)
{
	Person.bActive = true;
	Person.bDown = false;
	Person.Doing = ENeonDoing::Standing;
	Person.Leader = nullptr;
	Person.Beside = 0;
	Person.Talkers = 0;
	Person.Talker = 0;
	Person.bTakesPicture = false;
	Person.bHasSpot = false;
	Person.bSlow = Random.FRand() < Settings().SlowShare;
	Person.Ground = static_cast<float>(Person.Place.Z);
	Person.SinceGround = 1000;
	Person.StandingYaw = Person.RestYaw = Person.Yaw;
	Person.Moving = Person.Wish = FVector2D::ZeroVector;
	Person.StartDelay = 0;
	Person.NextStop = Now + Random.FRandRange(10.0f, 150.0f);
	Person.NextGlance = Now + Random.FRandRange(1.0f, 8.0f);
	Person.ReactAt = 0;
	Person.StuckTimes = 0;
	Person.StuckAt = Person.Place;
	Person.StuckSince = Now;
	Person.Rested = 0;
	Person.Tipped = 0;
	Person.NextThought = Now + Random.FRand() * 0.1f;
	Person.Pose = ChoosePose(Person);
	Person.SetActorLocationAndRotation(Person.Place, FRotator(0, Person.Yaw, 0));
	Person.SetActorHiddenInGame(false);
	Person.Body->SetComponentTickEnabled(true);
	ShowBody(Person);
}

void UNeonCrowd::Vanish(ANeonPedestrian& Person)
{
	EndLimp(Person);
	Person.bActive = false;
	Person.bHasSpot = false;
	Person.bDown = false;
	Person.Doing = ENeonDoing::Standing;
	Person.Leader = nullptr;
	Person.Way.Reset();
	Person.Moving = FVector2D::ZeroVector;
	Person.SetActorHiddenInGame(true);
	Person.Body->SetComponentTickEnabled(false);
}

// ---- Ways ----

int32 UNeonCrowd::PickEdge() const
{
	const int32 Index = Algo::LowerBound(NearSums, Random.FRand() * NearSums.Last());
	return NearEdges[FMath::Min(Index, NearEdges.Num() - 1)];
}

float UNeonCrowd::GetRoom(int32 Edge) const
{
	const FNeonWalkEdge& Walk = City->GetWalkEdges()[Edge];
	// On the crossing all cars stand, so people walk where they want.
	const float Width = IsCrosswalk(Edge) && Walk.Signal != INDEX_NONE ? Walk.Width * 1.6f : Walk.Width;
	return FMath::Clamp(Width / 2, 30.0f, 380.0f);
}

int32 UNeonCrowd::FindEdge(int32 A, int32 B) const
{
	const TArray<FNeonWalkNode>& Nodes = City->GetWalkNodes();
	if (Nodes.IsValidIndex(A))
	{
		for (const int32 Edge : Nodes[A].Edges)
		{
			if (City->GetWalkEdges()[Edge].Other(A) == B)
			{
				return Edge;
			}
		}
	}
	return INDEX_NONE;
}

void UNeonCrowd::AddNodes(ANeonPedestrian& Person, TConstArrayView<int32> Route, int32 Before) const
{
	for (const int32 Node : Route)
	{
		FNeonWayPoint& Point = Person.Way.AddDefaulted_GetRef();
		Point.At = City->GetWalkNodes()[Node].At;
		Point.Node = Node;
		Point.Edge = FindEdge(Before, Node);
		Point.Room = Point.Edge != INDEX_NONE ? GetRoom(Point.Edge) : FMath::Clamp(City->GetWalkNodes()[Node].Radius, 50.0f, 300.0f);
		Before = Node;
	}
}

bool UNeonCrowd::PlanWalk(ANeonPedestrian& Person, int32 From, int32 First, int32 Second)
{
	const TArray<FNeonWalkNode>& Nodes = City->GetWalkNodes();
	if (!Nodes.IsValidIndex(First) || NearSums.IsEmpty())
	{
		return false;
	}
	if (RouteFrame == Frame && FramesToFill == 0)
	{
		return false; // One search per frame. The next try comes in a moment.
	}
	RouteFrame = Frame;
	// Busy places are drawn more often, and far ones are worth more. So most ways lead over the crossing.
	int32 Goal = First;
	double Best = 0;
	for (int32 Try = 0; Try < 6; ++Try)
	{
		const FNeonWalkEdge& Edge = City->GetWalkEdges()[PickEdge()];
		const double Score = FMath::Clamp(FVector::Dist2D(Nodes[Edge.A].At, Person.Place) / 5500, 0.05, 1.0) * Random.FRandRange(0.4f, 1.0f);
		if (Score > Best)
		{
			Best = Score;
			Goal = Edge.A;
		}
	}
	TArray<int32> Route = City->FindWalkRoute(Second != INDEX_NONE ? Second : First, Goal);
	if (Route.IsEmpty())
	{
		Route = {Second != INDEX_NONE ? Second : First};
	}
	if (Second != INDEX_NONE)
	{
		Route.Insert(First, 0);
	}
	if (From != INDEX_NONE && Route.Num() > 1 && Route[1] == From)
	{
		// The other way around is shorter.
		From = First;
		Route.RemoveAt(0);
	}
	Person.Way.Reset();
	Person.Next = 1;
	FNeonWayPoint& Start = Person.Way.AddDefaulted_GetRef();
	Start.At = From != INDEX_NONE ? Nodes[From].At : Person.Place;
	Start.Node = From;
	AddNodes(Person, Route, From);
	return true;
}

void UNeonCrowd::PlanTo(ANeonPedestrian& Person, const FVector& Goal)
{
	Person.Way.Reset();
	Person.Next = 1;
	FNeonWayPoint Start;
	Start.At = Person.Place;
	Person.Way.Add(Start);
	FNeonWayPoint End;
	End.At = Goal;
	End.Room = 80;

	const bool bStraight = FVector::DistSquared2D(Person.Place, Goal) < FMath::Square(2500) && IsWayFree(Person.Place, Goal, Shoulder);
	if (!bStraight && City.IsValid() && City->IsReady())
	{
		const TArray<FNeonWalkNode>& Nodes = City->GetWalkNodes();
		TArray<int32> Route = City->FindWalkRoute(City->FindWalkNode(Person.Place), City->FindWalkNode(Goal));
		int32 Before = INDEX_NONE;
		// The nearest nodes can lie behind the start or behind the goal. Leave them out if the direct way is free.
		const auto IsDetour = [&](const FVector& Here, int32 Behind, int32 Ahead)
		{
			const FVector2D Way(Nodes[Ahead].At - Nodes[Behind].At);
			return ((FVector2D(Here - Nodes[Behind].At)) | Way) > 0 && !IsCrosswalk(FindEdge(Behind, Ahead)) && IsWayFree(Here, Nodes[Ahead].At, Shoulder);
		};
		while (Route.Num() > 1 && IsDetour(Person.Place, Route[0], Route[1]))
		{
			Before = Route[0];
			Route.RemoveAt(0);
		}
		while (Route.Num() > 1 && IsDetour(Goal, Route.Last(), Route.Last(1)))
		{
			Route.Pop();
		}
		AddNodes(Person, Route, Before);
	}
	Person.Way.Add(End);
}

void UNeonCrowd::PlanEscape(ANeonPedestrian& Person)
{
	Person.Way.Reset();
	Person.Next = 1;
	FNeonWayPoint Start;
	Start.At = Person.Place;
	Person.Way.Add(Start);
	if (!City.IsValid() || !City->IsReady())
	{
		return;
	}
	const TArray<FNeonWalkNode>& Nodes = City->GetWalkNodes();
	const FVector2D Danger(Person.Danger);
	const FVector2D Here(Person.Place);

	// The first corner: near, and not past the danger
	int32 Current = INDEX_NONE;
	double Best = -BIG_NUMBER;
	const auto Consider = [&](int32 Node)
	{
		if (Nodes.IsValidIndex(Node))
		{
			const FVector2D To = FVector2D(Nodes[Node].At) - Here;
			const double Score = FVector2D::Distance(FVector2D(Nodes[Node].At), Danger) - To.Size() * 0.6 - ((To.GetSafeNormal() | (Danger - Here).GetSafeNormal()) > 0.5 ? 1200 : 0);
			if (Score > Best)
			{
				Best = Score;
				Current = Node;
			}
		}
	};
	const int32 Nearest = City->FindWalkNode(Person.Place, 3500);
	Consider(Nearest);
	if (Nearest != INDEX_NONE)
	{
		for (const int32 Edge : Nodes[Nearest].Edges)
		{
			if (FVector::DistSquared2D(Nodes[City->GetWalkEdges()[Edge].Other(Nearest)].At, Person.Place) < FMath::Square(2500))
			{
				Consider(City->GetWalkEdges()[Edge].Other(Nearest));
			}
		}
	}
	if (Current == INDEX_NONE)
	{
		return;
	}
	// Then always away from it, over the road only if there is no other way
	TArray<int32, TInlineAllocator<16>> Route = {Current};
	double Length = FVector2D::Distance(Here, FVector2D(Nodes[Current].At));
	while (Length < 9000 && Route.Num() < 16)
	{
		int32 Next = INDEX_NONE;
		double Score = -0.2;
		for (const int32 Edge : Nodes[Current].Edges)
		{
			const int32 Other = City->GetWalkEdges()[Edge].Other(Current);
			const double Step = FMath::Max(FVector::Dist2D(Nodes[Current].At, Nodes[Other].At), 1.0);
			const double Gain = (FVector2D::Distance(FVector2D(Nodes[Other].At), Danger) - FVector2D::Distance(FVector2D(Nodes[Current].At), Danger)) / Step - (IsCrosswalk(Edge) ? 0.9 : 0) + Random.FRand() * 0.35;
			if (Gain > Score && !Route.Contains(Other))
			{
				Score = Gain;
				Next = Other;
			}
		}
		if (Next == INDEX_NONE)
		{
			break;
		}
		Length += FVector::Dist2D(Nodes[Current].At, Nodes[Next].At);
		Route.Add(Next);
		Current = Next;
	}
	AddNodes(Person, Route, INDEX_NONE);
}

bool UNeonCrowd::MayCross(const ANeonPedestrian& Person, int32 Edge, const FVector& Far) const
{
	const double Length = FVector::Dist2D(Person.Place, Far);
	const int32 Signal = City->GetWalkEdges()[Edge].Signal;
	if (Signal != INDEX_NONE)
	{
		// The rest of the yellow light is the reserve. Long ways need a quick step.
		return City->GetLight(Signal) == ENeonLight::Green && City->GetGreenLeft(Signal) + 1 > Length / FMath::Max(Person.Usual * 1.35, 215.0) + (Person.Doing == ENeonDoing::Waiting ? 0.4 : 0);
	}
	// Without a light people let the cars pass that can't stop anymore.
	const FVector2D Middle(Middles[Edge]);
	for (const FCar& Car : Cars)
	{
		if (Car.Speed > 150)
		{
			const FVector2D To = Middle - Car.Middle;
			const FVector2D Way = Car.Moving / Car.Speed;
			const double Ahead = To | Way;
			if (Ahead > -300 && Ahead < Car.Speed * 2.2 && FMath::Abs(To | RightOf(Way)) < Length / 2 + 100)
			{
				return false;
			}
		}
	}
	return true;
}

const UNeonCrowd::FCurb& UNeonCrowd::GetCurb(int32 Edge, int32 Node)
{
	const FIntPoint Key(Edge, Node);
	if (const FCurb* Known = Curbs.Find(Key))
	{
		return *Known;
	}
	FCurb& Curb = Curbs.Add(Key);
	const FVector Corner = City->GetWalkNodes()[Node].At;
	Curb.Out = FVector2D(City->GetWalkNodes()[City->GetWalkEdges()[Edge].Other(Node)].At - Corner).GetSafeNormal();
	const FVector2D Side = RightOf(Curb.Out);
	const int32 Columns = FMath::Clamp(FMath::RoundToInt32((GetRoom(Edge) + 110) / 82), 2, 6);
	struct FFound
	{
		FVector At;
		float Order;
	};
	TArray<FFound> Found;
	for (int32 Column = -Columns; Column <= Columns; ++Column)
	{
		// From the sidewalk towards the road until the ground drops: that is the curb.
		const FVector2D Base = FVector2D(Corner) + Side * (Column * 82 + Random.FRandRange(-15.0f, 15.0f));
		float Last = 0;
		double Edge2 = 0;
		if (!FindGround(FVector(Base - Curb.Out * 120, Corner.Z), Last) || FMath::Abs(Last - Corner.Z) > 40)
		{
			continue;
		}
		for (double Out = -120; Out <= 480; Out += 30)
		{
			float Height = 0;
			if (!FindGround(FVector(Base + Curb.Out * Out, Last), Height) || FMath::Abs(Height - Last) > 8)
			{
				Edge2 = Out;
				break;
			}
			Last = Height;
		}
		// Free ground behind the curb. The last meter and a half stays free for people who pass.
		FHitResult Behind;
		const FVector Trunk(Base + Curb.Out * (Edge2 - 40), Last + TrunkMiddle);
		const double Deep = GetWorld()->SweepSingleByObjectType(Behind, Trunk, Trunk - FVector(Curb.Out * 650, 0), FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionShape::MakeCapsule(16, TrunkHalf), GetQuery()) ? (Behind.bStartPenetrating ? 0 : Behind.Distance) : 650;
		const int32 Rows = FMath::Clamp(FMath::FloorToInt32((Deep - 100) / 84), 1, 5);
		for (int32 Row = 0; Row < Rows; ++Row)
		{
			const FVector2D At = Base + Curb.Out * (Edge2 - 48 - Row * 84 + Random.FRandRange(-14.0f, 14.0f));
			float Height = 0;
			if (FindGround(FVector(At, Corner.Z), Height) && FMath::Abs(Height - Corner.Z) < 40 && !GetWorld()->OverlapAnyTestByObjectType(FVector(At, Height + 100), FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionShape::MakeCapsule(Shoulder, 65), GetQuery()))
			{
				Found.Add({FVector(At, Height), Row + FMath::Abs(Column) * 0.35f});
			}
		}
	}
	Found.Sort([](const FFound& A, const FFound& B) { return A.Order < B.Order; });
	for (const FFound& Place : Found)
	{
		Curb.Spots.Add(Place.At);
	}
	return Curb;
}

bool UNeonCrowd::FindGround(const FVector& At, float& OutHeight, float Up) const
{
	FHitResult Hit;
	if (GetWorld()->LineTraceSingleByObjectType(Hit, At + FVector(0, 0, Up), At - FVector(0, 0, 160), FCollisionObjectQueryParams(ECC_WorldStatic), GetQuery()) && Hit.ImpactNormal.Z > 0.5)
	{
		OutHeight = static_cast<float>(Hit.ImpactPoint.Z);
		return true;
	}
	return false;
}

bool UNeonCrowd::IsWayFree(const FVector& From, const FVector& To, float Radius) const
{
	const FVector Up(0, 0, TrunkMiddle);
	return !GetWorld()->SweepTestByObjectType(From + Up, To + Up, FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionShape::MakeCapsule(Radius, TrunkHalf), GetQuery());
}

// ---- Steering ----

FVector2D UNeonCrowd::Steer(const ANeonPedestrian& Person, const FVector2D& Aim, float Speed, bool bFeel) const
{
	// After Moussaid, Helbing and Theraulaz (2011), "How simple rules determine pedestrian behavior": look in some directions,
	// see how far each one is free, and take the one that brings you nearest to the goal.
	const FVector2D Here(Person.Place);
	FVector2D Straight = Aim - Here;
	const double Distance = Straight.Size();
	if (Distance < 3 || Speed < 1)
	{
		return FVector2D::ZeroVector;
	}
	Straight /= Distance;
	const double Horizon = FMath::Min(FMath::Clamp(Speed * 3.0, 220.0, 700.0), Distance + 60);

	TArray<FThing, TInlineAllocator<32>> Things;
	const bool bHasty = Speed > 260;
	// Whoever doesn't get ahead squeezes through between the others.
	const double Patience = Person.Doing == ENeonDoing::Walking ? FMath::Clamp(1.5 - (Now - Person.StuckSince) * 0.4, 0.3, 1.0) : 1.0;
	ForNear(Here, FMath::Min(Horizon, 450.0), [&](const ANeonPedestrian& Other)
	{
		if (&Other == &Person || Things.Num() >= 24 || Other.Leader == &Person || Person.Leader == &Other)
		{
			return;
		}
		const FVector2D To = FVector2D(Other.Place) - Here;
		// Nobody watches people behind them.
		if ((To | Straight) > -30)
		{
			const double Umbrellas = Person.bHasUmbrella && Other.bHasUmbrella ? 16 : 0;
			Things.Add({To, Other.Moving, (Shoulder * 2 + (bHasty ? 4 : 14) + Umbrellas) * Patience});
		}
	});
	if (bPlayerWalks && Person.Leader != PlayerActor && FMath::Abs(Player.Z - Person.Place.Z) < 250)
	{
		const FVector2D To = FVector2D(Player) - Here;
		if (To.SizeSquared() < FMath::Square(600) && (To | Straight) > -50)
		{
			// The player gets more room than others.
			Things.Add({To, PlayerMoving, Shoulder * 2 + 38});
		}
	}
	for (const FCar& Car : Cars)
	{
		const FVector2D To = Car.Middle - Here;
		if (To.SizeSquared() < FMath::Square(900) && FMath::Abs(Car.Origin.Z - Person.Place.Z) < 250)
		{
			// A car is a row of discs.
			const FVector Half = Car.Outside.GetExtent();
			const double Radius = Half.Y + Shoulder + 12;
			for (const double Along : {-1.0, -0.33, 0.33, 1.0})
			{
				Things.Add({To + Car.Forward * (Along * (Half.X - Half.Y)), Car.Moving, Radius});
			}
		}
	}

	static constexpr double Angles[] = {0, -11, 11, -23, 23, -37, 37, -53, 53, -72, 72, -95, 95};
	constexpr int32 Count = UE_ARRAY_COUNT(Angles);
	double Costs[Count];
	double Free[Count];
	FVector2D Ways[Count];

	// The borders of the sidewalk
	double Aside = 0;
	double Room = BIG_NUMBER;
	FVector2D Along = Straight;
	if (Person.Way.IsValidIndex(Person.Next) && Person.Next > 0 && Person.Doing != ENeonDoing::Waiting)
	{
		const FVector2D From(Person.Way[Person.Next - 1].At);
		const FVector2D Piece = FVector2D(Person.Way[Person.Next].At) - From;
		if (Piece.SizeSquared() > 100)
		{
			Along = Piece.GetSafeNormal();
			Aside = (Here - From) | RightOf(Along);
			Room = Person.Way[Person.Next].Room - 18;
		}
	}

	for (int32 Index = 0; Index < Count; ++Index)
	{
		const FVector2D Way = Straight.GetRotated(Angles[Index]);
		const FVector2D Velocity = Way * Speed;
		double Until = Horizon;
		for (const FThing& Thing : Things)
		{
			const FVector2D Closing = Velocity - Thing.Moving;
			const double B = Thing.At | Closing;
			if (B <= 0)
			{
				continue;
			}
			const double A = FMath::Max(Closing.SizeSquared(), 1.0);
			const double C = Thing.At.SizeSquared() - FMath::Square(Thing.Radius);
			if (C <= 0)
			{
				// Too near already: only ways apart are free.
				Until = FMath::Min(Until, B * B > A * Thing.At.SizeSquared() * 0.1 ? 0.0 : Until);
				continue;
			}
			const double Root = B * B - A * C;
			if (Root > 0)
			{
				Until = FMath::Min(Until, Speed * (B - FMath::Sqrt(Root)) / A);
			}
		}
		Ways[Index] = Way;
		Free[Index] = Until;
		// People keep left here, so to the left is a bit better.
		Costs[Index] = Horizon * Horizon + Until * Until - 2 * Horizon * Until * FMath::Cos(FMath::DegreesToRadians(Angles[Index])) + (Angles[Index] > 0 ? 0.015 * Horizon * Horizon : 0);
		if (Room < BIG_NUMBER)
		{
			const double Later = Aside + (Way | RightOf(Along)) * FMath::Min(Horizon, 170.0);
			const double Out = FMath::Abs(Later) - Room;
			if (Out > 0 && FMath::Abs(Later) > FMath::Abs(Aside))
			{
				Costs[Index] += Horizon * Horizon * FMath::Min(Out / 90, 1.0) * 0.8;
			}
		}
	}

	// Walls, poles and parked things: feel along the best way, and take the next one if it is blocked.
	int32 Best = 0;
	const int32 Feelers = bFeel ? 4 : 2;
	for (int32 Try = 0; Try <= Feelers; ++Try)
	{
		Best = 0;
		for (int32 Index = 1; Index < Count; ++Index)
		{
			Best = Costs[Index] < Costs[Best] ? Index : Best;
		}
		if (Try == Feelers)
		{
			break;
		}
		const double Reach = FMath::Min3(Free[Best], bHasty ? 300.0 : 190.0, Distance) + Shoulder;
		const FVector From = Person.Place + FVector(0, 0, TrunkMiddle);
		FHitResult Hit;
		if (Reach < Shoulder + 5 || !GetWorld()->SweepSingleByObjectType(Hit, From, From + FVector(Ways[Best] * Reach, 0), FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionShape::MakeCapsule(18, TrunkHalf), GetQuery()) || Hit.ImpactNormal.Z > 0.7)
		{
			break;
		}
		const double Until = FMath::Max(Hit.bStartPenetrating ? 0.0 : Hit.Distance - Shoulder, 0.0);
		Free[Best] = FMath::Min(Free[Best], Until);
		Costs[Best] = FMath::Max(Costs[Best] + 0.05 * Horizon * Horizon, Horizon * Horizon + Until * Until - 2 * Horizon * Until * FMath::Cos(FMath::DegreesToRadians(Angles[Best])) + 0.25 * Horizon * Horizon);
	}
	// Slow enough to stop in half a second
	return Ways[Best] * FMath::Min(static_cast<double>(Speed), Free[Best] / 0.55);
}

// ---- What people do ----

void UNeonCrowd::Think(ANeonPedestrian& Person)
{
	if (!Person.bScripted && !Person.bDown)
	{
		if (Person.Doing != ENeonDoing::Dodging)
		{
			WatchCars(Person);
		}
		NoticeDanger(Person);
		if (Person.ReactAt > 0 && Now >= Person.ReactAt && Person.Doing != ENeonDoing::Dodging)
		{
			Person.ReactAt = 0;
			Person.Doing = ENeonDoing::Fleeing;
			Person.FleeSpeed = Random.FRandRange(Settings().PanicSpeed.X, Settings().PanicSpeed.Y);
			Person.Leader = nullptr;
			Person.Beside = 0;
			Person.bHasSpot = false;
			PlanEscape(Person);
		}
	}

	switch (Person.Doing)
	{
	case ENeonDoing::Standing:
		Person.Wish = FVector2D::ZeroVector;
		if (!Person.bScripted)
		{
			StartWalking(Person);
		}
		break;
	case ENeonDoing::Walking:
		ThinkWalk(Person);
		break;
	case ENeonDoing::Waiting:
		ThinkWait(Person);
		break;
	case ENeonDoing::Busy:
		if (Now >= Person.Until)
		{
			LeaveSpot(Person);
			StartWalking(Person);
		}
		else
		{
			StayAtSpot(Person);
		}
		break;
	case ENeonDoing::Following:
		if (Person.Beside != 0)
		{
			ThinkBeside(Person);
		}
		else
		{
			ThinkPursue(Person);
		}
		break;
	case ENeonDoing::Chasing:
		ThinkPursue(Person);
		break;
	case ENeonDoing::Fleeing:
		if (Now >= Person.CalmAt)
		{
			StartWalking(Person);
		}
		else if (!FollowWay(Person, Person.FleeSpeed, false))
		{
			// Nowhere to go: hides on the spot
			Person.Wish = FVector2D::ZeroVector;
			Person.StandingYaw = YawOf(FVector2D(Person.Danger - Person.Place));
		}
		break;
	case ENeonDoing::Dodging:
		if (Now >= Person.Until)
		{
			Person.Doing = ENeonDoing::Standing;
			Flee(Person, Person.Danger, 0.01f);
		}
		break;
	case ENeonDoing::Down:
		if (!Person.bScripted && Now >= Person.Until && Person.Moving.SizeSquared() < 100)
		{
			Person.GetUp();
		}
		break;
	case ENeonDoing::GettingUp:
		if (Now >= Person.Until)
		{
			EndLimp(Person);
			Person.bDown = false;
			Person.Tipped = 0;
			Person.StandingYaw = Person.Yaw;
			Person.Doing = Person.bScripted ? Person.Before : ENeonDoing::Standing;
			if (!Person.bScripted)
			{
				Flee(Person, Person.Danger, 0.01f);
			}
		}
		break;
	}

	WatchPlayer(Person);
	const bool bNear = FVector::DistSquared2D(Person.Place, Eye) < FMath::Square(Settings().ShadowReach * (Person.bNear ? 1.1 : 1.0));
	if (bNear != Person.bNear)
	{
		// Shadows and reflections of people far away cost more than they show.
		Person.bNear = bNear;
		TArray<USceneComponent*> Parts;
		Person.Body->GetChildrenComponents(true, Parts);
		Parts.Add(Person.Body);
		for (USceneComponent* Part : Parts)
		{
			if (UPrimitiveComponent* Thing = Cast<UPrimitiveComponent>(Part))
			{
				Thing->SetCastShadow(bNear);
				Thing->SetVisibleInRayTracing(bNear);
			}
		}
	}
	if (Person.Doing == ENeonDoing::Walking)
	{
		// Somebody who doesn't get ahead tries another way. After some tries the crowd takes them out when nobody looks.
		if (FVector::DistSquared2D(Person.Place, Person.StuckAt) > FMath::Square(60))
		{
			Person.StuckAt = Person.Place;
			Person.StuckSince = Now;
			Person.StuckTimes = 0;
		}
		else if (Now - Person.StuckSince > 3)
		{
			Person.StuckSince = Now;
			++Person.StuckTimes;
			Person.Lane = Random.FRandRange(-1.0f, 1.0f);
			if (!Person.bScripted && Person.StuckTimes > 1)
			{
				StartWalking(Person);
			}
		}
	}
	else
	{
		Person.StuckSince = Now;
	}
	if (Person.Talkers > 1 && (Person.Doing == ENeonDoing::Walking || Person.Doing == ENeonDoing::Following))
	{
		Fidget(Person);
	}
	Person.Pose = ChoosePose(Person);
}

bool UNeonCrowd::FollowWay(ANeonPedestrian& Person, float Speed, bool bObeysLights)
{
	const FVector2D Here(Person.Place);
	// Several corners can lie near each other.
	for (int32 Step = 0; Step < 6; ++Step)
	{
		if (Person.Next < 1 || !Person.Way.IsValidIndex(Person.Next))
		{
			return false;
		}
		const FNeonWayPoint& From = Person.Way[Person.Next - 1];
		const FNeonWayPoint& To = Person.Way[Person.Next];
		const FVector2D Corner(To.At);
		FVector2D Along = Corner - FVector2D(From.At);
		const double Length = Along.Size();
		Along = Length > 1 ? Along / Length : (Corner - Here).GetSafeNormal();
		const double Left = (Corner - Here) | Along;
		const bool bLast = Person.Next + 1 >= Person.Way.Num();
		if (bLast)
		{
			if (FVector2D::DistSquared(Here, Corner) < FMath::Square(Person.bScripted ? 35 : 90) || (Left < 5 && !Person.bScripted))
			{
				++Person.Next;
				return false;
			}
		}
		else
		{
			const FNeonWayPoint& Then = Person.Way[Person.Next + 1];
			const FVector2D NextPiece = FVector2D(Then.At) - Corner;
			const FVector2D NextAlong = NextPiece.GetSafeNormal();
			const bool bRoad = IsCrosswalk(Then.Edge);
			// Whoever comes from another crosswalk decides on the sidewalk between them.
			if (bRoad && bObeysLights && Left < (IsCrosswalk(To.Edge) ? 130 : 420) && !MayCross(Person, Then.Edge, Then.At))
			{
				Person.Doing = ENeonDoing::Waiting;
				Person.StartDelay = 0;
				if (!FindSpot(Person))
				{
					Person.Spot = Person.Place;
					Person.bHasSpot = true;
				}
				Person.StandingYaw = Person.RestYaw = YawOf(NextAlong) + Random.FRandRange(-24.0f, 24.0f);
				ThinkWait(Person);
				return true;
			}
			// Past the corner, or already beside the next piece
			const FVector2D Beyond = Here - Corner;
			if (Left < 55 || (!bRoad && (Beyond | NextAlong) > 0 && FMath::Abs(Beyond | RightOf(NextAlong)) < Then.Room))
			{
				++Person.Next;
				continue;
			}
		}

		if (To.Edge != INDEX_NONE && IsCrosswalk(To.Edge) && Left > 0)
		{
			// Over the road before the light changes
			const int32 Signal = City->GetWalkEdges()[To.Edge].Signal;
			const float GreenLeft = Signal != INDEX_NONE ? City->GetGreenLeft(Signal) : 1000;
			if (GreenLeft < Left / Speed + 0.8)
			{
				Speed = FMath::Max(Speed, FMath::Clamp(static_cast<float>(Left / FMath::Max(GreenLeft + 0.8f, 0.5f)), Speed * 1.25f, Settings().Hurry));
			}
		}

		// Towards a point some steps ahead, on this person's own line
		const auto Line = [&Person](const FNeonWayPoint& Point, const FVector2D& Direction)
		{
			return RightOf(Direction) * (Person.Lane * FMath::Max(Point.Room - Shoulder - 14, 0.0f));
		};
		const double Ahead = FMath::Clamp(Speed * 1.5, 130.0, 420.0);
		FVector2D Aim;
		if (Left > Ahead || bLast)
		{
			const double Share = bLast ? FMath::Clamp(Left / 400, 0.0, 1.0) : 1.0;
			Aim = Corner - Along * FMath::Max(Left - Ahead, 0.0) + Line(To, Along) * Share;
		}
		else
		{
			const FNeonWayPoint& Then = Person.Way[Person.Next + 1];
			const FVector2D NextPiece = FVector2D(Then.At) - Corner;
			const FVector2D NextAlong = NextPiece.GetSafeNormal();
			const double Rest = FMath::Clamp(Ahead - FMath::Max(Left, 0.0), 0.0, NextPiece.Size());
			Aim = Corner + NextAlong * Rest + FMath::Lerp(Line(To, Along), Line(Then, NextAlong), FMath::Clamp(Rest / Ahead, 0.0, 1.0));
		}
		Person.Wish = Steer(Person, Aim, Speed, Person.bScripted || Speed > 260);
		return true;
	}
	return true;
}

void UNeonCrowd::ThinkWalk(ANeonPedestrian& Person)
{
	if (FollowWay(Person, Person.Usual, !Person.bScripted || (Person.bObeysLights && Person.Usual <= 200)))
	{
		if (!Person.bScripted && Person.Doing == ENeonDoing::Walking && Now > Person.NextStop && Person.Way.IsValidIndex(Person.Next) && !IsCrosswalk(Person.Way[Person.Next].Edge))
		{
			// Something in a window looks interesting.
			Person.NextStop = Now + Random.FRandRange(40.0f, 180.0f);
			BeBusy(Person);
		}
		return;
	}
	Person.Wish = FVector2D::ZeroVector;
	Person.StandingYaw = Person.RestYaw = Person.Yaw;
	if (Person.bScripted)
	{
		Person.bArrived = true;
		Person.Doing = ENeonDoing::Standing;
		Person.Way.Reset();
	}
	else if (Random.FRand() > 0.4f || !BeBusy(Person))
	{
		StartWalking(Person);
	}
}

void UNeonCrowd::StartWalking(ANeonPedestrian& Person)
{
	if (Person.Beside != 0 || Person.TalkMiddle != FVector2D::ZeroVector)
	{
		// The group splits up. Whoever leads a pair keeps the friend.
		Person.Talkers = 0;
		Person.TalkMiddle = FVector2D::ZeroVector;
	}
	Person.bTakesPicture = false;
	Person.bHasSpot = false;
	Person.Leader = nullptr;
	Person.Beside = 0;
	Person.Doing = City.IsValid() && PlanWalk(Person, INDEX_NONE, City->FindWalkNode(Person.Place, 4000), INDEX_NONE) ? ENeonDoing::Walking : ENeonDoing::Standing;
}

void UNeonCrowd::Stay(ANeonPedestrian& Person, const FVector& At, float FaceYaw, float Seconds)
{
	Person.Spot = At;
	Person.bHasSpot = true;
	Person.StandingYaw = Person.RestYaw = FaceYaw;
	Person.Until = Now + Seconds;
	Person.Doing = ENeonDoing::Busy;
}

bool UNeonCrowd::BeBusy(ANeonPedestrian& Person)
{
	const double ToStatue = bHasStatue ? FVector::Dist2D(Person.Place, Statue) : BIG_NUMBER;
	if (ToStatue < 1500)
	{
		// The fox is where everybody meets, and where visitors take their pictures.
		for (int32 Try = 0; Try < 5; ++Try)
		{
			const bool bPicture = !Person.bHasUmbrella && Random.FRand() < 0.45f;
			const double Angle = YawOf(FVector2D(Person.Place - Statue)) + Random.FRandRange(-75.0f, 75.0f);
			const FVector Spot = Statue + FRotator(0, Angle, 0).Vector() * Random.FRandRange(bPicture ? 330.0f : 210.0f, bPicture ? 560.0f : 720.0f);
			float Height = 0;
			if (FindGround(FVector(Spot.X, Spot.Y, Person.Place.Z), Height) && FMath::Abs(Height - Person.Place.Z) < 40 && !IsTaken(Spot, 80) && IsWayFree(FVector(Spot.X, Spot.Y, Height), FVector(Statue.X, Statue.Y, Height) + FRotator(0, Angle, 0).Vector() * 170, 12))
			{
				Stay(Person, FVector(Spot.X, Spot.Y, Height), static_cast<float>(Angle) + 180 + (bPicture ? 0 : Random.FRandRange(-120.0f, 120.0f)), bPicture ? Random.FRandRange(6.0f, 16.0f) : Random.FRandRange(20.0f, 90.0f));
				Person.bTakesPicture = bPicture;
				return true;
			}
		}
	}
	// A shop window at the side?
	const FVector2D Forward(FRotator(0, Person.Yaw, 0).Vector());
	for (const double Side : {-1.0, 1.0})
	{
		const FVector2D Out = RightOf(Forward) * Side;
		const FVector From = Person.Place + FVector(0, 0, 110);
		FHitResult Hit;
		if (GetWorld()->LineTraceSingleByObjectType(Hit, From, From + FVector(Out * 650, 0), FCollisionObjectQueryParams(ECC_WorldStatic), GetQuery()) && FMath::Abs(Hit.ImpactNormal.Z) < 0.2 && Hit.Distance > 60)
		{
			const FVector2D Wall = FVector2D(Hit.ImpactNormal).GetSafeNormal();
			const FVector Spot = FVector(FVector2D(Hit.ImpactPoint) + Wall * Random.FRandRange(65.0f, 95.0f), Person.Place.Z);
			float Height = 0;
			// A wall, not a pole: it goes on to both sides.
			const FVector Eyes(FVector2D(Spot), From.Z);
			const auto IsWall = [&](double Shift)
			{
				const FVector Start = Eyes + FVector(RightOf(Wall) * Shift, 0);
				return GetWorld()->LineTraceTestByObjectType(Start, Start - FVector(Wall * 170, 0), FCollisionObjectQueryParams(ECC_WorldStatic), GetQuery());
			};
			if (FindGround(Spot, Height) && FMath::Abs(Height - Person.Place.Z) < 12 && !IsTaken(Spot, 75) && IsWall(-70) && IsWall(70))
			{
				Stay(Person, FVector(Spot.X, Spot.Y, Height), YawOf(-Wall) + Random.FRandRange(-20.0f, 20.0f), Random.FRandRange(7.0f, 22.0f));
				return true;
			}
		}
	}
	return false;
}

void UNeonCrowd::Fidget(ANeonPedestrian& Person)
{
	if (Now < Person.NextGlance)
	{
		return;
	}
	Person.NextGlance = Now + Random.FRandRange(3.0f, 10.0f);
	const ANeonPedestrian* Friend = nullptr;
	const bool bTalks = Person.Talkers > 1;
	const FVector2D Forward(FRotator(0, Person.Yaw, 0).Vector());
	ForNear(FVector2D(Person.Place), bTalks ? 200 : 450, [&](const ANeonPedestrian& Other)
	{
		const FVector2D To = FVector2D(Other.Place - Person.Place).GetSafeNormal();
		if (&Other != &Person && (bTalks ? Other.Talk == Person.Talk && Other.Talkers > 1 : (To | Forward) > 0.1) && (!Friend || Random.FRand() < 0.4f))
		{
			Friend = &Other;
		}
	});
	if (Friend && (bTalks || Random.FRand() < 0.55f))
	{
		Person.LookAt(Friend, bTalks ? Random.FRandRange(1.5f, 4.0f) : Random.FRandRange(0.8f, 2.0f));
	}
	else if (Person.Wish.IsNearlyZero())
	{
		Person.StandingYaw = Person.RestYaw + Random.FRandRange(-20.0f, 20.0f);
	}
}

bool UNeonCrowd::FindSpot(ANeonPedestrian& Person)
{
	const FNeonWayPoint& Corner = Person.Way[Person.Next];
	const FNeonWayPoint& Far = Person.Way[Person.Next + 1];
	if (Corner.Node == INDEX_NONE)
	{
		return false;
	}
	const FCurb& Curb = GetCurb(Far.Edge, Corner.Node);
	double Best = BIG_NUMBER;
	const FVector* Chosen = nullptr;
	for (int32 Index = 0; Index < Curb.Spots.Num(); ++Index)
	{
		// The front row fills first, and nobody walks around everybody else for it.
		const double Cost = FVector::Dist2D(Curb.Spots[Index], Person.Place) * 0.55 + Index * 9 + Random.FRand() * 90;
		if (Cost < Best && !IsTaken(Curb.Spots[Index], 58))
		{
			Best = Cost;
			Chosen = &Curb.Spots[Index];
		}
	}
	if (Chosen)
	{
		Person.Spot = *Chosen;
		Person.bHasSpot = true;
	}
	return Chosen != nullptr;
}

void UNeonCrowd::LeaveSpot(ANeonPedestrian& Person)
{
	Person.bHasSpot = false;
	Person.StartDelay = 0;
}

void UNeonCrowd::StayAtSpot(ANeonPedestrian& Person)
{
	Fidget(Person);
	const FVector2D Here(Person.Place);
	const FVector2D To = FVector2D(Person.bHasSpot ? Person.Spot : Person.Place) - Here;
	const double Distance = To.Size();
	Person.Wish = Distance > 18 ? Steer(Person, Here + To, FMath::Min(Person.Usual, static_cast<float>(Distance * 1.8 + 25)), false) : FVector2D::ZeroVector;
	ForNear(Here, 105, [&](const ANeonPedestrian& Other)
	{
		// Lets others through who wait for it
		if (&Other != &Person && Other.Doing == ENeonDoing::Walking && Now - Other.StuckSince > 0.8f && !Other.Way.IsEmpty() && Other.Way.IsValidIndex(Other.Next))
		{
			const FVector2D Way = FVector2D(Other.Way[Other.Next].At - Other.Place).GetSafeNormal();
			const FVector2D From = Here - FVector2D(Other.Place);
			if ((From | Way) > -10)
			{
				Person.Wish = RightOf(Way) * ((From | RightOf(Way)) >= 0 ? 70 : -70);
			}
		}
	});
	if (bPlayerWalks)
	{
		// A step aside for the player
		const double Speed = PlayerMoving.Size();
		const FVector2D From = Here - FVector2D(Player);
		if (Speed > 50 && From.SizeSquared() < FMath::Square(420))
		{
			const FVector2D Way = PlayerMoving / Speed;
			const double Ahead = From | Way;
			const double Side = From | RightOf(Way);
			if (Ahead > -20 && Ahead < Speed * 0.75 + 70 && FMath::Abs(Side) < 66)
			{
				Person.Wish = RightOf(Way) * ((Side >= 0 ? 1 : -1) * FMath::Clamp(Speed * 0.6, 110.0, 260.0));
			}
		}
	}
}

void UNeonCrowd::ThinkWait(ANeonPedestrian& Person)
{
	if (Person.Next < 1 || !Person.Way.IsValidIndex(Person.Next + 1))
	{
		LeaveSpot(Person);
		Person.Doing = ENeonDoing::Walking;
		return;
	}
	const FNeonWayPoint& Corner = Person.Way[Person.Next];
	const FNeonWayPoint& Far = Person.Way[Person.Next + 1];
	const FVector2D Piece = FVector2D(Far.At - Corner.At);
	if (MayCross(Person, Far.Edge, Far.At))
	{
		if (Person.StartDelay == 0)
		{
			// The front row starts first, and people with a phone notice it last.
			const double Row = FMath::Max(0.0, (FVector2D(Corner.At - Person.Place) | Piece.GetSafeNormal()) + 60) / 84;
			Person.StartDelay = Now + static_cast<float>(FMath::Min(Row, 5.0) * 0.28) + Random.FRandRange(0.05f, 0.75f) + (Person.bHasPhone ? 0.5f : 0.0f);
		}
		if (Now >= Person.StartDelay)
		{
			// Straight ahead from the place where they stood
			const double Usable = FMath::Max(Far.Room - Shoulder - 14, 10.0f);
			Person.Lane = static_cast<float>(FMath::Clamp((FVector2D(Person.Place - Corner.At) | RightOf(Piece.GetSafeNormal())) / Usable, -1.0, 1.0));
			LeaveSpot(Person);
			Person.Doing = ENeonDoing::Walking;
			++Person.Next;
			FollowWay(Person, Person.Usual, true);
			return;
		}
	}
	else
	{
		Person.StartDelay = 0;
	}
	StayAtSpot(Person);
}

void UNeonCrowd::ThinkBeside(ANeonPedestrian& Person)
{
	const ANeonPedestrian* Lead = Cast<ANeonPedestrian>(Person.Leader.Get());
	if (!Lead || !Lead->bActive || Lead->bDown || Lead->Doing == ENeonDoing::Fleeing || Lead->Doing == ENeonDoing::Dodging)
	{
		StartWalking(Person);
		return;
	}
	const FVector2D Here(Person.Place);
	if (Lead->Doing == ENeonDoing::Walking)
	{
		const double Speed = Lead->Moving.Size();
		const FVector2D Forward = Speed > 30 ? Lead->Moving / Speed : FVector2D(FRotator(0, Lead->Yaw, 0).Vector());
		const FVector2D Target = FVector2D(Lead->Place) + RightOf(Forward) * (Person.Beside * 68);
		const double Behind = (Target - Here) | Forward;
		Person.bHasSpot = false;
		Person.Wish = Steer(Person, Target + Forward * 190, static_cast<float>(FMath::Clamp(Speed + Behind * 1.1, 0.0, static_cast<double>(Settings().Hurry) + 40)), false);
	}
	else
	{
		if (!Person.bHasSpot)
		{
			const FVector2D Forward(FRotator(0, Lead->StandingYaw, 0).Vector());
			const FVector Base = Lead->bHasSpot ? Lead->Spot : Lead->Place;
			FVector Spot = Base + FVector(RightOf(Forward) * (Person.Beside * 66), 0);
			float Height = 0;
			if (!FindGround(Spot, Height) || FMath::Abs(Height - Base.Z) > 7)
			{
				// No room at the side, for example because the curb is there
				Spot = Base - FVector(Forward * 70, 0);
				Height = static_cast<float>(FindGround(Spot, Height) ? Height : Base.Z);
			}
			Person.Spot = FVector(Spot.X, Spot.Y, Height);
			Person.bHasSpot = true;
			Person.StandingYaw = Person.RestYaw = Lead->RestYaw - Person.Beside * 42;
		}
		StayAtSpot(Person);
	}
}

void UNeonCrowd::ThinkPursue(ANeonPedestrian& Person)
{
	const AActor* Target = Person.Leader.Get();
	if (!Target)
	{
		Person.StopWalking();
		return;
	}
	const FVector Goal = GetFeet(*Target);
	const FVector2D To(Goal - Person.Place);
	const double Distance = To.Size();
	Person.StandingYaw = YawOf(To);
	// Starts again only when the other one is clearly away, so that nobody trembles at the border.
	Person.bArrived = Distance < Person.LeaderDistance + (Person.bArrived ? 45 : 0);
	if (Person.bArrived)
	{
		Person.Wish = FVector2D::ZeroVector;
		return;
	}
	const FVector2D Velocity(Target->GetVelocity());
	const bool bChase = Person.Doing == ENeonDoing::Chasing;
	const float Speed = bChase ? Person.Usual : static_cast<float>(FMath::Clamp(Velocity.Size() * 0.9 + (Distance - Person.LeaderDistance) * 0.8, 70.0, 560.0));
	if (Now >= Person.NextPlan)
	{
		Person.bFreeView = Distance < 4500 && FMath::Abs(Goal.Z - Person.Place.Z) < 300 && IsWayFree(Person.Place, Goal, 14);
		Person.NextPlan = Now + (Person.bFreeView ? 0.25f : 0.8f) * Random.FRandRange(0.8f, 1.2f);
		if (Person.bFreeView)
		{
			Person.Way.Reset();
		}
		else if (Person.Way.IsEmpty() || Person.Next >= Person.Way.Num() || FVector::DistSquared2D(Person.Way.Last().At, Goal) > FMath::Square(FMath::Max(250.0, Distance * 0.12)))
		{
			PlanTo(Person, Goal);
		}
	}
	if (Person.bFreeView || !FollowWay(Person, Speed, false))
	{
		// To where the other one will be
		const double Seconds = FMath::Min(Distance / FMath::Max(Speed, 1.0f), 0.8);
		Person.Wish = Steer(Person, FVector2D(Goal) + (bChase ? Velocity * Seconds : FVector2D::ZeroVector), Speed, true);
	}
}

void UNeonCrowd::NoticeDanger(ANeonPedestrian& Person)
{
	for (const FDanger& Danger : Dangers)
	{
		const double Distance = FVector::Dist2D(Person.Place, Danger.At);
		if (Distance < Danger.Radius && FMath::Abs(Person.Place.Z - Danger.At.Z) < 600)
		{
			if (Person.Doing == ENeonDoing::Fleeing)
			{
				Person.CalmAt = Now + Settings().PanicSeconds * Random.FRandRange(0.8f, 1.2f);
				if (FVector::DistSquared2D(Person.Danger, Danger.At) > FMath::Square(900))
				{
					Person.Danger = Danger.At;
					PlanEscape(Person);
				}
			}
			else if (Person.ReactAt <= 0)
			{
				Flee(Person, Danger.At, static_cast<float>(Distance / 3000) + Random.FRandRange(0.05f, 0.45f));
			}
		}
	}
	if (Person.Doing != ENeonDoing::Fleeing && Person.ReactAt <= 0)
	{
		// Panic spreads to people who see somebody run.
		const ANeonPedestrian* Runner = nullptr;
		ForNear(FVector2D(Person.Place), 480, [&](const ANeonPedestrian& Other)
		{
			if (Other.Doing == ENeonDoing::Fleeing && Other.CalmAt - Now > Settings().PanicSeconds * 0.6f && FVector::DistSquared2D(Person.Place, Other.Danger) < FMath::Square(4200))
			{
				Runner = &Other;
			}
		});
		if (Runner && Random.FRand() < 0.07f)
		{
			// It ends for them when it ends for the others. Otherwise panic would go around forever.
			const float Calm = Runner->CalmAt;
			Flee(Person, Runner->Danger, Random.FRandRange(0.1f, 0.6f));
			Person.CalmAt = Calm;
		}
	}
}

void UNeonCrowd::Flee(ANeonPedestrian& Person, const FVector& From, float Delay)
{
	Person.Danger = From;
	Person.ReactAt = Now + Delay;
	Person.CalmAt = Now + Delay + Settings().PanicSeconds * Random.FRandRange(0.8f, 1.2f);
	Shout(Person);
}

void UNeonCrowd::WatchPlayer(ANeonPedestrian& Person)
{
	if (!bPlayerWalks || Person.bDown || Person.bScripted || Now < Person.NextGlance)
	{
		return;
	}
	const double Distance = FVector::DistSquared2D(Person.Place, Player);
	const double Speed = PlayerMoving.SizeSquared();
	const bool bBumped = Distance < FMath::Square(68) && Speed > FMath::Square(120);
	if (bBumped || (Distance < FMath::Square(280) && Speed > FMath::Square(380)))
	{
		Person.LookAt(PlayerActor.Get(), Random.FRandRange(1.3f, 2.6f));
		Person.NextGlance = Now + Random.FRandRange(3.0f, 7.0f);
		if (bBumped && Speed > FMath::Square(300) && Person.Moves)
		{
			Person.Moves->PlayOnce(TEXT("Stumble"), 1.6f);
		}
		else if (bBumped && Person.Moves && Random.FRand() < 0.4f)
		{
			Person.Moves->PlayOnce(TEXT("Shrug"));
		}
	}
}

ENeonPose UNeonCrowd::ChoosePose(const ANeonPedestrian& Person) const
{
	if (Person.bScripted)
	{
		return Person.Pose;
	}
	if (Person.Doing == ENeonDoing::GettingUp || (Person.Doing == ENeonDoing::Fleeing && Person.Wish.IsNearlyZero()))
	{
		return ENeonPose::Crouch;
	}
	if (Person.bHasUmbrella)
	{
		return ENeonPose::Umbrella;
	}
	const bool bStands = Person.Wish.IsNearlyZero() && Person.Moving.SizeSquared() < 400;
	if (bStands && Person.bTakesPicture)
	{
		return ENeonPose::Picture;
	}
	if (bStands && Person.Talkers > 1 && (Person.Doing == ENeonDoing::Busy || Person.Doing == ENeonDoing::Waiting || Person.Doing == ENeonDoing::Following))
	{
		// One talks, the others listen, and now and then something is funny.
		const int32 Turn = FMath::FloorToInt32(Now / 4.7f) + Person.Talk;
		return Turn % Person.Talkers == Person.Talker ? ENeonPose::Talk : Turn % 7 == 3 ? ENeonPose::Laugh : ENeonPose::Listen;
	}
	switch (Person.Doing)
	{
	case ENeonDoing::Walking:
		return Person.bHasPhone && Person.Turn % 2 == 0 ? ENeonPose::Phone : ENeonPose::Stand;
	case ENeonDoing::Waiting:
	case ENeonDoing::Busy:
		return Person.bHasPhone ? ENeonPose::Phone : Person.Turn % 3 == 0 ? ENeonPose::Stand : ENeonPose::Wait;
	default:
		return ENeonPose::Stand;
	}
}

// ---- Moving ----

void UNeonCrowd::Move(ANeonPedestrian& Person, float Seconds)
{
	if (Seconds <= 0)
	{
		return;
	}
	if (Person.Doing == ENeonDoing::Down)
	{
		Fall(Person, Seconds);
		return;
	}
	if (Person.Doing == ENeonDoing::GettingUp)
	{
		Person.Tipped = FMath::Max(0.0f, Person.Tipped - Seconds);
		Person.Wish = Person.Moving = FVector2D::ZeroVector;
		if (Person.bLimp)
		{
			// The animation takes over from physics within a second.
			const float Left = FMath::Clamp((Person.Until - Now - 0.45f) / 0.95f, 0.0f, 1.0f);
			Person.Body->SetAllBodiesPhysicsBlendWeight(FMath::SmoothStep(0.0f, 1.0f, Left));
			if (Left <= 0)
			{
				EndLimp(Person);
			}
		}
	}
	const FVector2D Here(Person.Place);
	const bool bHasty = Person.Doing == ENeonDoing::Fleeing || Person.Doing == ENeonDoing::Chasing || Person.Wish.SizeSquared() > FMath::Square(260);

	// Legs can only push so hard.
	const double Most = (Person.Doing == ENeonDoing::Dodging ? 2600 : bHasty ? 1100 : 430) * Seconds;
	Person.Moving += (Person.Wish - Person.Moving).GetClampedToMaxSize(Most);
	FVector2D Step = Person.Moving * Seconds;

	// Nobody stands inside others.
	bool bPushed = false;
	ForNear(Here, 60, [&](const ANeonPedestrian& Other)
	{
		if (&Other == &Person || Other.bDown)
		{
			return;
		}
		const FVector2D Apart = Here - FVector2D(Other.Place);
		const double Distance = Apart.Size();
		constexpr double Least = 44;
		if (Distance < Least)
		{
			Step += (Distance > 1 ? Apart / Distance : RightOf(EyeForward)) * FMath::Min((Least - Distance) * 0.5, 170.0 * Seconds);
			bPushed = true;
		}
	});
	if (bPlayerWalks && !Person.bScripted && FMath::Abs(Player.Z - Person.Place.Z) < 220)
	{
		const FVector2D Apart = Here - FVector2D(Player);
		const double Distance = Apart.Size();
		constexpr double Least = 58;
		if (Distance < Least)
		{
			Step += (Distance > 1 ? Apart / Distance : RightOf(EyeForward)) * FMath::Min(Least - Distance, 750.0 * Seconds);
			bPushed = true;
		}
	}
	for (const FCar& Car : Cars)
	{
		const FVector2D From = Here - Car.Middle;
		const FVector Half = Car.Outside.GetExtent();
		if (From.SizeSquared() < FMath::Square(Half.X + 100) && FMath::Abs(Car.Origin.Z - Person.Place.Z) < 200)
		{
			const double Along = From | Car.Forward;
			const double Side = From | RightOf(Car.Forward);
			const double InLength = Half.X + Shoulder - FMath::Abs(Along);
			const double InWidth = Half.Y + Shoulder - FMath::Abs(Side);
			if (InLength > 0 && InWidth > 0)
			{
				const FVector2D Out = InWidth < InLength ? RightOf(Car.Forward) * FMath::Sign(Side) : Car.Forward * FMath::Sign(Along);
				Step += Out * FMath::Min(FMath::Min(InLength, InWidth), 520.0 * Seconds);
				bPushed = true;
			}
		}
	}
	SlideAlongWalls(Person, Step);

	Person.SinceGround += static_cast<float>(Step.Size());
	const double Distance = FVector::DistSquared2D(Person.Place, Eye);
	if (Person.SinceGround > (Distance < FMath::Square(1800) ? 12 : 30))
	{
		Person.SinceGround = 0;
		float Height = Person.Ground;
		if (FindGround(Person.Place + FVector(Step, Person.Ground - Person.Place.Z), Height) && Height > Person.Ground + HighestStep)
		{
			// Too high to step on it, for example a bench: that's like a wall.
			Step = FVector2D::ZeroVector;
			Person.Moving = FVector2D::ZeroVector;
			Person.SinceGround = 1000;
		}
		else
		{
			Person.Ground = Height;
		}
	}
	Person.Place += FVector(Step, 0);
	Person.Place.Z = FMath::FInterpTo(Person.Place.Z, static_cast<double>(Person.Ground), Seconds, 13.0f);

	const double Speed = Person.Moving.Size();
	if (Person.Doing != ENeonDoing::Dodging)
	{
		const float Turn = FMath::FindDeltaAngleDegrees(Person.Yaw, Speed > 24 ? YawOf(Person.Moving) : Person.StandingYaw);
		const float Fastest = (Speed > 24 ? (bHasty ? 640.0f : 340.0f) : 190.0f) * Seconds;
		Person.Yaw = FRotator3f::NormalizeAxis(Person.Yaw + FMath::Clamp(Turn * FMath::Min(1.0f, Seconds * 10), -Fastest, Fastest));
	}
	Person.SetActorLocationAndRotation(Person.Place, FRotator(0, Person.Yaw, 0));
	ShowBody(Person);
}

void UNeonCrowd::SlideAlongWalls(const ANeonPedestrian& Person, FVector2D& Step) const
{
	const double Length = Step.Size();
	if (Length < 0.05)
	{
		return;
	}
	const FVector From = Person.Place + FVector(0, 0, TrunkMiddle);
	const FVector2D Way = Step / Length;
	FHitResult Hit;
	if (GetWorld()->SweepSingleByObjectType(Hit, From, From + FVector(Way * (Length + 8), 0), FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionShape::MakeCapsule(16, TrunkHalf), GetQuery()) && Hit.ImpactNormal.Z < 0.7)
	{
		const FVector2D Wall = FVector2D(Hit.bStartPenetrating ? Hit.Normal : Hit.ImpactNormal).GetSafeNormal();
		if (Hit.bStartPenetrating)
		{
			// Out of it, and on if that leads out too
			Step = Wall * FMath::Min(Hit.PenetrationDepth + 1.0f, 12.0f) + ((Step | Wall) > 0 ? Step : FVector2D::ZeroVector);
		}
		else
		{
			// Up to the wall, and the rest along it
			const FVector2D Free = Way * FMath::Clamp(Hit.Distance - 8.0, 0.0, Length);
			FVector2D Rest = Step - Free;
			Rest -= Wall * FMath::Min(Rest | Wall, 0.0);
			Step = Free + Rest;
		}
	}
}

bool UNeonCrowd::GoLimp(ANeonPedestrian& Person, const FVector& Push)
{
	int32 Count = 0;
	for (const ANeonPedestrian* Other : People)
	{
		Count += IsValid(Other) && Other->bLimp ? 1 : 0;
	}
	USkeletalMeshComponent* Body = Person.Body;
	if (Person.bLimp || !Limbs || Count >= 8 || !Body->GetSkeletalMeshAsset() || FVector::DistSquared2D(Person.Place, Eye) > FMath::Square(6000))
	{
		return false;
	}
	Person.bLimp = true;
	Person.LimpSince = GetWorld()->GetTimeSeconds();
	// The component stays with the actor, so the actor can follow the body.
	Body->PhysicsTransformUpdateMode = EPhysicsTransformUpdateMode::ComponentTransformIsKinematic;
	Body->bEnableUpdateRateOptimizations = false;
	Body->SetCollisionObjectType(ECC_PhysicsBody);
	Body->SetCollisionResponseToAllChannels(ECR_Ignore);
	Body->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Block);
	Body->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly);
	Body->SetPhysicsAsset(Limbs, true);
	Body->SetAllBodiesSimulatePhysics(true);
	Body->SetAllBodiesPhysicsBlendWeight(1);
	Body->SetAllPhysicsLinearVelocity(Push);
	// The car hits the legs, so the upper body turns towards it.
	Body->SetAllPhysicsAngularVelocityInRadians(FVector(Person.FallWay.Y, -Person.FallWay.X, 0) * FMath::Min(Push.Size2D() / 180, 6.0));
	return true;
}

void UNeonCrowd::EndLimp(ANeonPedestrian& Person)
{
	if (Person.bLimp)
	{
		Person.bLimp = false;
		Person.Body->SetAllBodiesSimulatePhysics(false);
		Person.Body->SetAllBodiesPhysicsBlendWeight(0);
		Person.Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Person.Body->bEnableUpdateRateOptimizations = true;
	}
}

void UNeonCrowd::Fall(ANeonPedestrian& Person, float Seconds)
{
	if (Person.bLimp)
	{
		// The actor follows the hips, so that the body stays inside its bounds and others see where somebody lies.
		if (const FBodyInstance* Hips = Person.Body->GetBodyInstance(TEXT("Pelvis")))
		{
			const FVector At = Hips->GetUnrealWorldTransform().GetLocation();
			FindGround(FVector(At.X, At.Y, FMath::Clamp(At.Z, Person.Ground - 60.0, Person.Ground + 60.0)), Person.Ground);
			Person.Place = FVector(At.X, At.Y, Person.Ground);
			Person.Moving = FVector2D(Hips->GetUnrealWorldVelocity());
			if (Now - Person.LimpSince > 5)
			{
				Person.Body->PutAllRigidBodiesToSleep();
				Person.Moving = FVector2D::ZeroVector;
			}
			Person.SetActorLocation(Person.Place);
			return;
		}
	}
	// Thrown through the air, then sliding on the wet ground until it stops
	Person.Tipped = FMath::Min(1.0f, Person.Tipped + Seconds * 2.4f);
	Person.Rise -= 980 * Seconds;
	FVector2D Step = Person.Moving * Seconds;
	SlideAlongWalls(Person, Step);
	Person.Place += FVector(Step, Person.Rise * Seconds);
	FindGround(FVector(Person.Place.X, Person.Place.Y, Person.Ground), Person.Ground);
	if (Person.Place.Z <= Person.Ground)
	{
		Person.Place.Z = Person.Ground;
		Person.Rise = Person.Rise < -260 ? Person.Rise * -0.22f : 0;
		const double Speed = Person.Moving.Size();
		Person.Moving *= Speed > 1 ? FMath::Max(0.0, 1 - 650 * Seconds / Speed) : 0.0;
	}
	ShowBody(Person);
}

void UNeonCrowd::ShowBody(ANeonPedestrian& Person)
{
	if (Person.bDown && !Person.bLimp)
	{
		// Tips over into the direction of the push. The height of the body lies above its back.
		const FVector Axis = FVector(-Person.FallWay.Y, Person.FallWay.X, 0);
		const float Angle = FMath::SmoothStep(0.0f, 1.0f, Person.Tipped) * 88;
		const FQuat Tip(Axis, FMath::DegreesToRadians(Angle));
		Person.SetActorLocationAndRotation(Person.Place + FVector(0, 0, 13 * FMath::Sin(FMath::DegreesToRadians(Angle))), Tip * FRotator(0, Person.Yaw, 0).Quaternion());
	}
	if (Person.Moves)
	{
		Person.Moves->SetSpeed(Person.bDown ? 0 : static_cast<float>(Person.Moving.Size()));
		Person.Moves->SetPose(Person.Doing == ENeonDoing::GettingUp ? ENeonPose::Crouch : Person.Pose);
		const AActor* Seen = Now < Person.SeenUntil ? Person.Seen.Get() : nullptr;
		if (Seen)
		{
			double Tall = 172;
			const FVector Bottom = GetFeet(*Seen, &Tall);
			Person.Moves->LookAtPoint(Bottom + FVector(0, 0, Tall * 0.93));
		}
		else
		{
			Person.Moves->SetLookAt(0, Person.Pose == ENeonPose::Phone ? -24 : 0);
		}
	}
}
