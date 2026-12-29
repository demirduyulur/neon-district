#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "NeonBenchmark.generated.h"

class UCameraComponent;
class USplineComponent;

/**
 * Flies one lap of the route in UNeonSettings, records every frame, reports the result and removes itself.
 * With -NeonMinutes=30 on the command line it keeps flying for that long.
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

private:
	void MoveCamera(double Distance);
	void Finish();

	UPROPERTY()
	TObjectPtr<USplineComponent> Route;

	UPROPERTY()
	TObjectPtr<UCameraComponent> Camera;

	double SecondsToRecord = 0;
	double StartTime = 0;
};
