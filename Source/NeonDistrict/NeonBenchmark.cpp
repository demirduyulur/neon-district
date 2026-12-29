#include "NeonBenchmark.h"

#include "Camera/CameraComponent.h"
#include "Components/SplineComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonFrameRecorder.h"
#include "NeonGameMode.h"
#include "NeonInterface.h"
#include "NeonLoading.h"
#include "NeonPolice.h"
#include "NeonScreen.h"
#include "NeonSettings.h"
#include "PipelineStateCache.h"
#include "UnrealClient.h"

#include <cstdio>

// The route is measured in pieces of this length, in cm.
static constexpr double PieceLength = 25;

static FString GetShotsFolder()
{
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Shots"));
}

ANeonBenchmark::ANeonBenchmark()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bTickEvenWhenPaused = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Route = CreateDefaultSubobject<USplineComponent>(TEXT("Route"));
	Route->SetupAttachment(RootComponent);
	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(RootComponent);
	Camera->SetFieldOfView(80);
	Camera->SetConstraintAspectRatio(false);
}

void ANeonBenchmark::BeginPlay()
{
	Super::BeginPlay();

	MeasureLap();
	float Minutes = 0;
	const bool bTimed = FParse::Value(FCommandLine::Get(), TEXT("NeonMinutes="), Minutes);
	SecondsToRecord = bTimed ? Minutes * 60 : GetLapSeconds();
	FParse::Value(FCommandLine::Get(), TEXT("NeonShots="), Shots);

	// The crosswalk at the start of the route. Its lights decide when the lap begins.
	if (const UNeonCity* City = UNeonCity::Get(this))
	{
		double Nearest = 3000;
		for (const FNeonCrosswalk& Crosswalk : City->GetCrosswalks())
		{
			const FVector Middle = (Crosswalk.Corners[0] + Crosswalk.Corners[1] + Crosswalk.Corners[2] + Crosswalk.Corners[3]) / 4;
			const double Distance = FVector::Dist2D(Middle, GetPlace(0));
			if (Crosswalk.Group != INDEX_NONE && Distance < Nearest)
			{
				Nearest = Distance;
				WalkSignal = Crosswalk.Group;
			}
		}
	}

	// No menus, no police, and the player comes along unseen, because traffic and crowd stay near the player.
	if (UNeonInterface* Interface = UNeonInterface::Get(this))
	{
		Interface->CloseAll();
		Interface->SetHidden(true);
	}
	if (UNeonPolice* Police = UNeonPolice::Get(this))
	{
		Police->SetActive(false);
	}
	if (ANeonCharacter* Character = ANeonCharacter::Get(this))
	{
		Character->LeaveVehicle(true);
		Character->SetFrozen(true);
		Character->SetActorEnableCollision(false);
		Character->GetCharacterMovement()->DisableMovement();
	}
	APlayerController* Player = GetWorld()->GetFirstPlayerController();
	Player->SetPause(false);
	Player->SetViewTargetWithBlend(this);
	if (Player->GetPawn())
	{
		Player->GetPawn()->SetActorHiddenInGame(true);
	}
	MoveCamera(0);
}

void ANeonBenchmark::EndPlay(const EEndPlayReason::Type Reason)
{
	// Esc, Cmd+Q or a closed window. Tells the scripts why there is no result.
	if (Reason == EEndPlayReason::Quit)
	{
		std::printf("\nNEON_STOPPED\n");
		std::fflush(stdout);
	}
	Super::EndPlay(Reason);
}

void ANeonBenchmark::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	// Follows the clock, so the lap takes equally long at any frame rate.
	const double Now = FPlatformTime::Seconds();
	const UNeonLoading* Loading = UNeonLoading::Get(this);
	if (WarmUpStart == 0 || (Loading && !Loading->IsDone()))
	{
		WarmUpStart = Now;
	}
	if (StartTime == 0)
	{
		MoveCamera(0);
		if (!IsReadyToStart())
		{
			return;
		}
		StartTime = Now;
		GetGameInstance()->GetSubsystem<UNeonFrameRecorder>()->StartRecording();
	}
	const double Seconds = Now - StartTime;
	if (Seconds >= SecondsToRecord)
	{
		if (Shots > 0)
		{
			ReportShots();
		}
		else
		{
			Finish();
		}
		return;
	}
	MoveCamera(Seconds);

	// Evenly along the lap, the first one half a step in
	if (ShotsTaken < Shots && Seconds >= SecondsToRecord * (ShotsTaken + 0.5) / Shots)
	{
		TakeShot();
	}
}

bool ANeonBenchmark::IsReadyToStart() const
{
	const double Waited = FPlatformTime::Seconds() - WarmUpStart;
	const double WarmUp = GetDefault<UNeonSettings>()->WarmUpSeconds;
	if (Waited < WarmUp)
	{
		return false;
	}
	// People have to be on the crossing, so the green has begun but still lasts. Without a light, or if it never comes, it starts anyway.
	const UNeonCity* City = UNeonCity::Get(this);
	return !City || WalkSignal == INDEX_NONE || Waited > WarmUp + 100 || (City->GetLight(WalkSignal) == ENeonLight::Green && City->GetGreenLeft(WalkSignal) > 8);
}

