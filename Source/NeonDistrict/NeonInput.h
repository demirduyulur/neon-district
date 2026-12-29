#pragma once

#include "CoreMinimal.h"

#include "NeonInput.generated.h"

class UEnhancedPlayerInput;
class UInputAction;
class UInputMappingContext;
class ULocalPlayer;

/** Everything the player can ask for with keys, mouse or controller. */
UENUM()
enum class ENeonAction : uint8
{
	// Everywhere
	/** Mouse, in steps of the mouse */
	Look,
	/** Right stick, -1 to 1 */
	LookStick,
	LookBack,
	Use,
	/** Only on the controller: get in and out. On the keyboard Use does it. */
	Car,
	/** Phone light or headlights */
	Light,
	View,
	Map,
	Pause,
	Overlay,
	Benchmark,

	// On foot
	Move,
	Sprint,
	/** L3 switches, Shift has to be held */
	SprintSwitch,
	SneakHold,
	SneakSwitch,
	/** Slower than usual while held, for walking next to somebody */
	Stroll,
	Jump,
	Shoulder,

	// Driving
	Gas,
	Brake,
	/** Keys: -1, 0 or 1 */
	SteerKeys,
	SteerStick,
	Handbrake,
	Horn,
	Bumper,

	Count UMETA(Hidden)
};

/**
 * The actions of Enhanced Input and the keys that trigger them, built here instead of in assets.
 * One key can mean two things, for example Space: whoever reads the actions picks the one that fits.
 */
UCLASS()
class UNeonInput : public UObject
{
	GENERATED_BODY()

public:
	/** Creates all actions and switches them on for this player. */
	void Start(const ULocalPlayer* Player);
	/** Takes over the keys of this frame. */
	void Read(const UEnhancedPlayerInput* Keys);
	/** Forgets what is pressed, for example when a menu closes. Keys count again once they were up. */
	void Forget();

	bool IsDown(ENeonAction Action) const { return Get(Action).bDown; }
	bool WasPressed(ENeonAction Action) const { return Get(Action).bDown && !Get(Action).bWasDown; }
	bool WasReleased(ENeonAction Action) const { return !Get(Action).bDown && Get(Action).bWasDown; }
	/** 0 while it isn't pressed */
	FVector2D GetValue(ENeonAction Action) const { return Get(Action).Value; }

	/** What to press, for example "E" or "X". */
	static FString GetKeyName(ENeonAction Action, bool bGamepad);

private:
	struct FState
	{
		FVector2D Value = FVector2D::ZeroVector;
		bool bDown = false;
		bool bWasDown = false;
		bool bWaitForRelease = false;
	};
	const FState& Get(ENeonAction Action) const { return States[static_cast<int32>(Action)]; }
	UInputAction* AddAction(ENeonAction Action, int32 Axes);

	UPROPERTY()
	TArray<TObjectPtr<UInputAction>> Actions;

	UPROPERTY()
	TObjectPtr<UInputMappingContext> Keys;

	FState States[static_cast<int32>(ENeonAction::Count)];
};
