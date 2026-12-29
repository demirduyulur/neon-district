#include "NeonVehicle.h"

#include "Components/BoxComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "NeonCharacter.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

static constexpr float KmhPerCm = 0.036f;

// The numbers that the car materials read, see Tools/unreal/cars.py. Paint takes the first three.
namespace CarData
{
	constexpr int32 Paint = 0;
	constexpr int32 Head = 3;
	constexpr int32 Brake = 4;
	constexpr int32 Reverse = 5;
	constexpr int32 Indicator = 6;
	constexpr int32 Siren = 7;
}

// ---- Looks ----

void FNeonVehicleLook::Create(AActor& Owner)
{
	Body = Owner.CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Body"));
	Body->SetCollisionProfileName(UCollisionProfile::Vehicle_ProfileName);
	Body->SetCanEverAffectNavigation(false);
	Owner.SetRootComponent(Body);

	const FName Names[4] = {TEXT("WheelFrontLeft"), TEXT("WheelFrontRight"), TEXT("WheelRearLeft"), TEXT("WheelRearRight")};
	for (int32 Wheel = 0; Wheel < 4; ++Wheel)
	{
		Wheels[Wheel] = Owner.CreateDefaultSubobject<UStaticMeshComponent>(Names[Wheel]);
		Wheels[Wheel]->SetupAttachment(Body);
		Wheels[Wheel]->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Wheels[Wheel]->SetCanEverAffectNavigation(false);
	}

	Driver = Owner.CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Driver"));
	Driver->SetupAttachment(Body);
	Driver->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Driver->SetCanEverAffectNavigation(false);
	Driver->SetCastShadow(false);
	Driver->SetVisibility(false);

	const FName BeamNames[2] = {TEXT("BeamRight"), TEXT("BeamLeft")};
	const FName SirenNames[2] = {TEXT("SirenRight"), TEXT("SirenLeft")};
	for (int32 Side = 0; Side < 2; ++Side)
	{
		Beams[Side] = Owner.CreateDefaultSubobject<USpotLightComponent>(BeamNames[Side]);
		Beams[Side]->SetupAttachment(Body);
		Beams[Side]->SetRelativeRotation(FRotator(-5, Side == 0 ? 2 : -2, 0));
		Beams[Side]->SetIntensityUnits(ELightUnits::Candelas);
		Beams[Side]->SetIntensity(220);
		Beams[Side]->SetLightColor(FLinearColor(1, 0.94f, 0.86f));
		Beams[Side]->SetAttenuationRadius(2500);
		Beams[Side]->SetInnerConeAngle(12);
		Beams[Side]->SetOuterConeAngle(34);
		Beams[Side]->SetSourceRadius(6);
		Beams[Side]->SetVolumetricScatteringIntensity(0.6f);
		// Lamps of cars far away only cost time, their glowing glass is enough.
		Beams[Side]->MaxDrawDistance = 5500;
		Beams[Side]->MaxDistanceFadeRange = 1500;
		Beams[Side]->SetVisibility(false);

		Sirens[Side] = Owner.CreateDefaultSubobject<UPointLightComponent>(SirenNames[Side]);
		Sirens[Side]->SetupAttachment(Body);
		Sirens[Side]->SetIntensityUnits(ELightUnits::Candelas);
		Sirens[Side]->SetIntensity(90);
		Sirens[Side]->SetLightColor(Side == 0 ? FLinearColor(0.05f, 0.15f, 1) : FLinearColor(1, 0.02f, 0.02f));
		Sirens[Side]->SetAttenuationRadius(1600);
		Sirens[Side]->SetSourceRadius(10);
		Sirens[Side]->SetCastShadows(false);
		Sirens[Side]->MaxDrawDistance = 9000;
		Sirens[Side]->MaxDistanceFadeRange = 2000;
		Sirens[Side]->SetVisibility(false);
	}
}

void FNeonVehicleLook::SetKind(const FNeonVehicleKind& Kind)
{
	Body->SetStaticMesh(Kind.Body.LoadSynchronous());
	UStaticMesh* Front = Kind.FrontWheel.LoadSynchronous();
	UStaticMesh* Rear = Kind.RearWheel.LoadSynchronous();
	for (int32 Wheel = 0; Wheel < 4; ++Wheel)
	{
		Wheels[Wheel]->SetStaticMesh(Wheel < 2 ? Front : Rear);
		WheelAt[Wheel] = Wheel < 2 ? Kind.FrontWheelAt : Kind.RearWheelAt;
		if (Wheel % 2 == 0)
		{
			WheelAt[Wheel].Y *= -1;
		}
		SetWheel(Wheel, 0, 0, 0);
	}
	Driver->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Vehicles/SM_Driver.SM_Driver")));
	Driver->SetRelativeLocation(Kind.Seat);

	BeamAt = Kind.Headlight;
	UpdateBeams();
	for (int32 Side = 0; Side < 2; ++Side)
	{
		Sirens[Side]->SetRelativeLocation(Kind.SirenLight * FVector(1, Side == 0 ? 1 : -1, 1));
	}
}

