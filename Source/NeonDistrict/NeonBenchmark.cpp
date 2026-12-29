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
#include "NeonSettings.h"

#include <cstdio>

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
	SecondsToRecord = bTimed ? Minutes * 60 : Route->GetSplineLength() / Settings->RouteSpeed;

	MoveCamera(0);
	GetWorld()->GetFirstPlayerController()->SetViewTargetWithBlend(this);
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
		Finish();
	}
	else if (Seconds >= 0)
	{
		UNeonFrameRecorder* Recorder = GetGameInstance()->GetSubsystem<UNeonFrameRecorder>();
		if (!Recorder->IsRecording())
		{
			Recorder->StartRecording();
		}
		MoveCamera(Seconds * Settings->RouteSpeed);
	}
}

void ANeonBenchmark::MoveCamera(double Distance)
{
	const float InLap = static_cast<float>(FMath::Fmod(Distance, static_cast<double>(Route->GetSplineLength())));
	Camera->SetWorldLocationAndRotation(Route->GetLocationAtDistanceAlongSpline(InLap, ESplineCoordinateSpace::World),
		Route->GetRotationAtDistanceAlongSpline(InLap, ESplineCoordinateSpace::World));
}

void ANeonBenchmark::Finish()
{
	APlayerController* Player = GetWorld()->GetFirstPlayerController();
	ANeonGameMode* GameMode = GetWorld()->GetAuthGameMode<ANeonGameMode>();
	const FNeonMode& Mode = GameMode->GetMode();
	const TArray<FNeonFrame> Frames = GetGameInstance()->GetSubsystem<UNeonFrameRecorder>()->StopRecording();

	double Seconds = 0;
	double GpuMs = 0;
	float PeakGB = 0;
	TArray<float> FrameMs;
	FrameMs.Reserve(Frames.Num());
	FString Csv = TEXT("second,frame_ms,gpu_ms,memory_gb\n");
	Csv.Reserve(Frames.Num() * 32);
	for (const FNeonFrame& Frame : Frames)
	{
		Seconds += Frame.FrameMs / 1000.0;
		GpuMs += Frame.GpuMs;
		PeakGB = FMath::Max(PeakGB, Frame.MemoryGB);
		FrameMs.Add(Frame.FrameMs);
		Csv += FString::Printf(TEXT("%.3f,%.3f,%.3f,%.3f\n"), Seconds, Frame.FrameMs, Frame.GpuMs, Frame.MemoryGB);
	}
	const float FirstGB = Frames.Num() > 0 ? Frames[0].MemoryGB : 0;
	const FNeonFrameStats Stats = GetNeonFrameStats(FrameMs.GetData(), FrameMs.Num());

	FIntPoint Size;
	float Percent = 0;
	const bool bPicture = GameMode->GetPicture(Size, Percent) && Player->GetViewTarget() == this;
	const bool bFps = Stats.LowFps >= Mode.MinLowFps;
	const float MemoryLimitGB = GetDefault<UNeonSettings>()->MemoryLimitGB;
	const bool bMemory = PeakGB > 0 && PeakGB < MemoryLimitGB;

	const FString Name = FString::Printf(TEXT("Benchmark-%s-%s.csv"), *Mode.Name, *FDateTime::Now().ToString(TEXT("%Y%m%d-%H%M%S")));
	FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / Name);
	if (!FFileHelper::SaveStringToFile(Csv, *Path))
	{
		Path = TEXT("none");
	}

	// For Tools/bench.sh. It uses printf because Shipping builds drop UE_LOG. The path comes last because it can contain spaces.
	std::printf("\nNEON_BENCHMARK mode=%s config=%s width=%d height=%d percent=%.1f seconds=%.1f frames=%d average=%.1f average_target=%.0f low=%.1f low_limit=%.0f median_ms=%.2f worst_ms=%.1f gpu_ms=%.2f memory_start_gb=%.2f memory_gb=%.2f memory_limit_gb=%.0f fps_test=%s memory_test=%s picture_test=%s csv=%s\n",
		TCHAR_TO_UTF8(*Mode.Name), TCHAR_TO_UTF8(UNeonFrameRecorder::GetBuildName()), Size.X, Size.Y, Percent, Seconds, Frames.Num(),
		Stats.AverageFps, Mode.TargetAverageFps, Stats.LowFps, Mode.MinLowFps, Stats.MedianMs, Stats.WorstMs, GpuMs / FMath::Max(Frames.Num(), 1),
		FirstGB, PeakGB, MemoryLimitGB,
		bFps ? "pass" : "fail", bMemory ? "pass" : "fail", bPicture ? "pass" : "fail", TCHAR_TO_UTF8(*Path));
	std::fflush(stdout);

	const bool bPassed = bFps && bMemory && bPicture;
	const FString Summary = FString::Printf(TEXT("Benchmark %s: %.0f fps, 1%% low %.0f fps, worst %.1f ms, %.1f GB"), bPassed ? TEXT("PASS") : TEXT("FAIL"),
		Stats.AverageFps, Stats.LowFps, Stats.WorstMs, PeakGB);
	Player->SetViewTargetWithBlend(Player->GetPawn());
	GameMode->OnBenchmarkDone(Summary, bPassed);
	Destroy();
}
