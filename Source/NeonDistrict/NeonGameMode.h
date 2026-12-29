#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"

#include "NeonGameMode.generated.h"

class ANeonBenchmark;
struct FNeonMode;

/** Runs the screen modes and the benchmark. */
UCLASS()
class ANeonGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	ANeonGameMode();

	/** The command line can pick a mode with -NeonMode=4K and run one benchmark with -NeonBenchmark. */
	virtual void StartPlay() override;

	const FNeonMode& GetMode() const;
	void NextMode();

	/** Reads what is really on screen. False if that isn't what the mode asked for. */
	bool GetPicture(FIntPoint& OutSize, float& OutPercent) const;

	void StartBenchmark();
	bool IsBenchmarkRunning() const;
	void OnBenchmarkDone(const FString& Summary, bool bPassed);

	/** One line about the last benchmark, or empty. */
	const FString& GetBenchmarkSummary() const { return BenchmarkSummary; }
	bool HasBenchmarkPassed() const { return bBenchmarkPassed; }

private:
	int32 ModeIndex = 0;
	TWeakObjectPtr<ANeonBenchmark> Benchmark;
	FString BenchmarkSummary;
	bool bBenchmarkPassed = false;
	bool bQuitAfterBenchmark = false;
};
