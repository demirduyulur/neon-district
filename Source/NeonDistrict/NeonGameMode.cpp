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
#include "NeonScreen.h"
#include "NeonSettings.h"
#include "NeonUserSettings.h"
#include "UnrealClient.h"

static IConsoleVariable* GetScreenPercentage()
{
	return IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage"));
}

// The upscaler's size as a share of the window's. If it is below 100, Unreal stretches the picture afterwards.
static IConsoleVariable* GetStretchPercentage()
{
	return IConsoleManager::Get().FindConsoleVariable(TEXT("r.SecondaryScreenPercentage.GameViewport"));
}

static bool FitsScreen(const FNeonMode& Mode)
{
	const FNeonScreen Screen = FNeonScreen::Read();
	return Mode.Width <= Screen.Width && Mode.Height <= Screen.Height;
}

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
	FViewport::ViewportResizedEvent.AddUObject(this, &ANeonGameMode::OnViewportResized);

	bQuitAfterBenchmark = FParse::Param(FCommandLine::Get(), TEXT("NeonBenchmark"));
	if (!bQuitAfterBenchmark && !FitsScreen(GetMode()))
	{
		ModeIndex = 0; // The choice came from a larger screen.
	}
	if (bQuitAfterBenchmark)
	{
		StartBenchmark();
	}
	else
	{
		ApplyMode(false);
	}
}

const FNeonMode& ANeonGameMode::GetMode() const
{
	return GetDefault<UNeonSettings>()->Modes[ModeIndex];
}

int32 ANeonGameMode::FindNextMode() const
{
	const TArray<FNeonMode>& Modes = GetDefault<UNeonSettings>()->Modes;
	for (int32 Step = 1; Step < Modes.Num(); ++Step)
	{
		const int32 Next = (ModeIndex + Step) % Modes.Num();
		if (FitsScreen(Modes[Next]))
		{
			return Next;
		}
	}
	return ModeIndex;
}

void ANeonGameMode::NextMode()
{
	if (!IsBenchmarkRunning() && HasOtherMode())
	{
		ModeIndex = FindNextMode();
		ApplyMode(false);
	}
}

void ANeonGameMode::ApplyMode(bool bForBenchmark)
{
	UNeonUserSettings::Get()->ApplyMode(GetMode(), bForBenchmark);
	StretchPicture();
}

void ANeonGameMode::OnViewportResized(FViewport* Viewport, uint32 Unused)
{
	StretchPicture();
}

void ANeonGameMode::StretchPicture() const
{
	int32 Width = 0;
	int32 Height = 0;
	// While the game quits, the window can still change after the player is gone.
	if (const APlayerController* Player = GetWorld()->GetFirstPlayerController())
	{
		Player->GetViewportSize(Width, Height);
	}
	if (Width > 0 && Height > 0)
	{
		// By the number of pixels, so that wide and upright screens get as many as the mode promises
		const float Share = FMath::Sqrt(static_cast<float>(GetMode().Width * GetMode().Height) / (Width * Height));
		GetStretchPercentage()->Set(100 * FMath::Min(Share, 1.0f), ECVF_SetByCode);
	}
}

bool ANeonGameMode::GetPicture(FIntPoint& OutSize, float& OutPercent) const
{
	int32 Width = 0;
	int32 Height = 0;
	GetWorld()->GetFirstPlayerController()->GetViewportSize(Width, Height);
	const float Stretch = GetStretchPercentage()->GetFloat() / 100;
	OutSize = FIntPoint(FMath::RoundToInt(Width * Stretch), FMath::RoundToInt(Height * Stretch));
	OutPercent = GetScreenPercentage()->GetFloat();

	const FNeonMode& Mode = GetMode();
	return OutSize.X == Mode.Width && OutSize.Y == Mode.Height && FMath::IsNearlyEqual(OutPercent, Mode.ScreenPercentage, 0.1f);
}

void ANeonGameMode::StartBenchmark()
{
	if (!IsBenchmarkRunning())
	{
		ApplyMode(true);
		Benchmark = GetWorld()->SpawnActor<ANeonBenchmark>();
	}
}

bool ANeonGameMode::IsBenchmarkRunning() const
{
	return Benchmark.IsValid();
}

int32 ANeonGameMode::GetBenchmarkMinutesLeft() const
{
	return IsBenchmarkRunning() ? Benchmark->GetMinutesLeft() : 0;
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
		ApplyMode(false);
	}
}
