#include "NeonInterface.h"

#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "NeonAudio.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonGameMode.h"
#include "NeonHUD.h"
#include "NeonHudModel.h"
#include "NeonHudWidget.h"
#include "NeonLoading.h"
#include "NeonMenus.h"
#include "NeonMissions.h"
#include "NeonStyle.h"
#include "NeonUserSettings.h"
#include "NeonVehicle.h"
#include "Widgets/Layout/SBackgroundBlur.h"
#include "Widgets/SOverlay.h"

/**
 * Sees every key before the game does. While a menu is open the game gets none of them. It also opens the pause menu and the
 * map, and notices whether the player uses a controller.
 */
class FNeonMenuInput : public IInputProcessor
{
public:
	explicit FNeonMenuInput(UNeonInterface* NewOwner)
		: Owner(NewOwner)
	{
	}

	TSharedPtr<SNeonMenu> Menu;

	virtual void Tick(const float DeltaTime, FSlateApplication& Slate, TSharedRef<ICursor> Cursor) override {}
	virtual const TCHAR* GetDebugName() const override { return TEXT("NeonMenuInput"); }

	virtual bool HandleKeyDownEvent(FSlateApplication& Slate, const FKeyEvent& Event) override
	{
		const FKey Key = Event.GetKey();
		if (!Owner.IsValid() || Owner->IsHidden() || !Menu)
		{
			return false;
		}
		Owner->SetUsingGamepad(Key.IsGamepadKey());
		if (Event.IsCommandDown())
		{
			return false; // These belong to macOS.
		}
		if (Event.IsRepeat() && Held.Contains(Key) && !Owner->IsOpen())
		{
			return true; // It closed a menu and is still down. The game must not take it for a new press.
		}
		if (Owner->IsInputBlocked())
		{
			return true;
		}
		if (Owner->IsOpen())
		{
			Held.Add(Key);
			// The stick also reports keys. The menu reads the stick itself.
			if (!IsStick(Key))
			{
				Menu->PressKey(Key, Event.IsRepeat());
			}
			return true;
		}
		if (Event.IsRepeat())
		{
			return false;
		}
		if (Key == EKeys::Escape || Key == EKeys::Gamepad_Special_Right)
		{
			Held.Add(Key);
			Owner->PlaySound(TEXT("Accept"));
			Owner->Open(ENeonMenu::Pause);
			return true;
		}
		if (Key == EKeys::M || Key == EKeys::Tab || Key == EKeys::Gamepad_Special_Left)
		{
			Held.Add(Key);
			Owner->PlaySound(TEXT("Accept"));
			Owner->Open(ENeonMenu::Map);
			return true;
		}
		return false;
	}

	virtual bool HandleKeyUpEvent(FSlateApplication& Slate, const FKeyEvent& Event) override
	{
		const bool bOurs = Held.Remove(Event.GetKey()) > 0;
		if (Menu)
		{
			Menu->ReleaseKey(Event.GetKey());
		}
		return bOurs;
	}

	virtual bool HandleAnalogInputEvent(FSlateApplication& Slate, const FAnalogInputEvent& Event) override
	{
		if (!Owner.IsValid() || !Menu || Owner->IsHidden())
		{
			return false;
		}
		if (Event.GetKey().IsGamepadKey() && FMath::Abs(Event.GetAnalogValue()) > 0.35f)
		{
			Owner->SetUsingGamepad(true);
		}
		if (Owner->IsOpen() && !Owner->IsInputBlocked())
		{
			Menu->MoveStick(Event.GetKey(), Event.GetAnalogValue());
			return true;
		}
		return false;
	}

	virtual bool HandleMouseMoveEvent(FSlateApplication& Slate, const FPointerEvent& Event) override
	{
		if (Owner.IsValid() && Event.GetCursorDelta().Size() > 4)
		{
			Owner->SetUsingGamepad(false);
		}
		return false;
	}

	void Forget() { Held.Reset(); }

private:
	static bool IsStick(const FKey& Key)
	{
		return Key == EKeys::Gamepad_LeftStick_Up || Key == EKeys::Gamepad_LeftStick_Down || Key == EKeys::Gamepad_LeftStick_Left || Key == EKeys::Gamepad_LeftStick_Right
			|| Key == EKeys::Gamepad_RightStick_Up || Key == EKeys::Gamepad_RightStick_Down || Key == EKeys::Gamepad_RightStick_Left || Key == EKeys::Gamepad_RightStick_Right;
	}

	TWeakObjectPtr<UNeonInterface> Owner;
	/** Keys that went down while a menu was open */
	TSet<FKey> Held;
};

UNeonInterface* UNeonInterface::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World && World->GetGameInstance() ? World->GetGameInstance()->GetSubsystem<UNeonInterface>() : nullptr;
}