void FNeonVehicleLook::SetPaint(const FLinearColor& Color)
{
	Body->SetCustomPrimitiveDataVector3(CarData::Paint, FVector(Color.R, Color.G, Color.B));
}

void FNeonVehicleLook::SetLights(bool bHead, bool bBrake, bool bReverse, int32 Side, bool bSiren)
{
	const FVector4f New(bHead ? 1.0f : 0.0f, bBrake ? 1.0f : 0.0f, bReverse ? 1.0f : 0.0f, static_cast<float>(Side) + (bSiren ? 10.0f : 0.0f));
	if (New == Lights)
	{
		return;
	}
	Lights = New;
	Body->SetCustomPrimitiveDataFloat(CarData::Head, New.X);
	Body->SetCustomPrimitiveDataFloat(CarData::Brake, New.Y);
	Body->SetCustomPrimitiveDataFloat(CarData::Reverse, New.Z);
	Body->SetCustomPrimitiveDataFloat(CarData::Indicator, static_cast<float>(Side));
	Body->SetCustomPrimitiveDataFloat(CarData::Siren, bSiren ? 1.0f : 0.0f);
	if (!bSiren)
	{
		Sirens[0]->SetVisibility(false);
		Sirens[1]->SetVisibility(false);
	}
	bBeamsOn = bHead;
	UpdateBeams();
}

void FNeonVehicleLook::SetBeams(int32 Count)
{
	if (BeamCount != Count)
	{
		BeamCount = Count;
		UpdateBeams();
	}
}

void FNeonVehicleLook::UpdateBeams()
{
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const float Place = BeamCount == 1 ? 0.0f : (Side == 0 ? 1.0f : -1.0f);
		Beams[Side]->SetRelativeLocation(BeamAt * FVector(1, Place, 1));
		Beams[Side]->SetOuterConeAngle(BeamCount == 1 ? 42.0f : 34.0f);
		Beams[Side]->SetCastShadows(BeamCount == 2);
		Beams[Side]->SetVisibility(bBeamsOn && Side < BeamCount);
	}
}

void FNeonVehicleLook::SetWheels(float Steer, double Rolled)
{
	for (int32 Wheel = 0; Wheel < 4; ++Wheel)
	{
		const double Radius = FMath::Max(WheelAt[Wheel].Z, 10.0);
		SetWheel(Wheel, Wheel < 2 ? Steer : 0.0f, static_cast<float>(FMath::Fmod(FMath::RadiansToDegrees(Rolled / Radius), 360.0)), 0);
	}
}

void FNeonVehicleLook::SetWheel(int32 Wheel, float Steer, float RollDegrees, float Drop)
{
	// The mesh is a right wheel. The left ones are the same mesh turned around, so that their outside also looks outside.
	const FQuat Side = Wheel % 2 == 0 ? FQuat(FVector::UpVector, UE_DOUBLE_PI) : FQuat::Identity;
	const FQuat Turned = FRotator(0, Steer, 0).Quaternion() * FRotator(-RollDegrees, 0, 0).Quaternion() * Side;
	Wheels[Wheel]->SetRelativeLocationAndRotation(WheelAt[Wheel] - FVector(0, 0, Drop), Turned);
}

void FNeonVehicleLook::SetDriverVisible(bool bVisible)
{
	Driver->SetVisibility(bVisible);
}

void FNeonVehicleLook::FlashSiren(double Seconds)
{
	// Two quick flashes on one side, then two on the other. The material of the lamps uses the same rhythm.
	const double Beat = FMath::Frac(Seconds * 1.6);
	const bool bFlash = FMath::Frac(Beat * 4) < 0.6;
	Sirens[0]->SetVisibility(Beat < 0.5 && bFlash);
	Sirens[1]->SetVisibility(Beat >= 0.5 && bFlash);
}

// ---- Physics ----

/** Runs inside the physics step, after Unreal's own tires and springs: help against turning over and spinning. */
class FNeonVehicleSimulation : public UChaosWheeledVehicleSimulation
{
public:
	explicit FNeonVehicleSimulation(const FNeonVehicleKind& Kind)
		: WheelBase(FMath::Max(100.0, Kind.FrontWheelAt.X - Kind.RearWheelAt.X))
		, Stability(Kind.Stability)
		, DriftTurn(FMath::DegreesToRadians(Kind.DriftTurn))
		, Grip(FMath::Min(Kind.FrontGrip, Kind.RearGrip))
	{
	}

	virtual void UpdateSimulation(float DeltaTime, const FChaosVehicleAsyncInput& InputData, Chaos::FRigidBodyHandle_Internal* Handle) override
	{
		// The first gear sometimes doesn't arrive from the game's side. Then the car would only rev in neutral.
		if (PVehicle && PVehicle->HasTransmission() && InputData.PhysicsInputs.NetworkInputs.VehicleInputs.ThrottleInput > 0.02f && PVehicle->GetTransmission().GetTargetGear() == 0)
		{
			PVehicle->GetTransmission().SetGear(1, true);
		}
		UChaosWheeledVehicleSimulation::UpdateSimulation(DeltaTime, InputData, Handle);
		if (Handle && PVehicle)
		{
			Assist(InputData.PhysicsInputs.NetworkInputs.VehicleInputs);
		}
	}

