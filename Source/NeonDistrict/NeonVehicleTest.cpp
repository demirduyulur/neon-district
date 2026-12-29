#include "CoreMinimal.h"

#if !UE_BUILD_SHIPPING

#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/DelayedAutoRegister.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "NeonVehicle.h"

/**
 * Drives every kind of car over a flat place and writes down how it behaves. Start the game with
 *     -NeonDrive=REPORT.txt [-NeonDriveKinds=Kitsune+Taxi] -nullrhi -benchmark -UseFixedTimeStep -fps=60
 * on a map with a large flat floor at height 0. It ends the game when it's done.
 */
class FNeonVehicleTest
{
public:
	/** Runs before the actors of each picture. */
	void Tick(UWorld* World, ELevelTick, float DeltaSeconds)
	{
		if (!World || !World->IsGameWorld() || !World->HasBegunPlay() || DeltaSeconds <= 0 || bDone)
		{
			return;
		}
		if (ReportFile.IsEmpty())
		{
			Start();
		}
		if (!Car.IsValid())
		{
			if (!Kinds.IsValidIndex(KindIndex))
			{
				bDone = true;
				FFileHelper::SaveStringToFile(Report, *ReportFile);
				FPlatformMisc::RequestExit(false);
				return;
			}
			Car = ANeonVehicle::Spawn(World, Kinds[KindIndex], FTransform(FVector(0, 0, 12)));
			Write(FString::Printf(TEXT("\n%s, %.0f pictures a second"), *Car->GetKind().Title, 1 / DeltaSeconds));
			Step = 0;
			Begin();
		}
		Time += DeltaSeconds;
		if (RunStep(DeltaSeconds))
		{
			++Step;
			Begin();
			if (Step > 8)
			{
				Car->Destroy();
				Car = nullptr;
				++KindIndex;
			}
		}
	}

private:
	void Start()
	{
		FParse::Value(FCommandLine::Get(), TEXT("NeonDrive="), ReportFile);
		FString Wanted;
		FParse::Value(FCommandLine::Get(), TEXT("NeonDriveKinds="), Wanted);
		TArray<FString> Names;
		Wanted.ParseIntoArray(Names, TEXT("+"));
		for (const FNeonVehicleKind& Kind : ANeonVehicle::GetKinds())
		{
			if (Names.IsEmpty() || Names.Contains(Kind.Name.ToString()))
			{
				Kinds.Add(Kind.Name);
			}
		}
	}

	void Write(const FString& Line) { Report += Line + TEXT("\n"); }

	void Begin()
	{
		Time = 0;
		Most = 0;
		Least = 1e9;
		Marks[0] = Marks[1] = Marks[2] = -1;
		StartAt = Car->GetActorLocation();
		StartYaw = LastYaw = Car->GetActorRotation().Yaw;
		Turned = 0;
		Lean = 0;
		LowestUp = 1;
		TopSpeed = 0;
		Samples.Reset();
	}

	/** Starts the next test standing still, or rolling with a speed in km/h */
	void Launch(float Speed)
	{
		Car->SetActorTransform(FTransform(FVector(0, 0, 1)), false, nullptr, ETeleportType::TeleportPhysics);
		Car->GetBody()->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
		Car->GetBody()->SetPhysicsLinearVelocity(FVector(Speed / 0.036f, 0, 0));
		StartAt = Car->GetActorLocation();
		StartYaw = LastYaw = 0;
	}