int32 ANeonBenchmark::GetMinutesLeft() const
{
	const double SecondsLeft = SecondsToRecord - (StartTime > 0 ? FPlatformTime::Seconds() - StartTime : 0);
	return SecondsToRecord >= 120 ? FMath::CeilToInt(SecondsLeft / 60) : 0;
}

/** The speed changes smoothly from point to point, so the time to every piece of the route is added up once. */
void ANeonBenchmark::MeasureLap()
{
	const TArray<FNeonRoutePoint>& Points = GetDefault<UNeonSettings>()->Route;
	TArray<FVector> Places;
	for (const FNeonRoutePoint& Point : Points)
	{
		Places.Add(Point.At);
	}
	Route->SetSplinePoints(Places, ESplineCoordinateSpace::World);
	Route->SetClosedLoop(true);

	double Seconds = 0;
	ReachedAt = {0};
	for (double Along = PieceLength; Points.Num() > 0 && Along <= Route->GetSplineLength(); Along += PieceLength)
	{
		const float Key = Route->GetInputKeyValueAtDistanceAlongSpline(Along);
		const int32 From = FMath::FloorToInt(Key);
		const double Speed = FMath::Lerp(Points[From % Points.Num()].Speed, Points[(From + 1) % Points.Num()].Speed, FMath::SmoothStep(0.0f, 1.0f, Key - From));
		Seconds += PieceLength / FMath::Max(Speed, 50.0);
		ReachedAt.Add(Seconds);
	}
}

FVector ANeonBenchmark::GetPlace(double Seconds) const
{
	const double InLap = FMath::Fmod(Seconds, FMath::Max(GetLapSeconds(), 1.0));
	const int32 Piece = FMath::Clamp(Algo::UpperBound(ReachedAt, InLap) - 1, 0, FMath::Max(ReachedAt.Num() - 2, 0));
	const double Rest = ReachedAt.IsValidIndex(Piece + 1) ? (InLap - ReachedAt[Piece]) / (ReachedAt[Piece + 1] - ReachedAt[Piece]) : 0;
	return Route->GetLocationAtDistanceAlongSpline((Piece + Rest) * PieceLength, ESplineCoordinateSpace::World);
}

void ANeonBenchmark::MoveCamera(double Seconds)
{
	// Looks at where it will be soon, on average, so the view turns gently before a corner.
	const FVector Place = GetPlace(Seconds);
	FVector Ahead = FVector::ZeroVector;
	for (const double Later : {0.5, 0.8, 1.1, 1.4, 1.7})
	{
		Ahead += (GetPlace(Seconds + Later) - Place).GetSafeNormal();
	}
	Camera->SetWorldLocationAndRotation(Place, Ahead.IsNearlyZero(0.1) ? Camera->GetComponentRotation() : Ahead.Rotation());

	APawn* Pawn = GetWorld()->GetFirstPlayerController()->GetPawn();
	if (Pawn)
	{
		Pawn->SetActorLocationAndRotation(Place, FRotator(0, Camera->GetComponentRotation().Yaw, 0), false, nullptr, ETeleportType::TeleportPhysics);
	}
}

void ANeonBenchmark::TakeShot()
{
	++ShotsTaken;
	const FString Name = FString::Printf(TEXT("%s-%d.png"), *GetWorld()->GetAuthGameMode<ANeonGameMode>()->GetMode().Name, ShotsTaken);
	FScreenshotRequest::RequestScreenshot(GetShotsFolder() / Name, false, false);
}

void ANeonBenchmark::ReportShots()
{
	GetGameInstance()->GetSubsystem<UNeonFrameRecorder>()->StopRecording();
	// For Tools/shots.sh
	std::printf("\nNEON_SHOTS taken=%d folder=%s\n", ShotsTaken, TCHAR_TO_UTF8(*GetShotsFolder()));
	std::fflush(stdout);
	End(FString::Printf(TEXT("%d pictures saved"), ShotsTaken), true);
}