	TArray<TUniquePtr<Chaos::FSimpleWheelConfig>> WheelNumbers;
	TArray<TUniquePtr<Chaos::FSimpleSuspensionConfig>> SpringNumbers;

private:
	void Assist(const FControlInputs& Inputs)
	{
		const FVector Up = VehicleState.VehicleUpAxis;
		const FVector Spin = VehicleState.VehicleWorldAngularVelocity;
		const double Tilt = FMath::Acos(FMath::Clamp(Up.Z, -1.0, 1.0));
		const bool bInAir = VehicleState.NumWheelsOnGround < 2;

		// Wheels down: pulls the car upright when it leans too far or flies.
		if (Tilt > (bInAir ? 0.05 : 0.3) && Tilt < 2.6)
		{
			const FVector Axis = (Up ^ FVector::UpVector).GetSafeNormal();
			const FVector Tumbling = Spin - Up * (Spin | Up);
			AddTorqueInRadians(Axis * (Tilt * (bInAir ? 9 : 16)) - Tumbling * 2.5, true, true);
		}
		if (bInAir)
		{
			return;
		}

		const double Forward = VehicleState.VehicleLocalVelocity.X;
		const double Sideways = VehicleState.VehicleLocalVelocity.Y;
		const double Speed = VehicleState.VehicleLocalVelocity.Size2D();
		if (Speed < 150)
		{
			return;
		}
		const double Turning = Spin | Up;
		const double Angle = FMath::DegreesToRadians(PVehicle->Wheels[0].GetSteeringAngle() + PVehicle->Wheels[1].GetSteeringAngle()) / 2;
		const double Sliding = FMath::Atan2(Sideways, FMath::Max(FMath::Abs(Forward), 1.0));
		const bool bHandbrake = Inputs.HandbrakeInput > 0.3f;
		const double SpeedShare = FMath::Clamp((Speed - 150) / 900, 0.0, 1.0);

		double Turn = 0;
		if (bHandbrake)
		{
			// The handbrake throws the tail out, but never into a full spin.
			const double Room = FMath::Clamp(1 - FMath::Abs(Sliding) / 0.95, 0.0, 1.0);
			Turn = Inputs.SteeringInput * DriftTurn * SpeedShare * Room - Turning * 0.7;
		}
		else
		{
			// What the front wheels ask for, as far as the tires could hold the car in such a curve
			const double Limit = Grip * 0.7 * 980 / Speed;
			const double Wanted = FMath::Clamp(Forward / WheelBase * FMath::Tan(Angle), -Limit, Limit);
			// While the car slides, the driver may hold the slide with gas and steering, so the help gets weaker.
			const double Slide = FMath::Clamp(FMath::Abs(Sliding) / 0.35, 0.0, 1.0);
			Turn = (Wanted - Turning) * (0.35 + 1.3 * Stability) * FMath::Lerp(6.0, 2.2, Slide) * SpeedShare;
			// More than about 50 degrees would end in a spin.
			const double TooFar = FMath::Abs(Sliding) - 0.85;
			if (TooFar > 0)
			{
				Turn += FMath::Sign(Sliding) * TooFar * 32 * SpeedShare;
			}
		}
		AddTorqueInRadians(Up * FMath::Clamp(Turn, -14.0, 14.0), true, true);
	}

	double WheelBase;
	double Stability;
	double DriftTurn;
	double Grip;
};

UNeonVehicleMovement::UNeonVehicleMovement(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	// Cars of the police and of missions have no controller.
	bRequiresControllerForInputs = false;
	// ANeonVehicle decides itself when the car drives backwards.
	bReverseAsBrake = false;
	bThrottleAsBrake = false;
	IdleBrakeInput = 0;
}

