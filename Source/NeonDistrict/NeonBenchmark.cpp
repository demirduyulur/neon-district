#include "NeonBenchmark.h"

#include "Camera/CameraComponent.h"
#include "Components/SplineComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "NeonFrameRecorder.h"
#include "NeonGameMode.h"
#include "NeonScreen.h"
#include "NeonSettings.h"
#include "PipelineStateCache.h"
#include "UnrealClient.h"

#include <cstdio>

static FString GetShotsFolder()
{
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Shots"));
}

ANeonBenchmark::ANeonBenchmark()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Route = CreateDefaultSubobject<USplineComponent>(TEXT("Route"));
	Route->SetupAttachment(RootComponent);
	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(RootComponent);
}

void ANeonBenchmark::BeginPlay()
{
	Super::BeginPlay();

	const UNeonSettings* Settings = GetDefault<UNeonSettings>();
	Route->SetSplinePoints(Settings->Route, ESplineCoordinateSpace::World);
	Route->SetClosedLoop(true);

	float Minutes = 0;
	const bool bTimed = FParse::Value(FCommandLine::Get(), TEXT("NeonMinutes="), Minutes);
	SecondsToRecord = bTimed ? Minutes * 60 : GetLapSeconds();
	FParse::Value(FCommandLine::Get(), TEXT("NeonShots="), Shots);

	MoveCamera(0);
	APlayerController* Player = GetWorld()->GetFirstPlayerController();
	Player->SetViewTargetWithBlend(this);
	Player->GetPawn()->SetActorHiddenInGame(true); // Seen from outside, the player is a gray ball.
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

	// Follows the clock, so the flight takes equally long at any frame rate.
	const UNeonSettings* Settings = GetDefault<UNeonSettings>();
	const double Now = FPlatformTime::Seconds();
	if (StartTime == 0)
	{
		StartTime = Now;
	}
	const double Seconds = Now - StartTime - Settings->WarmUpSeconds;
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
	}
	else if (Seconds >= 0)
	{
		UNeonFrameRecorder* Recorder = GetGameInstance()->GetSubsystem<UNeonFrameRecorder>();
		if (!Recorder->IsRecording())
		{
			Recorder->StartRecording();
		}
		MoveCamera(Seconds * Settings->RouteSpeed);

		// Evenly along the lap, the first one half a step in
		if (ShotsTaken < Shots && Seconds >= SecondsToRecord * (ShotsTaken + 0.5) / Shots)
		{
			TakeShot();
		}
	}
}

int32 ANeonBenchmark::GetMinutesLeft() const
{
	const double SecondsLeft = StartTime + GetDefault<UNeonSettings>()->WarmUpSeconds + SecondsToRecord - FPlatformTime::Seconds();
	return SecondsToRecord >= 120 ? FMath::CeilToInt(SecondsLeft / 60) : 0;
}

double ANeonBenchmark::GetLapSeconds() const
{
	return Route->GetSplineLength() / GetDefault<UNeonSettings>()->RouteSpeed;
}

void ANeonBenchmark::MoveCamera(double Distance)
{
	const float InLap = static_cast<float>(FMath::Fmod(Distance, static_cast<double>(Route->GetSplineLength())));
	Camera->SetWorldLocationAndRotation(Route->GetLocationAtDistanceAlongSpline(InLap, ESplineCoordinateSpace::World),
		Route->GetRotationAtDistanceAlongSpline(InLap, ESplineCoordinateSpace::World));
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
	Player->GetPawn()->SetActorHiddenInGame(false);
	GetWorld()->GetAuthGameMode<ANeonGameMode>()->OnBenchmarkDone(Summary, bPassed);
	Destroy();
}
