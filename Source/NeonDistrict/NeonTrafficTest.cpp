// Tests for the traffic, without anybody at the keys. They aren't part of the build that people play.
//
//   play 200 LOG -NeonTrafficTest=stand -NeonTrafficSeconds=300    the player stands at the big crossing
//   play 200 LOG -NeonTrafficTest=drive                            the camera flies along the streets at 80 km/h
//   play 200 LOG -NeonTrafficTest=take                             takes cars, rams them, clears the street
//
// -NeonTrafficFps=30 sets the length of a frame, -NeonTrafficDensity=2 the amount, -NeonTrafficAt="x y" the place.
#include "CoreMinimal.h"

#if !UE_BUILD_SHIPPING

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformMisc.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/DelayedAutoRegister.h"
#include "Misc/Parse.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonCrowd.h"
#include "NeonTraffic.h"
#include "NeonVehicle.h"
#include "Tickable.h"

class FNeonTrafficTest : public FTickableGameObject
{
public:
	explicit FNeonTrafficTest(const FString& InName)
		: Name(InName)
	{
		FParse::Value(FCommandLine::Get(), TEXT("NeonTrafficSeconds="), Length);
		FParse::Value(FCommandLine::Get(), TEXT("NeonTrafficFps="), Fps);
		FParse::Value(FCommandLine::Get(), TEXT("NeonTrafficDensity="), Density);
		FParse::Value(FCommandLine::Get(), TEXT("NeonTrafficAt="), Place, false);
		FApp::SetUseFixedTimeStep(true);
		FApp::SetFixedDeltaTime(1.0 / Fps);
	}

	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(FNeonTrafficTest, STATGROUP_Tickables); }
	virtual bool IsTickable() const override { return true; }

	virtual void Tick(float DeltaTime) override
	{
		if (!World.IsValid())
		{
			for (const FWorldContext& Context : GEngine->GetWorldContexts())
			{
				if (Context.WorldType == EWorldType::Game && Context.World() && Context.World()->HasBegunPlay())
				{
					World = Context.World();
				}
			}
		}
		UNeonTraffic* Traffic = UNeonTraffic::Get(World.Get());
		ANeonCharacter* Player = ANeonCharacter::Get(World.Get());
		if (!Traffic || !Traffic->bReady || !Player)
		{
			Waited += DeltaTime;
			if (Waited > 60)
			{
				Print(TEXT("nothing to test: no city, no traffic or no player"));
				FPlatformMisc::RequestExit(false);
			}
			return;
		}
		if (Clock == 0)
		{
			Traffic->SetDensity(Density);
			if (!Place.IsEmpty())
			{
				FVector At = Player->GetActorLocation();
				FString X;
				FString Y;
				Place.Split(TEXT(" "), &X, &Y);
				At.X = FCString::Atof(*X);
				At.Y = FCString::Atof(*Y);
				Traffic->City->FindGround(At, At, 5000);
				Player->SetActorLocation(At + FVector(0, 0, 100));
			}
			Print(FString::Printf(TEXT("%s: %d lanes, %d places to appear, player at %s"), *Name, Traffic->City->GetLanes().Num(), Traffic->Plan.Spots.Num(), *Player->GetActorLocation().ToCompactString()));
		}
		Clock += DeltaTime;
		if (Name == TEXT("drive"))
		{
			Fly(*Traffic, *Player, DeltaTime);
		}
		if (Name == TEXT("take"))
		{
			Take(*Traffic, *Player);
		}
		Watch(*Traffic, *Player, DeltaTime);
		if (Clock >= NextLine)
		{
			NextLine += 20;
			Report(*Traffic);
		}
		if (Clock > Length)
		{
			Summary(*Traffic);
			FPlatformMisc::RequestExit(false);
			Clock = -1e9;
		}
	}

