#include "NeonTraffic.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "NeonAudio.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonCrowd.h"
#include "NeonPolice.h"
#include "NeonSignals.h"
#include "NeonVehicle.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "PhysicsEngine/BodySetup.h"

/** Longer frames are cut into steps, so that the traffic behaves the same at every frame rate. */
static constexpr float LongestStep = 0.05f;
static constexpr float HardestBrake = 750;
static constexpr float KmhPerCm = 0.036f;
/** How far cars plan their way */
static constexpr float PathLength = 9000;
static constexpr float PeopleReach = 15000;
static constexpr double PeopleSquare = 400;
/** Below the city, for wheels that nobody needs now */
static const FTransform Hidden(FVector(0, 0, -50000));

// The numbers that the car materials read, the same as in NeonVehicle.cpp
namespace CarData
{
	constexpr int32 Paint = 0;
	constexpr int32 Head = 3;
	constexpr int32 Brake = 4;
	constexpr int32 Indicator = 6;
}

static const UNeonTrafficSettings& Settings()
{
	return *GetDefault<UNeonTrafficSettings>();
}

static FVector GetRight(const FVector& Direction)
{
	return FVector(-Direction.Y, Direction.X, 0).GetSafeNormal();
}

/** A car seen from above */
struct FNeonFootprint
{
	FVector2D Middle;
	FVector2D Forward;
	double HalfLength;
	double HalfWidth;

	FNeonFootprint(const FTransform& At, const FBox& Outside, double Margin = 0)
		: Middle(At.TransformPosition(Outside.GetCenter()))
		, Forward(FVector2D(At.GetUnitAxis(EAxis::X)).GetSafeNormal())
		, HalfLength(Outside.GetExtent().X + Margin)
		, HalfWidth(Outside.GetExtent().Y + Margin)
	{
	}

	FNeonFootprint(const FVector2D& InMiddle, const FVector2D& InForward, double InHalfLength, double InHalfWidth)
		: Middle(InMiddle)
		, Forward(InForward)
		, HalfLength(InHalfLength)
		, HalfWidth(InHalfWidth)
	{
	}

	/** Half the size along any direction */
	double GetReach(const FVector2D& Direction) const
	{
		return FMath::Abs(Forward | Direction) * HalfLength + FMath::Abs(Forward ^ Direction) * HalfWidth;
	}

	bool Overlaps(const FNeonFootprint& Other) const
	{
		const FVector2D Way = Other.Middle - Middle;
		for (const FVector2D& Axis : {Forward, Forward.GetRotated(90), Other.Forward, Other.Forward.GetRotated(90)})
		{
			if (FMath::Abs(Way | Axis) > GetReach(Axis) + Other.GetReach(Axis))
			{
				return false;
			}
		}
		return true;
	}
};

/** Seconds that a car needs for a way when it speeds up to its top speed */
static float GetSeconds(float Way, float Speed, float Top)
{
	const float Force = Settings().Acceleration * 0.8f;
	return Way <= 0 ? 0 : FMath::Max((FMath::Sqrt(Speed * Speed + 2 * Force * Way) - Speed) / Force, Way / FMath::Max(Top, 100.0f));
}

UNeonTrafficSettings::UNeonTrafficSettings()
{
	DrivingMix = {{TEXT("Taxi"), 30}, {TEXT("Hatch"), 34}, {TEXT("Hako"), 20}, {TEXT("Truck"), 9}, {TEXT("Kitsune"), 5}};
	ParkedMix = {{TEXT("Hatch"), 48}, {TEXT("Hako"), 36}, {TEXT("Taxi"), 6}, {TEXT("Kitsune"), 8}};
}

// ---- Shape ----

UNeonCarShape::UNeonCarShape()
{
	SetCollisionProfileName(UCollisionProfile::Vehicle_ProfileName);
	SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SetGenerateOverlapEvents(false);
	SetCanEverAffectNavigation(false);
	bCastDynamicShadow = false;
}

void UNeonCarShape::SetShape(UBodySetup* NewShape, const FBox& NewOutside)
{
	Shape = NewShape;
	Outside = NewOutside;
	if (IsRegistered())
	{
		RecreatePhysicsState();
		UpdateBounds();
	}
}

FBoxSphereBounds UNeonCarShape::CalcBounds(const FTransform& LocalToWorld) const
{
	return FBoxSphereBounds(Outside).TransformBy(LocalToWorld);
}

// ---- One car ----

ANeonTrafficCar::ANeonTrafficCar()
{
	Shape = CreateDefaultSubobject<UNeonCarShape>(TEXT("Shape"));
	RootComponent = Shape;

	Body = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Body"));
	Body->SetupAttachment(Shape);
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Body->SetGenerateOverlapEvents(false);
	Body->SetCanEverAffectNavigation(false);

	Sound = CreateDefaultSubobject<UNeonEngineSound>(TEXT("Sound"));
	Sound->SetupAttachment(Shape);
}

FVector ANeonTrafficCar::GetVelocity() const
{
	return State == ENeonTrafficState::Loose ? Shape->GetPhysicsLinearVelocity() : GetActorForwardVector() * Speed;
}

void ANeonTrafficCar::Setup(const FNeonVehicleKind& NewKind, UBodySetup* NewShape, UPhysicalMaterial* Rubber)
{
	Kind = NewKind.Name;
	Outside = NewKind.Outside;
	Front = Outside.Max.X;
	Rear = -Outside.Min.X;
	Side = Outside.GetExtent().Y;
	WheelAt[0] = NewKind.FrontWheelAt;
	WheelAt[1] = NewKind.RearWheelAt;
	Axle = (WheelAt[0].X - WheelAt[1].X) / 2;
	Seat = NewKind.Seat;
	Lamp = NewKind.Headlight;
	Mass = NewKind.Mass;
	Body->SetStaticMesh(NewKind.Body.LoadSynchronous());
	Sound->Engine = Kind == TEXT("Kitsune") ? ENeonEngine::Sport : Kind == TEXT("Hako") || Kind == TEXT("Truck") ? ENeonEngine::Van : ENeonEngine::Taxi;
	Shape->SetPhysMaterialOverride(Rubber);
	Shape->BodyInstance.COMNudge = FVector(0, 0, NewKind.MassCenter.Z - Outside.GetCenter().Z);
	Shape->SetShape(NewShape, Outside);
}

void ANeonTrafficCar::SetPaint(const FLinearColor& Color)
{
	Paint = Color;
	Body->SetCustomPrimitiveDataVector3(CarData::Paint, FVector(Color.R, Color.G, Color.B));
}

void ANeonTrafficCar::SetLights(bool bHead, bool bBrake, int32 InSide)
{
	const FVector4f New(bHead ? 1.0f : 0.0f, bBrake ? 1.0f : 0.0f, static_cast<float>(InSide), 0);
	if (New.X != Lights.X)
	{
		Body->SetCustomPrimitiveDataFloat(CarData::Head, New.X);
	}
	if (New.Y != Lights.Y)
	{
		Body->SetCustomPrimitiveDataFloat(CarData::Brake, New.Y);
	}
	if (New.Z != Lights.Z)
	{
		Body->SetCustomPrimitiveDataFloat(CarData::Indicator, New.Z);
	}
	Lights = New;
}

void ANeonTrafficCar::SetSolid(bool bNewSolid)
{
	if (bSolid != bNewSolid)
	{
		bSolid = bNewSolid;
		Shape->SetCollisionEnabled(bSolid ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision);
	}
}

bool ANeonTrafficCar::HasGrant(int32 InLane, int32 Block) const
{
	return Grants.ContainsByPredicate([InLane, Block](const FGrant& Each) { return Each.Lane == InLane && (Block == INDEX_NONE || Each.Block == Block); });
}

float ANeonTrafficCar::GetShift(double At) const
{
	return FMath::Lerp(ShiftFrom, ShiftTo, static_cast<float>(FMath::SmoothStep(0.0, 1.0, (At - ShiftStart) / ShiftLength)));
}

// ---- Start ----

UNeonTraffic* UNeonTraffic::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UNeonTraffic>() : nullptr;
}

TStatId UNeonTraffic::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UNeonTraffic, STATGROUP_Tickables);
}

bool UNeonTraffic::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return Super::ShouldCreateSubsystem(Outer) && World && World->IsGameWorld();
}

void UNeonTraffic::OnWorldBeginPlay(UWorld& World)
{
	Super::OnWorldBeginPlay(World);
	Dice.Initialize(FPlatformTime::Cycles());
	City = UNeonCity::Get(this);
	if (City && City->IsReady())
	{
		Planning = UE::Tasks::Launch(UE_SOURCE_LOCATION, [this]() { Plan.Build(City->GetLanes(), City->GetCrosswalks()); });
	}
}

void UNeonTraffic::Deinitialize()
{
	if (Planning.IsValid())
	{
		Planning.Wait();
	}
	Super::Deinitialize();
}

bool UNeonTraffic::Start()
{
	if (!bReady && Planning.IsValid() && Planning.IsCompleted())
	{
		bReady = true;
		Covers.SetNum(City->GetLanes().Num());
		MakeStage();
	}
	return bReady;
}

void UNeonTraffic::MakeStage()
{
	Stage = GetWorld()->SpawnActor<AActor>();
	USceneComponent* Root = NewObject<USceneComponent>(Stage, TEXT("Root"));
	Stage->SetRootComponent(Root);
	Root->RegisterComponent();

	GetWorld()->SpawnActor<ANeonSignals>();

	Rubber = NewObject<UPhysicalMaterial>(this);
	Rubber->Friction = 0.42f;
	Rubber->StaticFriction = 0.5f;
	Rubber->Restitution = 0.08f;
	Rubber->bOverrideFrictionCombineMode = true;
	Rubber->FrictionCombineMode = EFrictionCombineMode::Min;

	for (int32 Index = 0; Index < Settings().Beams; ++Index)
	{
		USpotLightComponent* Beam = NewObject<USpotLightComponent>(Stage);
		Beam->SetupAttachment(Root);
		Beam->SetMobility(EComponentMobility::Movable);
		Beam->SetIntensityUnits(ELightUnits::Candelas);
		Beam->SetIntensity(0);
		Beam->SetLightColor(FLinearColor(1, 0.94f, 0.86f));
		Beam->SetAttenuationRadius(2500);
		Beam->SetInnerConeAngle(12);
		Beam->SetOuterConeAngle(42);
		Beam->SetSourceRadius(6);
		Beam->SetVolumetricScatteringIntensity(0.6f);
		Beam->SetCastShadows(false);
		Beam->SetVisibility(false);
		Beam->RegisterComponent();
		Beams.Add(Beam);
		BeamCars.AddDefaulted();
	}

	// All cars exist from the start, so that none has to be made while somebody plays.
	const auto Make = [this](const TMap<FName, float>& Mix, int32 Count)
	{
		float Sum = 0;
		for (const auto& [Name, Weight] : Mix)
		{
			Sum += Weight;
		}
		for (const auto& [Name, Weight] : Mix)
		{
			for (int32 Index = 0; Index < FMath::CeilToInt32(Count * 1.15f * Weight / FMath::Max(Sum, 1.0f)); ++Index)
			{
				MakeCar(ANeonVehicle::FindKind(Name));
			}
		}
	};
	Make(Settings().DrivingMix, Settings().Cars);
	Make(Settings().ParkedMix, Settings().ParkedCars);
}

