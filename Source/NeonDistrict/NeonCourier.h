#pragma once

#include "CoreMinimal.h"

/**
 * Small jobs in the open city: take a parcel at one of the phone booths and bring it somewhere in time.
 * Only one runs at a time, and never during a mission.
 */
class FNeonCourier
{
public:
	/** Called while no mission runs. */
	void Tick(UWorld& World, float DeltaTime);
	/** Ends the job and takes the markers away, for example because a mission begins. */
	void Stop(UWorld& World);
	bool IsBusy() const { return bBusy; }

private:
	struct FBooth
	{
		FName Id;
		FVector At = FVector::ZeroVector;
		int32 Use = 0;
	};

	void FindBooths(UWorld& World);
	void ShowBooths(UWorld& World);
	void HideBooths(UWorld& World);
	void Take(UWorld& World, const FVector& From);
	void Deliver(UWorld& World);

	TArray<FBooth> Booths;
	bool bShown = false;
	bool bBusy = false;
	/** Set by the key, done in the next frame */
	int32 Wanted = INDEX_NONE;
	FVector Goal = FVector::ZeroVector;
	int32 Pay = 0;
	/** Until the booths show up again */
	float Pause = 0;
	int32 Jobs = 0;
};
