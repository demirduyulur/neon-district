// Tests for the drivers and the police, without anybody at the keys. They aren't part of the build that people play.
//
//   play 120 LOG -NeonPoliceTest=model        drivers with a simple car model, a whole tour in a moment
//   play 300 LOG -NeonStart -NeonPoliceTest=cars -NeonPoliceSeconds=300     ten real cars on tours through the city
//   play 300 LOG -NeonStart -NeonPoliceTest=stand,drive,hide,crime,rules    scenes with a player who is wanted
//
// Time runs in fixed steps, as fast as the Mac can. -NeonPoliceFps=30 sets their length, -NeonPoliceTraffic=0 the traffic.
#include "CoreMinimal.h"

#if !UE_BUILD_SHIPPING

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/PlatformMisc.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/DelayedAutoRegister.h"
#include "Misc/Parse.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonCrowd.h"
#include "NeonDriver.h"
#include "NeonPolice.h"
#include "NeonTraffic.h"
#include "NeonVehicle.h"
#include "Tickable.h"

/** A car that only knows its wheels, its engine and how much the road holds it. */
struct FNeonModelCar
{
	FNeonCarState State;
	float Yaw = 0;
	float Wheel = 0;

	void Place(const FVector& At, const FVector& Direction)
	{
		State = FNeonCarState();
		State.At = At;
		State.HalfLength = 238;
		State.HalfWidth = 92;
		State.WheelBase = 280;
		Yaw = FMath::Atan2(Direction.Y, Direction.X);
		State.Forward = FVector(FMath::Cos(Yaw), FMath::Sin(Yaw), 0);
		Wheel = 0;
	}

	void Step(const FNeonCarControls& Controls, float Seconds, const UNeonCity& City)
	{
		static const FVector2f Curve[] = {{0, 1}, {670, 0.85f}, {1565, 0.5f}, {2680, 0.3f}, {4470, 0.18f}};
		const float Fast = FMath::Abs(State.Speed);
		float Share = 0.18f;
		for (int32 Key = 0; Key < 4; ++Key)
		{
			if (Fast < Curve[Key + 1].X)
			{
				Share = FMath::GetMappedRangeValueClamped(FVector2f(Curve[Key].X, Curve[Key + 1].X), FVector2f(Curve[Key].Y, Curve[Key + 1].Y), Fast);
				break;
			}
		}
		State.Steering = FMath::DegreesToRadians(37.0f) * 0.875f * Share;
		Wheel = FMath::FInterpConstantTo(Wheel, Controls.Steer, Seconds, 3.2f);
		const float Hold = 1500 / FMath::Max(Fast, 100.0f);
		const float Wanted = FMath::Clamp(State.Speed / State.WheelBase * FMath::Tan(Wheel * State.Steering), -Hold, Hold);
		State.Turning = FMath::FInterpTo(State.Turning, Wanted, Seconds, 9);
		float Push = Controls.Throttle * (Controls.Throttle > 0 ? 720 * FMath::Max(0.15f, 1 - Fast / 5000) : 500) - State.Speed * 0.03f;
		State.Speed += Push * Seconds;
		const float Stop = (Controls.Brake * 1100 + (Controls.bHandbrake ? 700 : 0) + 25) * Seconds;
		State.Speed = FMath::Abs(State.Speed) < Stop ? 0 : State.Speed - FMath::Sign(State.Speed) * Stop;
		Yaw += State.Turning * Seconds;
		State.Forward = FVector(FMath::Cos(Yaw), FMath::Sin(Yaw), 0);
		State.Velocity = State.Forward * State.Speed;
		State.At += State.Velocity * Seconds;
		float Along = 0;
		const int32 Lane = City.FindLane(State.At, Along, nullptr, 2500);
		if (Lane != INDEX_NONE)
		{
			State.At.Z = City.GetLanePoint(Lane, Along).Z;
		}
	}
};

/** What happened on a tour */
struct FNeonTourLog
{
	double Seconds = 0;
	double Way = 0;
	double Fastest = 0;
	double OffLaneWorst = 0;
	double OffLaneTotal = 0;
	/** Seconds with a wheel beyond the edge of the road */
	double OffRoad = 0;
	double Standing = 0;
	int32 Frames = 0;

	void Add(const UNeonCity& City, UNeonRoads& Roads, const FNeonCarState& State, float Delta)
	{
		Seconds += Delta;
		++Frames;
		Way += FMath::Abs(State.Speed) * Delta;
		Fastest = FMath::Max(Fastest, static_cast<double>(State.Speed));
		Standing += FMath::Abs(State.Speed) < 30 ? Delta : 0;
		// The best lane is the one that has the car most clearly between its edges.
		double Off = 1500;
		double Beyond = 1500;
		const FVector Back = -State.Forward;
		for (const FVector* Heading : {&State.Forward, &Back, static_cast<const FVector*>(nullptr)})
		{
			float Along = 0;
			const int32 Lane = City.FindLane(State.At, Along, Heading, 1500);
			if (Lane != INDEX_NONE)
			{
				FVector Direction;
				const FVector Middle = City.GetLanePoint(Lane, Along, &Direction);
				const double Right = (State.At - Middle) | FVector(-Direction.Y, Direction.X, 0);
				const FNeonLaneSides& Sides = Roads.GetSides(Lane);
				Off = FMath::Min(Off, FVector::Dist2D(State.At, Middle));
				Beyond = FMath::Min(Beyond, FMath::Max(Right + State.HalfWidth - Sides.Right, -Right + State.HalfWidth - Sides.Left));
			}
		}
		OffLaneWorst = FMath::Max(OffLaneWorst, Off);
		OffLaneTotal += Off;
		OffRoad += Beyond > 40 ? Delta : 0;
	}

