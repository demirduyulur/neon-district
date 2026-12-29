#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"

#include "NeonPlayerController.generated.h"

class ANeonCameraManager;
class ANeonCharacter;
class UNeonInput;

/** Turns keys, mouse and controller into what the player and the camera do. Menus read their own keys. */
UCLASS()
class ANeonPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	ANeonPlayerController();

	/** The player touched a controller last, so prompts should show its buttons. */
	bool IsUsingGamepad() const { return bGamepad; }
	const UNeonInput* GetInput() const { return Input; }

	virtual bool InputKey(const FInputKeyEventArgs& Params) override;

protected:
	virtual void BeginPlay() override;
	virtual void PostProcessInput(const float DeltaTime, const bool bGamePaused) override;

private:
	/** The player sees the game and no menu. */
	bool IsInGame() const;
	void ReadMenus();
	void ReadView(ANeonCameraManager& Camera, float DeltaTime);
	void ReadWalking(ANeonCharacter& Player);
	void ReadDriving(ANeonCharacter& Player);

	UPROPERTY()
	TObjectPtr<UNeonInput> Input;

	bool bGamepad = false;
	bool bWasInGame = false;
	bool bWasDriving = false;
	/** The stick was clicked: sprints until it is let go. */
	bool bKeepSprinting = false;
	/** How long the right stick has been pushed all the way */
	float StickSeconds = 0;
};