UBodySetup* UNeonTraffic::GetShape(const FNeonVehicleKind& Kind)
{
	TObjectPtr<UBodySetup>& Shape = Shapes.FindOrAdd(Kind.Name);
	if (!Shape)
	{
		Shape = NewObject<UBodySetup>(this);
		Shape->CollisionTraceFlag = CTF_UseSimpleAsComplex;
		Shape->bNeverNeedsCookedCollisionData = true;
		const FVector Size = Kind.Outside.GetSize();
		// Vans and trucks are boxes, other cars have a hood and a narrower cabin.
		const bool bBox = Size.Z > 160;
		const float Low = Kind.Outside.Min.Z;
		const float High = bBox ? Kind.Outside.Max.Z : Low + Size.Z * 0.55f;
		FKBoxElem Lower(Size.X, Size.Y, High - Low);
		Lower.Center = FVector(Kind.Outside.GetCenter().X, 0, (Low + High) / 2);
		Shape->AggGeom.BoxElems.Add(Lower);
		if (!bBox)
		{
			FKBoxElem Cabin(Size.X * 0.45f, Size.Y * 0.75f, Kind.Outside.Max.Z - High);
			Cabin.Center = FVector(Kind.Outside.GetCenter().X - Size.X * 0.05f, 0, (High + Kind.Outside.Max.Z) / 2);
			Shape->AggGeom.BoxElems.Add(Cabin);
		}
		for (int32 Wheel = 0; Wheel < 4; ++Wheel)
		{
			const FVector At = Wheel < 2 ? Kind.FrontWheelAt : Kind.RearWheelAt;
			const float Radius = FMath::Min(At.Z, 34.0);
			FKSphereElem Ball(Radius);
			Ball.Center = FVector(At.X, (At.Y - Radius * 0.5) * (Wheel % 2 == 0 ? -1 : 1), Radius);
			Shape->AggGeom.SphereElems.Add(Ball);
		}
		Shape->CreatePhysicsMeshes();
	}
	return Shape;
}

ANeonTrafficCar* UNeonTraffic::MakeCar(const FNeonVehicleKind& Kind)
{
	ANeonTrafficCar* Car = GetWorld()->SpawnActor<ANeonTrafficCar>();
	if (!Car)
	{
		return nullptr;
	}
	Car->Setup(Kind, GetShape(Kind), Rubber);
	Car->SetActorHiddenInGame(true);
	Pool.Add(Car);

	// Every car keeps its own four copies of the shared wheel meshes.
	const TSoftObjectPtr<UStaticMesh> Wheels[2] = {Kind.FrontWheel, Kind.RearWheel};
	for (int32 End = 0; End < 2; ++End)
	{
		UStaticMesh* Mesh = Wheels[End].LoadSynchronous();
		int32 Part = WheelParts.IndexOfByPredicate([Mesh](const UInstancedStaticMeshComponent* Each) { return Each->GetStaticMesh() == Mesh; });
		if (Part == INDEX_NONE)
		{
			UInstancedStaticMeshComponent* New = NewObject<UInstancedStaticMeshComponent>(Stage);
			New->SetupAttachment(Stage->GetRootComponent());
			New->SetMobility(EComponentMobility::Movable);
			New->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			New->SetCanEverAffectNavigation(false);
			New->SetStaticMesh(Mesh);
			New->SetHasPerInstancePrevTransforms(true);
			New->RegisterComponent();
			Part = WheelParts.Add(New);
			WheelsBefore.AddDefaulted();
		}
		Car->WheelMesh[End] = Part;
		Car->WheelCopy[End] = WheelsBefore[Part].Num();
		for (int32 Copy = 0; Copy < 2; ++Copy)
		{
			WheelParts[Part]->AddInstance(Hidden);
			WheelsBefore[Part].Add(Hidden);
		}
	}
	if (!DriverPart)
	{
		DriverPart = NewObject<UInstancedStaticMeshComponent>(Stage);
		DriverPart->SetupAttachment(Stage->GetRootComponent());
		DriverPart->SetMobility(EComponentMobility::Movable);
		DriverPart->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		DriverPart->SetCanEverAffectNavigation(false);
		DriverPart->SetCastShadow(false);
		DriverPart->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Vehicles/SM_Driver.SM_Driver")));
		DriverPart->SetHasPerInstancePrevTransforms(true);
		DriverPart->RegisterComponent();
	}
	DriverPart->AddInstance(Hidden);
	DriversBefore.Add(Hidden);
	return Car;
}

ANeonTrafficCar* UNeonTraffic::GetFree(const TMap<FName, float>& Mix, float Roll, float Width)
{
	float Sum = 0;
	for (const auto& [Name, Weight] : Mix)
	{
		Sum += Weight;
	}
	FName Wanted;
	Roll *= Sum;
	for (const auto& [Name, Weight] : Mix)
	{
		Wanted = Name;
		Roll -= Weight;
		if (Roll <= 0)
		{
			break;
		}
	}
	ANeonTrafficCar* Spare = nullptr;
	for (ANeonTrafficCar* Car : Pool)
	{
		// Trucks stay out of the narrow streets.
		if (!Car || Car->State != ENeonTrafficState::Away || (Car->Side > 95 && Width < 290))
		{
			continue;
		}
		if (Car->Kind == Wanted)
		{
			return Car;
		}
		if (Mix.Contains(Car->Kind) && (!Spare || FMath::RandBool()))
		{
			Spare = Car;
		}
	}
	return Spare ? Spare : Pool.Num() < 170 ? MakeCar(ANeonVehicle::FindKind(TEXT("Hatch"))) : nullptr;
}

// ---- What is where ----

void UNeonTraffic::LookAround(float DeltaTime)
{
	const APlayerController* Player = GetWorld()->GetFirstPlayerController();
	if (!Player)
	{
		return;
	}
	FRotator Turn;
	Player->GetPlayerViewPoint(Eye, Turn);
	Look = Turn.Vector();
	const ANeonCharacter* Person = ANeonCharacter::Get(this);
	const FVector Before = Center;
	Center = Player->GetPawn() ? Player->GetPawn()->GetActorLocation() : Eye;
	if (Person && Person->GetVehicle())
	{
		Center = Person->GetVehicle()->GetActorLocation();
	}
	bOnFoot = Person && !Person->IsDriving();
	const FVector Way = Center - Before;
	if (Way.Size() > 6000)
	{
		// The player was put somewhere else, so the streets there have to be full at once.
		bFill = true;
		bFillParking = true;
		CenterSpeed = FVector::ZeroVector;
	}
	else
	{
		CenterSpeed = FMath::VInterpTo(CenterSpeed, Way / FMath::Max(DeltaTime, 0.001f), DeltaTime, 2);
	}

	NextVehicles -= DeltaTime;
	if (NextVehicles <= 0)
	{
		NextVehicles = 0.25f;
		Vehicles.Reset();
		for (TActorIterator<ANeonVehicle> It(GetWorld()); It; ++It)
		{
			Vehicles.Add(*It);
		}
	}
	FindThings();
	NextPeople -= DeltaTime;
	if (NextPeople <= 0)
	{
		NextPeople = 0.1f;
		FindPeople();
	}
}

void UNeonTraffic::FindThings()
{
	Things.Reset();
	const ANeonCharacter* Person = ANeonCharacter::Get(this);
	if (Person && !Person->IsDriving())
	{
		FThing& Thing = Things.AddDefaulted_GetRef();
		Thing.Actor = const_cast<ANeonCharacter*>(Person);
		Thing.At = Person->GetActorLocation();
		Thing.Velocity = FVector2D(Person->GetVelocity());
		Thing.HalfLength = Thing.HalfWidth = 40;
		Thing.bPlayer = true;
	}
	for (const TWeakObjectPtr<ANeonVehicle>& Weak : Vehicles)
	{
		ANeonVehicle* Vehicle = Weak.Get();
		if (!Vehicle || Vehicle->IsHidden() || FVector::DistSquared2D(Vehicle->GetActorLocation(), Center) > FMath::Square(Settings().Reach + 4000.0))
		{
			continue;
		}
		const FNeonFootprint Shape(Vehicle->GetActorTransform(), Vehicle->GetKind().Outside);
		FThing& Thing = Things.AddDefaulted_GetRef();
		Thing.Actor = Vehicle;
		Thing.At = FVector(Shape.Middle, Vehicle->GetActorLocation().Z);
		Thing.Forward = Shape.Forward;
		Thing.Velocity = FVector2D(Vehicle->GetVelocity());
		Thing.HalfLength = Shape.HalfLength;
		Thing.HalfWidth = Shape.HalfWidth;
		Thing.bPlayer = Person && Person->GetVehicle() == Vehicle;
	}
	for (ANeonTrafficCar* Car : Active)
	{
		if (Car->State == ENeonTrafficState::Loose)
		{
			const FNeonFootprint Shape(Car->GetActorTransform(), Car->Outside);
			FThing& Thing = Things.AddDefaulted_GetRef();
			Thing.Actor = Car;
			Thing.At = FVector(Shape.Middle, Car->GetActorLocation().Z);
			Thing.Forward = Shape.Forward;
			Thing.Velocity = FVector2D(Car->GetVelocity());
			Thing.HalfLength = Shape.HalfLength;
			Thing.HalfWidth = Shape.HalfWidth;
		}
	}
}

void UNeonTraffic::FindPeople()
{
	Walkers.Reset();
	OnZebras.Reset();
	const UNeonCrowd* Crowd = UNeonCrowd::Get(this);
	if (!Crowd)
	{
		return;
	}
	TArray<ANeonPedestrian*> People;
	Crowd->GetPeople(Center, PeopleReach, People);
	const auto Add = [this](const FVector& At, const FVector2D& Velocity)
	{
		const FWalker Walker = {At, Velocity};
		Walkers.FindOrAdd(FIntPoint(FMath::FloorToInt32(At.X / PeopleSquare), FMath::FloorToInt32(At.Y / PeopleSquare))).Add(Walker);
		const TArray<FNeonCrosswalk>& Crosswalks = City->GetCrosswalks();
		for (int32 Index = 0; Index < Crosswalks.Num(); ++Index)
		{
			const FVector* Corners = Crosswalks[Index].Corners;
			if (FMath::Abs(Corners[0].X - At.X) + FMath::Abs(Corners[0].Y - At.Y) > 6000)
			{
				continue;
			}
			int32 Sides = 0;
			for (int32 Corner = 0; Corner < 4; ++Corner)
			{
				const FVector2D Edge(Corners[(Corner + 1) % 4] - Corners[Corner]);
				Sides += (Edge ^ FVector2D(At - Corners[Corner])) > 0 ? 1 : -1;
			}
			if (FMath::Abs(Sides) == 4)
			{
				OnZebras.FindOrAdd(Index).Add(Walker);
			}
		}
	};
	for (const ANeonPedestrian* Person : People)
	{
		if (Person && !Person->IsHidden())
		{
			Add(Person->GetActorLocation(), FVector2D(Person->GetVelocity()));
		}
	}
	if (const ANeonCharacter* Player = ANeonCharacter::Get(this); Player && bOnFoot)
	{
		Add(Player->GetActorLocation(), FVector2D(Player->GetVelocity()));
	}
}

void UNeonTraffic::CoverLanes()
{
	for (const int32 Lane : Covered)
	{
		Covers[Lane].Reset();
	}
	Covered.Reset();
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	const auto Add = [this](ANeonTrafficCar* Car, int32 Lane, float Middle)
	{
		if (Covers[Lane].IsEmpty())
		{
			Covered.Add(Lane);
		}
		Covers[Lane].Add({Car, Middle - Car->Rear, Middle + Car->Front, Middle});
	};
	for (ANeonTrafficCar* Car : Active)
	{
		if (Car->State != ENeonTrafficState::Driving)
		{
			continue;
		}
		Add(Car, Car->Path[0], Car->Along);
		float Middle = Car->Along;
		for (int32 Index = 0; Middle < Car->Rear && Index < Car->Trail.Num(); ++Index)
		{
			Middle += Lanes[Car->Trail[Index]].Length;
			Add(Car, Car->Trail[Index], Middle);
		}
		Middle = Car->Along;
		for (int32 Index = 1; Index < Car->Path.Num() && Middle + Car->Front > Lanes[Car->Path[Index - 1]].Length; ++Index)
		{
			Middle -= Lanes[Car->Path[Index - 1]].Length;
			Add(Car, Car->Path[Index], Middle);
		}
		if (Car->OldLane != INDEX_NONE)
		{
			Add(Car, Car->OldLane, Car->OldAlong);
		}
	}
}