void UNeonInterface::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	FWorldDelegates::OnWorldCleanup.AddUObject(this, &UNeonInterface::OnWorldCleanup);
}

void UNeonInterface::Deinitialize()
{
	FWorldDelegates::OnWorldCleanup.RemoveAll(this);
	RemoveWidgets();
	if (Input && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().UnregisterInputPreProcessor(Input);
	}
	Input.Reset();
	Hud.Reset();
	MenuWidget.Reset();
	Widgets.Reset();
	Map.Reset();
	FNeonStyle::Get().Release();
	Super::Deinitialize();
}

void UNeonInterface::OnWorldCleanup(UWorld* World, bool bSessionEnded, bool bCleanupResources)
{
	if (World == GetWorld())
	{
		Map.Reset();
		RemoveWidgets();
		bPausedByMenu = false;
	}
}

TStatId UNeonInterface::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UNeonInterface, STATGROUP_Tickables);
}

// ---- Widgets ----

void UNeonInterface::ShowWidgets()
{
	UWorld* World = GetWorld();
	UGameViewportClient* Viewport = World ? World->GetGameViewport() : nullptr;
	if (!Viewport || ShownIn == World || !FSlateApplication::IsInitialized())
	{
		return;
	}
	// New ones for every world, because they remember its times.
	Hud = SNew(SNeonHud, this);
	MenuWidget = SNew(SNeonMenu, this);
	const TWeakPtr<SNeonMenu> WeakMenu = MenuWidget;
	Widgets = SNew(SOverlay)
		.Visibility(EVisibility::SelfHitTestInvisible)
		+ SOverlay::Slot()
		[
			Hud.ToSharedRef()
		]
		+ SOverlay::Slot()
		[
			SNew(SBackgroundBlur)
			.Visibility_Lambda([WeakMenu]() { const TSharedPtr<SNeonMenu> Open = WeakMenu.Pin(); return Open && Open->GetBlur() > 0 ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
			.BlurStrength_Lambda([WeakMenu]() { const TSharedPtr<SNeonMenu> Open = WeakMenu.Pin(); return Open ? Open->GetBlur() : 0; })
		]
		+ SOverlay::Slot()
		[
			MenuWidget.ToSharedRef()
		];
	if (!Input)
	{
		Input = MakeShared<FNeonMenuInput>(this);
		FSlateApplication::Get().RegisterInputPreProcessor(Input);
	}
	Input->Menu = MenuWidget;
	Input->Forget();
	Viewport->AddViewportWidgetContent(Widgets.ToSharedRef(), 10);
	ShownIn = World;
	MenuWidget->Show(Menu, true);
	ApplyInputMode();
}

void UNeonInterface::RemoveWidgets()
{
	UWorld* World = ShownIn.Get();
	if (UGameViewportClient* Viewport = World && Widgets ? World->GetGameViewport() : nullptr)
	{
		Viewport->RemoveViewportWidgetContent(Widgets.ToSharedRef());
	}
	ShownIn.Reset();
}

bool UNeonInterface::IsHidden() const
{
	const ANeonGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<ANeonGameMode>() : nullptr;
	return bHidden || (Mode && Mode->IsBenchmarkRunning());
}

bool UNeonInterface::IsInputBlocked() const
{
	const UNeonLoading* Loading = UNeonLoading::Get(this);
	return Loading && !Loading->IsDone();
}

void UNeonInterface::PlaySound(FName Sound) const
{
	if (UNeonAudio* Audio = UNeonAudio::Get(this))
	{
		Audio->Play(Sound);
	}
}

// ---- Opening and closing ----

void UNeonInterface::Open(ENeonMenu NewMenu)
{
	if (NewMenu == ENeonMenu::None)
	{
		CloseAll();
		return;
	}
	if (NewMenu == ENeonMenu::Title || NewMenu == ENeonMenu::Failed)
	{
		Stack.Reset(); // Nothing lies behind these.
	}
	Stack.Remove(NewMenu);
	Stack.Add(NewMenu);
	ApplyMenu(true);
}

void UNeonInterface::Back()
{
	if (Stack.Num() == 1 && Stack[0] == ENeonMenu::Title)
	{
		return;
	}
	if (Stack.Num() > 0)
	{
		Stack.Pop();
		ApplyMenu(false);
	}
}

void UNeonInterface::CloseAll()
{
	if (Stack.Num() > 0)
	{
		Stack.Reset();
		ApplyMenu(false);
	}
}

void UNeonInterface::ApplyMenu(bool bNew)
{
	const ENeonMenu Before = Menu;
	Menu = Stack.IsEmpty() ? ENeonMenu::None : Stack.Last();
	if (Before == ENeonMenu::Settings && Menu != ENeonMenu::Settings)
	{
		UNeonUserSettings::Get()->SaveSettings();
	}
	if (Menu == ENeonMenu::Title)
	{
		ReadSavedText();
	}
	if (MenuWidget)
	{
		MenuWidget->Show(Menu, bNew);
	}
	if ((Before == ENeonMenu::None) != (Menu == ENeonMenu::None))
	{
		ApplyInputMode();
	}
	UpdatePause();
}

void UNeonInterface::ApplyInputMode()
{
	APlayerController* Player = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (!Player || !Player->IsLocalController())
	{
		return;
	}
	if (MenuWidget)
	{
		MenuWidget->ForgetKeys();
	}
	// The game must not go on with keys that were down when the menu opened.
	Player->FlushPressedKeys();
	Player->SetShowMouseCursor(IsOpen());
	if (IsOpen())
	{
		Player->SetInputMode(FInputModeUIOnly());
	}
	else
	{
		Player->SetInputMode(FInputModeGameOnly());
	}
}

void UNeonInterface::UpdatePause()
{
	UWorld* World = GetWorld();
	const bool bPause = !Stack.IsEmpty() && Stack[0] != ENeonMenu::Title;
	if (World && bPause != bPausedByMenu && (bPausedByMenu || !World->IsPaused()))
	{
		if (UGameplayStatics::SetGamePaused(World, bPause))
		{
			bPausedByMenu = bPause;
		}
	}
}

// ---- What the player chose ----

void UNeonInterface::Continue()
{
	CloseAll();
	if (OnContinue.IsBound())
	{
		OnContinue.Broadcast();
		return;
	}
	UNeonGame* Game = UNeonGame::Get(this);
	ANeonCharacter* Player = ANeonCharacter::Get(this);
	if (Game && Game->Load() && Player && Game->GetProgress().bHasPlace)
	{
		Player->MoveTo(Game->GetProgress().Place);
	}
}

void UNeonInterface::NewGame()
{
	CloseAll();
	if (OnNewGame.IsBound())
	{
		OnNewGame.Broadcast();
		return;
	}
	if (UNeonGame* Game = UNeonGame::Get(this))
	{
		Game->StartNew();
	}
	const AActor* Start = UGameplayStatics::GetActorOfClass(this, APlayerStart::StaticClass());
	if (ANeonCharacter* Player = ANeonCharacter::Get(this); Player && Start)
	{
		Player->MoveTo(Start->GetActorTransform());
	}
}

void UNeonInterface::StartMission(FName Mission)
{
	CloseAll();
	if (OnStartMission.IsBound())
	{
		OnStartMission.Broadcast(Mission);
	}
	else if (UNeonMissions* Missions = UNeonMissions::Get(this))
	{
		if (UNeonGame* Game = UNeonGame::Get(this))
		{
			Game->Load(); // From the start screen the progress isn't there yet.
		}
		Missions->Start(Mission);
	}
}

void UNeonInterface::RestartCheckpoint()
{
	CloseAll();
	if (UNeonMissions* Missions = UNeonMissions::Get(this))
	{
		Missions->RestartFromCheckpoint();
	}
}

void UNeonInterface::AbortMission()
{
	CloseAll();
	if (UNeonMissions* Missions = UNeonMissions::Get(this))
	{
		Missions->Abort();
	}
}

bool UNeonInterface::SaveGame()
{
	UNeonGame* Game = UNeonGame::Get(this);
	return Game && Game->Save();
}

void UNeonInterface::LeaveToTitle()
{
	SaveGame();
	ClearWaypoint();
	CloseAll();
	if (UNeonMissions* Missions = UNeonMissions::Get(this))
	{
		Missions->Abort();
	}
	OnLeaveToTitle.Broadcast();
	if (Menu != ENeonMenu::Title)
	{
		Open(ENeonMenu::Title);
	}
}

void UNeonInterface::RunBenchmark()
{
	CloseAll();
	if (ANeonGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<ANeonGameMode>() : nullptr)
	{
		Mode->StartBenchmark();
	}
}

void UNeonInterface::QuitGame()
{
	if (APlayerController* Player = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr)
	{
		UKismetSystemLibrary::QuitGame(this, Player, EQuitPreference::Quit, false);
	}
}

// ---- Numbers for the menus ----

static FString FormatMoney(int32 Yen)
{
	return FString::Printf(TEXT("%s yen"), *FString::FormatAsNumber(Yen));
}

FNeonProgressText UNeonInterface::GetProgressText() const
{
	FNeonProgressText Text;
	if (const UNeonGame* Game = UNeonGame::Get(this))
	{
		Text.Money = FormatMoney(Game->GetProgress().Money);
		const int32 Minutes = FMath::FloorToInt32((Game->GetProgress().SecondsPlayed + SecondsSinceSave) / 60);
		Text.Played = Minutes < 60 ? FString::Printf(TEXT("%d min"), Minutes) : FString::Printf(TEXT("%d h %02d min"), Minutes / 60, Minutes % 60);
	}
	return Text;
}

void UNeonInterface::ReadSavedText()
{
	// Reads the file without changing the progress that is running.
	SavedText.Reset();
	const UNeonGame* Game = UNeonGame::Get(this);
	const UNeonSave* Save = Game && Game->HasSave() ? Cast<UNeonSave>(UGameplayStatics::LoadGameFromSlot(TEXT("Amagiri"), 0)) : nullptr;
	const UNeonMissions* Missions = UNeonMissions::Get(this);
	if (Save)
	{
		SavedText = FString::Printf(TEXT("%d of %d missions   %s"), Save->MissionsDone.Num(), FMath::Max(Missions ? Missions->GetMissions().Num() : 0, 3), *FormatMoney(Save->Money));
	}
}

// ---- Waypoint ----

void UNeonInterface::SetWaypoint(const FVector2D& Place)
{
	UNeonHudModel* Model = UNeonHudModel::Get(this);
	const UNeonCity* City = UNeonCity::Get(this);
	if (!Model)
	{
		return;
	}
	FVector At(Place, 0);
	if (const ANeonCharacter* Player = ANeonCharacter::Get(this))
	{
		At.Z = Player->GetActorLocation().Z;
	}
	if (City && City->IsReady())
	{
		City->FindGround(At, At, 5000);
	}
	Model->SetMarker(TEXT("Waypoint"), ENeonMarker::Goal, At, TEXT("Waypoint"));
}

void UNeonInterface::ClearWaypoint()
{
	if (UNeonHudModel* Model = UNeonHudModel::Get(this))
	{
		Model->RemoveMarker(TEXT("Waypoint"));
	}
}

void UNeonInterface::UpdateWaypoint()
{
	const UNeonHudModel* Model = UNeonHudModel::Get(this);
	const FNeonMarker* Waypoint = Model ? Model->FindMarker(TEXT("Waypoint")) : nullptr;
	const ANeonCharacter* Player = Waypoint ? ANeonCharacter::Get(this) : nullptr;
	if (Player && FVector::Dist2D(Player->GetVehicle() ? Player->GetVehicle()->GetActorLocation() : Player->GetActorLocation(), Waypoint->GetPlace()) < GetDefault<UNeonInterfaceSettings>()->WaypointReached)
	{
		ClearWaypoint();
	}
}

// ---- Every frame ----

void UNeonInterface::UpdateOverlay()
{
	// The O key and the menu both switch the overlay. Whoever did it last is right.
	const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	ANeonHUD* Overlay = Controller ? Cast<ANeonHUD>(Controller->GetHUD()) : nullptr;
	if (!Overlay)
	{
		return;
	}
	UNeonUserSettings* Settings = UNeonUserSettings::Get();
	if (bOverlayKnown && Overlay->IsOverlayShown() != bWasOverlay)
	{
		Settings->bFrameOverlay = Overlay->IsOverlayShown();
	}
	else if (Overlay->IsOverlayShown() != Settings->bFrameOverlay)
	{
		Overlay->ToggleOverlay();
	}
	bWasOverlay = Overlay->IsOverlayShown();
	bOverlayKnown = true;
}

void UNeonInterface::Tick(float DeltaTime)
{
	UWorld* World = GetWorld();
	if (!World || !World->IsGameWorld() || !World->HasBegunPlay())
	{
		return;
	}
	if (ShownIn != World)
	{
		ShowWidgets();
		bOverlayKnown = false;
		UNeonUserSettings::Get()->ApplyChoices(this);
#if !UE_BUILD_SHIPPING
		// -NeonShowMenu=Pause opens a menu at the start, for pictures.
		FString Name;
		if (FParse::Value(FCommandLine::Get(), TEXT("NeonShowMenu="), Name))
		{
			static const TMap<FString, ENeonMenu> Names = {{TEXT("Title"), ENeonMenu::Title}, {TEXT("Pause"), ENeonMenu::Pause}, {TEXT("Settings"), ENeonMenu::Settings}, {TEXT("Map"), ENeonMenu::Map},
				{TEXT("Failed"), ENeonMenu::Failed}, {TEXT("Credits"), ENeonMenu::Credits}, {TEXT("Missions"), ENeonMenu::Missions}};
			Open(Names.FindRef(Name));
		}
#endif
	}
	if (const UNeonGame* Game = UNeonGame::Get(this))
	{
		const double Saved = Game->GetProgress().SecondsPlayed;
		SecondsSinceSave = Saved == SavedSeconds ? SecondsSinceSave + DeltaTime : 0;
		SavedSeconds = Saved;
	}
	UpdatePause();
	UpdateOverlay();
	Map.Load(World);
	Map.Update(World, DeltaTime);
	if (!IsOpen())
	{
		UpdateWaypoint();
	}
}
