#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "NeonScene.generated.h"

/** Who says what. */
struct FNeonLine
{
	FString Speaker;
	FString Text;
};

/** One camera move of a scene. */
struct FNeonShot
{
	/** The camera goes from here to there. */
	FVector From = FVector::ZeroVector;
	FVector To = FVector::ZeroVector;
	/** It looks from this point to that one. */
	FVector LookFrom = FVector::ZeroVector;
	FVector LookTo = FVector::ZeroVector;
	/** If set, the four points are measured from this actor and turn with it. */
	TWeakObjectPtr<const AActor> Anchor;
	/** Lines can make it longer. */
	float Seconds = 3;
	/** Field of view at the start and at the end */
	float ViewFrom = 55;
	float ViewTo = 55;
	TArray<FNeonLine> Lines;
	/** Happens when the shot begins, also if the player skips the scene. */
	TFunction<void()> OnStart;
};

/**
 * Plays camera moves with dialog between black bars while the player stands still. The key that opens doors skips it.
 * Whoever starts it gets a call at the end, and can destroy it before without one.
 */
UCLASS(NotPlaceable, Transient)
class ANeonScene : public AActor
{
	GENERATED_BODY()

public:
	ANeonScene();

	static ANeonScene* Play(UWorld& World, TArray<FNeonShot>&& Shots, TFunction<void()>&& OnDone);
	void Skip();
	/** For tests: which shot runs, and how much of it is over (0 to 1) */
	int32 GetShot() const { return Current; }
	float GetShare() const { return ShotSeconds > 0 ? Seconds / ShotSeconds : 1; }

	virtual void Tick(float DeltaSeconds) override;
	virtual void CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	void StartShot();
	void Finish();
	/** Camera and look point of the current shot, Share is 0 at its start and 1 at its end. */
	void GetPose(float Share, FVector& OutCamera, FVector& OutLook) const;

	TArray<FNeonShot> Shots;
	TFunction<void()> OnDone;
	int32 Current = 0;
	float Seconds = 0;
	float ShotSeconds = 0;
	float TotalSeconds = 0;
	/** Walls are in the way: the camera stays this share of its distance from the look point. */
	float Reach = 1;
	FTransform AnchorPlace;
	bool bAnchored = false;
	bool bOver = false;
};

/** What the player sees through the viewfinder: from the eyes, in the direction of the mouse. */
UCLASS(NotPlaceable, Transient)
class ANeonViewfinder : public AActor
{
	GENERATED_BODY()

public:
	ANeonViewfinder();
	virtual void CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult) override;

	float FieldOfView = 28;
};