void UNeonVehicleMovement::Configure(const FNeonVehicleKind& NewKind)
{
	Kind = NewKind;
	bConfigured = true;

	Mass = Kind.Mass;
	bEnableCenterOfMassOverride = true;
	CenterOfMassOverride = Kind.MassCenter;
	const FVector Size = Kind.Outside.GetSize();
	ChassisWidth = Size.Y;
	ChassisHeight = Size.Z;
	DragCoefficient = Kind.Drag;
	DownforceCoefficient = Kind.Downforce;
	SleepThreshold = 0; // A sleeping car doesn't notice the gas pedal.

	EngineSetup.MaxTorque = Kind.Torque;
	EngineSetup.MaxRPM = Kind.MaxRpm;
	EngineSetup.EngineIdleRPM = 900;
	EngineSetup.EngineBrakeEffect = 0.12f;
	EngineSetup.EngineRevUpMOI = 2.5f;
	EngineSetup.EngineRevDownRate = 3000;
	FRichCurve& Curve = *EngineSetup.TorqueCurve.GetRichCurve();
	Curve.Reset();
	Curve.AddKey(0, 0.6f);
	Curve.AddKey(Kind.MaxRpm * 0.25f, 0.85f);
	Curve.AddKey(Kind.MaxRpm * 0.55f, 1);
	Curve.AddKey(Kind.MaxRpm * 0.85f, 0.92f);
	Curve.AddKey(Kind.MaxRpm, 0.7f);

	DifferentialSetup.DifferentialType = Kind.RearDrive >= 1 ? EVehicleDifferential::RearWheelDrive : Kind.RearDrive <= 0 ? EVehicleDifferential::FrontWheelDrive : EVehicleDifferential::AllWheelDrive;
	DifferentialSetup.FrontRearSplit = Kind.RearDrive;

	TransmissionSetup.bUseAutomaticGears = true;
	TransmissionSetup.bUseAutoReverse = false;
	TransmissionSetup.ForwardGearRatios = Kind.Gears;
	TransmissionSetup.ReverseGearRatios = {Kind.Gears.IsEmpty() ? 3.5f : Kind.Gears[0]};
	TransmissionSetup.FinalRatio = Kind.FinalGear;
	TransmissionSetup.ChangeUpRPM = Kind.MaxRpm * 0.9f;
	TransmissionSetup.ChangeDownRPM = Kind.MaxRpm * 0.42f;
	TransmissionSetup.GearChangeTime = Kind.ShiftSeconds;
	TransmissionSetup.TransmissionEfficiency = 0.92f;

	// Miles per hour against the share of the steering angle: calm at speed
	SteeringSetup.SteeringType = ESteeringType::AngleRatio;
	SteeringSetup.AngleRatio = 0.75f;
	FRichCurve& Steering = *SteeringSetup.SteeringCurve.GetRichCurve();
	Steering.Reset();
	Steering.AddKey(0, 1);
	Steering.AddKey(15, 0.85f);
	Steering.AddKey(35, 0.5f);
	Steering.AddKey(60, 0.3f);
	Steering.AddKey(100, 0.18f);
	Steering.AddKey(150, 0.12f);
	SteeringInputRate.RiseRate = Kind.SteeringSpeed;
	SteeringInputRate.FallRate = Kind.SteeringSpeed * 1.8f;
	ThrottleInputRate.RiseRate = 5;
	ThrottleInputRate.FallRate = 10;
	BrakeInputRate.RiseRate = 7;
	BrakeInputRate.FallRate = 12;
	HandbrakeInputRate.RiseRate = 12;
	HandbrakeInputRate.FallRate = 12;

	// Unreal wants the names of four bones, but the car is a static mesh. GetWheelRestingPosition says where the wheels are.
	const FName Names[4] = {TEXT("FrontLeft"), TEXT("FrontRight"), TEXT("RearLeft"), TEXT("RearRight")};
	WheelSetups.SetNum(4);
	for (int32 Wheel = 0; Wheel < 4; ++Wheel)
	{
		WheelSetups[Wheel].WheelClass = UChaosVehicleWheel::StaticClass();
		WheelSetups[Wheel].BoneName = Names[Wheel];
		WheelSetups[Wheel].AdditionalOffset = (Wheel < 2 ? Kind.FrontWheelAt : Kind.RearWheelAt) * FVector(1, Wheel % 2 == 0 ? -1 : 1, 1);
	}

	// Curbs, streets and other cars carry the wheels, people don't.
	SetWheelTraceResponseToChannel(ECC_Pawn, ECR_Ignore);
	SetWheelTraceResponseToChannel(ECC_PhysicsBody, ECR_Ignore);
	SetWheelTraceResponseToChannel(ECC_Vehicle, ECR_Ignore);
}

bool UNeonVehicleMovement::ShouldCreatePhysicsState() const
{
	const ANeonVehicle* Car = Cast<ANeonVehicle>(GetOwner());
	return bConfigured && Car && Car->HasPhysics() && Super::ShouldCreatePhysicsState();
}

void UNeonVehicleMovement::CreateWheels()
{
	Super::CreateWheels();
	for (int32 Index = 0; Index < Wheels.Num(); ++Index)
	{
		ConfigureWheel(*Wheels[Index], Index < 2);
	}
}

void UNeonVehicleMovement::SetupVehicle(TUniquePtr<Chaos::FSimpleWheeledVehicle>& PVehicle)
{
	Super::SetupVehicle(PVehicle);

	// Unreal gives the physics the standard numbers of the wheel's class, so all kinds of cars would drive on the same wheels without an engine.
	// These here belong to this car and live as long as its simulation.
	FNeonVehicleSimulation& Simulation = static_cast<FNeonVehicleSimulation&>(*VehicleSimulationPT);
	UChaosVehicleWheel* Template = NewObject<UChaosVehicleWheel>(GetTransientPackage());
	const float RearShare = FMath::Clamp(Kind.RearDrive, 0.0f, 1.0f);
	PVehicle->NumDrivenWheels = 0;
	for (int32 Index = 0; Index < PVehicle->Wheels.Num(); ++Index)
	{
		const bool bFront = Index < 2;
		ConfigureWheel(*Template, bFront);
		Chaos::FSimpleWheelConfig& Wheel = *Simulation.WheelNumbers.Add_GetRef(MakeUnique<Chaos::FSimpleWheelConfig>(Template->GetPhysicsWheelConfig()));
		Wheel.TorqueRatio = (bFront ? 1 - RearShare : RearShare) / 2;
		Wheel.EngineEnabled = Wheel.TorqueRatio > 0;
		PVehicle->Wheels[Index] = Chaos::FSimpleWheelSim(&Wheel);
		PVehicle->NumDrivenWheels += Wheel.EngineEnabled ? 1 : 0;

		const FVector Place = PVehicle->Suspension[Index].GetLocalRestingPosition();
		Chaos::FSimpleSuspensionConfig& Spring = *Simulation.SpringNumbers.Add_GetRef(MakeUnique<Chaos::FSimpleSuspensionConfig>(Template->GetPhysicsSuspensionConfig()));
		PVehicle->Suspension[Index] = Chaos::FSimpleSuspensionSim(&Spring);
		PVehicle->Suspension[Index].SetLocalRestingPosition(Place);
		PVehicle->Suspension[Index].SetSpringIndex(Index);
	}
	SetupSuspension(PVehicle);
}

