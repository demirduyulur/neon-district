#pragma once

#include "Animation/AnimInstance.h"
#include "CoreMinimal.h"

#include "NeonAnimInstance.generated.h"

/** What people do while they stand. Umbrella and Phone also work while walking. */
UENUM(BlueprintType)
enum class ENeonPose : uint8
{
	Stand,
	Wait,
	Phone,
	Umbrella,
	Talk,
	Listen,
	/** In a car: hands on the wheel. */
	Sit,
	Crouch,
	Work,
	Picture,
	Dance,
	Laugh,
	Angry,
	Count UMETA(Hidden)
};

/**
 * Moves a person without any animation graph. Whoever moves the person calls SetSpeed every frame, turning is measured from the component.
 * UNeonLooks::Dress sets it up. The work happens in NeonAnimInstance.cpp on worker threads.
 */
UCLASS(Transient)
class UNeonAnimInstance : public UAnimInstance
{
	GENERATED_BODY()

public:
	UNeonAnimInstance();

	/** Speed over the ground in cm per second. */
	UFUNCTION(BlueprintCallable, Category = "Neon")
	void SetSpeed(float CmPerSecond) { Speed = CmPerSecond; }

	UFUNCTION(BlueprintCallable, Category = "Neon")
	void SetPose(ENeonPose NewPose);

	UFUNCTION(BlueprintPure, Category = "Neon")
	ENeonPose GetPose() const { return Pose; }

	/**
	 * One short move: KnockDoor, Take, Wave, Work, Shrug, TryDoor, Stumble. While walking only the upper body does it.
	 * Rate makes it faster. False if there is no such move.
	 */
	UFUNCTION(BlueprintCallable, Category = "Neon")
	bool PlayOnce(FName Move, float Rate = 1);

	/** Ends a short move early. */
	UFUNCTION(BlueprintCallable, Category = "Neon")
	void StopOnce();

	UFUNCTION(BlueprintPure, Category = "Neon")
	bool IsPlayingOnce() const { return bPlayingOnce; }

	/** Turns the head. Degrees from straight ahead, right and up are positive. */
	UFUNCTION(BlueprintCallable, Category = "Neon")
	void SetLookAt(float Yaw, float Pitch) { Look = FVector2f(Yaw, Pitch); }

	/** The same for a point in the world. */
	UFUNCTION(BlueprintCallable, Category = "Neon")
	void LookAtPoint(const FVector& Point);

	/** Where a driver's hands are, in the space of the component. */
	UFUNCTION(BlueprintCallable, Category = "Neon")
	void SetWheel(const FVector& Left, const FVector& Right) { LeftHand = Left; RightHand = Right; }

	/** Called by UNeonLooks. Walk is the usual walk of this person. */
	void SetPerson(bool bNewFemale, FName NewWalk, int32 NewSeed);

protected:
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;

private:
	friend struct FNeonAnimProxy;

	float Speed = 0;
	ENeonPose Pose = ENeonPose::Stand;
	FVector2f Look = FVector2f::ZeroVector;
	FVector LeftHand = FVector(42, -17, 92);
	FVector RightHand = FVector(42, 17, 92);
	bool bFemale = false;
	FName Walk;
	int32 Seed = 0;

	/** Goes to the worker thread with the next update. */
	FName Once;
	float OnceRate = 1;
	bool bOnceChanged = false;
	bool bPlayingOnce = false;
};
