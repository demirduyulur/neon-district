#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "NeonBenchmark.generated.h"

class UCameraComponent;
class USplineComponent;

/**
 * Takes the camera through the city on the route in UNeonSettings, records every frame, reports the result and removes itself.
 * It begins when people get green at the crossing, on foot and then as fast as a car, with the same traffic and crowd as in the game.
 * With -NeonMinutes=30 on the command line it keeps going round for that long.
 * With -NeonShots=8 it saves that many pictures along the lap instead. Saving them takes time, so it reports no numbers.
 */
UCLASS()
class ANeonBenchmark : public AActor
{
	GENERATED_BODY()

public:
	ANeonBenchmark();
	virtual void Tick(float DeltaSeconds) override;

	/** For laps of several minutes, otherwise 0. */
	int32 GetMinutesLeft() const;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	void MeasureLap();
	double GetLapSeconds() const { return ReachedAt.Num() > 0 ? ReachedAt.Last() : 0; }
	/** Where the camera is after so many seconds. Starts again after a lap. */
	FVector GetPlace(double Seconds) const;
	void MoveCamera(double Seconds);
	bool IsReadyToStart() const;
	void TakeShot();
	void ReportShots();
	void Finish();
	void End(const FString& Summary, bool bPassed);

	UPROPERTY()
	TObjectPtr<USplineComponent> Route;

	UPROPERTY()
	TObjectPtr<UCameraComponent> Camera;

	/** Seconds into the lap at which the camera reaches each piece of the route */
	TArray<double> ReachedAt;
	double SecondsToRecord = 0;
	double WarmUpStart = 0;
	double StartTime = 0;
	int32 WalkSignal = INDEX_NONE;
	int32 Shots = 0;
	int32 ShotsTaken = 0;
};
