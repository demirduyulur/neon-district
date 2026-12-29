#pragma once

#include "CoreMinimal.h"
#include "NeonGame.h"
#include "Subsystems/WorldSubsystem.h"

#include "NeonLoading.generated.h"

class SWidget;

/**
 * Covers the screen at the start until the graphics card has all shaders and the first textures.
 * Without that, the first minutes would stutter. The first start after an update takes longest, because macOS keeps the finished shaders.
 */
UCLASS()
class UNeonLoading : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UNeonLoading* Get(const UObject* WorldContext);

	virtual void OnWorldBeginPlay(UWorld& World) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual bool IsTickableWhenPaused() const override { return true; }
	virtual TStatId GetStatId() const override;
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;

	/** From here on the player sees the game. */
	bool IsDone() const { return bDone; }
	FNeonEvent OnDone;

	/** 0 to 1 */
	float GetShare() const { return Share; }
	/** 1 while loading, then it fades to 0. */
	float GetCover() const { return Cover; }

private:
	void Finish();

	TSharedPtr<SWidget> Widget;
	double Started = 0;
	double LastTick = 0;
	double QuietSince = 0;
	uint32 MostRequests = 0;
	float Share = 0;
	float Cover = 0;
	bool bDone = true;
};
