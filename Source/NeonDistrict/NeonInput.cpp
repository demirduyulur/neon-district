#include "NeonInput.h"

#include "Engine/LocalPlayer.h"
#include "EnhancedInputSubsystems.h"
#include "EnhancedPlayerInput.h"
#include "GameFramework/InputSettings.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "InputModifiers.h"

/** What a key adds to an action: its value goes to X or Y, as it is or negative. */
enum class ENeonPart : uint8
{
	X,
	MinusX,
	Y,
	MinusY,
	/** Both axes of a stick, without the small values that a stick has while nobody touches it */
	Stick,
	/** One axis with the same dead zone */
	StickX,
};

struct FNeonKey
{
	ENeonAction Action;
	FKey Key;
	ENeonPart Part = ENeonPart::X;
};

// The first key and the first button of an action are the ones that prompts show.
static const TArray<FNeonKey>& GetKeys()
{
	static const TArray<FNeonKey> Keys = {
		{ENeonAction::Look, EKeys::Mouse2D},
		{ENeonAction::LookStick, EKeys::Gamepad_Right2D, ENeonPart::Stick},
		{ENeonAction::LookBack, EKeys::Q},
		{ENeonAction::LookBack, EKeys::Gamepad_RightThumbstick},
		{ENeonAction::Use, EKeys::E},
		{ENeonAction::Use, EKeys::Gamepad_FaceButton_Left},
		{ENeonAction::Car, EKeys::Gamepad_FaceButton_Top},
		{ENeonAction::Light, EKeys::F},
		{ENeonAction::Light, EKeys::Gamepad_DPad_Up},
		{ENeonAction::View, EKeys::V},
		{ENeonAction::View, EKeys::Gamepad_DPad_Right},
		{ENeonAction::Map, EKeys::M},
		{ENeonAction::Map, EKeys::Gamepad_Special_Left},
		{ENeonAction::Pause, EKeys::Escape},
		{ENeonAction::Pause, EKeys::Gamepad_Special_Right},
		{ENeonAction::Overlay, EKeys::O},
		{ENeonAction::Benchmark, EKeys::B},

		{ENeonAction::Move, EKeys::W, ENeonPart::Y},
		{ENeonAction::Move, EKeys::S, ENeonPart::MinusY},
		{ENeonAction::Move, EKeys::D, ENeonPart::X},
		{ENeonAction::Move, EKeys::A, ENeonPart::MinusX},
		{ENeonAction::Move, EKeys::Up, ENeonPart::Y},
		{ENeonAction::Move, EKeys::Down, ENeonPart::MinusY},
		{ENeonAction::Move, EKeys::Right, ENeonPart::X},
		{ENeonAction::Move, EKeys::Left, ENeonPart::MinusX},
		{ENeonAction::Move, EKeys::Gamepad_Left2D, ENeonPart::Stick},
		{ENeonAction::Sprint, EKeys::LeftShift},
		{ENeonAction::Sprint, EKeys::RightShift},
		{ENeonAction::SprintSwitch, EKeys::Gamepad_LeftThumbstick},
		{ENeonAction::SneakHold, EKeys::LeftControl},
		{ENeonAction::SneakSwitch, EKeys::C},
		{ENeonAction::SneakSwitch, EKeys::Gamepad_FaceButton_Right},
		{ENeonAction::Stroll, EKeys::LeftAlt},
		{ENeonAction::Jump, EKeys::SpaceBar},
		{ENeonAction::Jump, EKeys::Gamepad_FaceButton_Bottom},
		{ENeonAction::Shoulder, EKeys::X},
		{ENeonAction::Shoulder, EKeys::Gamepad_LeftShoulder},

		{ENeonAction::Gas, EKeys::W},
		{ENeonAction::Gas, EKeys::Up},
		{ENeonAction::Gas, EKeys::Gamepad_RightTriggerAxis},
		{ENeonAction::Brake, EKeys::S},
		{ENeonAction::Brake, EKeys::Down},
		{ENeonAction::Brake, EKeys::Gamepad_LeftTriggerAxis},
		{ENeonAction::SteerKeys, EKeys::D, ENeonPart::X},
		{ENeonAction::SteerKeys, EKeys::A, ENeonPart::MinusX},
		{ENeonAction::SteerKeys, EKeys::Right, ENeonPart::X},
		{ENeonAction::SteerKeys, EKeys::Left, ENeonPart::MinusX},
		{ENeonAction::SteerStick, EKeys::Gamepad_LeftX, ENeonPart::StickX},
		{ENeonAction::Handbrake, EKeys::SpaceBar},
		{ENeonAction::Handbrake, EKeys::Gamepad_FaceButton_Bottom},
		{ENeonAction::Horn, EKeys::H},
		{ENeonAction::Horn, EKeys::Gamepad_RightShoulder},
		{ENeonAction::Bumper, EKeys::C},
		{ENeonAction::Bumper, EKeys::Gamepad_LeftShoulder},
	};
	return Keys;
}

UInputAction* UNeonInput::AddAction(ENeonAction Action, int32 Axes)
{
	UInputAction* New = NewObject<UInputAction>(this);
	New->ValueType = Axes == 0 ? EInputActionValueType::Boolean : Axes == 1 ? EInputActionValueType::Axis1D : EInputActionValueType::Axis2D;
	// W and S together cancel each other out.
	New->AccumulationBehavior = Axes == 0 ? EInputActionAccumulationBehavior::TakeHighestAbsoluteValue : EInputActionAccumulationBehavior::Cumulative;
	New->bConsumeInput = false; // Several actions share a key.
	New->bTriggerWhenPaused = Action == ENeonAction::Pause || Action == ENeonAction::Map || Action == ENeonAction::Overlay;
	return New;
}

