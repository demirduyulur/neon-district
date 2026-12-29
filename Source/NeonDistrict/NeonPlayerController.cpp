#include "NeonPlayerController.h"

#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EnhancedPlayerInput.h"
#include "InputCoreTypes.h"
#include "NeonCamera.h"
#include "NeonCharacter.h"
#include "NeonGameMode.h"
#include "NeonHUD.h"
#include "NeonInput.h"
#include "NeonInterface.h"
#include "NeonLoading.h"
#include "NeonPlayerSettings.h"
#include "NeonUserSettings.h"

ANeonPlayerController::ANeonPlayerController()
{
	PlayerCameraManagerClass = ANeonCameraManager::StaticClass();
}

void ANeonPlayerController::BeginPlay()
{
	Super::BeginPlay();
	Input = NewObject<UNeonInput>(this);
	Input->Start(GetLocalPlayer());
	SetInputMode(FInputModeGameOnly());
}

bool ANeonPlayerController::InputKey(const FInputKeyEventArgs& Params)
{
	// Sticks and triggers that nobody touches still send small values, and a table can shake a mouse.
	const bool bMeant = Params.Key.IsAnalog() ? FMath::Abs(Params.AmountDepressed) > (Params.Key.IsGamepadKey() ? 0.35f : 1.5f) : Params.Event == IE_Pressed;
	if (bMeant && Params.Key.IsGamepadKey() != bGamepad)
	{
		bGamepad = !bGamepad;
		if (UNeonInterface* Interface = UNeonInterface::Get(this))
		{
			Interface->SetUsingGamepad(bGamepad);
		}
	}
	return Super::InputKey(Params);
}

bool ANeonPlayerController::IsInGame() const
{
	const UNeonInterface* Interface = UNeonInterface::Get(this);
	const UNeonLoading* Loading = UNeonLoading::Get(this);
	const ANeonGameMode* GameMode = GetWorld()->GetAuthGameMode<ANeonGameMode>();
	return !(Interface && Interface->IsOpen()) && !(Loading && !Loading->IsDone()) && GameMode && !GameMode->IsAtTitle() && !GameMode->IsBenchmarkRunning();
}

void ANeonPlayerController::PostProcessInput(const float DeltaTime, const bool bGamePaused)
{
	Super::PostProcessInput(DeltaTime, bGamePaused);
	if (!Input)
	{
		return;
	}
	Input->Read(Cast<UEnhancedPlayerInput>(PlayerInput));

	ANeonCharacter* Player = Cast<ANeonCharacter>(GetPawn());
	ANeonCameraManager* Camera = Cast<ANeonCameraManager>(PlayerCameraManager);
	const bool bInGame = IsInGame() && !bGamePaused;
	if (bInGame != bWasInGame)
	{
		// The key that closed a menu shouldn't also make the player jump.
		bWasInGame = bInGame;
		Input->Forget();
		bKeepSprinting = false;
	}
	if (!Player || !Camera || !bInGame)
	{
		if (Player)
		{
			Player->SetWish(FNeonWish());
		}
		return;
	}
	if (Player->IsDriving() != bWasDriving)
	{
		bWasDriving = Player->IsDriving();
		bKeepSprinting = false;
	}

	ReadMenus();
	ReadView(*Camera, DeltaTime);
	if (Player->IsDriving())
	{
		ReadDriving(*Player);
	}
	else
	{
		ReadWalking(*Player);
	}
}

void ANeonPlayerController::ReadMenus()
{
	if (Input->WasPressed(ENeonAction::Overlay))
	{
		if (ANeonHUD* Overlay = GetHUD<ANeonHUD>())
		{
			Overlay->ToggleOverlay();
		}
	}
	// B is only a benchmark for somebody who looks at the numbers anyway. It would interrupt the game.
	const ANeonHUD* Overlay = GetHUD<ANeonHUD>();
	if (Input->WasPressed(ENeonAction::Benchmark) && Overlay && Overlay->IsOverlayShown())
	{
		GetWorld()->GetAuthGameMode<ANeonGameMode>()->StartBenchmark();
	}
	if (UNeonInterface* Interface = UNeonInterface::Get(this))
	{
		if (Input->WasPressed(ENeonAction::Pause))
		{
			Interface->Open(ENeonMenu::Pause);
		}
		else if (Input->WasPressed(ENeonAction::Map))
		{
			Interface->Open(ENeonMenu::Map);
		}
	}
}

