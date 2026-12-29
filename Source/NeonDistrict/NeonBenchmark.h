#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "NeonBenchmark.generated.h"

class UCameraComponent;
class USplineComponent;

/**
 * Flies one lap of the route in UNeonSettings, records every frame, reports the result and removes itself.
 * With -NeonMinutes=30 on the command line it keeps flying for that long.
 * With -NeonShots=8 it saves that many pictures along the lap instead. Saving them takes time, so it reports no numbers.
 */
UCLASS()
class ANeonBenchmark : public AActor
{
	GENERATED_BODY()

public:
	ANeonBenchmark();
	virtual void Tick(float DeltaSeconds) override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	void MoveCamera(double Distance);
	void TakeShot();
	void ReportShots();
	void Finish();
	void End(const FString& Summary, bool bPassed);

	UPROPERTY()
	TObjectPtr<USplineComponent> Route;

	UPROPERTY()
	TObjectPtr<UCameraComponent> Camera;

	double SecondsToRecord = 0;
	double StartTime = 0;
	int32 Shots = 0;
	int32 ShotsTaken = 0;
};