FVector UNeonTraffic::GetPoint(const ANeonTrafficCar& Car, float Ahead, FVector& OutDirection) const
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	float At = Car.Along + Ahead;
	int32 Lane = Car.Path[0];
	for (int32 Index = 1; At > Lanes[Lane].Length && Index < Car.Path.Num(); ++Index)
	{
		At -= Lanes[Lane].Length;
		Lane = Car.Path[Index];
	}
	for (int32 Index = 0; At < 0 && Index < Car.Trail.Num(); ++Index)
	{
		Lane = Car.Trail[Index];
		At += Lanes[Lane].Length;
	}
	FVector Point = City->GetLanePoint(Lane, At, &OutDirection);
	// Before the first and after the last known lane it goes on straight.
	Point += OutDirection * (At < 0 ? At : FMath::Max(0.0f, At - Lanes[Lane].Length));
	return Point + GetRight(OutDirection) * Car.GetShift(Car.Rolled + Ahead);
}

FTransform UNeonTraffic::GetPlace(const ANeonTrafficCar& Car) const
{
	// Both axles follow the lane, so the car turns as smoothly as a real one.
	FVector Direction;
	const FVector Front = GetPoint(Car, Car.Axle, Direction);
	const FVector Rear = GetPoint(Car, -Car.Axle, Direction);
	FRotator Turn = (Front - Rear).Rotation();
	Turn.Yaw += Car.NudgeYaw;
	return FTransform(Turn, (Front + Rear) / 2 + Car.NudgeAt);
}

// ---- Driving ----

/** Collects everything that a driver has to watch out for, and how hard it makes the car brake. */
struct UNeonTraffic::FThought
{
	float Speed = 0;
	float Wanted = 0;
	float Accelerate = 0;
	float Brake = 0;
	float Headway = 1;
	/** How far the driver looks, from the nose of the car */
	float Reach = 0;
	float Best = 0;
	/** Free way in cm. The car never drives farther than this. */
	float Clear = BIG_NUMBER;
	ENeonWait Why = ENeonWait::None;
	const AActor* Who = nullptr;
	/** Something before the next junction stops the car anyway. */
	bool bStops = false;
	/** The next car on the way: from the middle of this car to its rear bumper */
	float NextAt = BIG_NUMBER;
	float NextSpeed = 0;
	ANeonTrafficCar* Next = nullptr;

	float GetFree() const
	{
		return Speed <= Wanted ? Accelerate * (1 - FMath::Pow(Speed / Wanted, 4)) : -Brake * (1 - FMath::Pow(Wanted / Speed, Accelerate * 4 / Brake));
	}

	/** The intelligent driver model (Treiber) in its improved form: keeps Rest cm and Seconds of time to something that moves with OtherSpeed. */
	void Consider(float Gap, float OtherSpeed, float Rest, float Seconds, ENeonWait Reason, const AActor* Actor = nullptr)
	{
		const float Dream = Rest + FMath::Max(0.0f, Speed * Seconds + Speed * (Speed - OtherSpeed) / (2 * FMath::Sqrt(Accelerate * Brake)));
		const float Share = Dream / FMath::Max(Gap, 5.0f);
		const float Free = GetFree();
		float Now = 0;
		if (Speed <= Wanted)
		{
			Now = Share < 1 ? Free * (1 - FMath::Pow(Share, FMath::Min(2 * Accelerate / FMath::Max(Free, 1.0f), 50.0f))) : Accelerate * (1 - Share * Share);
		}
		else
		{
			Now = Share < 1 ? Free : Free + Accelerate * (1 - Share * Share);
		}
		if (Now < Best)
		{
			Best = Now;
			Why = Reason;
			Who = Actor;
		}
	}
};

void UNeonTraffic::Simulate(float DeltaTime)
{
	CoverLanes();
	for (ANeonTrafficCar* Car : Active)
	{
		if (Car->State == ENeonTrafficState::Driving)
		{
			Think(*Car, DeltaTime);
		}
	}
	for (ANeonTrafficCar* Car : Active)
	{
		if (Car->State == ENeonTrafficState::Driving)
		{
			Roll(*Car, DeltaTime);
		}
	}
}

void UNeonTraffic::Think(ANeonTrafficCar& Car, float DeltaTime)
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	FThought Thought;
	Thought.Speed = Car.Speed;
	Thought.Accelerate = Settings().Acceleration * (Car.Mass > 3000 ? 0.65f : Car.Hurry);
	Thought.Brake = Settings().Braking;
	Thought.Headway = Settings().Headway * Car.Distance;
	Thought.Reach = FMath::Square(Car.Speed) / (1.6f * Thought.Brake) + Car.Speed * 1.5f + 1200;

	// Speed limits, also those of the curves ahead
	Thought.Wanted = Plan[Car.Path[0]].GetLimit(Car.Along) * Car.Hurry;
	float Base = -Car.Along;
	for (int32 Index = 1; Index < Car.Path.Num(); ++Index)
	{
		Base += Lanes[Car.Path[Index - 1]].Length;
		if (Base > Thought.Reach)
		{
			break;
		}
		Thought.Wanted = FMath::Min(Thought.Wanted, FMath::Sqrt(FMath::Square(Plan[Car.Path[Index]].Limits[0] * Car.Hurry) + 2 * 180 * Base));
	}
	Thought.Wanted = FMath::Max(Thought.Wanted, 150.0f);
	Thought.Best = Thought.GetFree();
	if (Car.Speed > Thought.Wanted)
	{
		// Keep to the limit, so that nobody is too fast in a curve.
		Thought.Best = FMath::Min(Thought.Best, FMath::Max((Thought.Wanted - Car.Speed) * 3.5f, -500.0f));
	}

	ThinkAboutCars(Car, Thought);
	Base = -Car.Along;
	for (int32 Index = 0; Index < Car.Path.Num() && Base - Car.Front < Thought.Reach; ++Index)
	{
		ThinkAboutLane(Car, Thought, Index, Base);
		Base += Lanes[Car.Path[Index]].Length;
		if (Lanes[Car.Path[Index]].Next.IsEmpty())
		{
			Thought.Consider(Base - Car.Front, 0, 100, 0.3f, ENeonWait::RoadEnd);
			Thought.Clear = FMath::Min(Thought.Clear, Base - Car.Front);
		}
	}
	ThinkAboutThings(Car, Thought);

	const float Goal = FMath::Clamp(Thought.Best, -HardestBrake, Thought.Accelerate);
	Car.Accel = FMath::FInterpTo(Car.Accel, Goal, DeltaTime, Goal < -350 ? 25 : 8);
	Car.Clear = Thought.Clear;
	Car.Wait = Thought.Why;
	Car.WaitFor = Thought.Who;
	if (Car.Speed < 15 && Goal <= 5)
	{
		Car.Speed = 0;
		Car.Accel = FMath::Min(Car.Accel, 0.0f);
	}

	if (Car.Speed < 20)
	{
		Car.Standing += DeltaTime;
		const ANeonTrafficCar* Other = Cast<ANeonTrafficCar>(Thought.Who);
		const bool bGoodReason = Car.Wait == ENeonWait::Light || (Car.Wait == ENeonWait::People && Car.Standing < 60) || (Car.Wait == ENeonWait::Car && Other && Other->Stuck <= 0);
		Car.Stuck = bGoodReason ? 0 : Car.Stuck + DeltaTime;
		Car.bUnwanted |= Car.Stuck > Settings().StuckSeconds || Car.Wait == ENeonWait::RoadEnd;
	}
	else if (Car.Speed > 150)
	{
		Car.Standing = 0;
		Car.Stuck = 0;
	}

	// Indicators for the next turn, or for the lane change
	int32 Side = 0;
	if (Car.Rolled < Car.ShiftStart + Car.ShiftLength && FMath::Abs(Car.ShiftFrom - Car.ShiftTo) > 100)
	{
		Side = Car.ShiftTo > Car.ShiftFrom ? 1 : -1;
	}
	Base = -Car.Along;
	for (int32 Index = 0; Side == 0 && Index < Car.Path.Num() && Base < 3500; ++Index)
	{
		const float Angle = Plan[Car.Path[Index]].Turn;
		if (Lanes[Car.Path[Index]].bTurn && FMath::Abs(Angle) > 35)
		{
			Side = Angle > 0 ? 1 : -1;
		}
		Base += Lanes[Car.Path[Index]].Length;
	}
	Car.Turning = Side;

	Honk(Car);
	TryLaneChange(Car);
}

void UNeonTraffic::ThinkAboutCars(ANeonTrafficCar& Car, FThought& Thought)
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	const auto Meet = [&Car, &Thought](const FCover& Cover, float Offset)
	{
		const float Middle = Offset + Cover.Middle;
		// The one whose middle is ahead goes first.
		if (Middle < 0 || (Middle < 1 && Cover.Car < &Car))
		{
			return;
		}
		if (Offset + Cover.From < Thought.NextAt)
		{
			Thought.NextAt = Offset + Cover.From;
			Thought.NextSpeed = Cover.Car->Speed;
			Thought.Next = Cover.Car;
		}
	};
	float Base = -Car.Along;
	for (int32 Index = 0; Index < Car.Path.Num() && Base - Car.Front < Thought.Reach && !Thought.Next; ++Index)
	{
		const int32 Lane = Car.Path[Index];
		for (const FCover& Cover : Covers[Lane])
		{
			if (Cover.Car != &Car)
			{
				Meet(Cover, Base);
			}
		}
		for (const FNeonClash& Clash : Plan[Lane].Clashes)
		{
			if (Clash.Kind == FNeonClash::EKind::Cross || Base + Clash.To + Car.Rear < 0)
			{
				continue;
			}
			for (const FCover& Cover : Covers[Clash.Other])
			{
				if (Cover.Car == &Car)
				{
					continue;
				}
				if (Clash.Kind == FNeonClash::EKind::Split)
				{
					// It took another way, but its tail may still be here.
					if (Cover.From < Clash.OtherTo)
					{
						Meet(Cover, Base);
					}
				}
				else if (Cover.To > Clash.OtherFrom || Cover.Car->HasGrant(Clash.Other, INDEX_NONE))
				{
					// Both lanes end at the same point, so compare the ways up to there.
					Meet(Cover, Base + Lanes[Lane].Length - Lanes[Clash.Other].Length);
				}
			}
		}
		Base += Lanes[Lane].Length;
	}
	if (Thought.Next)
	{
		const float Gap = Thought.NextAt - Car.Front;
		Thought.Consider(Gap, Thought.NextSpeed, Settings().Gap * Car.Distance, Thought.Headway, ENeonWait::Car, Thought.Next);
		Thought.Clear = FMath::Min(Thought.Clear, Gap - 30);
	}
}

bool UNeonTraffic::IsZebraBusy(const FNeonZebra& Zebra, int32 Lane) const
{
	const TArray<FWalker>* People = OnZebras.Find(Zebra.Crosswalk);
	if (!People)
	{
		return false;
	}
	FVector Direction;
	const FVector Middle = City->GetLanePoint(Lane, (Zebra.From + Zebra.To) / 2, &Direction);
	const FVector2D Right(GetRight(Direction));
	for (const FWalker& Walker : *People)
	{
		const double Away = FVector2D(Walker.At - Middle) | Right;
		const double Speed = Walker.Velocity | Right;
		const bool bComes = Away * Speed < 0;
		if (FMath::Abs(Away) < 190 + (bComes ? FMath::Abs(Speed) * 2.2 : 0))
		{
			return true;
		}
	}
	return false;
}

