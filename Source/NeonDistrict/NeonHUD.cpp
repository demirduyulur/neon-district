#include "NeonHUD.h"

#include "Engine/Canvas.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "NeonGameMode.h"
#include "NeonSettings.h"

void ANeonHUD::DrawHUD()
{
	Super::DrawHUD();

	const float Scale = 1.5f * Canvas->ClipY / 1080;
	const float Margin = 12 * Scale;
	const ANeonGameMode* GameMode = GetWorld()->GetAuthGameMode<ANeonGameMode>();
	if (GameMode->IsBenchmarkRunning())
	{
		// Drawing the overlay costs time, so it stays out of the benchmark. A long flight only says why the game plays by itself.
		if (const int32 Minutes = GameMode->GetBenchmarkMinutesLeft())
		{
			DrawText(FString::Printf(TEXT("Benchmark, %d min left. Please leave the computer alone. Esc quits."), Minutes), FLinearColor::White, Margin, Margin, nullptr, Scale);
		}
		return;
	}
	if (!bShowOverlay)
	{
		return;
	}

	// Numbers that change every frame can't be read.
	const double Now = FPlatformTime::Seconds();
	if (Now >= NextRefresh)
	{
		const UNeonFrameRecorder* Recorder = GetGameInstance()->GetSubsystem<UNeonFrameRecorder>();
		Stats = Recorder->GetHistory().GetStats();
		Frame = Recorder->GetLastFrame();
		Screen = FNeonScreen::Read();
		bHasOtherMode = GameMode->HasOtherMode();
		NextRefresh = Now + 0.25;
	}

	const FNeonMode& Mode = GameMode->GetMode();
	const float MemoryLimitGB = GetDefault<UNeonSettings>()->MemoryLimitGB;
	FIntPoint Size;
	float Percent = 0;
	const bool bRightPicture = GameMode->GetPicture(Size, Percent);
	const int32 RenderWidth = FMath::RoundToInt(Size.X * Percent / 100);
	const int32 RenderHeight = FMath::RoundToInt(Size.Y * Percent / 100);

	struct FLine
	{
		FString Text;
		bool bGood;
	};
	TArray<FLine> Lines;
	Lines.Add({FString::Printf(TEXT("%s: %d x %d upscaled to %d x %d, %d Hz screen, %s build"), *Mode.Name, RenderWidth, RenderHeight, Size.X, Size.Y, Screen.Hz, UNeonFrameRecorder::GetBuildName()), bRightPicture});
	Lines.Add({FString::Printf(TEXT("%.0f fps, %.1f ms per frame, GPU %.1f ms"), Stats.AverageFps, 1000 / FMath::Max(Stats.AverageFps, 1.0), Frame.GpuMs), Stats.AverageFps >= Mode.TargetAverageFps});
	Lines.Add({FString::Printf(TEXT("1%% low %.0f fps, worst %.1f ms"), Stats.LowFps, Stats.WorstMs), Stats.LowFps >= Mode.MinLowFps});
	Lines.Add({FString::Printf(TEXT("Memory %.1f of %.0f GB"), Frame.MemoryGB, MemoryLimitGB), Frame.MemoryGB < MemoryLimitGB});
	if (!GameMode->GetBenchmarkSummary().IsEmpty())
	{
		Lines.Add({GameMode->GetBenchmarkSummary(), GameMode->HasBenchmarkPassed()});
	}
	Lines.Add({bHasOtherMode ? TEXT("O overlay   B benchmark   M screen mode   Esc quit") : TEXT("O overlay   B benchmark   Esc quit"), true});

	float BoxWidth = 0;
	float LineHeight = 0;
	for (const FLine& Line : Lines)
	{
		float Width = 0;
		GetTextSize(Line.Text, Width, LineHeight, nullptr, Scale);
		BoxWidth = FMath::Max(BoxWidth, Width);
	}

	DrawRect(FLinearColor(0, 0, 0, 0.6f), Margin, Margin, BoxWidth + 2 * Margin, LineHeight * Lines.Num() + 2 * Margin);
	float Y = 2 * Margin;
	for (const FLine& Line : Lines)
	{
		DrawText(Line.Text, Line.bGood ? FLinearColor::White : FLinearColor::Red, 2 * Margin, Y, nullptr, Scale);
		Y += LineHeight;
	}
}