void UNeonVehicleMovement::ConfigureWheel(UChaosVehicleWheel& Wheel, bool bFront) const
{
	Wheel.AxleType = bFront ? EAxleType::Front : EAxleType::Rear;
	Wheel.WheelRadius = bFront ? Kind.FrontWheelAt.Z : Kind.RearWheelAt.Z;
	Wheel.WheelWidth = 22;
	Wheel.WheelMass = 20;
	Wheel.bAffectedBySteering = bFront;
	Wheel.MaxSteerAngle = bFront ? Kind.Steering : 0;
	Wheel.bAffectedByBrake = true;
	Wheel.bAffectedByHandbrake = !bFront;
	Wheel.bAffectedByEngine = bFront ? Kind.RearDrive < 1 : Kind.RearDrive > 0;
	Wheel.bABSEnabled = true;
	Wheel.bTractionControlEnabled = true;
	Wheel.MaxWheelspinRotation = 45;
	Wheel.CorneringStiffness = 1000;
	Wheel.FrictionForceMultiplier = bFront ? Kind.FrontGrip : Kind.RearGrip;
	Wheel.SideSlipModifier = bFront ? 0.9f : Kind.SlideGrip;
	Wheel.MaxBrakeTorque = Kind.Brakes * (bFront ? 1.0f : 0.65f);
	Wheel.MaxHandBrakeTorque = Kind.Brakes * 1.5f;
	Wheel.SpringRate = Kind.Spring;
	Wheel.SpringPreload = Kind.Spring * 0.3f;
	Wheel.SuspensionDampingRatio = Kind.Damping;
	Wheel.SuspensionMaxRaise = Kind.Travel;
	Wheel.SuspensionMaxDrop = Kind.Travel;
	Wheel.SuspensionSmoothing = 0;
	Wheel.WheelLoadRatio = 0.5f;
	Wheel.RollbarScaling = 0.5f;
	// A ball instead of a thin ray climbs curbs softly.
	Wheel.SweepShape = ESweepShape::Spherecast;
	Wheel.SweepType = ESweepType::ComplexSweep;
}

FVector UNeonVehicleMovement::GetWheelRestingPosition(const FChaosWheelSetup& WheelSetup)
{
	return WheelSetup.AdditionalOffset;
}

TUniquePtr<Chaos::FSimpleWheeledVehicle> UNeonVehicleMovement::CreatePhysicsVehicle()
{
	VehicleSimulationPT = MakeUnique<FNeonVehicleSimulation>(Kind);
	return UChaosVehicleMovementComponent::CreatePhysicsVehicle();
}

// ---- The car ----

ANeonVehicle::ANeonVehicle()
{
	PrimaryActorTick.bCanEverTick = true;
	// After the physics, so that the wheels fit the body in the same picture
	PrimaryActorTick.TickGroup = TG_PostPhysics;

	Look.Create(*this);
	Look.Body->BodyInstance.bSimulatePhysics = true;
	Look.Body->BodyInstance.bUseCCD = true;
	Look.Body->SetNotifyRigidBodyCollision(true);
	Look.Body->SetGenerateOverlapEvents(true);
	Look.Body->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
	Look.Body->OnComponentHit.AddDynamic(this, &ANeonVehicle::OnBodyHit);
	Look.Body->OnComponentBeginOverlap.AddDynamic(this, &ANeonVehicle::OnPersonOverlap);

	Shell = CreateDefaultSubobject<UBoxComponent>(TEXT("Shell"));
	Shell->SetupAttachment(Look.Body);
	Shell->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Shell->SetCollisionObjectType(ECC_Vehicle);
	Shell->SetCollisionResponseToAllChannels(ECR_Ignore);
	Shell->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
	Shell->SetGenerateOverlapEvents(false);
	Shell->SetCanEverAffectNavigation(false);
	Shell->BodyInstance.bAutoWeld = false;
	Shell->CanCharacterStepUpOn = ECB_No;

	Movement = CreateDefaultSubobject<UNeonVehicleMovement>(TEXT("Movement"));
	Movement->UpdatedComponent = Look.Body;
}

