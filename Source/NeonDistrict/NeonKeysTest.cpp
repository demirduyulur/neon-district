#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "NeonGameMode.h"
#include "NeonHUD.h"
#include "NeonSettings.h"

/**
 * Presses every key of the running game the way macOS hands them to Unreal, and checks what they do.
 * Tests/keys.sh starts it. Esc comes last: the script checks that the game quits.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNeonKeysTest, "NeonDistrict.Keys", EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

static UWorld* GetGameWorld()
{
	return GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
}

static APlayerController* GetPlayer()
{
	const UWorld* World = GetGameWorld();
	return World ? World->GetFirstPlayerController() : nullptr;
}

static ANeonGameMode* GetNeonGameMode()
{
	return GetGameWorld()->GetAuthGameMode<ANeonGameMode>();
}

static void SetKey(const FKey& Key, bool bDown)
{
	const uint32* KeyCode = nullptr;
	const uint32* CharacterCode = nullptr;
	FInputKeyManager::Get().GetCodesFromKey(Key, KeyCode, CharacterCode);
	const int32 KeyNumber = KeyCode ? static_cast<int32>(*KeyCode) : 0;
	const uint32 Character = CharacterCode ? *CharacterCode : 0;
	if (bDown)
	{
		FSlateApplication::Get().OnKeyDown(KeyNumber, Character, false);
	}
	else
	{
		FSlateApplication::Get().OnKeyUp(KeyNumber, Character, false);
	}
}

bool FNeonKeysTest::RunTest(const FString& Parameters)
{
	// Runs a step in a later frame, some seconds after the step before it
	const auto Then = [](float Delay, TFunction<void()> Step)
	{
		ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand(MoveTemp(Step), Delay));
	};
	const auto Press = [&Then](const FKey& Key)
	{
		Then(0.1f, [Key] { SetKey(Key, true); });
		Then(0.1f, [Key] { SetKey(Key, false); });
	};

	ADD_LATENT_AUTOMATION_COMMAND(FUntilCommand([] { return GetPlayer() && GetPlayer()->GetPawn() && GetPlayer()->GetHUD(); },
		[this] { AddError(TEXT("No player after 20 seconds")); return true; }, 20.0f));
	Then(1.0f, [] { FSlateApplication::Get().SetAllUserFocusToGameViewport(); });

	// WASD
	struct FMove
	{
		FKey Key;
		FVector Direction; // seen from the player: X forward, Y right
	};
	for (const FMove& Move : {FMove{EKeys::W, FVector::ForwardVector}, FMove{EKeys::S, FVector::BackwardVector}, FMove{EKeys::D, FVector::RightVector}, FMove{EKeys::A, FVector::LeftVector}})
	{
		const TSharedRef<FVector> Start = MakeShared<FVector>();
		Then(0.5f, [Start, Move] { *Start = GetPlayer()->GetPawn()->GetActorLocation(); SetKey(Move.Key, true); });
		Then(0.4f, [this, Start, Move]
		{
			SetKey(Move.Key, false);
			const FVector Moved = GetPlayer()->GetControlRotation().UnrotateVector(GetPlayer()->GetPawn()->GetActorLocation() - *Start);
			AddInfo(FString::Printf(TEXT("%s moved the player by %.0f cm forward, %.0f cm right"), *Move.Key.ToString(), Moved.X, Moved.Y));
			TestTrue(FString::Printf(TEXT("%s flies the right way"), *Move.Key.ToString()), Moved.Size() > 50 && (Moved.GetSafeNormal() | Move.Direction) > 0.99);
		});
	}

	// Mouse
	const TSharedRef<FRotator> Before = MakeShared<FRotator>();
	Then(0.5f, [Before] { *Before = GetPlayer()->GetControlRotation(); FSlateApplication::Get().OnRawMouseMove(200, 0); });
	Then(0.2f, [this, Before]
	{
		const double Yaw = FRotator::NormalizeAxis(GetPlayer()->GetControlRotation().Yaw - Before->Yaw);
		AddInfo(FString::Printf(TEXT("The mouse turned the view by %.1f degrees to the right"), Yaw));
		TestTrue(TEXT("Mouse to the right looks right"), Yaw > 1);
		*Before = GetPlayer()->GetControlRotation();
		FSlateApplication::Get().OnRawMouseMove(0, -200);
	});
	Then(0.2f, [this, Before]
	{
		const double Pitch = FRotator::NormalizeAxis(GetPlayer()->GetControlRotation().Pitch - Before->Pitch);
		AddInfo(FString::Printf(TEXT("The mouse turned the view up by %.1f degrees"), Pitch));
		TestTrue(TEXT("Mouse away from you looks up"), Pitch > 1);
	});

	// O
	Press(EKeys::O);
	Then(0.1f, [this] { TestFalse(TEXT("O hides the overlay"), CastChecked<ANeonHUD>(GetPlayer()->GetHUD())->IsOverlayShown()); });
	Press(EKeys::O);
	Then(0.1f, [this] { TestTrue(TEXT("O shows the overlay again"), CastChecked<ANeonHUD>(GetPlayer()->GetHUD())->IsOverlayShown()); });

	// M: twice, to end in the first mode again
	for (int32 Time = 0; Time < 2; ++Time)
	{
		const TSharedRef<FString> Mode = MakeShared<FString>();
		Then(0.1f, [Mode] { *Mode = GetNeonGameMode()->GetMode().Name; });
		Press(EKeys::M);
		Then(1.0f, [this, Mode]
		{
			const FString& Now = GetNeonGameMode()->GetMode().Name;
			AddInfo(FString::Printf(TEXT("M: from %s to %s"), **Mode, *Now));
			TestEqual(TEXT("M changes the mode, if the screen fits another one"), Now != *Mode, GetNeonGameMode()->HasOtherMode());
			FIntPoint Size;
			float Percent = 0;
			TestTrue(TEXT("The picture is what the mode asks for"), GetNeonGameMode()->GetPicture(Size, Percent));
		});
	}

	// B. The script asks for a flight of a few seconds.
	Press(EKeys::B);
	Then(0.1f, [this]
	{
		TestTrue(TEXT("B starts the benchmark"), GetNeonGameMode()->IsBenchmarkRunning());
		TestTrue(TEXT("The benchmark's camera is on"), GetPlayer()->GetViewTarget() != GetPlayer()->GetPawn());
		TestTrue(TEXT("The player's body is out of the picture"), GetPlayer()->GetPawn()->IsHidden());
	});
	ADD_LATENT_AUTOMATION_COMMAND(FUntilCommand([] { return !GetNeonGameMode()->IsBenchmarkRunning(); },
		[this] { AddError(TEXT("The benchmark never ended")); return true; }, 20.0f));
	Then(0.5f, [this]
	{
		AddInfo(GetNeonGameMode()->GetBenchmarkSummary());
		TestFalse(TEXT("The benchmark says how it went"), GetNeonGameMode()->GetBenchmarkSummary().IsEmpty());
		TestTrue(TEXT("The player's own camera is back"), GetPlayer()->GetViewTarget() == GetPlayer()->GetPawn());
		TestFalse(TEXT("The player's body is back"), GetPlayer()->GetPawn()->IsHidden());
	});
	return true;
}

/** Ends the game with Esc. A test of its own, because the report about the other keys has to be out before the game quits. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNeonQuitTest, "NeonDistrict.Quit", EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FNeonQuitTest::RunTest(const FString& Parameters)
{
	ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([] { SetKey(EKeys::Escape, true); }, 0.5f));
	return true;
}

#endif