void UNeonTraffic::ThinkAboutLane(ANeonTrafficCar& Car, FThought& Thought, int32 Index, float Base)
{
	const int32 LaneId = Car.Path[Index];
	const FNeonLane& Lane = City->GetLanes()[LaneId];
	const FNeonLanePlan& LanePlan = Plan[LaneId];
	const float Length = Car.Front + Car.Rear;

	/** The first crosswalk on this lane where the car has to stop */
	float StopsAt = BIG_NUMBER;
	for (const FNeonZebra& Zebra : LanePlan.Zebras)
	{
		const float Gap = Base + Zebra.From - Car.Front;
		if (Gap < 0 || Gap > Thought.Reach)
		{
			continue;
		}
		if (IsZebraBusy(Zebra, LaneId))
		{
			Thought.Consider(Gap, 0, 90, 0.3f, ENeonWait::People);
			StopsAt = FMath::Min(StopsAt, Zebra.From);
		}
		else if (Thought.NextSpeed < 100 && Thought.NextAt > Base + Zebra.From && Thought.NextAt < Base + Zebra.To + Length + 60)
		{
			// Nobody stands on a crosswalk while the cars ahead stand.
			Thought.Consider(Gap, 0, 90, 0.3f, ENeonWait::Car, Thought.Next);
			StopsAt = FMath::Min(StopsAt, Zebra.From);
		}
	}

	for (int32 Number = 0; Number < LanePlan.Blocks.Num(); ++Number)
	{
		const FNeonBlock& Block = LanePlan.Blocks[Number];
		const float ToBlock = Base + Block.From - Car.Front;
		if (Base + Block.To + Car.Rear < 0 || ToBlock > Thought.Reach)
		{
			continue;
		}
		Thought.bStops |= StopsAt < Block.From;
		if (!Car.HasGrant(LaneId, Number))
		{
			const AActor* Who = nullptr;
			const float ToHold = Base + Block.Hold - Car.Front;
			const float Need = FMath::Square(Car.Speed) / (2 * Thought.Brake) + Car.Speed * 0.9f + 500;
			if (ToBlock <= 0 || (!Thought.bStops && FMath::Max(ToHold, 0.0f) < Need && Ask(Car, Thought, Index, Base, Number, Who)))
			{
				Car.Grants.Add({LaneId, Number});
			}
			else
			{
				if (!Thought.bStops)
				{
					Thought.Consider(ToHold > -10 ? ToHold : ToBlock - 20, 0, 40, 0.3f, ENeonWait::Junction, Who);
				}
				Thought.Clear = FMath::Min(Thought.Clear, ToBlock);
				Thought.bStops = true;
				continue;
			}
		}
		// Somebody may be slower in there than expected.
		for (const int32 ClashIndex : Block.Clashes)
		{
			const FNeonClash& Clash = LanePlan.Clashes[ClashIndex];
			const float Gap = Base + Clash.From - Car.Front;
			if (Clash.Kind != FNeonClash::EKind::Cross || Gap <= 0)
			{
				continue;
			}
			for (const FCover& Cover : Covers[Clash.Other])
			{
				if (Cover.Car != &Car && Cover.To > Clash.OtherFrom && Cover.From < Clash.OtherTo
					&& (Cover.Car->Clear < Clash.OtherTo - Cover.From || GetSeconds(Clash.OtherTo - Cover.From, Cover.Car->Speed, FMath::Max(Cover.Car->Speed, 300.0f)) + 0.4f > GetSeconds(Gap, Car.Speed, Thought.Wanted)))
				{
					Thought.Consider(Gap, 0, 80, 0.3f, ENeonWait::Junction, Cover.Car);
					Thought.Clear = FMath::Min(Thought.Clear, Gap);
				}
			}
		}
	}
	Thought.bStops |= StopsAt < BIG_NUMBER;

	if (Lane.Signal != INDEX_NONE)
	{
		const float Line = Base + Lane.Length - Car.Front;
		const ENeonLight Light = City->GetLight(Lane.Signal);
		if (Line > 0 && Light != ENeonLight::Green)
		{
			// At yellow, go on if braking would be too hard. Whoever waited all the time for a gap to turn may still go now.
			const float Needed = FMath::Square(Car.Speed) / (2 * FMath::Max(Line - 30, 1.0f));
			Car.bLastChance = Light == ENeonLight::Yellow && (Car.bLastChance || (Line < 400 && Car.Standing > 2 && Car.Wait == ENeonWait::Junction));
			if (Light == ENeonLight::Red || (Needed < 380 && !Car.bLastChance))
			{
				Thought.Consider(Line, 0, 80, 0.3f, ENeonWait::Light);
				Thought.Clear = FMath::Min(Thought.Clear, Line - 5);
				Thought.bStops = true;
			}
		}
	}
}

bool UNeonTraffic::Ask(ANeonTrafficCar& Car, const FThought& Thought, int32 Index, float Base, int32 Block, const AActor*& OutWho) const
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	const int32 LaneId = Car.Path[Index];
	const FNeonLanePlan& LanePlan = Plan[LaneId];
	const FNeonBlock& Wanted = LanePlan.Blocks[Block];
	const float Length = Car.Front + Car.Rear;
	const float End = Base + Wanted.To;

	// Never enter without room behind it, because then nobody else could cross.
	if (Thought.Next && Thought.NextSpeed + FMath::Max(Thought.Next->Accel, 0.0f) * 2 < 300 && Thought.NextAt < End + Length + 80)
	{
		Car.Denied = 1;
		OutWho = Thought.Next;
		return false;
	}
	if (Car.Path.IsValidIndex(Index + 1))
	{
		const int32 Exit = Car.Path[Index + 1];
		if (Lanes[Exit].Signal != INDEX_NONE && Lanes[Exit].Length < 6000 && City->GetLight(Lanes[Exit].Signal) != ENeonLight::Green)
		{
			float Room = Lanes[Exit].Length - FMath::Max(0.0f, Wanted.To - Lanes[LaneId].Length) - 100;
			for (const FCover& Cover : Covers[Exit])
			{
				Room -= Cover.To - FMath::Max(Cover.From, 0.0f) + Settings().Gap;
			}
			if (Room < Length)
			{
				Car.Denied = 2;
				return false;
			}
		}
	}

	// With people on the crosswalk behind it, the car would have to stop there. That's fine where it stands in nobody's way.
	float ZebraBase = Base;
	for (int32 Step = Index; Step < FMath::Min(Index + 2, Car.Path.Num()); ++Step)
	{
		for (const FNeonZebra& Zebra : Plan[Car.Path[Step]].Zebras)
		{
			const float Tail = ZebraBase + Zebra.From - 90 - Length;
			if (ZebraBase + Zebra.From < Base + Wanted.From || Tail > End || !IsZebraBusy(Zebra, Car.Path[Step]))
			{
				continue;
			}
			for (const int32 ClashIndex : Wanted.Clashes)
			{
				const FNeonClash& Clash = LanePlan.Clashes[ClashIndex];
				if (Clash.Kind == FNeonClash::EKind::Cross && Base + Clash.To > Tail && !IsHeldBack(Clash.Other))
				{
					Car.Denied = 3;
					return false;
				}
			}
		}
		ZebraBase += Lanes[Car.Path[Step]].Length;
	}

	const float Out = GetSeconds(End + Car.Rear, Car.Speed, Thought.Wanted);
	const auto IsFree = [&](const FNeonClash& Clash, const ANeonTrafficCar& Other, float OtherBase, bool bHeld)
	{
		const float ToIn = OtherBase + Clash.OtherFrom - Other.Front;
		const float ToOut = OtherBase + Clash.OtherTo + Other.Rear;
		if (ToOut <= 0)
		{
			return true;
		}
		const bool bFirst = ToIn <= 0 || Other.Grants.ContainsByPredicate([&](const ANeonTrafficCar::FGrant& Grant)
		{
			return Grant.Lane == Clash.Other && Plan[Grant.Lane].Blocks[Grant.Block].From < Clash.OtherTo && Plan[Grant.Lane].Blocks[Grant.Block].To > Clash.OtherFrom;
		});
		if (Clash.Kind == FNeonClash::EKind::Merge && bFirst)
		{
			// Fine if it is clearly ahead: then this car just follows it.
			const float MyWay = Base + Lanes[LaneId].Length;
			const float ItsWay = OtherBase + Lanes[Clash.Other].Length;
			return MyWay - ItsWay > Other.Rear + Car.Front + 100 + Car.Speed * 0.35f + FMath::Max(0.0f, Car.Speed - Other.Speed) * 1.2f;
		}
		if (bFirst)
		{
			return Other.Speed > 200 && Other.Accel > -80 && Other.Clear > ToOut && GetSeconds(ToOut, Other.Speed, Other.Speed) + 0.5f < GetSeconds(Base + Clash.From - Car.Front, Car.Speed, Thought.Wanted);
		}
		// Be so kind and let somebody in who waits for a long time.
		if (!Clash.bYield && Other.Standing > 9 && Other.Wait == ENeonWait::Junction && Other.Denied == 4 && ToIn < 700 && Car.Standing < 5)
		{
			return false;
		}
		// Not there yet: only those with the right of way count, and only if they really come.
		const bool bComes = Other.Speed > 100 || (Other.Wait == ENeonWait::Light && Other.Standing > 0);
		return !Clash.bYield || bHeld || !bComes || Car.Standing > 14 || GetSeconds(ToIn, FMath::Max(Other.Speed, 100.0f), 1200) > Out + 0.8f;
	};
	Car.Denied = 4;
	for (const ANeonTrafficCar* Other : Active)
	{
		if (Other == &Car || Other->State != ENeonTrafficState::Driving)
		{
			continue;
		}
		float OtherBase = -Other->Along;
		bool bHeld = false;
		for (int32 Step = 0; Step < Other->Path.Num() && OtherBase < 7000; ++Step)
		{
			const int32 OtherLane = Other->Path[Step];
			for (const int32 ClashIndex : Wanted.Clashes)
			{
				const FNeonClash& Clash = LanePlan.Clashes[ClashIndex];
				if (Clash.Other == OtherLane && !IsFree(Clash, *Other, OtherBase, bHeld))
				{
					OutWho = Other;
					return false;
				}
			}
			// Behind a red light it can't come.
			bHeld |= Lanes[OtherLane].Signal != INDEX_NONE && City->GetLight(Lanes[OtherLane].Signal) != ENeonLight::Green && !Other->bLastChance;
			OtherBase += Lanes[OtherLane].Length;
		}
		OtherBase = -Other->Along;
		for (int32 Step = 0; Step < Other->Trail.Num() && -OtherBase < Other->Rear + 100; ++Step)
		{
			OtherBase -= Lanes[Other->Trail[Step]].Length;
			for (const int32 ClashIndex : Wanted.Clashes)
			{
				const FNeonClash& Clash = LanePlan.Clashes[ClashIndex];
				if (Clash.Other == Other->Trail[Step] && !IsFree(Clash, *Other, OtherBase, false))
				{
					OutWho = Other;
					return false;
				}
			}
		}
	}
	Car.Denied = 0;
	return true;
}

bool UNeonTraffic::IsHeldBack(int32 Lane) const
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	if (Plan[Lane].Before.IsEmpty())
	{
		return false;
	}
	for (const int32 Before : Plan[Lane].Before)
	{
		const int32 Signal = Lanes[Before].Signal;
		if (Signal == INDEX_NONE || (City->GetLight(Signal) == ENeonLight::Green && City->GetGreenLeft(Signal) > 2))
		{
			return false;
		}
	}
	return true;
}

