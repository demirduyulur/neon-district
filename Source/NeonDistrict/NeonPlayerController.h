#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"

#include "NeonPlayerController.generated.h"

/** The keys that work everywhere: O overlay, B benchmark, M screen mode, Esc quit. */
UCLASS()
class ANeonPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	virtual void PlayerTick(float DeltaTime) override;
};