TConstArrayView<FNeonVehicleKind> ANeonVehicle::GetKinds()
{
	const TArray<FNeonVehicleKind>& Kinds = GetDefault<UNeonVehicleKinds>()->Kinds;
	if (Kinds.IsEmpty())
	{
		// Without the ini file the game still has one car that drives.
		static const FNeonVehicleKind Plain;
		return MakeArrayView(&Plain, 1);
	}
	return Kinds;
}

const FNeonVehicleKind& ANeonVehicle::FindKind(FName Name)
{
	const TConstArrayView<FNeonVehicleKind> Kinds = GetKinds();
	const FNeonVehicleKind* Found = Kinds.FindByPredicate([Name](const FNeonVehicleKind& Each) { return Each.Name == Name; });
	return Found ? *Found : Kinds[0];
}

ANeonVehicle* ANeonVehicle::Spawn(UWorld* World, FName Kind, const FTransform& Where, const FLinearColor* Paint)
{
	ANeonVehicle* Car = World ? World->SpawnActorDeferred<ANeonVehicle>(StaticClass(), Where, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn) : nullptr;
	if (Car)
	{
		Car->KindName = Kind;
		if (Paint)
		{
			Car->Paint = *Paint;
		}
		Car->FinishSpawning(Where);
	}
	return Car;
}

void ANeonVehicle::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	SetKind(KindName);
}

void ANeonVehicle::PostInitializeComponents()
{
	Super::PostInitializeComponents();
	// Cars that were saved in a map don't run OnConstruction in the game.
	if (LoadedKind != KindName)
	{
		SetKind(KindName);
	}
	LastGoodPlace = GetActorTransform();
}

void ANeonVehicle::SetKind(FName Name)
{
	Kind = FindKind(Name);
	KindName = Kind.Name;
	LoadedKind = Kind.Name;
	if (Paint.R + Paint.G + Paint.B <= 0 && Kind.Paints.Num() > 0)
	{
		Paint = Kind.Paints[0];
	}
	Look.SetKind(Kind);
	Look.SetPaint(Paint);
	Look.SetLights(bHeadlights, false, false, Indicator, bSiren);
	Shell->SetRelativeLocation(Kind.Outside.GetCenter());
	Shell->SetBoxExtent(Kind.Outside.GetExtent());
	Movement->Configure(Kind);
	Movement->RecreatePhysicsState();
}

void ANeonVehicle::SetControls(float NewThrottle, float NewBrake, float NewSteer, bool bNewHandbrake)
{
	Throttle = FMath::Clamp(NewThrottle, -1.0f, 1.0f);
	Brake = FMath::Clamp(NewBrake, 0.0f, 1.0f);
	Steer = FMath::Clamp(NewSteer, -1.0f, 1.0f);
	bHandbrake = bNewHandbrake;
}

void ANeonVehicle::SetLights(bool bHead, bool bNewSiren)
{
	bHeadlights = bHead;
	bSiren = bNewSiren && Kind.bHasSiren;
}

bool ANeonVehicle::IsPlayerDriving() const
{
	const ANeonCharacter* Player = ANeonCharacter::Get(this);
	return IsPlayerControlled() || (Player && Player->GetVehicle() == this);
}

float ANeonVehicle::GetForwardSpeed() const
{
	return static_cast<float>(GetVelocity() | GetActorForwardVector()) * KmhPerCm;
}

float ANeonVehicle::GetSpeed() const
{
	return static_cast<float>(GetVelocity().Size()) * KmhPerCm;
}

FVector ANeonVehicle::GetVelocity() const
{
	return bPhysics ? Look.Body->GetPhysicsLinearVelocity() : FVector::ZeroVector;
}

float ANeonVehicle::GetRpmShare() const
{
	if (!bPhysics || IsWrecked())
	{
		return 0;
	}
	const float Highest = Movement->GetEngineMaxRotationSpeed();
	return Highest > 0 ? FMath::Clamp(Movement->GetEngineRotationSpeed() / Highest, 0.0f, 1.0f) : 0;
}

int32 ANeonVehicle::GetGear() const
{
	return bPhysics ? Movement->GetCurrentGear() : 0;
}

bool ANeonVehicle::IsOnGround() const
{
	int32 Touching = 0;
	for (int32 Wheel = 0; bPhysics && Wheel < Movement->GetNumWheels(); ++Wheel)
	{
		Touching += Movement->GetWheelState(Wheel).bInContact ? 1 : 0;
	}
	return !bPhysics || Touching >= 3;
}

void ANeonVehicle::GetSlidingWheels(TArray<FVector>& Out) const
{
	for (int32 Wheel = 0; bPhysics && Wheel < Movement->GetNumWheels(); ++Wheel)
	{
		const FWheelStatus& State = Movement->GetWheelState(Wheel);
		if (State.bInContact && (FMath::Abs(State.SkidMagnitude) > 220 || FMath::Abs(State.SlipMagnitude) > 450))
		{
			Out.Add(State.ContactPoint);
		}
	}
}

