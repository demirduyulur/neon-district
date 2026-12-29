#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"

#include "NeonGameMode.generated.h"

class ANeonBenchmark;
class ANeonCameraManager;
class ANeonCharacter;
class ANeonVehicle;
class FViewport;
class UNeonSave;
struct FNeonMode;

/**
 * The way through the game: start screen, playing, coming back after being caught, saving.
 * It also runs the screen modes and the benchmark.
 *
 * Command line: -NeonBenchmark runs one benchmark, -NeonViews takes pictures, -NeonStart skips the start screen and never
 * saves by itself, -NeonMode=1080p picks a screen mode.
 */
UCLASS()
class ANeonGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	ANeonGameMode();

	virtual void StartPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	// The way through the game

	/** The start screen over a slow flight above the crossing. Everything goes back to its beginning behind it. */
	void OpenTitle();
	/** Forgets all progress and starts next to the fox statue. */
	void StartNewGame();
	/** Goes on where the player saved last. Without a save file it starts a new game. */
	void ContinueGame();
	/** From the start screen or the map straight into a mission */
	void StartMission(FName Mission);
	bool IsAtTitle() const { return bAtTitle; }
	/** Caught or down: the screen gets dark and the player wakes up somewhere else. */
	bool IsComingBack() const { return ComeBackIn >= 0; }

	// Screen modes and benchmark

	const FNeonMode& GetMode() const;
	void NextMode();

	/** False if this screen is too small for every other mode. */
	bool HasOtherMode() const { return FindNextMode() != ModeIndex; }

	/** Reads the size that the upscaler delivers and the share it starts from. False if that isn't what the mode asked for. */
	bool GetPicture(FIntPoint& OutSize, float& OutPercent) const;

	void StartBenchmark();
	bool IsBenchmarkRunning() const;
	int32 GetBenchmarkMinutesLeft() const;
	void OnBenchmarkDone(const FString& Summary, bool bPassed);

	/** One line about the last benchmark, or empty. */
	const FString& GetBenchmarkSummary() const { return BenchmarkSummary; }
	bool HasBenchmarkPassed() const { return bBenchmarkPassed; }

protected:
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	ANeonCharacter* GetPlayer() const;
	ANeonCameraManager* GetCamera() const;
	/** A named place where somebody can stand, looking towards the crossing */
	FTransform GetPlace(FName Name) const;

	/** Hands the city over to the player. */
	void BeginPlaying(const FTransform& Where);
	void LeaveTitle();
	void ParkCars();
	ANeonVehicle* Park(FName Kind, const FTransform& Where, const FLinearColor* Paint = nullptr);
	void WatchPlayer();
	void OnPlayerDown();
	void OnPlayerBusted();
	void StartComingBack(const TCHAR* Title, const TCHAR* Text);
	void UpdateComingBack(float DeltaSeconds);
	void UpdateSaving(float DeltaSeconds);
	bool CanSave() const;
	void FillSave(UNeonSave& Save);
	void UpdateSound(float DeltaSeconds);
	void HidePlayerForPictures();

	int32 FindNextMode() const;
	void ApplyMode(bool bForBenchmark);
	void OnViewportResized(FViewport* Viewport, uint32 Unused);
	void StretchPicture() const;

	bool bAtTitle = false;
	bool bTakesPictures = false;
	bool bSavesAlone = true;
	float SinceSave = 0;
	/** Seconds until the player is back, or below 0 */
	float ComeBackIn = -1;
	/** Seconds since a mission failed without anybody asking what to do now */
	float FailedFor = 0;
	float CrowdShare = 0;
	float NextCrowdCount = 0;
	TWeakObjectPtr<ANeonCharacter> Watched;
	/** Cars that wait for the player */
	TArray<TWeakObjectPtr<ANeonVehicle>> ParkedCars;

	int32 ModeIndex = 0;
	TWeakObjectPtr<ANeonBenchmark> Benchmark;
	FString BenchmarkSummary;
	bool bBenchmarkPassed = false;
	bool bQuitAfterBenchmark = false;
};