void UNeonTraffic::ThinkAboutThings(ANeonTrafficCar& Car, FThought& Thought)
{
	const FVector At = Car.GetActorLocation();
	const FVector Forward = Car.GetActorForwardVector();
	TArray<const FThing*, TInlineAllocator<8>> Near;
	for (const FThing& Thing : Things)
	{
		const FVector Way = Thing.At - At;
		if (Way.SizeSquared2D() < FMath::Square(Thought.Reach + 700.0) && FMath::Abs(Way.Z) < 400 && (Way | Forward) > -400)
		{
			Near.Add(&Thing);
		}
	}
	const bool bPeople = Walkers.Num() > 0 && FVector::DistSquared2D(At, Center) < FMath::Square(PeopleReach + 2000.0);
	if (Near.IsEmpty() && !bPeople)
	{
		return;
	}

	const float Farthest = FMath::Min(Thought.Reach, 4500.0f);
	for (float Ahead = 0; Ahead < Farthest; Ahead += 130)
	{
		FVector Direction;
		const FVector Point = GetPoint(Car, Car.Front + Ahead, Direction);
		const FVector2D Along = FVector2D(Direction).GetSafeNormal();
		const float Seconds = FMath::Min(GetSeconds(Ahead, Car.Speed, Thought.Wanted), 1.6f);
		for (int32 Index = Near.Num() - 1; Index >= 0; --Index)
		{
			const FThing& Thing = *Near[Index];
			const FNeonFootprint Shape(FVector2D(Thing.At), Thing.Forward, Thing.HalfLength, Thing.HalfWidth);
			const double Length = Shape.GetReach(Along);
			const double Width = Shape.GetReach(Along.GetRotated(90)) + Car.Side + 30;
			const double With = Thing.Velocity | Along;
			// Where it is now, and where it will be when this car gets here, if it crosses the way
			const bool bCrosses = FMath::Abs(Thing.Velocity ^ Along) > 150 && Car.Speed > 100;
			for (const float Later : {0.0f, Seconds})
			{
				const FVector2D Way = FVector2D(Thing.At - Point) + Thing.Velocity * Later;
				if (FMath::Abs(Way ^ Along) < Width && FMath::Abs(Way | Along) < Length + 65)
				{
					const float Gap = FMath::Max(0.0, Ahead + (Way | Along) - Length);
					const bool bStands = Thing.Velocity.SizeSquared() < FMath::Square(60.0);
					// Room to steer around things that stay there
					Thought.Consider(Gap, FMath::Max(0.0, With), bStands && !Thing.bPlayer ? 480 : 260, Thought.Headway * 0.8f, ENeonWait::Thing, Thing.Actor);
					Near.RemoveAt(Index);
					break;
				}
				if (!bCrosses)
				{
					break;
				}
			}
		}
		if (bPeople && Ahead < 3000)
		{
			const FIntPoint Middle(FMath::FloorToInt32(Point.X / PeopleSquare), FMath::FloorToInt32(Point.Y / PeopleSquare));
			for (int32 Square = 0; Square < 4; ++Square)
			{
				// The four squares around the point
				const FIntPoint Offset(Square % 2 * (Point.X / PeopleSquare - Middle.X > 0.5 ? 1 : -1), Square / 2 * (Point.Y / PeopleSquare - Middle.Y > 0.5 ? 1 : -1));
				const TArray<FWalker, TInlineAllocator<4>>* Found = Walkers.Find(Middle + Offset);
				for (int32 Index = 0; Found && Index < Found->Num(); ++Index)
				{
					const FWalker& Walker = (*Found)[Index];
					const FVector2D Way(Walker.At - Point);
					const double Away = FMath::Abs(Way ^ Along);
					const double Comes = (Way ^ Along) * (Walker.Velocity ^ Along) < 0 ? FMath::Abs(Walker.Velocity ^ Along) * 0.8 : 0;
					if (Away < Car.Side + 55 + Comes && FMath::Abs(Way | Along) < 100 && FMath::Abs(Walker.At.Z - Point.Z) < 260)
					{
						Thought.Consider(FMath::Max(0.0, Ahead + (Way | Along) - 40), 0, 160, 0.4f, ENeonWait::People);
						return;
					}
				}
			}
		}
	}
}

void UNeonTraffic::Roll(ANeonTrafficCar& Car, float DeltaTime)
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	const float Speed = FMath::Max(0.0f, Car.Speed + Car.Accel * DeltaTime);
	float Step = (Car.Speed + Speed) / 2 * DeltaTime;
	Car.Speed = Speed;
	if (Step > Car.Clear)
	{
		Step = FMath::Max(0.0f, Car.Clear);
		Car.Speed = FMath::Min(Car.Speed, Step / DeltaTime);
	}
	Car.Along += Step;
	Car.OldAlong += Step;
	Car.Rolled += Step;
	const float Fade = FMath::Exp(-Step / 300);
	Car.NudgeAt *= Fade;
	Car.NudgeYaw *= Fade;
	while (Car.Path.Num() > 1 && Car.Along > Lanes[Car.Path[0]].Length)
	{
		Car.Along -= Lanes[Car.Path[0]].Length;
		Car.Trail.Insert(Car.Path[0], 0);
		Car.Trail.SetNum(FMath::Min(Car.Trail.Num(), 6));
		Car.Path.RemoveAt(0);
	}
	Car.Lane = Car.Path[0];
	if (Car.OldLane != INDEX_NONE && (Car.OldAlong > Lanes[Car.OldLane].Length || FMath::Abs(Car.GetShift(Car.Rolled - Car.Rear) - Car.ShiftTo) < 40))
	{
		Car.OldLane = INDEX_NONE;
	}
	ExtendPath(Car);

	// Give back what lies behind.
	Car.Grants.RemoveAll([&](const ANeonTrafficCar::FGrant& Grant)
	{
		float Base = -Car.Along;
		for (const int32 Lane : Car.Path)
		{
			if (Lane == Grant.Lane)
			{
				// Also if something else stops the car before it gets there
				const float ToBlock = Base + Plan[Lane].Blocks[Grant.Block].From - Car.Front;
				return Base + Plan[Lane].Blocks[Grant.Block].To + Car.Rear < 0 || (ToBlock > 0 && Car.Standing > 1.5f);
			}
			Base += Lanes[Lane].Length;
		}
		Base = -Car.Along;
		for (const int32 Lane : Car.Trail)
		{
			Base -= Lanes[Lane].Length;
			if (Lane == Grant.Lane)
			{
				return Base + Plan[Lane].Blocks[Grant.Block].To + Car.Rear < 0;
			}
		}
		return true;
	});
}

void UNeonTraffic::ExtendPath(ANeonTrafficCar& Car)
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	float Length = -Car.Along;
	for (const int32 Lane : Car.Path)
	{
		Length += Lanes[Lane].Length;
	}
	while (Length < PathLength && Car.Path.Num() < 16)
	{
		const int32 Next = ChooseNext(Car, Car.Path.Last());
		if (Next == INDEX_NONE)
		{
			break;
		}
		Car.Path.Add(Next);
		Length += Lanes[Next].Length;
	}
}

int32 UNeonTraffic::ChooseNext(const ANeonTrafficCar& Car, int32 Lane) const
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	TArray<float, TInlineAllocator<8>> Weights;
	float Sum = 0;
	for (const int32 Next : Lanes[Lane].Next)
	{
		const FNeonLanePlan& NextPlan = Plan[Next];
		const int32 Exit = Lanes[Next].bTurn && Lanes[Next].Next.Num() > 0 ? Lanes[Next].Next[0] : Next;
		float Weight = FMath::Abs(NextPlan.Turn) < 35 ? 1.0f : NextPlan.Turn < 0 ? 0.55f : 0.4f;
		// Not out of the city, not away from the player, not into a jam
		if (NextPlan.Room + Lanes[Next].Length < 20000)
		{
			Weight *= 0.02f;
		}
		const double Away = FVector::Dist2D(Lanes[Exit].Points.Last(), Center);
		Weight *= Away > Settings().Reach ? 0.35f : Away < FVector::Dist2D(Lanes[Next].Points[0], Center) ? 1.3f : 1.0f;
		Weight *= FMath::Max(0.05f, 1 - Covers[Exit].Num() * 700 / FMath::Max(Lanes[Exit].Length, 700.0f));
		if (Car.Side > 95 && Lanes[Exit].Width < 290)
		{
			Weight *= 0.1f;
		}
		Weights.Add(Weight);
		Sum += Weight;
	}
	float Pick = FMath::FRand() * Sum;
	for (int32 Index = 0; Index < Weights.Num(); ++Index)
	{
		Pick -= Weights[Index];
		if (Pick <= 0)
		{
			return Lanes[Lane].Next[Index];
		}
	}
	return Lanes[Lane].Next.IsEmpty() ? INDEX_NONE : Lanes[Lane].Next.Last();
}

void UNeonTraffic::TryLaneChange(ANeonTrafficCar& Car)
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	const FNeonLane& Lane = Lanes[Car.Path[0]];
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now < Car.NextLaneChange || (Lane.Left == INDEX_NONE && Lane.Right == INDEX_NONE) || Car.OldLane != INDEX_NONE || Car.Rolled < Car.ShiftStart + Car.ShiftLength)
	{
		return;
	}
	const bool bBlocked = Car.Wait == ENeonWait::Thing && Car.WaitFor.IsValid() && Car.WaitFor->GetVelocity().Size() < 80;
	const ANeonTrafficCar* Slow = Car.Wait == ENeonWait::Car ? Cast<ANeonTrafficCar>(Car.WaitFor.Get()) : nullptr;
	const bool bSlow = Slow && Car.Speed > 200 && Slow->Speed < Lane.Speed * 0.55f;
	const bool bJam = Slow && Car.Stuck > 6;
	if (!bBlocked && !bSlow && !bJam)
	{
		return;
	}
	Car.NextLaneChange = Now + (bBlocked ? 0.5 : 2.5);
	const float Way = FMath::Max(bBlocked ? 800.0f : 1400.0f, Car.Speed * 2.2f);
	const FVector At = Car.GetActorLocation();
	for (const int32 Side : {Lane.Right, Lane.Left})
	{
		if (Side == INDEX_NONE)
		{
			continue;
		}
		const FNeonLane& Other = Lanes[Side];
		// The same place on the other lane
		float Along = 0;
		double Nearest = BIG_NUMBER;
		for (int32 Piece = 0; Piece + 1 < Other.Points.Num(); ++Piece)
		{
			const FVector Point = FMath::ClosestPointOnSegment(At, Other.Points[Piece], Other.Points[Piece + 1]);
			const double Distance = FVector::DistSquared(At, Point);
			if (Distance < Nearest)
			{
				Nearest = Distance;
				Along = Other.Along[Piece] + FVector::Dist(Other.Points[Piece], Point);
			}
		}
		if (Along < 900 || Along + Way + 900 > Other.Length || Nearest > FMath::Square(450.0))
		{
			continue;
		}
		bool bFree = true;
		for (const FCover& Cover : Covers[Side])
		{
			const float Behind = 350 + FMath::Max(0.0f, Cover.Car->Speed - Car.Speed * 0.7f) * 1.6f;
			const float Ahead = 500 + Car.Speed * 0.8f;
			bFree &= Cover.From > Along + Car.Front + Ahead || Cover.To < Along - Car.Rear - Behind;
		}
		for (const FThing& Thing : Things)
		{
			float ThingAlong = 0;
			bFree &= FVector::DistSquared2D(Thing.At, At) > FMath::Square(4000.0) || City->FindLane(Thing.At, ThingAlong, nullptr, 260) != Side || ThingAlong < Along - 900 || ThingAlong > Along + Way + 1200;
		}
		if (!bFree)
		{
			continue;
		}
		FVector Direction;
		const FVector Point = City->GetLanePoint(Side, Along, &Direction);
		Car.OldLane = Car.Path[0];
		Car.OldAlong = Car.Along;
		Car.ShiftFrom = static_cast<float>(FVector2D(At - Point) | FVector2D(GetRight(Direction)));
		Car.ShiftTo = FMath::FRandRange(-12.0f, 12.0f);
		Car.ShiftStart = Car.Rolled + Car.Axle;
		Car.ShiftLength = Way;
		Car.Along = Along;
		Car.Path.Reset();
		Car.Path.Add(Side);
		Car.Trail.Reset();
		Car.Lane = Side;
		Car.NextLaneChange = Now + 6;
		ExtendPath(Car);
		return;
	}
}