void ANeonVehicle::TakeHit(float Damage, const FVector& Where)
{
	if (Damage > 0 && !IsWrecked())
	{
		Health = FMath::Max(0.0f, Health - Damage / FMath::Max(Kind.Toughness, 1.0f));
		if (IsWrecked())
		{
			OnWrecked.Broadcast(this);
		}
	}
}

void ANeonVehicle::Repair()
{
	Health = 1;
}

void ANeonVehicle::SetDriverVisible(bool bVisible)
{
	Look.SetDriverVisible(bVisible);
}

void ANeonVehicle::SetPaint(const FLinearColor& Color)
{
	Paint = Color;
	Look.SetPaint(Color);
}

FTransform ANeonVehicle::GetSeat() const
{
	return FTransform(Kind.Seat) * GetActorTransform();
}

FTransform ANeonVehicle::GetExit(bool bOtherSide) const
{
	const float Side = bOtherSide ? -1 : 1;
	const FVector At = GetActorTransform().TransformPosition(Kind.Exit * FVector(1, Side, 1));
	const float Away = Kind.Exit.Y * Side > 0 ? 90 : -90;
	return FTransform(FRotator(0, GetActorRotation().Yaw + Away, 0), At);
}

bool ANeonVehicle::FindExit(FTransform& Out) const
{
	FTransform Places[4] = {GetExit(false), GetExit(true), FTransform(), FTransform()};
	const float Yaw = GetActorRotation().Yaw;
	Places[2] = FTransform(FRotator(0, Yaw + 180, 0), GetActorTransform().TransformPosition(FVector(Kind.Outside.Min.X - 60, 0, 0)));
	Places[3] = FTransform(FRotator(0, Yaw, 0), GetActorTransform().TransformPosition(FVector(Kind.Outside.Max.X + 60, 0, 0)));

	FCollisionQueryParams Ignore(SCENE_QUERY_STAT(NeonVehicleExit), false, this);
	Ignore.AddIgnoredActor(ANeonCharacter::Get(this));
	const FVector Middle = GetActorTransform().TransformPosition(FVector(0, 0, 100));
	for (const FTransform& Place : Places)
	{
		FHitResult Ground;
		const FVector Above = Place.GetLocation() + FVector(0, 0, 110);
		// Not through a wall, not into a hole, not into something
		if (GetWorld()->LineTraceTestByChannel(Middle, Above, ECC_Pawn, Ignore) || !GetWorld()->LineTraceSingleByChannel(Ground, Above, Above - FVector(0, 0, 320), ECC_Pawn, Ignore))
		{
			continue;
		}
		if (!GetWorld()->OverlapBlockingTestByChannel(Ground.ImpactPoint + FVector(0, 0, 95), FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(32, 86), Ignore))
		{
			Out = FTransform(Place.GetRotation(), Ground.ImpactPoint);
			return true;
		}
	}
	return false;
}

void ANeonVehicle::SetPhysics(bool bOn)
{
	if (bPhysics != bOn)
	{
		bPhysics = bOn;
		Look.Body->SetSimulatePhysics(bOn);
		Movement->SetComponentTickEnabled(bOn);
		Movement->RecreatePhysicsState();
		if (!bOn)
		{
			Slip = 0;
			Look.SetWheels(0, 0);
		}
	}
}

void ANeonVehicle::PlaceAt(const FTransform& Where)
{
	// A little above the ground, so that the wheels never start inside it
	const FTransform At(FRotator(0, Where.Rotator().Yaw, 0), Where.GetLocation() + FVector(0, 0, 6));
	SetActorTransform(At, false, nullptr, ETeleportType::ResetPhysics);
	if (bPhysics)
	{
		Look.Body->SetPhysicsLinearVelocity(FVector::ZeroVector);
		Look.Body->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
		if (Movement->IsPhysicsStateCreated())
		{
			Movement->ResetVehicle();
		}
	}
	VelocityBefore = FVector::ZeroVector;
	LyingSeconds = 0;
	LastGoodPlace = Where;
}

void ANeonVehicle::Rescue()
{
	PlaceAt(LastGoodPlace);
}

void ANeonVehicle::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bPhysics)
	{
		ApplyControls(DeltaSeconds);
		UpdateWheels();
		UpdateSlip(DeltaSeconds);
		KeepUpright(DeltaSeconds);
		VelocityBefore = GetVelocity();
	}
	Look.SetBeams(IsPlayerDriving() ? 2 : 1);
	Look.SetLights(bHeadlights, bBraking, bReversing && Throttle + Brake != 0, Indicator, bSiren);
	if (bSiren)
	{
		Look.FlashSiren(GetWorld()->GetTimeSeconds());
	}
}

