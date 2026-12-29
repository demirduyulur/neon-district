#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "NeonGame.h"
#include "NeonMinimap.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"

#include "NeonInterface.generated.h"

class FNeonMenuInput;
class SNeonHud;
class SNeonMenu;
class SWidget;

enum class ENeonMenu : uint8
{
	None,
	/** Start screen: continue, new game, settings, quit */
	Title,
	Pause,
	Settings,
	/** The large map with missions */
	Map,
	/** Mission failed or busted: try again, leave */
	Failed,
	Credits,
	/** Choose a mission, from the start screen */
	Missions,
};

DECLARE_MULTICAST_DELEGATE_OneParam(FNeonMissionPicked, FName);

/** Numbers of the interface that can be tuned in Config/DefaultGame.ini. cm and seconds, sizes in units of a screen that is 1080 high. */
UCLASS(Config = Game, DefaultConfig)
class UNeonInterfaceSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/** From the middle of the minimap to its rim on foot */
	UPROPERTY(Config, EditAnywhere, Category = "Minimap")
	float MapReachWalking = 8500;

	/** The same in a car, slow and at 140 km/h */
	UPROPERTY(Config, EditAnywhere, Category = "Minimap")
	FVector2D MapReachDriving = FVector2D(11000, 23000);

	/** The player's own waypoint disappears this close to it. */
	UPROPERTY(Config, EditAnywhere, Category = "Minimap")
	float WaypointReached = 1500;

	/** How long the name of a street stays after the player came into it */
	UPROPERTY(Config, EditAnywhere, Category = "HUD")
	float StreetSeconds = 6;

	/** The objective gets quieter after this time. */
	UPROPERTY(Config, EditAnywhere, Category = "HUD")
	float ObjectiveSeconds = 9;

	/** Units per second */
	UPROPERTY(Config, EditAnywhere, Category = "Menus")
	float CreditsSpeed = 62;
};

/** Numbers as the menus show them. */
struct FNeonProgressText
{
	FString Money;
	FString Played;
};

/** Shows the HUD and the menus, drawn with Slate. The rest of the game opens and closes menus here. */
UCLASS()
class UNeonInterface : public UGameInstanceSubsystem, public FTickableGameObject
{
	GENERATED_BODY()

public:
	static UNeonInterface* Get(const UObject* WorldContext);

	void Open(ENeonMenu Menu);
	/** Back to the menu before, or to the game. */
	void Back();
	void CloseAll();
	ENeonMenu GetMenu() const { return Menu; }
	bool IsOpen() const { return Menu != ENeonMenu::None; }
	/** Hides everything, for the benchmark and pictures. */
	void SetHidden(bool bNewHidden) { bHidden = bNewHidden; }

	// What the player chose in a menu. The menus are already closed when these are called. The game mode listens and
	// loads, resets or moves things. If nobody listens, the interface does the simplest thing that works.
	FNeonEvent OnContinue;
	FNeonEvent OnNewGame;
	/** From the start screen or the map. In the open city the player drives there instead. */
	FNeonMissionPicked OnStartMission;
	/** The game is saved already. Whoever listens opens the start screen. */
	FNeonEvent OnLeaveToTitle;

	void Continue();
	void NewGame();
	void StartMission(FName Mission);
	void LeaveToTitle();
	void RestartCheckpoint();
	void AbortMission();
	bool SaveGame();
	void RunBenchmark();
	void QuitGame();

	/** The player touched a controller last, so prompts show its buttons. */
	bool IsUsingGamepad() const { return bGamepad; }
	void SetUsingGamepad(bool bNewGamepad) { bGamepad = bNewGamepad; }
	bool IsHidden() const;
	/** Nothing can be pressed while the loading screen covers everything. */
	bool IsInputBlocked() const;
	FNeonMap& GetMap() { return Map; }
	FNeonProgressText GetProgressText() const;
	/** What the save file holds in a few words, or empty */
	const FString& GetSavedText() const { return SavedText; }
	/** Move, Accept or Back */
	void PlaySound(FName Sound) const;

	/** Where the player wants to go. It shows on the map with a way to it, and disappears on arrival. */
	void SetWaypoint(const FVector2D& Place);
	void ClearWaypoint();

	// USubsystem
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	// FTickableGameObject
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual ETickableTickType GetTickableTickType() const override { return IsTemplate() ? ETickableTickType::Never : ETickableTickType::Always; }
	virtual bool IsTickableWhenPaused() const override { return true; }
	virtual UWorld* GetTickableGameObjectWorld() const override { return GetWorld(); }

protected:
	ENeonMenu Menu = ENeonMenu::None;
	bool bHidden = false;

private:
	void OnWorldCleanup(UWorld* World, bool bSessionEnded, bool bCleanupResources);
	void ShowWidgets();
	void RemoveWidgets();
	/** Mouse, keys and pause follow the open menu. */
	void ApplyMenu(bool bNew);
	void ApplyInputMode();
	void UpdatePause();
	void UpdateWaypoint();
	void UpdateOverlay();
	void ReadSavedText();

	/** The open menus, the newest last. */
	TArray<ENeonMenu> Stack;
	FNeonMap Map;
	TSharedPtr<SNeonHud> Hud;
	TSharedPtr<SNeonMenu> MenuWidget;
	/** Both, in the order they lie on the screen */
	TSharedPtr<SWidget> Widgets;
	TSharedPtr<FNeonMenuInput> Input;
	TWeakObjectPtr<UWorld> ShownIn;
	FString SavedText;
	/** The save file only counts at every save. This is the time since then. */
	double SavedSeconds = -1;
	double SecondsSinceSave = 0;
	bool bGamepad = false;
	bool bPausedByMenu = false;
	bool bOverlayKnown = false;
	bool bWasOverlay = false;
};