void UNeonTraffic::Honk(ANeonTrafficCar& Car)
{
	const double Now = GetWorld()->GetTimeSeconds();
	if (Car.Standing < Settings().Patience || Now < Car.NextHonk || Now < LastHonk + 0.8 || FVector::DistSquared2D(Car.GetActorLocation(), Center) > FMath::Square(9000.0))
	{
		return;
	}
	const bool bThing = Car.Wait == ENeonWait::Thing;
	const bool bJam = Car.Wait == ENeonWait::Car && Car.Stuck > Settings().Patience * 2;
	if (bThing || bJam)
	{
		Car.NextHonk = Now + FMath::FRandRange(3.0f, 9.0f);
		LastHonk = Now;
		Car.Sound->PlayHorn();
	}
}

// ---- Hits ----

void UNeonTraffic::FindHits(float DeltaTime)
{
	for (const FThing& Thing : Things)
	{
		const ANeonVehicle* Vehicle = Cast<ANeonVehicle>(Thing.Actor);
		if (!Vehicle && !Cast<ANeonTrafficCar>(Thing.Actor))
		{
			continue;
		}
		for (ANeonTrafficCar* Car : Active)
		{
			if (Car == Thing.Actor || (Car->State != ENeonTrafficState::Driving && Car->State != ENeonTrafficState::Parked) || FVector::DistSquared(Car->GetActorLocation(), Thing.At) > FMath::Square(1100.0))
			{
				continue;
			}
			// The physics has to know the car before the bumpers touch, otherwise it would be as hard as a wall.
			const FVector2D Closing = Thing.Velocity - FVector2D(Car->GetVelocity());
			const FNeonFootprint Mine(Car->GetActorTransform(), Car->Outside, 4);
			const float Later = FMath::Clamp(DeltaTime * 3, 0.05f, 0.12f);
			const FNeonFootprint Now(FVector2D(Thing.At), Thing.Forward, Thing.HalfLength, Thing.HalfWidth);
			const FNeonFootprint Soon(FVector2D(Thing.At) + Closing * Later, Thing.Forward, Thing.HalfLength, Thing.HalfWidth);
			const bool bFast = Closing.SizeSquared() > FMath::Square(130.0) && (Mine.Overlaps(Soon) || Mine.Overlaps(Now));
			const bool bPushes = Vehicle && Vehicle->GetThrottle() > 0.5f && Mine.Overlaps(Now);
			Car->PushSeconds = bPushes ? Car->PushSeconds + DeltaTime : 0;
			if (bFast || Car->PushSeconds > 0.4f)
			{
				MakeLoose(*Car, Thing.Actor);
			}
		}
	}
	if (bOnFoot)
	{
		for (ANeonTrafficCar* Car : Active)
		{
			if (Car->State == ENeonTrafficState::Driving && Car->Speed > 220 && FVector::DistSquared(Car->GetActorLocation(), Center) < FMath::Square(700.0))
			{
				HitPlayer(*Car);
			}
		}
	}
}

void UNeonTraffic::HitPlayer(ANeonTrafficCar& Car)
{
	ANeonCharacter* Player = ANeonCharacter::Get(this);
	const double Now = GetWorld()->GetTimeSeconds();
	const FVector Place = Car.GetActorTransform().InverseTransformPosition(Center);
	// Only the front of the car hurts. Whoever runs into its side just stops there.
	if (!Player || Now < LastPlayerHit + 1.2 || Place.X < Car.Front - 90 || Place.X > Car.Front + 45 || FMath::Abs(Place.Y) > Car.Side + 25 || Place.Z < -50 || Place.Z > 220)
	{
		return;
	}
	LastPlayerHit = Now;
	Player->Hurt(FMath::Clamp((Car.Speed - 150) / 1300, 0.08f, 1.0f), Car.GetActorLocation());
	Player->LaunchCharacter(Car.GetActorForwardVector() * Car.Speed * 0.9 + FVector(0, 0, 180 + Car.Speed * 0.15), true, true);
	Car.Speed *= 0.5f;
	Car.NextHonk = Now + 1;
	if (UNeonAudio* Audio = UNeonAudio::Get(this))
	{
		Audio->Play(TEXT("CrashSmall"), Center, 0.8f);
	}
}

void UNeonTraffic::MakeLoose(ANeonTrafficCar& Car, AActor* Cause)
{
	const FVector Velocity = Car.GetVelocity();
	Car.State = ENeonTrafficState::Loose;
	Car.HitBy = Cause;
	Car.LooseSeconds = 0;
	Car.RestSeconds = 0;
	Car.Damage = 0;
	Car.bReported = false;
	Car.PushSeconds = 0;
	Car.LastVelocity = Velocity;
	Car.Grants.Reset();
	Car.OldLane = INDEX_NONE;
	if (Car.ParkingSpot != INDEX_NONE)
	{
		// The place stays empty until the player comes back later.
		EmptySpots.Add(Car.ParkingSpot);
		Car.ParkingSpot = INDEX_NONE;
	}
	Car.SetSolid(true);
	Car.Shape->SetMassOverrideInKg(NAME_None, Car.Mass, true);
	Car.Shape->SetSimulatePhysics(true);
	Car.Shape->SetAngularDamping(0.9f);
	Car.Shape->SetLinearDamping(0.05f);
	Car.Shape->SetPhysicsLinearVelocity(Velocity);
	Car.Shape->SetPhysicsAngularVelocityInDegrees(FVector(0, 0, Car.YawSpeed));
}

void UNeonTraffic::UpdateLoose(ANeonTrafficCar& Car, float DeltaTime)
{
	const FVector At = Car.GetActorLocation();
	const FVector Velocity = Car.Shape->GetPhysicsLinearVelocity();
	const float Change = static_cast<float>((Velocity - Car.LastVelocity).Size2D());
	Car.LastVelocity = Velocity;
	Car.Speed = static_cast<float>(Velocity.Size());
	Car.LooseSeconds += DeltaTime;
	Car.RestSeconds = Car.Speed < 25 ? Car.RestSeconds + DeltaTime : 0;

	if (Change > 90 && Change > Car.Damage * 0.6f)
	{
		Car.Damage = FMath::Max(Car.Damage, Change);
		if (UNeonAudio* Audio = UNeonAudio::Get(this))
		{
			Audio->Play(Change < 350 ? TEXT("CrashSmall") : Change < 850 ? TEXT("CrashMedium") : TEXT("CrashHeavy"), At, FMath::GetMappedRangeValueClamped(FVector2f(90, 700), FVector2f(0.4f, 1), Change));
		}
		if (UNeonCrowd* Crowd = UNeonCrowd::Get(this))
		{
			Crowd->Scare(At, FMath::Clamp(500 + Change * 1.6f, 700.0f, 2500.0f));
		}
		const ANeonCharacter* Player = ANeonCharacter::Get(this);
		if (!Car.bReported && Player && Car.HitBy.IsValid() && Player->GetVehicle() == Car.HitBy.Get())
		{
			Car.bReported = true;
			if (UNeonPolice* Police = UNeonPolice::Get(this))
			{
				Police->ReportCrime(ENeonCrime::HitCar, At);
			}
		}
	}
	// Whoever stands in the way of a sliding car falls.
	if (Car.Speed > 250)
	{
		if (const UNeonCrowd* Crowd = UNeonCrowd::Get(this))
		{
			TArray<ANeonPedestrian*> People;
			Crowd->GetPeople(At, 450, People);
			for (ANeonPedestrian* Person : People)
			{
				const FVector Place = Car.GetActorTransform().InverseTransformPosition(Person->GetActorLocation());
				if (!Person->IsDown() && FMath::Abs(Place.X - Car.Outside.GetCenter().X) < (Car.Front + Car.Rear) / 2 + 30 && FMath::Abs(Place.Y) < Car.Side + 30)
				{
					Person->Knock(Velocity * 0.8 + FVector(0, 0, 150));
				}
			}
		}
	}

	const bool bUpright = Car.GetActorUpVector().Z > 0.94;
	if (Car.bDriver && Car.Damage < 520 && bUpright && Car.RestSeconds > 1.5f + Car.Distance && Rejoin(Car))
	{
		Car.NextHonk = GetWorld()->GetTimeSeconds() + 0.2f;
		return;
	}
	if ((Car.LooseSeconds > Settings().WreckSeconds && IsUnseen(At, 3500, 4000)) || At.Z < Center.Z - 8000)
	{
		Leave(Car);
	}
}

bool UNeonTraffic::Rejoin(ANeonTrafficCar& Car)
{
	const FVector At = Car.GetActorLocation();
	const FVector Forward = Car.GetActorForwardVector();
	float Along = 0;
	const int32 Lane = City->FindLane(At, Along, &Forward, 220);
	FVector Direction;
	if (Lane == INDEX_NONE)
	{
		return false;
	}
	const FVector Point = City->GetLanePoint(Lane, Along, &Direction);
	if ((Direction | Forward) < 0.8 || City->GetLanes()[Lane].Next.IsEmpty())
	{
		return false;
	}
	Car.Shape->SetSimulatePhysics(false);
	// Simulating components let go of their parent, and the body has to sit in its place again.
	Car.State = ENeonTrafficState::Driving;
	Car.Speed = 0;
	Car.Accel = 0;
	Car.Path.Reset();
	Car.Path.Add(Lane);
	Car.Trail.Reset();
	if (Along < Car.Rear + 200 && Plan[Lane].Before.Num() > 0)
	{
		Car.Trail.Add(Plan[Lane].Before[0]);
	}
	Car.Lane = Lane;
	Car.Along = Along;
	Car.ShiftFrom = Car.ShiftTo = 0;
	Car.ShiftStart = Car.Rolled - Car.ShiftLength;
	Car.NudgeAt = FVector::ZeroVector;
	Car.NudgeYaw = 0;
	const FTransform Place = GetPlace(Car);
	Car.NudgeAt = At - Place.GetLocation();
	Car.NudgeYaw = FRotator::NormalizeAxis(Forward.Rotation().Yaw - Place.Rotator().Yaw);
	Car.Standing = Car.Stuck = 0;
	ExtendPath(Car);
	return true;
}

// ---- Looks ----