void ANeonPlayerController::ReadView(ANeonCameraManager& Camera, float DeltaTime)
{
	const UNeonPlayerSettings& Tuning = *GetDefault<UNeonPlayerSettings>();
	const UNeonUserSettings* Choices = UNeonUserSettings::Get();
	const FVector2D Upwards(1, Choices && Choices->bInvertY ? -1 : 1);

	// The mouse already sends distances. A long frame sends more of them, so time plays no role.
	// Unreal multiplies them with 0.07 before anybody sees them (BaseInput.ini).
	static constexpr float UnrealShare = 0.07f;
	const float MouseSpeed = Choices ? FMath::Clamp(Choices->MouseSensitivity, 0.05f, 5.0f) : 1;
	Camera.Look(Input->GetValue(ENeonAction::Look) * Upwards * Tuning.MouseDegrees / UnrealShare * MouseSpeed, false);

	// The stick sends a speed: exact in the middle, fast at the edge, and faster still after a moment there.
	const FVector2D Stick = Input->GetValue(ENeonAction::LookStick).GetClampedToMaxSize(1);
	const float StickSpeed = Choices ? FMath::Clamp(Choices->StickSensitivity, 0.05f, 5.0f) : 1;
	StickSeconds = Stick.Size() > 0.93 ? StickSeconds + DeltaTime : 0;
	const double Boost = FMath::GetMappedRangeValueClamped(FVector2f(0.2f, 0.8f), FVector2f(1, 1.45f), StickSeconds);
	Camera.Look(Stick * FMath::Pow(Stick.Size(), 0.8) * FVector2D(Boost, 1) * Upwards * Tuning.StickDegrees * StickSpeed * DeltaTime, true);

	Camera.SetLookBack(Input->IsDown(ENeonAction::LookBack));
	if (Input->WasPressed(ENeonAction::View))
	{
		Camera.NextView();
	}
}

void ANeonPlayerController::ReadWalking(ANeonCharacter& Player)
{
	FNeonWish Wish;
	const FVector2D Way = Input->GetValue(ENeonAction::Move).GetClampedToMaxSize(1);
	const FRotationMatrix View(FRotator(0, GetControlRotation().Yaw, 0));
	Wish.Move = View.GetUnitAxis(EAxis::X) * Way.Y + View.GetUnitAxis(EAxis::Y) * Way.X;

	bKeepSprinting |= Input->WasPressed(ENeonAction::SprintSwitch);
	bKeepSprinting &= Way.Size() > 0.6;
	Wish.bSprint = Input->IsDown(ENeonAction::Sprint) || bKeepSprinting;
	Wish.bStroll = Input->IsDown(ENeonAction::Stroll);
	Wish.bUse = Input->IsDown(ENeonAction::Use);
	Wish.bCar = Input->WasPressed(ENeonAction::Car);
	Player.SetWish(Wish);

	if (Input->WasPressed(ENeonAction::Jump))
	{
		Player.PressJump();
	}
	if (Input->WasPressed(ENeonAction::SneakSwitch))
	{
		Player.SetSneaking(!Player.IsSneaking());
		bKeepSprinting = false;
	}
	if (Input->WasPressed(ENeonAction::SneakHold) || Input->WasReleased(ENeonAction::SneakHold))
	{
		Player.SetSneaking(Input->IsDown(ENeonAction::SneakHold));
	}
	if (Input->WasPressed(ENeonAction::Light))
	{
		Player.ToggleLight();
	}
	if (Input->WasPressed(ENeonAction::Shoulder))
	{
		CastChecked<ANeonCameraManager>(PlayerCameraManager)->SwapShoulder();
	}
}

void ANeonPlayerController::ReadDriving(ANeonCharacter& Player)
{
	FNeonWish Wish;
	Wish.Gas = static_cast<float>(FMath::Clamp(Input->GetValue(ENeonAction::Gas).X, 0.0, 1.0));
	Wish.Brake = static_cast<float>(FMath::Clamp(Input->GetValue(ENeonAction::Brake).X, 0.0, 1.0));
	const double Keys = FMath::Clamp(Input->GetValue(ENeonAction::SteerKeys).X, -1.0, 1.0);
	const double Stick = FMath::Clamp(Input->GetValue(ENeonAction::SteerStick).X, -1.0, 1.0);
	Wish.bKeySteer = Keys != 0 || !bGamepad;
	Wish.Steer = static_cast<float>(Wish.bKeySteer ? Keys : Stick);
	Wish.bHandbrake = Input->IsDown(ENeonAction::Handbrake);
	Wish.bHorn = Input->IsDown(ENeonAction::Horn);
	Wish.bUse = Input->IsDown(ENeonAction::Use);
	Wish.bCar = Input->WasPressed(ENeonAction::Car);
	Player.SetWish(Wish);

	if (Input->WasPressed(ENeonAction::Light))
	{
		Player.ToggleLight();
	}
	if (Input->WasPressed(ENeonAction::Bumper))
	{
		CastChecked<ANeonCameraManager>(PlayerCameraManager)->ToggleBumper();
	}
}
