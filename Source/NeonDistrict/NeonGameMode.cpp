#include "NeonGameMode.h"

#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "NeonBenchmark.h"
#include "NeonHUD.h"
#include "NeonPlayerController.h"
#include "NeonSettings.h"
#include "NeonUserSettings.h"

ANeonGameMode::ANeonGameMode()
{
	HUDClass = ANeonHUD::StaticClass();
	PlayerControllerClass = ANeonPlayerController::StaticClass();
}

void ANeonGameMode::StartPlay()
{
	Super::StartPlay();

	FString Name = UNeonUserSettings::Get()->Mode;
	FParse::Value(FCommandLine::Get(), TEXT("NeonMode="), Name);
	const int32 Found = GetDefault<UNeonSettings>()->Modes.IndexOfByPredicate([&Name](const FNeonMode& Mode) { return Mode.Name == Name; });
	ModeIndex = FMath::Max(Found, 0);

	bQuitAfterBenchmark = FParse::Param(FCommandLine::Get(), TEXT("NeonBenchmark"));
	if (bQuitAfterBenchmark)
	{
		StartBenchmark();
	}
	else
	{
		UNeonUserSettings::Get()->ApplyMode(GetMode(), false);
	}
}

const FNeonMode& ANeonGameMode::GetMode() const
{
	return GetDefault<UNeonSettings>()->Modes[ModeIndex];
}

void ANeonGameMode::NextMode()
{
	if (!IsBenchmarkRunning())
	{
		ModeIndex = (ModeIndex + 1) % GetDefault<UNeonSettings>()->Modes.Num();
		UNeonUserSettings::Get()->ApplyMode(GetMode(), false);
	}
}

bool ANeonGameMode::GetPicture(FIntPoint& OutSize, float& OutPercent) const
{
	GetWorld()->GetFirstPlayerController()->GetViewportSize(OutSize.X, OutSize.Y);
	const float Primary = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage"))->GetFloat();
	const float Secondary = IConsoleManager::Get().FindConsoleVariable(TEXT("r.SecondaryScreenPercentage.GameViewport"))->GetFloat();
	OutPercent = Primary * Secondary / 100;

	const FNeonMode& Mode = GetMode();
	return OutSize.X == Mode.Width && OutSize.Y == Mode.Height && FMath::IsNearlyEqual(OutPercent, Mode.ScreenPercentage, 0.1f);
}

void ANeonGameMode::StartBenchmark()
{
	if (!IsBenchmarkRunning())
	{
		UNeonUserSettings::Get()->ApplyMode(GetMode(), true);
		Benchmark = GetWorld()->SpawnActor<ANeonBenchmark>();
	}
}

bool ANeonGameMode::IsBenchmarkRunning() const
{
	return Benchmark.IsValid();
}

void ANeonGameMode::OnBenchmarkDone(const FString& Summary, bool bPassed)
{
	BenchmarkSummary = Summary;
	bBenchmarkPassed = bPassed;
	if (bQuitAfterBenchmark)
	{
		UKismetSystemLibrary::QuitGame(this, GetWorld()->GetFirstPlayerController(), EQuitPreference::Quit, false);
	}
	else
	{
		UNeonUserSettings::Get()->ApplyMode(GetMode(), false);
	}
}
