#pragma once

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"

#include "NeonGuard.generated.h"

class ANeonCharacter;
class ANeonPedestrian;
class USpotLightComponent;

enum class ENeonGuardMode : uint8
{
	/** The mission moves the person. */
	Rest,
	/** Walks along a route and back, always at the same times. */
	Patrol,
	/** Goes where it heard or saw something and looks around. */
	Search,
	/** Runs after the player. */
	Hunt
};

/**
 * Lets a person of the crowd look for the player and run after them: guards with flashlights and the men in black suits.
 * What they notice fills Suspicion. At 1 they are sure, call OnAlarm and hunt.
 */
UCLASS(Transient)
class UNeonGuard : public UActorComponent
{
	GENERATED_BODY()

public:
	UNeonGuard();

	/** Turns a person into a guard. With a lamp, a guard sees only what it shines on while the power is out. */
	static UNeonGuard* Make(ANeonPedestrian* Person, bool bLamp);
	ANeonPedestrian* GetPerson() const;

	void Rest();
	/** There and back once in every Period seconds, with a pause at both ends. The same clock for everybody lets the player learn the rhythm. */
	void Patrol(const TArray<FVector>& NewRoute, float NewPeriod, float NewOffset = 0);
	/** Afterwards the guard goes back to its patrol, or rests if it has none. */
	void Search(const FVector& At, float Speed = 230, float Seconds = 9);
	void Hunt();

	ENeonGuardMode GetMode() const { return Mode; }
	/** 0 to 1 */
	float GetSuspicion() const { return Suspicion; }
	bool SeesPlayer() const { return bSees; }
	bool IsDown() const;
	/** Middle of the body, for markers and distances */
	FVector GetPlace() const;
	double GetDistanceToPlayer() const;

	/** Notices the player at all */
	bool bWatches = true;
	/** The power is out: only lamps show anything. */
	bool bDark = false;
	/** How well this one sees, 1 is normal. */
	float Senses = 1;
	/** cm per second while hunting */
	float RunSpeed = 470;
	/** Hunting ends after this long without seeing the player. */
	float GiveUpSeconds = 8;
	/** Damage of one blow. 0 only runs after the player. */
	float Blow = 0.2f;
	TFunction<void()> OnAlarm;
	TFunction<void()> OnBlow;
	/** The player got away. */
	TFunction<void()> OnLost;

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	void Sense(float DeltaTime);
	bool IsInSight(const ANeonCharacter& Player, float& OutClearness) const;
	void TickPatrol();
	void TickSearch(float DeltaTime);
	void TickHunt(float DeltaTime);
	void Go(const FVector& To, float Speed);
	void Stand();
	void LookAround(const FVector& Middle);
	/** Straight to the player, or along the way the player took if a wall is between them. */
	FVector FindWayToPlayer(const ANeonCharacter& Player) const;
	bool IsFree(const FVector& From, const FVector& To) const;
	void Exclaim(std::initializer_list<const TCHAR*> Lines) const;

	UPROPERTY()
	TObjectPtr<USpotLightComponent> Lamp;

	ENeonGuardMode Mode = ENeonGuardMode::Rest;
	TArray<FVector> Route;
	float Period = 0;
	float Offset = 0;

	float Suspicion = 0;
	bool bSees = false;
	float NextSense = 0;
	float SenseSeconds = 0;

	FVector Clue = FVector::ZeroVector;
	FVector SearchSpot = FVector::ZeroVector;
	float SearchSpeed = 230;
	float SearchLeft = 0;
	float SpotSeconds = 0;

	float BlindSeconds = 0;
	float NextStep = 0;
	float NextBlow = 0;

	FVector GoingTo = FVector::ZeroVector;
	float GoingSpeed = 0;
	bool bGoing = false;
	float LookSeconds = 0;
	int32 LookSide = 1;
};
