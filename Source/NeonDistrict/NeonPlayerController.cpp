#include "NeonPlayerController.h"

#include "Engine/World.h"
#include "InputCoreTypes.h"
#include "Kismet/KismetSystemLibrary.h"
#include "NeonGameMode.h"
#include "NeonHUD.h"

void ANeonPlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);

	if (WasInputKeyJustPressed(EKeys::O))
	{
		CastChecked<ANeonHUD>(GetHUD())->ToggleOverlay();
	}
	if (WasInputKeyJustPressed(EKeys::M))
	{
		GetWorld()->GetAuthGameMode<ANeonGameMode>()->NextMode();
	}
	if (WasInputKeyJustPressed(EKeys::B))
	{
		GetWorld()->GetAuthGameMode<ANeonGameMode>()->StartBenchmark();
	}
	if (WasInputKeyJustPressed(EKeys::Escape))
	{
		UKismetSystemLibrary::QuitGame(this, this, EQuitPreference::Quit, false);
	}
}
