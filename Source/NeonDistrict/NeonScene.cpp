#include "NeonScene.h"

#include "Camera/CameraTypes.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "NeonCharacter.h"
#include "NeonHudModel.h"

// A scene can't be skipped in its first moment, because the same key starts it.
static constexpr float NoSkipSeconds = 0.6f;

ANeonScene::ANeonScene()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

ANeonScene* ANeonScene::Play(UWorld& World, TArray<FNeonShot>&& NewShots, TFunction<void()>&& NewOnDone)
{
	ANeonScene* Scene = World.SpawnActor<ANeonScene>();
	if (!Scene)
	{
		return nullptr;
	}
	Scene->Shots = MoveTemp(NewShots);
	Scene->OnDone = MoveTemp(NewOnDone);
	if (UNeonHudModel* Hud = UNeonHudModel::Get(Scene))
	{
		Hud->bCinema = true;
	}
	if (ANeonCharacter* Player = ANeonCharacter::Get(Scene))
	{
		Player->SetFrozen(true);
	}
	if (APlayerController* Controller = World.GetFirstPlayerController())
	{
		Controller->SetViewTarget(Scene);
	}
	Scene->StartShot();
	return Scene;
}

void ANeonScene::StartShot()
{
	if (!Shots.IsValidIndex(Current))
	{
		Finish();
		return;
	}
	const FNeonShot& Shot = Shots[Current];
	Seconds = 0;
	ShotSeconds = Shot.Seconds;
	if (UNeonHudModel* Hud = UNeonHudModel::Get(this))
	{
		for (const FNeonLine& Line : Shot.Lines)
		{
			// The next shot starts just before the last line fades, so that scenes don't drag.
			ShotSeconds = FMath::Max(ShotSeconds, Hud->Say(Line.Speaker, Line.Text));
		}
	}
	if (Shot.OnStart)
	{
		const TFunction<void()> OnStart = Shot.OnStart;
		OnStart();
	}
	bAnchored = Shots[Current].Anchor.IsValid();
	AnchorPlace = bAnchored ? FTransform(FRotator(0, Shots[Current].Anchor->GetActorRotation().Yaw, 0), Shots[Current].Anchor->GetActorLocation()) : FTransform::Identity;

	// The city can have a wall or a sign where the camera wants to be. Then the whole move happens closer to what it looks at.
	Reach = 1;
	for (int32 Step = 0; Step <= 4; ++Step)
	{
		FVector From;
		FVector Look;
		GetPose(Step / 4.0f, From, Look);
		FHitResult Hit;
		const FCollisionObjectQueryParams Solid(ECC_WorldStatic);
		if (GetWorld()->SweepSingleByObjectType(Hit, Look, From, FQuat::Identity, Solid, FCollisionShape::MakeSphere(20)) && !Hit.bStartPenetrating)
		{
			Reach = FMath::Min(Reach, FMath::Max(Hit.Time - 0.02f, 0.15f));
		}
	}
}

void ANeonScene::GetPose(float Share, FVector& OutCamera, FVector& OutLook) const
{
	const FNeonShot& Shot = Shots[FMath::Min(Current, Shots.Num() - 1)];
	// Slow at both ends, like a camera on rails
	const float Smooth = FMath::InterpEaseInOut(0.0f, 1.0f, FMath::Clamp(Share, 0.0f, 1.0f), 1.6f);
	OutCamera = FMath::Lerp(Shot.From, Shot.To, static_cast<double>(Smooth));
	OutLook = FMath::Lerp(Shot.LookFrom, Shot.LookTo, static_cast<double>(Smooth));
	if (bAnchored)
	{
		OutCamera = AnchorPlace.TransformPosition(OutCamera);
		OutLook = AnchorPlace.TransformPosition(OutLook);
	}
	OutCamera = OutLook + (OutCamera - OutLook) * Reach;
}

void ANeonScene::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	if (Shots.Num() == 0)
	{
		return;
	}
	const FNeonShot& Shot = Shots[FMath::Min(Current, Shots.Num() - 1)];
	const float Share = ShotSeconds > 0 ? Seconds / ShotSeconds : 1;
	FVector From;
	FVector Look;
	GetPose(Share, From, Look);
	OutResult.Location = From;
	OutResult.Rotation = (Look - From).Rotation();
	// A little life, as if somebody holds the camera
	OutResult.Rotation.Pitch += FMath::Sin(TotalSeconds * 0.9f) * 0.12f;
	OutResult.Rotation.Yaw += FMath::Sin(TotalSeconds * 0.63f + 1) * 0.16f;
	OutResult.FOV = FMath::Lerp(Shot.ViewFrom, Shot.ViewTo, FMath::Clamp(Share, 0.0f, 1.0f));
	OutResult.bConstrainAspectRatio = false;
}

void ANeonScene::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bOver)
	{
		return;
	}
	Seconds += DeltaSeconds;
	TotalSeconds += DeltaSeconds;
	const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	if (TotalSeconds > NoSkipSeconds && Controller && (Controller->WasInputKeyJustPressed(EKeys::E) || Controller->WasInputKeyJustPressed(EKeys::Gamepad_FaceButton_Left) || Controller->WasInputKeyJustPressed(EKeys::Gamepad_FaceButton_Bottom)))
	{
		Skip();
		return;
	}
	if (Seconds >= ShotSeconds)
	{
		++Current;
		StartShot();
	}
}

void ANeonScene::Skip()
{
	if (bOver)
	{
		return;
	}
	if (UNeonHudModel* Hud = UNeonHudModel::Get(this))
	{
		Hud->SilenceAll();
	}
	// What the scene changes in the world has to happen anyway.
	for (int32 Index = Current + 1; Index < Shots.Num(); ++Index)
	{
		if (Shots[Index].OnStart)
		{
			Shots[Index].OnStart();
		}
	}
	Finish();
}

void ANeonScene::Finish()
{
	if (bOver)
	{
		return;
	}
	bOver = true;
	const TFunction<void()> Done = MoveTemp(OnDone);
	Destroy();
	if (Done)
	{
		Done();
	}
}

void ANeonScene::EndPlay(const EEndPlayReason::Type Reason)
{
	bOver = true;
	if (Reason == EEndPlayReason::Destroyed)
	{
		if (UNeonHudModel* Hud = UNeonHudModel::Get(this))
		{
			Hud->bCinema = false;
			Hud->SetPrompt(FString());
		}
		ANeonCharacter* Player = ANeonCharacter::Get(this);
		APlayerController* Controller = GetWorld()->GetFirstPlayerController();
		if (Player)
		{
			Player->SetFrozen(false);
		}
		// The next scene may already look through its own camera.
		if (Player && Controller && Controller->GetViewTarget() == this)
		{
			Controller->SetViewTarget(Player);
		}
	}
	Super::EndPlay(Reason);
}

ANeonViewfinder::ANeonViewfinder()
{
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void ANeonViewfinder::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	const ANeonCharacter* Player = ANeonCharacter::Get(this);
	if (Controller && Player)
	{
		OutResult.Rotation = Controller->GetControlRotation();
		// In front of the face, so that the player's own head stays out of the picture
		OutResult.Location = Player->GetPawnViewLocation() + OutResult.Rotation.Vector() * 45;
		OutResult.FOV = FieldOfView;
		OutResult.bConstrainAspectRatio = false;
	}
}