void UNeonTraffic::ShowCars(float DeltaTime)
{
	// Backwards, because a wreck may leave here.
	for (int32 Number = Active.Num() - 1; Number >= 0; --Number)
	{
		ANeonTrafficCar* Car = Active[Number];
		const double Away = FVector::Dist2D(Car->GetActorLocation(), Center);
		if (Car->State == ENeonTrafficState::Driving)
		{
			const FTransform Place = GetPlace(*Car);
			FVector Direction;
			GetPoint(*Car, Car->Axle, Direction);
			const float Yaw = Place.Rotator().Yaw;
			const float Turned = Car->bMoved ? FRotator::NormalizeAxis(Yaw - Car->LastYaw) / FMath::Max(DeltaTime, 0.001f) : 0;
			Car->YawSpeed = FMath::FInterpTo(Car->YawSpeed, Turned, DeltaTime, 10);
			Car->LastYaw = Yaw;
			const float SteerGoal = FMath::Clamp(FRotator::NormalizeAxis(Direction.Rotation().Yaw - Yaw) * 1.1f, -38.0f, 38.0f);
			Car->Steer = FMath::FInterpTo(Car->Steer, SteerGoal, DeltaTime, 9);

			// The body leans out of curves and nods when it brakes. A spring lets it swing a little.
			const float Soft = Car->Mass > 3000 ? 1.4f : 1;
			const FVector2f Goal(FMath::Clamp(Car->Accel * 0.0034f, -2.2f, 1.2f) * Soft, FMath::Clamp(-Car->Speed * FMath::DegreesToRadians(Car->YawSpeed) * 0.0052f, -2.4f, 2.4f) * Soft);
			const float Step = FMath::Min(DeltaTime, 0.033f);
			Car->LeanSpeed += ((Goal - Car->Lean) * 80 - Car->LeanSpeed * 9) * Step;
			Car->Lean += Car->LeanSpeed * Step;
			Car->Body->SetRelativeRotation_Direct(FRotator(Car->Lean.X, 0, Car->Lean.Y));
			Car->SetActorTransform(Place, false, nullptr, Car->bMoved ? ETeleportType::None : ETeleportType::TeleportPhysics);
			Car->bMoved = true;

			const bool bBraked = Car->Lights.Y > 0.5f;
			Car->SetLights(true, Car->Speed < 15 || Car->Accel < (bBraked ? -25 : -70), Car->Turning);
		}
		else if (Car->State == ENeonTrafficState::Loose)
		{
			UpdateLoose(*Car, DeltaTime);
			if (Car->State == ENeonTrafficState::Loose)
			{
				// The hazard lights of a car that somebody rammed
				Car->SetLights(Car->bDriver, Car->bDriver, Car->bDriver && Car->Damage > 250 ? 2 : 0);
			}
		}
		if (Car->State != ENeonTrafficState::Loose && Car->State != ENeonTrafficState::Away)
		{
			bool bSolid = Away < (Car->bSolid ? 9000 : 7500);
			for (int32 Index = 0; !bSolid && Index < Things.Num(); ++Index)
			{
				bSolid = Things[Index].Actor != Car && FVector::DistSquared2D(Things[Index].At, Car->GetActorLocation()) < FMath::Square(3000.0);
			}
			Car->SetSolid(bSolid);
		}
		if (Car->bDriver && Away < 7000)
		{
			Car->Sound->SetSpeed(Car->Speed * KmhPerCm, FMath::Clamp(Car->Accel / 200, 0.0f, 1.0f), Car->State == ENeonTrafficState::Loose && Car->Speed > 200 ? 0.8f : 0);
		}
	}
}

void UNeonTraffic::ShowWheels()
{
	TArray<TArray<FTransform>> Now = WheelsBefore;
	TArray<FTransform> DriversNow = DriversBefore;
	TArray<TArray<FTransform>>& Before = WheelsBefore;
	for (int32 Index = 0; Index < Pool.Num(); ++Index)
	{
		ANeonTrafficCar* Car = Pool[Index];
		if (Car->State == ENeonTrafficState::Parked && Car->bWheelsShown)
		{
			continue; // They stay where they are.
		}
		const bool bAway = Car->State == ENeonTrafficState::Away;
		if (bAway && !Car->bWheelsShown)
		{
			continue;
		}
		const FTransform At = Car->GetActorTransform();
		for (int32 Wheel = 0; Wheel < 4; ++Wheel)
		{
			// The mesh is a right wheel. On the left it is turned around, so that its outside also looks outside.
			const int32 End = Wheel / 2;
			FVector Middle = Car->WheelAt[End];
			const double Degrees = FMath::Fmod(FMath::RadiansToDegrees(Car->Rolled / FMath::Max(Middle.Z, 10.0)), 360.0);
			FQuat Turn = FRotator(0, End == 0 ? Car->Steer : 0, 0).Quaternion() * FRotator(-Degrees, 0, 0).Quaternion();
			if (Wheel % 2 == 0)
			{
				Middle.Y *= -1;
				Turn = Turn * FQuat(FVector::UpVector, UE_DOUBLE_PI);
			}
			FTransform& Place = Now[Car->WheelMesh[End]][Car->WheelCopy[End] + Wheel % 2];
			Place = bAway ? Hidden : FTransform(Turn, Middle) * At;
			if (!Car->bWheelsShown || bAway)
			{
				Before[Car->WheelMesh[End]][Car->WheelCopy[End] + Wheel % 2] = Place;
			}
		}
		DriversNow[Index] = bAway || !Car->bDriver ? Hidden : FTransform(FRotator(Car->Lean.X, 0, Car->Lean.Y), Car->Seat) * At;
		if (!Car->bWheelsShown || bAway || !Car->bDriver)
		{
			DriversBefore[Index] = DriversNow[Index];
		}
		Car->bWheelsShown = !bAway;
	}
	for (int32 Part = 0; Part < WheelParts.Num(); ++Part)
	{
		WheelParts[Part]->BatchUpdateInstancesTransforms(0, Now[Part], WheelsBefore[Part], true, false, false);
	}
	if (DriverPart)
	{
		DriverPart->BatchUpdateInstancesTransforms(0, DriversNow, DriversBefore, true, false, false);
	}
	WheelsBefore = MoveTemp(Now);
	DriversBefore = MoveTemp(DriversNow);
}

void UNeonTraffic::ShowBeams(float DeltaTime)
{
	// The nearest cars light the street, first of all those in the picture.
	TArray<TPair<double, ANeonTrafficCar*>, TInlineAllocator<64>> Near;
	for (ANeonTrafficCar* Car : Active)
	{
		if (Car->bDriver && Car->State == ENeonTrafficState::Driving)
		{
			const FVector Way = Car->GetActorLocation() + Car->GetActorForwardVector() * 600 - Eye;
			const double Distance = Way.Size() + ((Way | Look) < 0 ? 2000 : 0) - (BeamCars.Contains(Car) ? 400 : 0);
			if (Distance < 6500)
			{
				Near.Emplace(Distance, Car);
			}
		}
	}
	Near.Sort([](const TPair<double, ANeonTrafficCar*>& A, const TPair<double, ANeonTrafficCar*>& B) { return A.Key < B.Key; });
	Near.SetNum(FMath::Min(Near.Num(), Beams.Num()));
	for (int32 Index = 0; Index < Beams.Num(); ++Index)
	{
		ANeonTrafficCar* Car = BeamCars[Index].Get();
		const bool bStays = Car && Near.ContainsByPredicate([Car](const TPair<double, ANeonTrafficCar*>& Each) { return Each.Value == Car; });
		float Share = BeamShares.IsValidIndex(Index) ? BeamShares[Index] : 0;
		Share = FMath::FInterpConstantTo(Share, bStays ? 1.0f : 0.0f, DeltaTime, 3);
		if (Share <= 0)
		{
			Car = nullptr;
			for (const TPair<double, ANeonTrafficCar*>& Each : Near)
			{
				if (!BeamCars.Contains(Each.Value))
				{
					Car = Each.Value;
					break;
				}
			}
			BeamCars[Index] = Car;
		}
		BeamShares.SetNumZeroed(Beams.Num());
		BeamShares[Index] = Share;
		const bool bOn = Car && Car->State != ENeonTrafficState::Away;
		if (Beams[Index]->IsVisible() != bOn)
		{
			Beams[Index]->SetVisibility(bOn);
		}
		if (bOn)
		{
			Beams[Index]->SetIntensity(Settings().BeamCandela * Share);
			const FTransform At = Car->GetActorTransform();
			Beams[Index]->SetWorldLocationAndRotation(At.TransformPosition(FVector(Car->Lamp.X, 0, Car->Lamp.Z)), At.GetRotation() * FRotator(-5 + Car->Lean.X, 0, 0).Quaternion());
		}
	}
}

// ---- Coming and going ----

bool UNeonTraffic::IsUnseen(const FVector& At, float Behind, float HiddenFrom) const
{
	const FVector Way = At + FVector(0, 0, 90) - Eye;
	const double Distance = Way.Size();
	if (Distance > Settings().SeenDistance)
	{
		return true;
	}
	// Outside of the picture, with room for a quick look to the side
	if ((Way | Look) < Distance * 0.35)
	{
		return Distance > Behind;
	}
	if (Distance < HiddenFrom)
	{
		return false;
	}
	FCollisionQueryParams Params(SCENE_QUERY_STAT(NeonTrafficUnseen), false);
	const FCollisionObjectQueryParams Walls(ECC_WorldStatic);
	const FVector Side = GetRight(Way.GetSafeNormal()) * 220;
	return GetWorld()->LineTraceTestByObjectType(Eye, At + FVector(0, 0, 150) + Side, Walls, Params) && GetWorld()->LineTraceTestByObjectType(Eye, At + FVector(0, 0, 150) - Side, Walls, Params);
}

void UNeonTraffic::Populate(float DeltaTime)
{
	// Whoever is too far away or not wanted any more leaves.
	int32 Count = 0;
	for (int32 Index = Active.Num() - 1; Index >= 0; --Index)
	{
		ANeonTrafficCar* Car = Active[Index];
		if (Car->State == ENeonTrafficState::Driving)
		{
			const double Away = FVector::Dist2D(Car->GetActorLocation(), Center);
			if (Away > Settings().Reach + 1000 || (Car->bUnwanted && IsUnseen(Car->GetActorLocation(), 3500, 4000)))
			{
				Leave(*Car);
				continue;
			}
			++Count;
		}
	}
	const int32 Wanted = FMath::RoundToInt32(Settings().Cars * Density);
	if (Count > Wanted + 2)
	{
		for (int32 Index = Active.Num() - 1; Index >= 0 && Count > Wanted; --Index)
		{
			if (Active[Index]->State == ENeonTrafficState::Driving && IsUnseen(Active[Index]->GetActorLocation(), 3500, 4000))
			{
				Leave(*Active[Index]);
				--Count;
			}
		}
	}
	const TArray<TPair<int32, float>>& Spots = Plan.Spots;
	int32 Tries = bFill ? 3000 : 24;
	int32 Traces = 0;
	while (Count < Wanted && Tries-- > 0 && Spots.Num() > 0)
	{
		const TPair<int32, float>& Spot = Spots[Dice.RandHelper(Spots.Num())];
		const FVector At = City->GetLanePoint(Spot.Key, Spot.Value);
		const double Away = FVector::Dist2D(At, Center);
		if (Away > Settings().Reach || Away < 2500)
		{
			continue;
		}
		if (!bFill)
		{
			// New cars come from ahead of a fast player, where they are missing.
			const FVector Way = (At - Center).GetSafeNormal2D();
			if (CenterSpeed.Size2D() > 600 && (Way | CenterSpeed.GetSafeNormal2D()) < 0.1 && Dice.FRand() < 0.8f)
			{
				continue;
			}
			if (++Traces > 6 || !IsUnseen(At, 7000, 5000))
			{
				continue;
			}
		}
		if (Enter(Spot.Key, Spot.Value))
		{
			++Count;
			if (!bFill)
			{
				break; // One per frame is enough.
			}
		}
	}
	bFill = false;
}