void UNeonInput::Start(const ULocalPlayer* Player)
{
	// Raw mouse: smoothing makes the view lag behind the hand, and a wide view would turn faster than a narrow one.
	UInputSettings* Settings = GetMutableDefault<UInputSettings>();
	Settings->bEnableMouseSmoothing = false;
	Settings->bEnableFOVScaling = false;

	for (int32 Index = 0; Index < static_cast<int32>(ENeonAction::Count); ++Index)
	{
		const ENeonAction Action = static_cast<ENeonAction>(Index);
		const bool bTwoAxes = Action == ENeonAction::Look || Action == ENeonAction::LookStick || Action == ENeonAction::Move;
		const bool bOneAxis = Action == ENeonAction::Gas || Action == ENeonAction::Brake || Action == ENeonAction::SteerKeys || Action == ENeonAction::SteerStick;
		Actions.Add(AddAction(Action, bTwoAxes ? 2 : bOneAxis ? 1 : 0));
	}

	Keys = NewObject<UInputMappingContext>(this);
	for (const FNeonKey& Key : GetKeys())
	{
		FEnhancedActionKeyMapping& Mapping = Keys->MapKey(Actions[static_cast<int32>(Key.Action)], Key.Key);
		if (Key.Part == ENeonPart::Stick || Key.Part == ENeonPart::StickX)
		{
			UInputModifierDeadZone* DeadZone = NewObject<UInputModifierDeadZone>(Keys);
			DeadZone->LowerThreshold = Key.Part == ENeonPart::Stick ? 0.2f : 0.12f;
			DeadZone->UpperThreshold = 0.95f;
			Mapping.Modifiers.Add(DeadZone);
		}
		if (Key.Part == ENeonPart::MinusX || Key.Part == ENeonPart::MinusY)
		{
			Mapping.Modifiers.Add(NewObject<UInputModifierNegate>(Keys));
		}
		if (Key.Part == ENeonPart::Y || Key.Part == ENeonPart::MinusY)
		{
			Mapping.Modifiers.Add(NewObject<UInputModifierSwizzleAxis>(Keys)); // swaps X and Y
		}
	}
	if (UEnhancedInputLocalPlayerSubsystem* System = Player ? Player->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>() : nullptr)
	{
		System->AddMappingContext(Keys, 0);
	}
}

void UNeonInput::Read(const UEnhancedPlayerInput* Input)
{
	for (int32 Index = 0; Index < Actions.Num(); ++Index)
	{
		FState& State = States[Index];
		State.bWasDown = State.bDown;
		const FVector Value = Input ? Input->GetActionValue(Actions[Index].Get()).Get<FVector>() : FVector::ZeroVector;
		State.Value = FVector2D(Value.X, Value.Y);
		State.bDown = !State.Value.IsNearlyZero(0.01);
		State.bWaitForRelease &= State.bDown;
		if (State.bWaitForRelease)
		{
			State.Value = FVector2D::ZeroVector;
			State.bDown = false;
		}
	}
}

void UNeonInput::Forget()
{
	for (FState& State : States)
	{
		State.bWaitForRelease = true;
		State.bDown = State.bWasDown = false;
		State.Value = FVector2D::ZeroVector;
	}
}

FString UNeonInput::GetKeyName(ENeonAction Action, bool bGamepad)
{
	for (const FNeonKey& Key : GetKeys())
	{
		if (Key.Action == Action && Key.Key.IsGamepadKey() == bGamepad)
		{
			// Unreal calls the buttons "Gamepad Face Button Left", which nobody would find.
			static const TMap<FKey, FString> Buttons = {
				{EKeys::Gamepad_FaceButton_Bottom, TEXT("A")},
				{EKeys::Gamepad_FaceButton_Right, TEXT("B")},
				{EKeys::Gamepad_FaceButton_Left, TEXT("X")},
				{EKeys::Gamepad_FaceButton_Top, TEXT("Y")},
				{EKeys::Gamepad_LeftShoulder, TEXT("LB")},
				{EKeys::Gamepad_RightShoulder, TEXT("RB")},
				{EKeys::Gamepad_LeftTriggerAxis, TEXT("LT")},
				{EKeys::Gamepad_RightTriggerAxis, TEXT("RT")},
				{EKeys::Gamepad_LeftThumbstick, TEXT("L3")},
				{EKeys::Gamepad_RightThumbstick, TEXT("R3")},
				{EKeys::Gamepad_DPad_Up, TEXT("Up")},
				{EKeys::Gamepad_DPad_Right, TEXT("Right")},
				{EKeys::Gamepad_Special_Left, TEXT("View")},
				{EKeys::Gamepad_Special_Right, TEXT("Menu")},
				{EKeys::LeftShift, TEXT("Shift")},
				{EKeys::LeftControl, TEXT("Ctrl")},
				{EKeys::LeftAlt, TEXT("Option")},
				{EKeys::SpaceBar, TEXT("Space")},
				{EKeys::Escape, TEXT("Esc")},
			};
			const FString* Name = Buttons.Find(Key.Key);
			return Name ? *Name : Key.Key.GetDisplayName(false).ToString();
		}
	}
	return FString();
}
