#include "CoreMinimal.h"

#if !UE_BUILD_SHIPPING

#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Application/SlateUser.h"
#include "GameFramework/PlayerController.h"
#include "Misc/CommandLine.h"
#include "Misc/DelayedAutoRegister.h"
#include "Misc/Parse.h"
#include "NeonGameMode.h"
#include "NeonInterface.h"
#include "NeonLoading.h"
#include "Slate/SceneViewport.h"
#include "Widgets/SWindow.h"

/**
 * -NeonMouseTest: clicks through the start screen and looks around with the events that macOS sends, through the window and the menus.
 * The other tests hand mouse movement straight to the player, so they can't see it when a menu keeps the mouse.
 */
class FNeonMouseTest
{
public:
	bool Tick(float DeltaTime)
	{
		UGameViewportClient* View = GEngine ? GEngine->GameViewport : nullptr;
		UWorld* World = View ? View->GetWorld() : nullptr;
		APlayerController* Player = World ? World->GetFirstPlayerController() : nullptr;
		UNeonInterface* Menus = Player ? UNeonInterface::Get(Player) : nullptr;
		const ANeonGameMode* Mode = World ? World->GetAuthGameMode<ANeonGameMode>() : nullptr;
		const UNeonLoading* Loading = Player ? UNeonLoading::Get(Player) : nullptr;
		if (!Player || !Menus || !Mode || (Loading && !Loading->IsDone()))
		{
			return true;
		}
		Clock += DeltaTime;
		if (Clock < Next)
		{
			return true;
		}
		Next = Clock + 0.1;
		FSlateApplication& Slate = FSlateApplication::Get();
		const TSharedPtr<SWindow> Window = View->GetWindow();
		if (!Window)
		{
			return true;
		}
		switch (Stage)
		{
		case 0:
			Say(TEXT("start screen"), *Player, *Menus, *View);
			Stage = Clock > 3 ? 1 : 0;
			break;
		case 1:
			if (Menus->IsOpen() && Row < 0.97f)
			{
				// Tries one place after another down the left side, like a hand that looks for the first entry.
				const FVector2f Size(Window->GetClientSizeInScreen());
				const FVector2f From = At;
				At = FVector2f(Window->GetClientRectInScreen().GetTopLeft()) + FVector2f(Size.X * 0.12f, Size.Y * Row);
				Row += 0.03f;
				Slate.SetCursorPos(FVector2D(At));
				const FPointerEvent Move(0, At, From, TSet<FKey>(), EKeys::Invalid, 0, FModifierKeysState());
				Slate.ProcessMouseMoveEvent(Move);
				const FPointerEvent Down(0, At, At, TSet<FKey>({EKeys::LeftMouseButton}), EKeys::LeftMouseButton, 0, FModifierKeysState());
				Slate.ProcessMouseButtonDownEvent(Window->GetNativeWindow(), Down);
				Stage = 2;
			}
			else
			{
				Say(Menus->IsOpen() ? TEXT("FAIL no click left the start screen") : TEXT("ok a click started the game"), *Player, *Menus, *View);
				Stage = 3;
				Next = Clock + 1;
			}
			break;
		case 2:
		{
			const FPointerEvent Up(0, At, At, TSet<FKey>(), EKeys::LeftMouseButton, 0, FModifierKeysState());
			Slate.ProcessMouseButtonUpEvent(Up);
			Stage = 1;
			break;
		}
		case 3:
			Before = Player->GetControlRotation();
			Moves = 0;
			Stage = 4;
			break;
		case 4:
			Next = Clock;
			Slate.OnRawMouseMove(12, 0);
			if (++Moves > 30)
			{
				const double Yaw = FRotator::NormalizeAxis(Player->GetControlRotation().Yaw - Before.Yaw);
				Say(*FString::Printf(TEXT("%s looking around round %d turned the view by %.1f degrees"), FMath::Abs(Yaw) > 1 ? TEXT("ok") : TEXT("FAIL"), Round, Yaw), *Player, *Menus, *View);
				Stage = ++Round < 4 ? 5 : 9;
				Next = Clock + 0.5;
			}
			break;
		case 5: // pause and go on, as a person would
			Menus->Open(ENeonMenu::Pause);
			Stage = 6;
			Next = Clock + 0.5;
			break;
		case 6:
			Say(TEXT("paused"), *Player, *Menus, *View);
			Menus->CloseAll();
			Stage = 3;
			Next = Clock + 0.7;
			break;
		default:
			UE_LOG(LogTemp, Display, TEXT("NEON MOUSE END"));
			FPlatformMisc::RequestExit(false);
			return false;
		}
		return true;
	}

private:
	static void Say(const TCHAR* What, const APlayerController& Player, const UNeonInterface& Menus, const UGameViewportClient& View)
	{
		FSlateApplication& Slate = FSlateApplication::Get();
		const TSharedPtr<SWidget> Captor = Slate.GetUser(0) ? Slate.GetUser(0)->GetCursorCaptor() : nullptr;
		const TSharedPtr<SWidget> Focus = Slate.GetUserFocusedWidget(0);
		const FSceneViewport* Scene = const_cast<UGameViewportClient&>(View).GetGameViewport();
		UE_LOG(LogTemp, Display, TEXT("NEON MOUSE %s | menu %d, cursor %d, ignores input %d, captor %s, focus %s, viewport captures %d, raw mouse %d, window active %d"), What, static_cast<int32>(Menus.GetMenu()),
			Player.bShowMouseCursor, const_cast<UGameViewportClient&>(View).IgnoreInput(), Captor ? *Captor->GetTypeAsString() : TEXT("none"), Focus ? *Focus->GetTypeAsString() : TEXT("none"),
			Scene && Scene->HasMouseCapture(), Slate.IsUsingHighPrecisionMouseMovment(), Slate.IsActive());
	}

	double Clock = 0;
	double Next = 0;
	int32 Stage = 0;
	int32 Round = 0;
	int32 Moves = 0;
	float Row = 0.2f;
	FVector2f At = FVector2f::ZeroVector;
	FRotator Before = FRotator::ZeroRotator;
};

static FDelayedAutoRegisterHelper GNeonMouseTest(EDelayedRegisterRunPhase::EndOfEngineInit, []
{
	if (FParse::Param(FCommandLine::Get(), TEXT("NeonMouseTest")))
	{
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Test = MakeShared<FNeonMouseTest>()](float DeltaTime) { return Test->Tick(DeltaTime); }));
	}
});

#endif