private:
	struct FKnown
	{
		FVector At = FVector::ZeroVector;
		double Yaw = 0;
		TMap<int32, float> Lines;
		bool bKnown = false;
	};

	static void Print(const FString& Text)
	{
		UE_LOG(LogTemp, Display, TEXT("NEON traffic %s"), *Text);
	}

	static FString Describe(const ANeonTrafficCar& Car)
	{
		static const TCHAR* Waits[] = {TEXT("none"), TEXT("light"), TEXT("people"), TEXT("car"), TEXT("junction"), TEXT("thing"), TEXT("road end")};
		FString Path;
		for (int32 Index = 0; Index < FMath::Min(Car.Path.Num(), 4); ++Index)
		{
			Path += FString::Printf(TEXT(" %d"), Car.Path[Index]);
		}
		return FString::Printf(TEXT("%s %s state %d at (%.0f %.0f) lane%s along %.0f speed %.0f accel %.0f wait %s for %s standing %.0f stuck %.0f clear %.0f grants %d denied %d"), *Car.GetName(), *Car.Kind.ToString(), static_cast<int32>(Car.State),
			Car.GetActorLocation().X, Car.GetActorLocation().Y, *Path, Car.Along, Car.Speed, Car.Accel, Waits[static_cast<int32>(Car.Wait)], Car.WaitFor.IsValid() ? *Car.WaitFor->GetName() : TEXT("-"), Car.Standing, Car.Stuck, FMath::Min(Car.Clear, 9999.0f), Car.Grants.Num(), Car.Denied);
	}

	static bool Overlap(const ANeonTrafficCar& A, const ANeonTrafficCar& B)
	{
		const ANeonTrafficCar* Cars[2] = {&A, &B};
		FVector2D Middle[2];
		FVector2D Forward[2];
		FVector2D Half[2];
		for (int32 Index = 0; Index < 2; ++Index)
		{
			const FTransform At = Cars[Index]->GetActorTransform();
			Middle[Index] = FVector2D(At.TransformPosition(Cars[Index]->Outside.GetCenter()));
			Forward[Index] = FVector2D(At.GetUnitAxis(EAxis::X)).GetSafeNormal();
			Half[Index] = FVector2D(Cars[Index]->Outside.GetExtent());
		}
		for (int32 Index = 0; Index < 4; ++Index)
		{
			const FVector2D Axis = Index % 2 == 0 ? Forward[Index / 2] : Forward[Index / 2].GetRotated(90);
			double Reach = 0;
			for (int32 Car = 0; Car < 2; ++Car)
			{
				Reach += FMath::Abs(Forward[Car] | Axis) * Half[Car].X + FMath::Abs(Forward[Car] ^ Axis) * Half[Car].Y;
			}
			if (FMath::Abs((Middle[1] - Middle[0]) | Axis) > Reach)
			{
				return false;
			}
		}
		return FMath::Abs(A.GetActorLocation().Z - B.GetActorLocation().Z) < 150;
	}

	/** Moves the player over the streets, high enough that no car minds. */
	void Fly(UNeonTraffic& Traffic, ANeonCharacter& Player, float DeltaTime)
	{
		const TArray<FNeonLane>& Lanes = Traffic.City->GetLanes();
		if (FlyLane == INDEX_NONE)
		{
			FlyLane = Traffic.City->FindLane(Player.GetActorLocation(), FlyAlong, nullptr, 10000);
			Player.SetActorEnableCollision(false);
		}
		FlyAlong += 2222 * DeltaTime;
		while (FlyAlong > Lanes[FlyLane].Length)
		{
			FlyAlong -= Lanes[FlyLane].Length;
			int32 Best = INDEX_NONE;
			float Highest = -1;
			for (const int32 Next : Lanes[FlyLane].Next)
			{
				const float Score = Traffic.Plan[Next].Room * FMath::FRandRange(0.6f, 1.0f) + (FMath::Abs(Traffic.Plan[Next].Turn) < 30 ? 30000 : 0);
				if (Score > Highest)
				{
					Highest = Score;
					Best = Next;
				}
			}
			if (Best == INDEX_NONE)
			{
				Best = Traffic.Plan.Spots[FMath::RandHelper(Traffic.Plan.Spots.Num())].Key;
				Print(TEXT("the camera jumps to another street"));
			}
			FlyLane = Best;
		}
		FVector Direction;
		const FVector At = Traffic.City->GetLanePoint(FlyLane, FlyAlong, &Direction);
		Player.SetActorLocation(At + FVector(0, 0, 900));
		if (AController* Controller = Player.GetController())
		{
			Controller->SetControlRotation(Direction.Rotation() + FRotator(-8, 0, 0));
		}
	}

	/** Tries what a player does with other people's cars. */
	void Take(UNeonTraffic& Traffic, ANeonCharacter& Player)
	{
		if (Clock < NextAction)
		{
			return;
		}
		NextAction = Clock + 6;
		++Action;
		const FVector At = Player.GetActorLocation();
		ANeonTrafficCar* Car = Traffic.FindCar(At, 9000);
		if (!Car)
		{
			Print(TEXT("no car near"));
			return;
		}
		if (Action % 4 == 1 || Action % 4 == 2)
		{
			Print(FString::Printf(TEXT("takes %s"), *Describe(*Car)));
			const FVector Where = Car->GetActorLocation();
			ANeonVehicle* Vehicle = Traffic.TakeCar(Car);
			Print(FString::Printf(TEXT("got %s, %.0f cm from there, %d cars left"), Vehicle ? *Vehicle->GetKind().Name.ToString() : TEXT("nothing"), Vehicle ? FVector::Dist(Vehicle->GetActorLocation(), Where) : 0, Traffic.GetCars().Num()));
			Taken.Add(Vehicle);
		}
		else if (Action % 4 == 3)
		{
			// A real car rams the nearest one from behind.
			const FTransform Where = Car->GetActorTransform();
			ANeonVehicle* Rammer = ANeonVehicle::Spawn(World.Get(), TEXT("Kitsune"), FTransform(Where.GetRotation(), Where.TransformPosition(FVector(-1500, 0, 30))));
			if (Rammer)
			{
				Rammer->GetBody()->SetPhysicsLinearVelocity(Where.GetUnitAxis(EAxis::X) * 1800);
				Rammer->SetControls(1, 0, 0, false);
				Taken.Add(Rammer);
				Rammed = Car;
				Print(FString::Printf(TEXT("rams %s"), *Describe(*Car)));
			}
		}
		else
		{
			if (Rammed.IsValid())
			{
				Print(FString::Printf(TEXT("rammed car now: %s, damage %.0f, tilt %.2f"), *Describe(*Rammed), Rammed->Damage, Rammed->GetActorUpVector().Z));
			}
			for (const TWeakObjectPtr<ANeonVehicle>& Each : Taken)
			{
				if (Each.IsValid())
				{
					Each->Destroy();
				}
			}
			Taken.Reset();
			if (Action % 8 == 0)
			{
				const int32 Before = Traffic.GetCars().Num();
				Traffic.ClearAround(At, 5000);
				Print(FString::Printf(TEXT("cleared 50 m: %d cars before, %d after"), Before, Traffic.GetCars().Num()));
			}
		}
	}

	void Watch(UNeonTraffic& Traffic, const ANeonCharacter& Player, float DeltaTime)
	{
		++Frames;
		Milliseconds += Traffic.Milliseconds;
		Worst = FMath::Max(Worst, Traffic.Milliseconds);
		Slow += Traffic.Milliseconds > 1 ? 1 : 0;
		const TArray<ANeonTrafficCar*>& Cars = Traffic.GetCars();
		const TArray<FNeonLane>& Lanes = Traffic.City->GetLanes();
		int32 Driving = 0;
		int32 Parked = 0;
		int32 Standing = 0;
		int32 Jammed = 0;
		for (ANeonTrafficCar* Car : Cars)
		{
			if (Car->State == ENeonTrafficState::Parked)
			{
				++Parked;
				continue;
			}
			FKnown& Before = Known.FindOrAdd(Car);
			const FVector At = Car->GetActorLocation();
			const double Yaw = Car->GetActorRotation().Yaw;
			if (Car->State != ENeonTrafficState::Driving)
			{
				Before.bKnown = false;
				continue;
			}
			++Driving;
			Way += Car->Speed * DeltaTime;
			CarSeconds += DeltaTime;
			Standing += Car->Speed < 20 ? 1 : 0;
			Jammed += Car->Stuck > 15 ? 1 : 0;
			LongestStuck = FMath::Max(LongestStuck, Car->Stuck);
			LongestStanding = FMath::Max(LongestStanding, Car->Standing);
			// The same car on another trip
			Before.bKnown &= FVector::DistSquared(Before.At, At) < FMath::Square(600.0) || Car->Rolled > 5000;
			if (Before.bKnown)
			{
				const double Moved = FVector::Dist(Before.At, At);
				if (Moved > (Car->Speed + FMath::Abs(Car->Accel) * DeltaTime) * DeltaTime * 1.25 + 4 && Jumps++ < 8)
				{
					Print(FString::Printf(TEXT("JUMP of %.0f cm: %s"), Moved, *Describe(*Car)));
				}
				const double Turned = FMath::Abs(FRotator::NormalizeAxis(Yaw - Before.Yaw)) / DeltaTime;
				FastestTurn = FMath::Max(FastestTurn, Turned);
				if (Turned > 110 && Twists++ < 8)
				{
					Print(FString::Printf(TEXT("TWIST of %.0f degrees per second: %s"), Turned, *Describe(*Car)));
				}
			}
			if (Car->Accel < -600 && Car->Speed > 150)
			{
				if (HardBrakes++ % 40 == 0 && HardBrakes < 400)
				{
					Print(FString::Printf(TEXT("HARD BRAKE: %s"), *Describe(*Car)));
				}
			}

			// Did its nose just pass a red light?
			TMap<int32, float> Lines;
			float Base = -Car->Along;
			for (int32 Index = 0; Index < FMath::Min(Car->Path.Num(), 5); ++Index)
			{
				Base += Lanes[Car->Path[Index]].Length;
				if (Lanes[Car->Path[Index]].Signal != INDEX_NONE)
				{
					Lines.Add(Car->Path[Index], Base - Car->Front);
				}
			}
			for (const auto& [Lane, Line] : Before.Lines)
			{
				const float* Now = Lines.Find(Lane);
				if (Before.bKnown && Line > 0 && Line < 400 && Car->OldLane == INDEX_NONE && (!Now || *Now <= 0))
				{
					++Passed;
					if (Traffic.City->GetLight(Traffic.City->GetLanes()[Lane].Signal) == ENeonLight::Red)
					{
						++RedLights;
						Print(FString::Printf(TEXT("RED LIGHT of lane %d: %s"), Lane, *Describe(*Car)));
					}
				}
			}
			Before = {At, Yaw, Lines, true};
		}
		CarSum += Driving;
		ParkedSum += Parked;
		StandingSum += Standing;
		MostJammed = FMath::Max(MostJammed, Jammed);
		LastDriving = Driving;
		LastStanding = Standing;

		// Cars that weren't there a frame ago
		TSet<ANeonTrafficCar*> Now(Cars);
		for (ANeonTrafficCar* Car : Now)
		{
			if (!Last.Contains(Car) && Clock > 1)
			{
				++Entered;
				CheckSight(Traffic, *Car, TEXT("APPEARED"));
			}
		}
		for (ANeonTrafficCar* Car : Last)
		{
			if (!Now.Contains(Car))
			{
				++Left;
				Known.Remove(Car);
			}
		}
		Last = MoveTemp(Now);

		if ((Frames % 3) == 0)
		{
			for (int32 A = 0; A < Cars.Num(); ++A)
			{
				for (int32 B = A + 1; B < Cars.Num(); ++B)
				{
					const bool bBothCalm = Cars[A]->State != ENeonTrafficState::Loose && Cars[B]->State != ENeonTrafficState::Loose;
					if (bBothCalm && FVector::DistSquared(Cars[A]->GetActorLocation(), Cars[B]->GetActorLocation()) < FMath::Square(1200.0) && Overlap(*Cars[A], *Cars[B]))
					{
						const TPair<ANeonTrafficCar*, ANeonTrafficCar*> Pair(Cars[A], Cars[B]);
						const double* Since = Touching.Find(Pair);
						if (!Since || *Since < Clock - 1)
						{
							if (Overlaps++ < 12)
							{
								Print(FString::Printf(TEXT("OVERLAP at %.1f s: %s"), Clock, *Describe(*Cars[A])));
								Print(FString::Printf(TEXT("   with %s"), *Describe(*Cars[B])));
							}
						}
						Touching.Add(Pair, Clock);
					}
				}
			}
		}
	}

	void CheckSight(const UNeonTraffic& Traffic, const ANeonTrafficCar& Car, const TCHAR* What)
	{
		const FVector Toward = Car.GetActorLocation() + FVector(0, 0, 100) - Traffic.Eye;
		const double Distance = Toward.Size();
		if (Distance > 12000 || (Toward.GetSafeNormal() | Traffic.Look) < 0.6)
		{
			return;
		}
		if (!World->LineTraceTestByObjectType(Traffic.Eye, Car.GetActorLocation() + FVector(0, 0, 100), FCollisionObjectQueryParams(ECC_WorldStatic)))
		{
			++Seen;
			Print(FString::Printf(TEXT("%s in plain view, %.0f m away: %s"), What, Distance / 100, *Describe(Car)));
		}
	}

	void Report(const UNeonTraffic& Traffic)
	{
		int32 Waits[7] = {};
		int32 Loose = 0;
		for (const ANeonTrafficCar* Car : Traffic.GetCars())
		{
			Loose += Car->State == ENeonTrafficState::Loose ? 1 : 0;
			if (Car->State == ENeonTrafficState::Driving && Car->Speed < 20)
			{
				++Waits[static_cast<int32>(Car->Wait)];
			}
			if (Car->Stuck > 12)
			{
				Print(FString::Printf(TEXT("   stuck: %s"), *Describe(*Car)));
				if (const ANeonTrafficCar* Other = Cast<ANeonTrafficCar>(Car->WaitFor.Get()))
				{
					Print(FString::Printf(TEXT("      for: %s"), *Describe(*Other)));
				}
			}
		}
		Print(FString::Printf(TEXT("%.0f s: %d driving, %d of them stand (light %d, people %d, car %d, junction %d, thing %d), %d hit, average %.1f km/h, %d overlaps, %d red lights, %.2f ms"), Clock, LastDriving, LastStanding, Waits[1], Waits[2], Waits[3], Waits[4], Waits[5], Loose,
			CarSeconds > 0 ? Way / CarSeconds * 0.036 : 0, Overlaps, RedLights, Milliseconds / FMath::Max(Frames, 1)));
	}

	void Summary(const UNeonTraffic& Traffic)
	{
		Print(FString::Printf(TEXT("RESULT %s, %.0f s at %.0f fps: %.1f cars driving, %.1f parked, average %.1f km/h, %.0f%% standing"), *Name, Clock, Fps, CarSum / Frames, ParkedSum / Frames, Way / CarSeconds * 0.036, StandingSum / CarSum * 100));
		Print(FString::Printf(TEXT("RESULT %d overlaps, %d red lights of %d passed, %d jumps, %d twists (fastest turn %.0f degrees/s), %d frames of hard braking"), Overlaps, RedLights, Passed, Jumps, Twists, FastestTurn, HardBrakes));
		Print(FString::Printf(TEXT("RESULT longest standing %.0f s, longest without reason %.0f s, most jammed at once %d, %d came, %d left, %d appeared in plain view"), LongestStanding, LongestStuck, MostJammed, Entered, Left, Seen));
		Print(FString::Printf(TEXT("RESULT %.3f ms per frame, worst %.2f ms, %d of %d frames above 1 ms"), Milliseconds / Frames, Worst, Slow, Frames));
	}

	FString Name;
	FString Place;
	TWeakObjectPtr<UWorld> World;
	float Length = 300;
	float Fps = 30;
	float Density = 1;
	double Clock = 0;
	double Waited = 0;
	double NextLine = 0;
	double NextAction = 5;
	int32 Action = 0;
	int32 FlyLane = INDEX_NONE;
	float FlyAlong = 0;
	TArray<TWeakObjectPtr<ANeonVehicle>> Taken;
	TWeakObjectPtr<ANeonTrafficCar> Rammed;

	TMap<ANeonTrafficCar*, FKnown> Known;
	TSet<ANeonTrafficCar*> Last;
	TMap<TPair<ANeonTrafficCar*, ANeonTrafficCar*>, double> Touching;
	int32 Frames = 0;
	int32 Slow = 0;
	double Milliseconds = 0;
	double Worst = 0;
	double Way = 0;
	double CarSeconds = 0;
	double CarSum = 0;
	double ParkedSum = 0;
	double StandingSum = 0;
	double FastestTurn = 0;
	float LongestStuck = 0;
	float LongestStanding = 0;
	int32 LastDriving = 0;
	int32 LastStanding = 0;
	int32 MostJammed = 0;
	int32 Overlaps = 0;
	int32 RedLights = 0;
	int32 Passed = 0;
	int32 Jumps = 0;
	int32 Twists = 0;
	int32 HardBrakes = 0;
	int32 Entered = 0;
	int32 Left = 0;
	int32 Seen = 0;
};

static FDelayedAutoRegisterHelper StartTrafficTest(EDelayedRegisterRunPhase::EndOfEngineInit, []
{
	FString Name;
	if (FParse::Value(FCommandLine::Get(), TEXT("NeonTrafficTest="), Name, false))
	{
		new FNeonTrafficTest(Name); // It ends with the game.
	}
});

#endif