	bool RunStep(float DeltaSeconds)
	{
		const float Speed = Car->GetSpeed();
		const FVector At = Car->GetActorLocation();
		const FRotator Turn = Car->GetActorRotation();
		const float Yaw = Turn.Yaw;
		Turned += FMath::FindDeltaAngleDegrees(LastYaw, Yaw);
		LastYaw = Yaw;
		LowestUp = FMath::Min(LowestUp, static_cast<float>(Car->GetActorUpVector().Z));
		TopSpeed = FMath::Max(TopSpeed, Speed);
		const FVector Along = Car->GetVelocity();
		const float Slide = Speed > 8 ? FMath::Abs(FMath::FindDeltaAngleDegrees(static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(Along.Y, Along.X))), Yaw)) : 0;

		switch (Step)
		{
		case 0: // Settle on the springs and stand still
			Car->SetControls(0, 0, 0, false);
			if (Time > 2.5f)
			{
				Most = FMath::Max(Most, static_cast<float>(At.Z));
				Least = FMath::Min(Least, static_cast<float>(At.Z));
				Lean = FMath::Max(Lean, FMath::Max(FMath::Abs(Turn.Pitch), FMath::Abs(Turn.Roll)));
			}
			if (Time > 5)
			{
				Write(FString::Printf(TEXT("  standing: height %.2f cm, moves %.3f cm, moved away %.2f cm, leans %.2f degrees, rpm share %.2f"),
					At.Z, Most - Least, FVector::Dist2D(At, StartAt), Lean, Car->GetRpmShare()));
				for (int32 Wheel = 0; Wheel < 4; ++Wheel)
				{
					const FWheelStatus& State = Car->GetMovement()->GetWheelState(Wheel);
					const UChaosVehicleWheel* Part = Car->GetMovement()->Wheels[Wheel];
					Write(FString::Printf(TEXT("  DEBUG wheel %d contact %d length %.2f force %.0f offset %.2f radius %.1f raise %.1f drop %.1f rate %.0f rest %s mass %.0f"), Wheel, State.bInContact, State.NormalizedSuspensionLength, State.SpringForce,
						Part->GetSuspensionOffset(), Part->WheelRadius, Part->SuspensionMaxRaise, Part->SuspensionMaxDrop, Part->SpringRate, *Car->GetMovement()->WheelSetups[Wheel].AdditionalOffset.ToString(), Car->GetBody()->GetMass()));
				}
				return true;
			}
			return false;

		case 1: // Full gas
		{
			Car->SetControls(1, 0, 0, false);
			const float Goals[3] = {60, 100, 150};
			for (int32 Index = 0; Index < 3; ++Index)
			{
				if (Marks[Index] < 0 && Speed >= Goals[Index])
				{
					Marks[Index] = Time;
				}
			}
			if (Samples.Num() < Time)
			{
				Samples.Add(FString::Printf(TEXT("%.0f"), Speed));
			}
			if (Time > 40)
			{
				Write(FString::Printf(TEXT("  0 to 60: %.2f s, 0 to 100: %.2f s, 0 to 150: %.2f s, top speed %.0f km/h, drifted sideways %.1f m, gear %d, rpm share %.2f"),
					Marks[0], Marks[1], Marks[2], TopSpeed, FMath::Abs(At.Y) / 100, Car->GetGear(), Car->GetRpmShare()));
				Write(TEXT("  speed each second: ") + FString::Join(Samples, TEXT(" ")));
				Launch(100);
				return true;
			}
			return false;
		}

		case 2: // Brake from 100 km/h
			Car->SetControls(0, 1, 0, false);
			if (Speed < 1 || Time > 15)
			{
				Write(FString::Printf(TEXT("  braking from 100: %.1f m in %.2f s"), FVector::Dist2D(At, StartAt) / 100, Time));
				return true;
			}
			return false;

		case 3: // At rest after braking: does it creep, shake or roll back?
			Car->SetControls(0, 0, 0, false);
			if (Time > 1)
			{
				Most = FMath::Max(Most, Speed);
			}
			if (Time > 3)
			{
				Write(FString::Printf(TEXT("  at rest after braking: fastest movement %.3f km/h"), Most));
				Launch(0);
				return true;
			}
			return false;

		case 4: // Smallest circle at walking speed
			Car->SetControls(Speed < 14 ? 0.35f : 0, Speed > 17 ? 0.4f : 0, 1, false);
			if (Time > 3 && Marks[0] < 0)
			{
				Marks[0] = Turned;
				StartAt = At;
			}
			if (Marks[0] >= 0)
			{
				Most = FMath::Max(Most, static_cast<float>(FVector::Dist2D(At, StartAt)));
			}
			if ((Marks[0] >= 0 && Turned - Marks[0] > 360) || Time > 40)
			{
				Write(FString::Printf(TEXT("  turning circle: %.1f m across"), Most / 100));
				Launch(70);
				return true;
			}
			return false;

		case 5: // Quick changes from left to right at 70 km/h, as in a chase
			Car->SetControls(Speed < 70 ? 0.8f : 0.2f, 0, FMath::Sin(Time * 3.4f) > 0 ? 1 : -1, false);
			Most = FMath::Max(Most, Slide);
			Lean = FMath::Max(Lean, FMath::Abs(Turn.Roll));
			if (Time > 8)
			{
				Write(FString::Printf(TEXT("  slalom at 70: leans up to %.1f degrees, slides up to %.0f degrees, lowest up %.2f, speed at the end %.0f"), Lean, Most, LowestUp, Speed));
				Launch(75);
				return true;
			}
			return false;

		case 6: // A handbrake turn at 75 km/h, then gas to catch the slide
			if (Time < 0.9f)
			{
				Car->SetControls(0.3f, 0, 1, true);
			}
			else
			{
				Car->SetControls(0.75f, 0, Time < 1.6f ? 0.3f : 0, false);
			}
			Most = FMath::Max(Most, Slide);
			if (Time > 1.6f && Marks[0] < 0 && Slide < 6)
			{
				Marks[0] = Time - 1.6f;
			}
			if (Time > 5)
			{
				Write(FString::Printf(TEXT("  handbrake turn at 75: slides up to %.0f degrees, turned %.0f degrees, straight again after %.2f s, lowest up %.2f, speed at the end %.0f"), Most, Turned, Marks[0], LowestUp, Speed));
				Launch(0);
				return true;
			}
			return false;

		case 7: // Drive backwards
			Car->SetControls(-1, 0, 0, false);
			if (Time > 5)
			{
				Write(FString::Printf(TEXT("  backwards: %.0f km/h after 5 s"), Car->GetForwardSpeed()));
				Car->SetActorTransform(FTransform(FRotator(0, 0, 170), FVector(0, 0, 200)), false, nullptr, ETeleportType::ResetPhysics);
				return true;
			}
			return false;

		default: // Thrown on its roof
			Car->SetControls(0, 0, 0, false);
			if (Car->GetActorUpVector().Z > 0.95f && Car->IsOnGround())
			{
				Write(FString::Printf(TEXT("  thrown on its roof: on its wheels again after %.1f s"), Time));
				return true;
			}
			if (Time > 12)
			{
				Write(TEXT("  thrown on its roof: STAYS THERE"));
				return true;
			}
			return false;
		}
	}

	TWeakObjectPtr<ANeonVehicle> Car;
	TArray<FName> Kinds;
	int32 KindIndex = 0;
	int32 Step = 0;
	bool bDone = false;
	FString ReportFile;
	FString Report;
	TArray<FString> Samples;
	FVector StartAt = FVector::ZeroVector;
	float Time = 0;
	float Marks[3] = {-1, -1, -1};
	float Most = 0;
	float Least = 0;
	float StartYaw = 0;
	float LastYaw = 0;
	float Turned = 0;
	float Lean = 0;
	float LowestUp = 1;
	float TopSpeed = 0;
};

static FDelayedAutoRegisterHelper GNeonVehicleTest(EDelayedRegisterRunPhase::EndOfEngineInit, []
{
	FString File;
	if (FParse::Value(FCommandLine::Get(), TEXT("NeonDrive="), File))
	{
		static FNeonVehicleTest Test;
		FWorldDelegates::OnWorldPreActorTick.AddRaw(&Test, &FNeonVehicleTest::Tick);
	}
});

#endif