bool UNeonTraffic::Enter(int32 Lane, float Along)
{
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	FVector Direction;
	const FVector At = City->GetLanePoint(Lane, Along, &Direction);
	float Speed = FMath::Min(Plan[Lane].GetLimit(Along), Lanes[Lane].Speed) * 0.85f;
	for (const ANeonTrafficCar* Car : Active)
	{
		const double Distance = FVector::DistSquared(Car->GetActorLocation(), At);
		if (Distance < FMath::Square(1000.0) || (Car->State == ENeonTrafficState::Driving && Car->Lane == Lane && Distance < FMath::Square(1300.0 + FMath::Max(Car->Speed, Speed) * 1.3)))
		{
			return false;
		}
	}
	for (const FThing& Thing : Things)
	{
		if (FVector::DistSquared2D(Thing.At, At) < FMath::Square(1500.0 + Thing.Velocity.Size() * 1.5))
		{
			return false;
		}
	}
	for (int32 X = -1; X <= 1; ++X)
	{
		for (int32 Y = -1; Y <= 1; ++Y)
		{
			if (Walkers.Contains(FIntPoint(FMath::FloorToInt32(At.X / PeopleSquare) + X, FMath::FloorToInt32(At.Y / PeopleSquare) + Y)))
			{
				return false;
			}
		}
	}
	ANeonTrafficCar* Car = GetFree(Settings().DrivingMix, Dice.FRand(), Lanes[Lane].Width);
	if (!Car)
	{
		return false;
	}
	// Slow enough to stop at the end of the lane, whatever waits there
	Speed = FMath::Min(Speed, FMath::Sqrt(2 * 200 * FMath::Max(0.0f, Lanes[Lane].Length - Along - Car->Front - 150)));

	Car->State = ENeonTrafficState::Driving;
	Car->Path.Reset();
	Car->Path.Add(Lane);
	Car->Trail.Reset();
	Car->Grants.Reset();
	Car->Lane = Lane;
	Car->Along = Along;
	Car->Speed = Speed;
	Car->Accel = 0;
	Car->Rolled = Dice.FRandRange(0, 200);
	Car->ShiftFrom = Car->ShiftTo = Dice.FRandRange(-14, 14);
	Car->ShiftStart = Car->Rolled - 1;
	Car->ShiftLength = 1;
	Car->OldLane = INDEX_NONE;
	Car->bDriver = true;
	Car->Hurry = Dice.FRandRange(0.88f, 1.1f);
	Car->Distance = Dice.FRandRange(0.8f, 1.3f);
	Car->Standing = Car->Stuck = 0;
	Car->NextHonk = Car->NextLaneChange = 0;
	Car->bUnwanted = false;
	Car->bLastChance = false;
	Car->Steer = 0;
	Car->Lean = Car->LeanSpeed = FVector2f::ZeroVector;
	Car->YawSpeed = 0;
	Car->NudgeAt = FVector::ZeroVector;
	Car->NudgeYaw = 0;
	Car->bMoved = false;
	const TArray<FLinearColor>& Paints = ANeonVehicle::FindKind(Car->Kind).Paints;
	Car->SetPaint(Paints.IsEmpty() ? FLinearColor::Gray : Paints[Car->Kind == TEXT("Taxi") && Dice.FRand() < 0.6f ? 0 : Dice.RandHelper(Paints.Num())]);
	ExtendPath(*Car);
	Car->SetActorTransform(GetPlace(*Car), false, nullptr, ETeleportType::TeleportPhysics);
	Car->SetActorHiddenInGame(false);
	Car->Sound->SetRunning(true);
	Active.Add(Car);
	return true;
}

void UNeonTraffic::Leave(ANeonTrafficCar& Car)
{
	if (Car.State == ENeonTrafficState::Loose)
	{
		Car.Shape->SetSimulatePhysics(false);
	}
	Car.State = ENeonTrafficState::Away;
	Car.SetSolid(false);
	Car.Sound->SetRunning(false);
	Car.SetActorHiddenInGame(true);
	Car.Grants.Reset();
	Car.Speed = 0;
	Car.bDriver = false;
	Car.ParkingSpot = INDEX_NONE;
	Active.RemoveSwap(&Car);
}

void UNeonTraffic::Park()
{
	const TArray<FTransform>& Spots = City->GetParking();
	TArray<TPair<double, int32>, TInlineAllocator<128>> Near;
	for (int32 Index = 0; Index < Spots.Num(); ++Index)
	{
		const double Away = FVector::Dist2D(Spots[Index].GetLocation(), Center);
		// The same places are taken every time the player comes by.
		if (Away < Settings().ParkedReach && FRandomStream(Index * 7919 + 13).FRand() < Settings().ParkedShare)
		{
			if (!EmptySpots.Contains(Index))
			{
				Near.Emplace(Away, Index);
			}
		}
		else if (Away > Settings().ParkedReach + 6000)
		{
			EmptySpots.Remove(Index);
		}
	}
	Near.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });
	Near.SetNum(FMath::Min(Near.Num(), FMath::RoundToInt32(Settings().ParkedCars * FMath::Min(Density, 1.0f))));

	TSet<int32> Taken;
	for (int32 Index = Active.Num() - 1; Index >= 0; --Index)
	{
		ANeonTrafficCar* Car = Active[Index];
		if (Car->ParkingSpot == INDEX_NONE)
		{
			continue;
		}
		const bool bWanted = Near.ContainsByPredicate([Car](const TPair<double, int32>& Each) { return Each.Value == Car->ParkingSpot; });
		if (!bWanted && IsUnseen(Car->GetActorLocation(), 3500, 4000))
		{
			Leave(*Car);
			continue;
		}
		Taken.Add(Car->ParkingSpot);
	}
	for (const TPair<double, int32>& Each : Near)
	{
		const FTransform& Spot = Spots[Each.Value];
		if (Taken.Contains(Each.Value) || (!bFillParking && !IsUnseen(Spot.GetLocation(), 5000, 4500)) || Each.Key < 400)
		{
			continue;
		}
		const bool bBlocked = Things.ContainsByPredicate([&Spot](const FThing& Thing) { return FVector::DistSquared2D(Thing.At, Spot.GetLocation()) < FMath::Square(450.0); })
			|| Active.ContainsByPredicate([&Spot](const ANeonTrafficCar* Car) { return FVector::DistSquared2D(Car->GetActorLocation(), Spot.GetLocation()) < FMath::Square(Car->IsParked() ? 440.0 : 380.0); });
		const FRandomStream Same(Each.Value * 104729 + 7);
		ANeonTrafficCar* Car = bBlocked ? nullptr : GetFree(Settings().ParkedMix, Same.FRand(), 200);
		if (!Car)
		{
			continue;
		}
		// On the slope of the street
		FVector Front;
		FVector Rear;
		const FVector Forward = Spot.GetUnitAxis(EAxis::X);
		FTransform At = Spot;
		if (City->FindGround(Spot.GetLocation() + Forward * Car->Axle, Front, 250) && City->FindGround(Spot.GetLocation() - Forward * Car->Axle, Rear, 250) && FMath::Abs(Front.Z - Rear.Z) < 120)
		{
			At = FTransform((Front - Rear).Rotation(), (Front + Rear) / 2);
		}
		Car->State = ENeonTrafficState::Parked;
		Car->ParkingSpot = Each.Value;
		Car->bDriver = false;
		Car->Lane = INDEX_NONE;
		Car->Speed = 0;
		Car->Steer = Same.FRand() < 0.3f ? Same.FRandRange(-25, 25) : 0;
		Car->Rolled = Same.FRandRange(0, 200);
		Car->bWheelsShown = false;
		Car->bMoved = false;
		const TArray<FLinearColor>& Paints = ANeonVehicle::FindKind(Car->Kind).Paints;
		Car->SetPaint(Paints.IsEmpty() ? FLinearColor::Gray : Paints[Same.RandHelper(Paints.Num())]);
		Car->SetLights(false, false, 0);
		Car->Body->SetRelativeRotation_Direct(FRotator::ZeroRotator);
		Car->SetActorTransform(At, false, nullptr, ETeleportType::TeleportPhysics);
		Car->SetActorHiddenInGame(false);
		Active.Add(Car);
		if (!bFillParking)
		{
			break;
		}
	}
	bFillParking = false;
}

void UNeonTraffic::ClearAround(const FVector& At, float Radius)
{
	for (int32 Index = Active.Num() - 1; Index >= 0; --Index)
	{
		ANeonTrafficCar* Car = Active[Index];
		if (FVector::DistSquared2D(Car->GetActorLocation(), At) < FMath::Square(Radius))
		{
			if (Car->ParkingSpot != INDEX_NONE)
			{
				EmptySpots.Add(Car->ParkingSpot);
			}
			Leave(*Car);
		}
	}
}

ANeonTrafficCar* UNeonTraffic::FindCar(const FVector& At, float Radius) const
{
	ANeonTrafficCar* Best = nullptr;
	double Nearest = Radius;
	for (ANeonTrafficCar* Car : Active)
	{
		// To the side of the car, not to its middle
		const FVector Place = Car->GetActorTransform().InverseTransformPosition(At);
		const double Distance = FVector::Dist(Place, Car->Outside.GetClosestPointTo(Place));
		if (Distance < Nearest)
		{
			Nearest = Distance;
			Best = Car;
		}
	}
	return Best;
}

ANeonVehicle* UNeonTraffic::TakeCar(ANeonTrafficCar* Car)
{
	if (!Car || Car->State == ENeonTrafficState::Away)
	{
		return nullptr;
	}
	const FTransform At = Car->GetActorTransform();
	const FVector Velocity = Car->GetVelocity();
	const FLinearColor Paint = Car->Paint;
	const FName Kind = Car->Kind;
	const bool bDriver = Car->bDriver;
	if (Car->ParkingSpot != INDEX_NONE)
	{
		EmptySpots.Add(Car->ParkingSpot);
	}
	Leave(*Car);
	ANeonVehicle* Vehicle = ANeonVehicle::Spawn(GetWorld(), Kind, FTransform(At.GetRotation(), At.GetLocation() + FVector(0, 0, 4)), &Paint);
	if (!Vehicle)
	{
		return nullptr;
	}
	Vehicle->GetBody()->SetPhysicsLinearVelocity(Velocity);
	Vehicle->SetLights(true, false);
	Vehicles.Add(Vehicle);

	UNeonCrowd* Crowd = UNeonCrowd::Get(this);
	if (bDriver && Crowd)
	{
		// The player stands at one door, so the driver leaves through the other one.
		const bool bOtherSide = FVector::DistSquared2D(Vehicle->GetExit(false).GetLocation(), Center) < FVector::DistSquared2D(Vehicle->GetExit(true).GetLocation(), Center);
		if (ANeonPedestrian* Person = Crowd->SpawnPerson(NAME_None, Vehicle->GetExit(bOtherSide)))
		{
			Person->bScripted = true;
			const FVector Away = (Person->GetActorLocation() - Center).GetSafeNormal2D();
			if (FMath::FRand() < 0.65f)
			{
				Person->WalkTo(Person->GetActorLocation() + Away * 5000 + GetRight(Away) * FMath::FRandRange(-2500.0f, 2500.0f), 420);
			}
			else
			{
				Person->Face(Center);
			}
			Drivers.Add({Person, 0});
		}
	}
	if (UNeonPolice* Police = UNeonPolice::Get(this))
	{
		Police->ReportCrime(ENeonCrime::TookCar, At.GetLocation());
	}
	return Vehicle;
}

void UNeonTraffic::UpdateDrivers(float DeltaTime)
{
	for (int32 Index = Drivers.Num() - 1; Index >= 0; --Index)
	{
		FDriver& Driver = Drivers[Index];
		ANeonPedestrian* Person = Driver.Person.Get();
		Driver.Age += DeltaTime;
		if (!Person)
		{
			Drivers.RemoveAtSwap(Index);
		}
		else if (Driver.Age > 12 && (IsUnseen(Person->GetActorLocation(), 2500, 3000) || FVector::Dist(Person->GetActorLocation(), Center) > 9000))
		{
			Person->Destroy();
			Drivers.RemoveAtSwap(Index);
		}
	}
}

void UNeonTraffic::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!Start() || DeltaTime <= 0)
	{
		return;
	}
	const double Begin = FPlatformTime::Seconds();
	LookAround(DeltaTime);
	const float Seconds = FMath::Min(DeltaTime, 0.3f);
	const int32 Steps = FMath::CeilToInt32(Seconds / LongestStep);
	for (int32 Step = 0; Step < Steps; ++Step)
	{
		Simulate(Seconds / Steps);
	}
	ShowCars(DeltaTime);
	FindHits(DeltaTime);
	Populate(DeltaTime);
	NextParking -= DeltaTime;
	if (NextParking <= 0 || bFillParking)
	{
		NextParking = 0.1f;
		Park();
	}
	UpdateDrivers(DeltaTime);
	ShowWheels();
	ShowBeams(DeltaTime);
	Milliseconds = (FPlatformTime::Seconds() - Begin) * 1000;
}