	FString Describe() const
	{
		return FString::Printf(TEXT("%.0f s, %.0f m, average %.1f km/h, top %.0f km/h, off lane average %.2f m worst %.2f m, off road %.1f s, standing %.1f s"), Seconds, Way / 100,
			Way / FMath::Max(Seconds, 0.1) * 0.036, Fastest * 0.036, OffLaneTotal / FMath::Max(Frames, 1) / 100, OffLaneWorst / 100, OffRoad, Standing);
	}
};

class FNeonPoliceTest : public FTickableGameObject
{
public:
	explicit FNeonPoliceTest(const FString& InName) : Name(InName)
	{
		FParse::Value(FCommandLine::Get(), TEXT("NeonPoliceSeconds="), Length);
		FParse::Value(FCommandLine::Get(), TEXT("NeonPoliceFps="), Fps);
		FParse::Value(FCommandLine::Get(), TEXT("NeonPoliceTraffic="), Density);
		FApp::SetUseFixedTimeStep(true);
		FApp::SetFixedDeltaTime(1.0 / Fps);
	}

	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(FNeonPoliceTest, STATGROUP_Tickables); }
	virtual bool IsTickableWhenPaused() const override { return true; }

	virtual void Tick(float DeltaTime) override
	{
		World = nullptr;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			if (Context.WorldType == EWorldType::Game && Context.World() && Context.World()->HasBegunPlay())
			{
				World = Context.World();
			}
		}
		City = World ? UNeonCity::Get(World) : nullptr;
		Clock += DeltaTime;
		if (!City || !City->IsReady() || Clock < 2)
		{
			if (Clock > 60)
			{
				Print(TEXT("no city"));
				End();
			}
			return;
		}
		if (Name == TEXT("model"))
		{
			RunModel();
			End();
			return;
		}
		Player = ANeonCharacter::Get(World);
		if (!Player || bEnded)
		{
			return;
		}
		if (!bPrepared)
		{
			bPrepared = true;
			if (UNeonTraffic* Traffic = UNeonTraffic::Get(World))
			{
				Traffic->SetDensity(Density);
			}
			if (UNeonCrowd* Crowd = UNeonCrowd::Get(World))
			{
				Crowd->SetDensity(Density);
			}
			Began = FPlatformTime::Seconds();
			if (Name == TEXT("look"))
			{
				StartLook();
			}
			else if (Name == TEXT("cars"))
			{
				StartCars();
			}
			else
			{
				PlanScenes();
			}
		}
		++Frames;
		if (Name == TEXT("look"))
		{
			RunLook(DeltaTime);
		}
		else if (Name == TEXT("cars"))
		{
			RunCars(DeltaTime);
		}
		else
		{
			RunScenes(DeltaTime);
		}
	}