void ANeonBenchmark::Finish()
{
	const APlayerController* Player = GetWorld()->GetFirstPlayerController();
	const ANeonGameMode* GameMode = GetWorld()->GetAuthGameMode<ANeonGameMode>();
	const FNeonMode& Mode = GameMode->GetMode();
	const TArray<FNeonFrame> Frames = GetGameInstance()->GetSubsystem<UNeonFrameRecorder>()->StopRecording();

	double Seconds = 0;
	double GpuMs = 0;
	float PeakGB = 0;
	float FirstLapGB = 0;
	float LastLapGB = 0;
	TArray<float> FrameMs;
	FrameMs.Reserve(Frames.Num());
	FString Csv = TEXT("second,frame_ms,newest_gpu_ms,memory_gb\n");
	Csv.Reserve(Frames.Num() * 32);
	for (const FNeonFrame& Frame : Frames)
	{
		Seconds += Frame.FrameMs / 1000.0;
		GpuMs += Frame.GpuMs;
		PeakGB = FMath::Max(PeakGB, Frame.MemoryGB);
		if (Seconds <= GetLapSeconds())
		{
			FirstLapGB = FMath::Max(FirstLapGB, Frame.MemoryGB);
		}
		if (Seconds >= SecondsToRecord - GetLapSeconds())
		{
			LastLapGB = FMath::Max(LastLapGB, Frame.MemoryGB);
		}
		FrameMs.Add(Frame.FrameMs);
		Csv += FString::Printf(TEXT("%.3f,%.3f,%.3f,%.3f\n"), Seconds, Frame.FrameMs, Frame.GpuMs, Frame.MemoryGB);
	}
	const FNeonFrameStats Stats = GetNeonFrameStats(FrameMs.GetData(), FrameMs.Num());

	FIntPoint Size;
	float Percent = 0;
	const bool bPicture = GameMode->GetPicture(Size, Percent) && Player->GetViewTarget() == this;
	const bool bFps = Stats.LowFps >= Mode.MinLowFps;
	const float MemoryLimitGB = GetDefault<UNeonSettings>()->MemoryLimitGB;
	const bool bMemory = PeakGB > 0 && PeakGB < MemoryLimitGB;
	const bool bLevel = LastLapGB - FirstLapGB <= GetDefault<UNeonSettings>()->MemoryGrowthLimitGB;

	const FString Name = FString::Printf(TEXT("Benchmark-%s-%s.csv"), *Mode.Name, *FDateTime::Now().ToString(TEXT("%Y%m%d-%H%M%S")));
	FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / Name);
	if (!FFileHelper::SaveStringToFile(Csv, *Path))
	{
		Path = TEXT("none");
	}

	// For Tools/bench.sh. It uses printf because Shipping builds drop UE_LOG. The path comes last because it can contain spaces.
	std::printf("\nNEON_BENCHMARK mode=%s config=%s width=%d height=%d percent=%.1f screen_hz=%d shader_precaching=%s seconds=%.1f frames=%d average=%.1f average_target=%.0f low=%.1f low_limit=%.0f median_ms=%.2f worst_ms=%.1f gpu_ms=%.2f memory_first_lap_gb=%.3f memory_last_lap_gb=%.3f memory_gb=%.2f memory_limit_gb=%.0f fps_test=%s memory_test=%s leak_test=%s picture_test=%s csv=%s\n",
		TCHAR_TO_UTF8(*Mode.Name), TCHAR_TO_UTF8(UNeonFrameRecorder::GetBuildName()), Size.X, Size.Y, Percent, FNeonScreen::Read().Hz,
		PipelineStateCache::IsPSOPrecachingEnabled() ? "on" : "off", Seconds, Frames.Num(),
		Stats.AverageFps, Mode.TargetAverageFps, Stats.LowFps, Mode.MinLowFps, Stats.MedianMs, Stats.WorstMs, GpuMs / FMath::Max(Frames.Num(), 1),
		FirstLapGB, LastLapGB, PeakGB, MemoryLimitGB,
		bFps ? "pass" : "fail", bMemory ? "pass" : "fail", bLevel ? "pass" : "fail", bPicture ? "pass" : "fail", TCHAR_TO_UTF8(*Path));
	std::fflush(stdout);

	const bool bPassed = bFps && bMemory && bLevel && bPicture;
	const FString Summary = FString::Printf(TEXT("Benchmark %s: %.0f fps, 1%% low %.0f fps, worst %.1f ms, %.1f GB"), bPassed ? TEXT("PASS") : TEXT("FAIL"),
		Stats.AverageFps, Stats.LowFps, Stats.WorstMs, PeakGB);
	End(Summary, bPassed);
}

void ANeonBenchmark::End(const FString& Summary, bool bPassed)
{
	APlayerController* Player = GetWorld()->GetFirstPlayerController();
	Player->SetViewTargetWithBlend(Player->GetPawn());
	if (Player->GetPawn())
	{
		Player->GetPawn()->SetActorHiddenInGame(false);
	}
	if (ANeonCharacter* Character = ANeonCharacter::Get(this))
	{
		Character->SetActorEnableCollision(true);
		Character->GetCharacterMovement()->SetDefaultMovementMode();
		Character->SetFrozen(false);
		Character->MoveTo(FTransform(FRotator(0, Camera->GetComponentRotation().Yaw, 0), GetPlace(0)));
	}
	if (UNeonPolice* Police = UNeonPolice::Get(this))
	{
		Police->SetActive(true);
	}
	if (UNeonInterface* Interface = UNeonInterface::Get(this))
	{
		Interface->SetHidden(false);
	}
	GetWorld()->GetAuthGameMode<ANeonGameMode>()->OnBenchmarkDone(Summary, bPassed);
	Destroy();
}
