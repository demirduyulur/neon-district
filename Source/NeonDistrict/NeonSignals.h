#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "NeonSignals.generated.h"

class UAudioComponent;
class UInstancedStaticMeshComponent;

/** All traffic lights of the city, for cars and for people */
UCLASS()
class ANeonSignals : public AActor
{
	GENERATED_BODY()

public:
	ANeonSignals();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;

private:
	struct FHead
	{
		int32 Group = INDEX_NONE;
		int32 Instance = 0;
		bool bForPeople = false;
		/** The lamps that are on now: bit 0 red, 1 yellow, 2 green */
		uint8 Lamps = 255;
		FVector At = FVector::ZeroVector;
	};

	/** The crossing sings near the player while people may walk. */
	void PlayMelody();

	UPROPERTY()
	TObjectPtr<UInstancedStaticMeshComponent> CarHeads;

	UPROPERTY()
	TObjectPtr<UInstancedStaticMeshComponent> WalkHeads;

	TArray<FHead> Heads;
	TWeakObjectPtr<UAudioComponent> Melody;
	int32 MelodyHead = INDEX_NONE;
};