private:
	static void Print(const FString& Text)
	{
		UE_LOG(LogTemp, Display, TEXT("NEON POLICE %s"), *Text);
	}

	void End()
	{
		if (Frames > 0)
		{
			const double Took = FPlatformTime::Seconds() - Began;
			Print(FString::Printf(TEXT("%lld frames in %.0f s, %.2f ms each"), Frames, Took, Took * 1000 / Frames));
		}
		Print(TEXT("end"));
		bEnded = true;
		FPlatformMisc::RequestExit(false);
	}

	static FString Describe(const UNeonDriver& Driver)
	{
		const UNeonDriver::FReport& Report = Driver.GetReport();
		return FString::Printf(TEXT("stuck %d, turned round %d, reset %d"), Report.Stuck, Report.Turns, Report.Resets);
	}

	/** Puts a model onto the lane that is nearest to a place of the city. */
	FNeonModelCar MakeModel(FName Place)
	{
		FTransform At;
		City->FindPlace(Place, At);
		float Along = 0;
		const int32 Lane = City->FindLane(At.GetLocation(), Along, nullptr, 10000);
		FVector Direction = FVector::ForwardVector;
		const FVector Start = Lane == INDEX_NONE ? At.GetLocation() : City->GetLanePoint(Lane, Along, &Direction);
		FNeonModelCar Car;
		Car.Place(Start, Direction);
		return Car;
	}

	void RunModel()
	{
		UNeonRoads* Roads = UNeonRoads::Get(World);
		int32 Loops = 0;
		for (const FNeonLane& Lane : City->GetLanes())
		{
			Loops += Roads->IsLoop(Lane.Id) ? 1 : 0;
		}
		Print(FString::Printf(TEXT("%d of %d lanes lead back"), Loops, City->GetLanes().Num()));

		constexpr float Delta = 1 / 60.0f;
		const TArray<FName> Starts = {"Crossing", "NorthAvenue", "TowerPlaza", "Garage", "StationFront", "EastAvenue", "WestFork"};
		AActor* Dummy = World->SpawnActor<AActor>();
		const double Begin = FPlatformTime::Seconds();
		int64 Steps = 0;

		// Along the lanes, from careful to wild
		for (int32 Tour = 0; Tour < 6; ++Tour)
		{
			UNeonDriver* Driver = NewObject<UNeonDriver>(Dummy);
			Driver->RegisterComponent();
			FNeonModelCar Car = MakeModel(Starts[Tour]);
			const float Share = 0.8f + Tour * 0.3f;
			Driver->Cruise(Share);
			FNeonTourLog Log;
			for (; Log.Seconds < 400; ++Steps)
			{
				City->Tick(Delta);
				Car.Step(Driver->Think(Car.State, Delta), Delta, *City);
				Log.Add(*City, *Roads, Car.State, Delta);
			}
			Print(FString::Printf(TEXT("model cruise %.1f from %s: %s, %s"), Share, *Starts[Tour].ToString(), *Log.Describe(), *Describe(*Driver)));
			Driver->DestroyComponent();
		}

		// To places, one after the other
		for (const float Share : {1.0f, 1.8f})
		{
			UNeonDriver* Driver = NewObject<UNeonDriver>(Dummy);
			Driver->RegisterComponent();
			FNeonModelCar Car = MakeModel("PoliceBox");
			for (const FName Goal : Starts)
			{
				FTransform At;
				City->FindPlace(Goal, At);
				Driver->DriveTo(At.GetLocation(), Share, true);
				FNeonTourLog Log;
				for (; Log.Seconds < 400 && !Driver->HasArrived(); ++Steps)
				{
					City->Tick(Delta);
					Car.Step(Driver->Think(Car.State, Delta), Delta, *City);
					Log.Add(*City, *Roads, Car.State, Delta);
				}
				Print(FString::Printf(TEXT("model drive %.1f to %s: %s, %.1f m from the goal: %s, %s"), Share, *Goal.ToString(), Driver->HasArrived() ? TEXT("arrived") : TEXT("NOT THERE"),
					FVector::Dist2D(Car.State.At, At.GetLocation()) / 100, *Log.Describe(), *Describe(*Driver)));
			}
			Driver->DestroyComponent();
		}

		// One flees, one chases
		for (const float Skill : {0.2f, 0.5f, 0.8f, 1.0f})
		{
			AActor* Runner = World->SpawnActor<AActor>();
			AActor* Hunter = World->SpawnActor<AActor>();
			for (AActor* Actor : {Runner, Hunter})
			{
				USceneComponent* Root = NewObject<USceneComponent>(Actor);
				Actor->SetRootComponent(Root);
				Root->RegisterComponent();
			}
			UNeonDriver* Away = UNeonDriver::Attach(Runner);
			UNeonDriver* After = UNeonDriver::Attach(Hunter);
			FNeonModelCar RunnerCar = MakeModel("NorthAvenue");
			FNeonModelCar HunterCar = MakeModel("Crossing");
			FNeonTourLog RunnerLog;
			FNeonTourLog HunterLog;
			double Near = 0;
			double Total = 0;
			double Contact = -1;
			double Still = 0;
			for (; RunnerLog.Seconds < 300; ++Steps)
			{
				City->Tick(Delta);
				const auto Show = [](AActor* Actor, const FNeonModelCar& Car)
				{
					Actor->SetActorLocationAndRotation(Car.State.At, Car.State.Forward.ToOrientationQuat());
					Actor->GetRootComponent()->ComponentVelocity = Car.State.Velocity;
				};
				Show(Runner, RunnerCar);
				Show(Hunter, HunterCar);
				Away->Flee(Hunter, 0.6f);
				After->Chase(Runner, Skill);
				RunnerCar.Step(Away->Think(RunnerCar.State, Delta), Delta, *City);
				HunterCar.Step(After->Think(HunterCar.State, Delta), Delta, *City);
				RunnerLog.Add(*City, *Roads, RunnerCar.State, Delta);
				HunterLog.Add(*City, *Roads, HunterCar.State, Delta);
				const double Gap = FVector::Dist2D(RunnerCar.State.At, HunterCar.State.At);
				Total += Gap * Delta;
				Near += Gap < 3000 ? Delta : 0;
				Still = FMath::Abs(HunterCar.State.Speed) < 30 ? Still + Delta : 0;
				if (Still > 4)
				{
					Still = -20;
					Print(FString::Printf(TEXT("  %.0f s: hunter stands, %.0f m away: %s"), HunterLog.Seconds, Gap / 100, *After->Describe()));
				}
				if (Contact < 0 && Gap < 700)
				{
					Contact = RunnerLog.Seconds;
				}
			}
			Print(FString::Printf(TEXT("model chase %.1f: distance average %.0f m, within 30 m %.0f%%, first contact after %.0f s"), Skill, Total / RunnerLog.Seconds / 100, Near / RunnerLog.Seconds * 100, Contact));
			Print(FString::Printf(TEXT("  runner %s, %s"), *RunnerLog.Describe(), *Describe(*Away)));
			Print(FString::Printf(TEXT("  hunter %s, %s"), *HunterLog.Describe(), *Describe(*After)));
			Runner->Destroy();
			Hunter->Destroy();
		}
		Print(FString::Printf(TEXT("one driver needs %.1f microseconds per frame with the model"), (FPlatformTime::Seconds() - Begin) * 1e6 / Steps));
		Dummy->Destroy();
	}

	// ---- Does a car drive at all? ----

	/** Looks into the part of the car that the physics use. */
	struct FPeek : public UNeonVehicleMovement
	{
		static FString Describe(UNeonVehicleMovement& Movement)
		{
			const TUniquePtr<UChaosVehicleSimulation>& Inside = static_cast<FPeek&>(Movement).VehicleSimulationPT;
			FString Text = FString::Printf(TEXT("%d setups, %d wheels, simulation %d, vehicle %d"), Movement.WheelSetups.Num(), Movement.Wheels.Num(), Inside.IsValid(), Inside.IsValid() && Inside->PVehicle.IsValid());
			if (Inside.IsValid() && Inside->PVehicle.IsValid())
			{
				Text += FString::Printf(TEXT(", inside %d wheels, %d springs, sleeping %d, can simulate %d"), Inside->PVehicle->Wheels.Num(), Inside->PVehicle->Suspension.Num(), Inside->VehicleState.bSleeping, Inside->CanSimulate());
				for (int32 Wheel = 0; Wheel < Inside->PVehicle->Suspension.Num(); ++Wheel)
				{
					const Chaos::FSimpleSuspensionConfig& Spring = Inside->PVehicle->Suspension[Wheel].Setup();
					Text += FString::Printf(TEXT(" [radius %.0f rate %.0f raise %.0f drop %.0f most %.0f force %.0f contact %d]"), Inside->PVehicle->Wheels[Wheel].Setup().WheelRadius, Spring.SpringRate, Spring.SuspensionMaxRaise, Spring.SuspensionMaxDrop, Spring.MaxLength,
						Inside->PVehicle->Suspension[Wheel].GetSuspensionForce(), Inside->PVehicle->Wheels[Wheel].InContact());
				}
			}
			return Text;
		}
	};

	void StartLook()
	{
		for (int32 Index = 0; Index < 4; ++Index)
		{
			static const FName Places[] = {"Crossing", "NorthAvenue", "EastAvenue", "StationFront"};
			ANeonVehicle* Car = PutCar("Police", Places[Index]);
			LookCars.Add(Car);
			if (!Car)
			{
				continue;
			}
			UNeonVehicleMovement& Movement = *Car->GetMovement();
			Print(FString::Printf(TEXT("car %d new: %s"), Index, *FPeek::Describe(Movement)));
			if (Index == 2)
			{
				Movement.RecreatePhysicsState();
			}
		}
	}

	void RunLook(float Delta)
	{
		Seconds += Delta;
		const bool bPrint = Seconds >= NextLine;
		NextLine += bPrint ? 0.5 : 0;
		for (int32 Index = 0; Index < LookCars.Num(); ++Index)
		{
			ANeonVehicle* Car = LookCars[Index].Get();
			if (!Car)
			{
				continue;
			}
			Car->SetControls(Seconds > 2 ? 1 : 0, 0, 0, false);
			if (bPrint)
			{
				const UNeonVehicleMovement& Movement = *Car->GetMovement();
				FString Text = FString::Printf(TEXT("%.1f s car %d: z %.1f, vz %.1f, %.1f km/h, gear %d, rpm %.0f, awake %d, mass %.0f, on ground %d |"), Seconds, Index, Car->GetActorLocation().Z, Car->GetVelocity().Z, Car->GetSpeed(), Movement.GetCurrentGear(),
					Movement.GetEngineRotationSpeed(), Car->GetBody()->IsAnyRigidBodyAwake(), Car->GetBody()->GetMass(), Car->IsOnGround());
				for (int32 Wheel = 0; Wheel < Movement.GetNumWheels(); ++Wheel)
				{
					const FWheelStatus& State = Movement.GetWheelState(Wheel);
					Text += FString::Printf(TEXT(" [%d %.2f %.0f drive %.0f brake %.0f]"), State.bInContact, State.NormalizedSuspensionLength, State.SpringForce, State.DriveTorque, State.BrakeTorque);
				}
				Print(Text);
				if (FMath::Frac(Seconds) < 0.4)
				{
					Print(FString::Printf(TEXT("    %s"), *FPeek::Describe(*Car->GetMovement())));
				}
			}
		}
		if (Seconds > 5)
		{
			End();
		}
	}

	TArray<TWeakObjectPtr<ANeonVehicle>> LookCars;

	// ---- Real cars ----

	/** One car on its tour */
	struct FTour
	{
		FString Label;
		TWeakObjectPtr<ANeonVehicle> Car;
		TWeakObjectPtr<UNeonDriver> Driver;
		FNeonTourLog Log;
		int32 Crashes = 0;
		int32 Hard = 0;
		float Lost = 0;
		int32 People = 0;
		TArray<FName> Goals;
		int32 Goal = 0;
		int32 Arrived = 0;
		float Share = 1;
		bool bLights = true;
		float Skill = 0.5f;
		/** The tour that this one chases, and the one it flees from */
		int32 Hunts = INDEX_NONE;
		int32 Flees = INDEX_NONE;
		double StillFor = 0;
		double Near = 0;
		double Gap = 0;
		double Contact = -1;
	};

	static FNeonCarState Read(const ANeonVehicle& Car)
	{
		FNeonCarState State;
		State.At = Car.GetActorLocation();
		State.Forward = Car.GetActorForwardVector();
		State.Velocity = Car.GetVelocity();
		State.Speed = Car.GetForwardSpeed() / 0.036f;
		State.HalfLength = Car.GetKind().Outside.GetExtent().X;
		State.HalfWidth = Car.GetKind().Outside.GetExtent().Y;
		return State;
	}

	/** A car on the lane nearest to a place, or Shift cm further along */
	ANeonVehicle* PutCar(FName Kind, FName Place, float Shift = 0)
	{
		FTransform At;
		City->FindPlace(Place, At);
		float Along = 0;
		int32 Lane = City->FindLane(At.GetLocation(), Along, nullptr, 10000);
		if (Lane == INDEX_NONE)
		{
			return nullptr;
		}
		Along += Shift;
		while (Along > City->GetLanes()[Lane].Length && City->GetLanes()[Lane].Next.Num() > 0)
		{
			Along -= City->GetLanes()[Lane].Length;
			Lane = City->GetLanes()[Lane].Next[0];
		}
		FVector Direction;
		const FVector Start = City->GetLanePoint(Lane, Along, &Direction);
		if (UNeonTraffic* Traffic = UNeonTraffic::Get(World))
		{
			Traffic->ClearAround(Start, 900);
		}
		return ANeonVehicle::Spawn(World, Kind, FTransform(FRotator(0, Direction.ToOrientationRotator().Yaw, 0), Start));
	}

	FTour* AddTour(const TCHAR* Label, FName Kind, FName Place, float Shift = 0)
	{
		ANeonVehicle* Car = PutCar(Kind, Place, Shift);
		if (!Car || !Car->HasPhysics())
		{
			Print(FString::Printf(TEXT("no car or no physics for %s"), Label));
			return nullptr;
		}
		FTour* Tour = Tours.Add_GetRef(MakeUnique<FTour>()).Get();
		Tour->Label = Label;
		Tour->Car = Car;
		Tour->Driver = UNeonDriver::Attach(Car);
		Car->OnHit.AddLambda([Tour](ANeonVehicle*, AActor* Other, float Strength, const FVector&)
		{
			Tour->Crashes += Strength > 6 ? 1 : 0;
			Tour->Hard += Strength > 25 ? 1 : 0;
			Tour->Lost += Strength;
		});
		Car->OnHitPerson.AddLambda([Tour](ANeonVehicle*, AActor*, float, const FVector&) { ++Tour->People; });
		return Tour;
	}

	void StartCars()
	{
		const TArray<FName> Goals = {"NorthAvenue", "TowerPlaza", "Garage", "StationFront", "EastAvenue", "WestFork", "Crossing"};
		if (FTour* Tour = AddTour(TEXT("cruise 0.9 with lights"), "Police", "Crossing"))
		{
			Tour->Share = 0.9f;
		}
		if (FTour* Tour = AddTour(TEXT("cruise 1.0 with lights, van"), "Hako", "NorthAvenue"))
		{
			Tour->Share = 1;
		}
		if (FTour* Tour = AddTour(TEXT("cruise 1.6"), "Taxi", "StationFront"))
		{
			Tour->Share = 1.6f;
		}
		if (FTour* Tour = AddTour(TEXT("cruise 2.2"), "Kitsune", "TowerPlaza"))
		{
			Tour->Share = 2.2f;
		}
		if (FTour* Tour = AddTour(TEXT("places 1.0 with lights"), "Hatch", "EastAvenue"))
		{
			Tour->Goals = Goals;
		}
		if (FTour* Tour = AddTour(TEXT("places 1.7 without lights"), "Police", "WestFork"))
		{
			Tour->Goals = Goals;
			Tour->Goal = 3;
			Tour->Share = 1.7f;
			Tour->bLights = false;
		}
		int32 Pair = 0;
		for (const float Skill : {0.25f, 0.55f, 0.85f})
		{
			static const FName Places[] = {"Garage", "NorthAvenue", "EastAvenue"};
			FTour* Runner = AddTour(*FString::Printf(TEXT("flees from skill %.2f"), Skill), "Kitsune", Places[Pair], 9000);
			const int32 RunnerIndex = Tours.Num() - 1;
			FTour* Hunter = AddTour(*FString::Printf(TEXT("chases with skill %.2f"), Skill), "Police", Places[Pair], 3000);
			if (Runner && Hunter)
			{
				Runner->Skill = 0.6f;
				Runner->Flees = RunnerIndex + 1;
				Hunter->Skill = Skill;
				Hunter->Hunts = RunnerIndex;
			}
			++Pair;
		}
		for (const TUniquePtr<FTour>& Tour : Tours)
		{
			Order(*Tour);
		}
	}

	void Order(FTour& Tour)
	{
		UNeonDriver& Driver = *Tour.Driver;
		if (Tour.Hunts != INDEX_NONE)
		{
			Driver.Chase(Tours[Tour.Hunts]->Car.Get(), Tour.Skill);
		}
		else if (Tour.Flees != INDEX_NONE)
		{
			Driver.Flee(Tours[Tour.Flees]->Car.Get(), Tour.Skill);
		}
		else if (Tour.Goals.Num() > 0)
		{
			FTransform At;
			City->FindPlace(Tour.Goals[Tour.Goal % Tour.Goals.Num()], At);
			Driver.DriveTo(At.GetLocation(), Tour.Share, Tour.bLights);
		}
		else
		{
			Driver.Cruise(Tour.Share);
		}
	}

	void RunCars(float Delta)
	{
		UNeonRoads* Roads = UNeonRoads::Get(World);
		if (UNeonPolice* Police = UNeonPolice::Get(World); Police && Seconds == 0)
		{
			Police->SetActive(false);
		}
		Seconds += Delta;
		for (const TUniquePtr<FTour>& Tour : Tours)
		{
			if (!Tour->Car.IsValid() || !Tour->Driver.IsValid())
			{
				continue;
			}
			ANeonVehicle& Car = *Tour->Car;
			UNeonDriver& Driver = *Tour->Driver;
			Tour->Log.Add(*City, *Roads, Read(Car), Delta);
			if (Car.IsWrecked())
			{
				Print(FString::Printf(TEXT("  %.0f s: %s is wrecked and gets repaired"), Seconds, *Tour->Label));
				Car.Repair();
			}
			if (Tour->Goals.Num() > 0 && Driver.HasArrived())
			{
				++Tour->Arrived;
				++Tour->Goal;
				Order(*Tour);
			}
			if (Tour->Hunts != INDEX_NONE && Tours[Tour->Hunts]->Car.IsValid())
			{
				const double Gap = FVector::Dist2D(Car.GetActorLocation(), Tours[Tour->Hunts]->Car->GetActorLocation());
				Tour->Gap += Gap * Delta;
				Tour->Near += Gap < 3000 ? Delta : 0;
				Tour->Contact = Tour->Contact < 0 && Gap < 700 ? Seconds : Tour->Contact;
			}
			Tour->StillFor = Car.GetSpeed() < 2 ? Tour->StillFor + Delta : 0;
			if (Tour->StillFor > (Tour->bLights ? 45 : 8))
			{
				Tour->StillFor = -40;
				Print(FString::Printf(TEXT("  %.0f s: %s stands at %s: %s"), Seconds, *Tour->Label, *Car.GetActorLocation().ToCompactString(), *Driver.Describe()));
			}
		}
		if (Seconds < Length)
		{
			return;
		}
		for (const TUniquePtr<FTour>& Tour : Tours)
		{
			if (!Tour->Car.IsValid())
			{
				Print(FString::Printf(TEXT("%s: the car is gone"), *Tour->Label));
				continue;
			}
			Print(FString::Printf(TEXT("%s: %s"), *Tour->Label, *Tour->Log.Describe()));
			Print(FString::Printf(TEXT("  crashes %d (%d hard, %.0f km/h in all), people hit %d, health %.0f%%, arrived %d, %s"), Tour->Crashes, Tour->Hard, Tour->Lost, Tour->People, Tour->Car->GetHealth() * 100, Tour->Arrived, *Describe(*Tour->Driver)));
			if (Tour->Hunts != INDEX_NONE)
			{
				Print(FString::Printf(TEXT("  distance average %.0f m, within 30 m %.0f%%, first contact after %.0f s"), Tour->Gap / Seconds / 100, Tour->Near / Seconds * 100, Tour->Contact));
			}
		}
		End();
	}

	// ---- Scenes with a wanted player ----

	struct FScene
	{
		FString Kind;
		int32 Stars = 1;
		FName Place;
		float Skill = 0.6f;
	};

	struct FResult
	{
		FString Kind;
		int32 Stars = 0;
		double Contact = -1;
		double Busted = -1;
		double Escaped = -1;
		double Seconds = 0;
	};

	void PlanScenes()
	{
		TArray<FString> Kinds;
		Name.ParseIntoArray(Kinds, TEXT(","));
		for (const FString& Kind : Kinds)
		{
			if (Kind == TEXT("stand"))
			{
				for (const FName Place : {FName("Crossing"), FName("NorthAvenue"), FName("TowerPlaza"), FName("BackAlley2")})
				{
					for (int32 Stars = 1; Stars <= 3; ++Stars)
					{
						Scenes.Add({Kind, Stars, Place});
					}
				}
			}
			else if (Kind == TEXT("hide"))
			{
				for (const FName Place : {FName("BackAlley1"), FName("BackAlley2"), FName("BackAlley3"), FName("Garage")})
				{
					for (int32 Stars = 1; Stars <= 3; ++Stars)
					{
						Scenes.Add({Kind, Stars, Place});
					}
				}
			}
			else if (Kind == TEXT("drive"))
			{
				for (const float Skill : {0.4f, 0.9f})
				{
					for (int32 Stars = 1; Stars <= 3; ++Stars)
					{
						Scenes.Add({Kind, Stars, Stars == 1 ? FName("Crossing") : Stars == 2 ? FName("EastAvenue") : FName("NorthAvenue"), Skill});
					}
				}
			}
			else if (Kind == TEXT("crime"))
			{
				Scenes.Add({Kind, 0, "Crossing"});
				Scenes.Add({Kind, 0, "BackAlley3"});
			}
			else if (Kind == TEXT("rules"))
			{
				Scenes.Add({Kind, 3, "StationFront"});
			}
		}
		if (UNeonPolice* Police = UNeonPolice::Get(World))
		{
			Police->OnBusted.AddLambda([this] { Now_.Busted = Now_.Busted < 0 ? Seconds : Now_.Busted; });
			Police->OnEscaped.AddLambda([this] { Now_.Escaped = Now_.Escaped < 0 ? Seconds : Now_.Escaped; });
			Police->OnWantedChanged.AddLambda([this, Police] { Print(FString::Printf(TEXT("  %.1f s: %d stars"), Seconds, Police->GetWanted())); });
		}
	}

	/** Where somebody on foot can stand near a place */
	FTransform GetSpot(FName Place) const
	{
		FTransform At;
		City->FindPlace(Place, At);
		const int32 Node = City->FindWalkNode(At.GetLocation(), 5000);
		return Node == INDEX_NONE ? At : FTransform(At.GetRotation(), City->GetWalkNodes()[Node].At);
	}

	void StartScene(const FScene& Scene, UNeonPolice& Police)
	{
		Seconds = 0;
		Phase = 0;
		NextLine = 0;
		Now_ = {Scene.Kind, Scene.Stars};
		Hits = 0;
		Fastest = 0;
		Police.SetSuspect(nullptr);
		Police.SetActive(true);
		Police.SetWanted(0);
		Player->StandUp();
		Player->SetFrozen(false);
		Print(FString::Printf(TEXT("scene %d: %s, %d stars, %s"), SceneIndex + 1, *Scene.Kind, Scene.Stars, *Scene.Place.ToString()));
		if (Scene.Kind == TEXT("drive"))
		{
			Fugitive = PutCar("Kitsune", Scene.Place);
			if (Fugitive.IsValid())
			{
				UNeonDriver::Attach(Fugitive.Get())->Cruise(1.4f);
				Fugitive->OnHit.AddLambda([this](ANeonVehicle*, AActor* Other, float Strength, const FVector&) { Hits += Other && Other->IsA<ANeonVehicle>() && Strength > 6 ? 1 : 0; });
				Police.SetSuspect(Fugitive.Get());
			}
			Player->SetFrozen(true);
			Player->SetActorEnableCollision(false);
		}
		else
		{
			Player->SetActorEnableCollision(true);
			Player->MoveTo(Scene.Kind == TEXT("hide") ? GetSpot("Crossing") : GetSpot(Scene.Place));
		}
	}

	void RunScenes(float Delta)
	{
		UNeonPolice* Police = UNeonPolice::Get(World);
		if (!Police)
		{
			End();
			return;
		}
		if (Pause > 0)
		{
			Pause -= Delta;
			return;
		}
		if (SceneIndex < 0 || bSceneOver)
		{
			bSceneOver = false;
			++SceneIndex;
			if (!Scenes.IsValidIndex(SceneIndex))
			{
				Summary();
				End();
				return;
			}
			StartScene(Scenes[SceneIndex], *Police);
		}
		const FScene& Scene = Scenes[SceneIndex];
		Seconds += Delta;
		if (Seconds >= NextLine)
		{
			NextLine += 15;
			Print(FString::Printf(TEXT("  %.0f s: %s"), Seconds, *Police->Describe()));
		}
		MostCars = FMath::Max(MostCars, Police->CountCars());
		MostOfficers = FMath::Max(MostOfficers, Police->CountOfficers());
		if (Now_.Contact < 0 && Police->IsSeen())
		{
			Now_.Contact = Seconds;
		}

		bool bOver = Now_.Busted >= 0 || Now_.Escaped >= 0 || Seconds > 240;
		if (Scene.Kind == TEXT("stand") || Scene.Kind == TEXT("drive"))
		{
			if (Phase == 0 && Seconds > 2)
			{
				Phase = 1;
				Police->SetWanted(Scene.Stars);
			}
			if (Scene.Kind == TEXT("drive") && Fugitive.IsValid())
			{
				DriveRunner(*Police, Scene);
			}
		}
		else if (Scene.Kind == TEXT("hide"))
		{
			if (Phase == 0 && Seconds > 2)
			{
				Phase = 1;
				Police->SetWanted(Scene.Stars);
			}
			// As soon as the police are there, the player is somewhere else, for example after a good sprint.
			if (Phase == 1 && (Now_.Contact >= 0 || Seconds > 40))
			{
				Phase = 2;
				HidSince = Seconds;
				Player->MoveTo(GetSpot(Scene.Place));
			}
		}
		else if (Scene.Kind == TEXT("crime"))
		{
			if (Phase == 0 && Seconds > 4)
			{
				Phase = 1;
				Police->ReportCrime(ENeonCrime::HitPerson, Player->GetFeet());
			}
			bOver = Seconds > 16;
			if (bOver)
			{
				Print(FString::Printf(TEXT("  a person was hit at %s: %d stars after 12 s"), *Scene.Place.ToString(), Police->GetWanted()));
			}
		}
		else if (Scene.Kind == TEXT("rules"))
		{
			// On and off, twice, and the chase has to stop at once.
			if (Phase % 2 == 0 && Seconds > 2 + Phase * 20)
			{
				Police->SetActive(true);
				Police->SetWanted(3);
				++Phase;
			}
			else if (Phase % 2 == 1 && Seconds > 2 + Phase * 20)
			{
				Print(FString::Printf(TEXT("  before: %s"), *Police->Describe()));
				Police->SetActive(false);
				Print(FString::Printf(TEXT("  switched off: %s"), *Police->Describe()));
				++Phase;
			}
			bOver = Phase >= 4 && Seconds > 100;
			if (bOver)
			{
				Print(FString::Printf(TEXT("  20 s later: %s"), *Police->Describe()));
				Police->SetActive(true);
			}
		}
		if (bOver)
		{
			EndScene(*Police, Scene);
		}
	}

	void DriveRunner(UNeonPolice& Police, const FScene& Scene)
	{
		// The camera and the traffic go with the car.
		Player->SetActorLocation(Fugitive->GetActorLocation() + FVector(0, 0, 320), false, nullptr, ETeleportType::ResetPhysics);
		UNeonDriver& Driver = *UNeonDriver::Attach(Fugitive.Get());
		AActor* Nearest = nullptr;
		double Best = FMath::Square(20000.0);
		for (TActorIterator<ANeonVehicle> It(World); It; ++It)
		{
			const double Distance = FVector::DistSquared2D(It->GetActorLocation(), Fugitive->GetActorLocation());
			if (*It != Fugitive && !It->IsHidden() && It->GetKind().Name == "Police" && Distance < Best)
			{
				Best = Distance;
				Nearest = *It;
			}
		}
		if (Nearest && Police.GetWanted() > 0)
		{
			Driver.Flee(Nearest, Scene.Skill);
		}
		else if (Police.GetWanted() > 0)
		{
			Driver.Cruise(1.6f);
		}
		Fastest = FMath::Max(Fastest, Fugitive->GetSpeed());
	}

	void EndScene(UNeonPolice& Police, const FScene& Scene)
	{
		Now_.Seconds = Seconds;
		FString Text = FString::Printf(TEXT("  => contact %.1f s, "), Now_.Contact);
		Text += Now_.Busted >= 0 ? FString::Printf(TEXT("BUSTED after %.1f s"), Now_.Busted) : Now_.Escaped >= 0 ? FString::Printf(TEXT("escaped after %.1f s"), Now_.Escaped) : TEXT("no end");
		if (Scene.Kind == TEXT("hide"))
		{
			Text += FString::Printf(TEXT(", %.1f s of it hidden"), Seconds - HidSince);
			Now_.Seconds = Seconds - HidSince;
		}
		if (Scene.Kind == TEXT("drive"))
		{
			Text += FString::Printf(TEXT(", police rammed %d times, top %.0f km/h, health %.0f%%"), Hits, Fastest, Fugitive.IsValid() ? Fugitive->GetHealth() * 100 : 0);
		}
		Print(Text);
		Results.Add(Now_);
		Police.SetSuspect(nullptr);
		if (Fugitive.IsValid())
		{
			Fugitive->Destroy();
			Fugitive = nullptr;
		}
		Police.SetWanted(0);
		bSceneOver = true;
		Pause = 7; // The game mode needs some seconds to bring the player back.
	}

	void Summary()
	{
		for (const TCHAR* Kind : {TEXT("stand"), TEXT("hide"), TEXT("drive")})
		{
			for (int32 Stars = 1; Stars <= 3; ++Stars)
			{
				int32 Count = 0;
				int32 Busted = 0;
				int32 Escaped = 0;
				double Contact = 0;
				double BustedAfter = 0;
				double EscapedAfter = 0;
				for (const FResult& Result : Results)
				{
					if (Result.Kind == Kind && Result.Stars == Stars)
					{
						++Count;
						Contact += FMath::Max(Result.Contact, 0.0);
						Busted += Result.Busted >= 0 ? 1 : 0;
						BustedAfter += FMath::Max(Result.Busted, 0.0);
						Escaped += Result.Escaped >= 0 ? 1 : 0;
						EscapedAfter += Result.Escaped >= 0 ? Result.Seconds : 0;
					}
				}
				if (Count > 0)
				{
					Print(FString::Printf(TEXT("%s with %d stars: %d runs, contact after %.1f s, busted %d (after %.1f s), escaped %d (after %.1f s)"), Kind, Stars, Count, Contact / Count, Busted, BustedAfter / FMath::Max(Busted, 1), Escaped,
						EscapedAfter / FMath::Max(Escaped, 1)));
				}
			}
		}
		Print(FString::Printf(TEXT("at most %d cars and %d officers at once"), MostCars, MostOfficers));
	}

	FString Name;
	UWorld* World = nullptr;
	UNeonCity* City = nullptr;
	ANeonCharacter* Player = nullptr;
	double Clock = 0;
	double Seconds = 0;
	double Began = 0;
	int64 Frames = 0;
	float Length = 240;
	float Fps = 60;
	float Density = 1;
	bool bPrepared = false;
	bool bEnded = false;

	TArray<TUniquePtr<FTour>> Tours;

	TArray<FScene> Scenes;
	int32 SceneIndex = -1;
	bool bSceneOver = false;
	double Pause = 3;
	double NextLine = 0;
	int32 Phase = 0;
	double HidSince = 0;
	FResult Now_;
	TArray<FResult> Results;
	TWeakObjectPtr<ANeonVehicle> Fugitive;
	int32 Hits = 0;
	float Fastest = 0;
	int32 MostCars = 0;
	int32 MostOfficers = 0;
};

static FDelayedAutoRegisterHelper StartPoliceTest(EDelayedRegisterRunPhase::EndOfEngineInit, []
{
	FString Name;
	if (FParse::Value(FCommandLine::Get(), TEXT("NeonPoliceTest="), Name, false))
	{
		new FNeonPoliceTest(Name); // It ends with the game.
	}
});

#endif