void ANeonVehicle::ApplyControls(float DeltaSeconds)
{
	const float Forward = Movement->GetForwardSpeed();
	const bool bPlayer = IsPlayerDriving();
	StandingSeconds = FMath::Abs(Forward) < 40 ? StandingSeconds + DeltaSeconds : 0;

	// The player holds one key to brake and then to drive backwards. A short stop in between feels like changing the gear.
	const float BackPedal = FMath::Max(-Throttle, bPlayer && Throttle <= 0 ? Brake : 0.0f);
	const bool bWantsBack = BackPedal > 0.02f && (bReversing || Throttle < -0.02f || StandingSeconds > 0.12f);
	const bool bWantsForward = Throttle > 0.02f;

	float Gas = 0;
	float Stop = Brake;
	if (bWantsBack)
	{
		bReversing = Forward < 120;
		Gas = bReversing ? BackPedal * 0.7f : 0;
		Stop = bReversing ? 0 : FMath::Max(BackPedal, Brake);
	}
	else if (bWantsForward)
	{
		bReversing = Forward < -120;
		Gas = bReversing ? 0 : Throttle;
		Stop = bReversing ? 1 : Brake;
	}
	else if (Forward > 40)
	{
		bReversing = false;
	}

	if (IsWrecked())
	{
		Gas = 0;
	}
	bBraking = Stop > 0.05f;
	// Without gas the car holds itself, also on a slope.
	if (Gas < 0.02f && FMath::Abs(Forward) < 60)
	{
		Stop = 1;
	}

	const int32 Gear = Movement->GetTargetGear();
	if (bReversing && bWantsBack && Gear >= 0)
	{
		Movement->SetTargetGear(-1, true);
	}
	else if (!bReversing && Gear <= 0 && !bWantsBack)
	{
		Movement->SetTargetGear(1, true);
	}
	if (Gas > 0.02f)
	{
		Look.Body->WakeAllRigidBodies();
	}
	Movement->SetThrottleInput(Gas);
	Movement->SetBrakeInput(Stop);
	Movement->SetSteeringInput(Steer);
	Movement->SetHandbrakeInput(bHandbrake);
}

void ANeonVehicle::UpdateWheels()
{
	for (int32 Index = 0; Index < FMath::Min(4, Movement->Wheels.Num()); ++Index)
	{
		const UChaosVehicleWheel* Wheel = Movement->Wheels[Index];
		Look.SetWheel(Index, Wheel->GetSteerAngle(), -Wheel->GetRotationAngle(), Wheel->GetSuspensionOffset());
	}
}

void ANeonVehicle::UpdateSlip(float DeltaSeconds)
{
	float Now = 0;
	for (int32 Wheel = 0; Wheel < Movement->GetNumWheels(); ++Wheel)
	{
		const FWheelStatus& State = Movement->GetWheelState(Wheel);
		if (State.bInContact)
		{
			Now = FMath::Max3(Now, (FMath::Abs(State.SkidMagnitude) - 120) / 700, (FMath::Abs(State.SlipMagnitude) - 250) / 1300);
		}
	}
	Slip = FMath::FInterpTo(Slip, FMath::Clamp(Now, 0.0f, 1.0f), DeltaSeconds, 14);
}

void ANeonVehicle::KeepUpright(float DeltaSeconds)
{
	const double Up = GetActorUpVector().Z;
	const FVector At = GetActorLocation();
	if (Up > 0.92 && IsOnGround())
	{
		LyingSeconds = 0;
		// Only places the car drove away from, so that it never comes back into the same trap
		if (FVector::DistSquared(At, LastGoodPlace.GetLocation()) > FMath::Square(1500.0) && GetSpeed() > 10)
		{
			LastGoodPlace = GetActorTransform();
		}
		return;
	}
	LyingSeconds = Up < 0.45 && GetSpeed() < 8 ? LyingSeconds + DeltaSeconds : 0;
	if (LyingSeconds > 1.5f)
	{
		PlaceAt(FTransform(GetActorRotation(), At + FVector(0, 0, 40)));
	}
	else if (At.Z < LastGoodPlace.GetLocation().Z - 4000)
	{
		Rescue();
	}
}

void ANeonVehicle::OnBodyHit(UPrimitiveComponent* HitComponent, AActor* Other, UPrimitiveComponent* OtherComponent, FVector NormalImpulse, const FHitResult& Hit)
{
	const float Strength = static_cast<float>((GetVelocity() - VelocityBefore).Size()) * KmhPerCm;
	const double Now = GetWorld()->GetTimeSeconds();
	if (Strength < 3 || Now - LastHit < 0.25)
	{
		return;
	}
	LastHit = Now;
	OnHit.Broadcast(this, Other, Strength, Hit.ImpactPoint);
	// Scratches are free. A crash at 70 km/h takes about half of the car.
	TakeHit((Strength - 12) * 0.9f, Hit.ImpactPoint);
}

void ANeonVehicle::OnPersonOverlap(UPrimitiveComponent* Overlapped, AActor* Other, UPrimitiveComponent* OtherComponent, int32 OtherIndex, bool bFromSweep, const FHitResult& Hit)
{
	const APawn* Person = Cast<APawn>(Other);
	if (!Person || Person == this || Person->IsAttachedTo(this))
	{
		return;
	}
	const float Strength = static_cast<float>((GetVelocity() - Person->GetVelocity()).Size()) * KmhPerCm;
	if (Strength > 5)
	{
		OnHitPerson.Broadcast(this, Other, Strength, Person->GetActorLocation());
	}
}
