#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"

#include "NeonInteractions.generated.h"

/** Something the player can do at a place, with one key. */
struct FNeonInteraction
{
	/** What the screen says, for example "Open the power box". */
	FString Prompt;
	FVector At = FVector::ZeroVector;
	/** If set, the place follows it. */
	TWeakObjectPtr<const AActor> Actor;
	/** How near the player has to be, in cm. */
	float Radius = 180;
	/** 0 acts at once, otherwise the player holds the key this long. */
	float HoldSeconds = 0;
	/** Also while sitting in a car. */
	bool bFromCar = false;
	/** Optional: hides the prompt while it returns false. */
	TFunction<bool()> IsPossible;
	/** While the player holds the key, for example to play a sound. Optional. */
	TFunction<void()> OnStart;
	TFunction<void()> OnDone;

	FVector GetPlace() const { return Actor.IsValid() ? Actor->GetActorLocation() : At; }
};

/** All things the player can use. Missions add and remove theirs, the player asks for the best one. */
UCLASS()
class UNeonInteractions : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	static UNeonInteractions* Get(const UObject* WorldContext);

	/** Returns a number to remove it with. */
	int32 Add(const FNeonInteraction& Interaction);
	void Remove(int32& Id);

	/** The nearest one that is possible here and roughly in view, or 0. */
	int32 FindBest(const FVector& At, const FVector& Look, bool bInCar) const;
	const FNeonInteraction* Find(int32 Id) const { return Items.Find(Id); }

private:
	TMap<int32, FNeonInteraction> Items;
	int32 LastId = 0;
};
