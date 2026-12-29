#include "CoreMinimal.h"

#if !UE_BUILD_SHIPPING

#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Parse.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonHudModel.h"
#include "NeonInterface.h"
#include "NeonLoading.h"
#include "NeonPolice.h"
#include "NeonUserSettings.h"
#include "NeonVehicle.h"
#include "UnrealClient.h"

/**
 * Brings the interface into every state and takes a picture of each, the interface included:
 * -NeonInterfaceTest=/path/folder, and -NeonInterfaceSteps=Walk,Pause for only a few of them.
 */
class FNeonInterfaceTest
{
public:
	explicit FNeonInterfaceTest(const FString& NewFolder)
		: Folder(NewFolder)
	{
		AddSteps();
		FString Wanted;
		if (FParse::Value(FCommandLine::Get(), TEXT("NeonInterfaceSteps="), Wanted, false))
		{
			TArray<FString> Names;
			Wanted.ParseIntoArray(Names, TEXT(","));
			Steps.RemoveAll([&Names](const FStep& Step) { return !Names.Contains(Step.Name); });
		}
		Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(this, &FNeonInterfaceTest::Tick));
	}

private:
	struct FStep
	{
		FString Name;
		/** World seconds until the picture. Menus stop them, so real seconds count there. */
		float Seconds = 1;
		TFunction<void()> Do;
	};

	UWorld* World() const { return GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr; }
	UNeonHudModel* Hud() const { return UNeonHudModel::Get(World()); }
	UNeonInterface* Interface() const { return UNeonInterface::Get(World()); }
	ANeonCharacter* Player() const { return ANeonCharacter::Get(World()); }

	void Add(const TCHAR* Name, float Seconds, TFunction<void()> Do)
	{
		Steps.Add({Name, Seconds, MoveTemp(Do)});
	}

	void Clear()
	{
		Interface()->CloseAll();
		Hud()->SetObjective(FString());
		Hud()->SilenceAll();
		Hud()->StopTimer();
		Hud()->SetBar(FString(), -1);
		Hud()->SetPrompt(FString());
		Hud()->RemoveMarker(TEXT("TestGoal"));
		Hud()->RemoveMarker(TEXT("TestEnemy"));
		Hud()->RemoveMarker(TEXT("TestMission"));
		Hud()->bCinema = false;
		Hud()->Fade(0, 0);
		UNeonPolice::Get(World())->SetWanted(0);
		Interface()->ClearWaypoint();
		Interface()->SetUsingGamepad(false);
	}

	void AddSteps()
	{
		Add(TEXT("Walk"), 2, [this]
		{
			Clear();
			const FVector Here = Player()->GetActorLocation();
			Hud()->SetObjective(TEXT("Bring the red umbrella to the tower plaza"));
			Hud()->SetMarker(TEXT("TestGoal"), ENeonMarker::Goal, Here + Player()->GetActorForwardVector() * 9000 + FVector(0, 1500, 0), TEXT("Tower Plaza"));
			Hud()->SetMarker(TEXT("TestMission"), ENeonMarker::Mission, Here + FVector(-3000, -26000, 0), TEXT("Blackout"));
			Hud()->SetMarker(TEXT("TestEnemy"), ENeonMarker::Enemy, Here + Player()->GetActorForwardVector() * 2500, FString());
		});
		Add(TEXT("Quiet"), 13, [this] {});
		Add(TEXT("Talk"), 1.2f, [this]
		{
			Clear();
			Hud()->SetObjective(TEXT("Follow Ren without being seen, and don't lose sight of the umbrella in the crowd"));
			Hud()->Say(TEXT("Tomoe"), TEXT("He keeps looking over his shoulder. Stay behind the vending machines, and whatever you do, don't let him see that umbrella of yours."), 6);
			Hud()->SetPrompt(TEXT("Open the power box"), 0.62f);
			Hud()->StartTimer(83);
			Hud()->SetBar(TEXT("Suspicion"), 0.64f);
			Hud()->Notify(TEXT("Checkpoint reached"));
			Hud()->Notify(TEXT("+ ¥12,000"));
		});
		Add(TEXT("Pad"), 1, [this]
		{
			Clear();
			Interface()->SetUsingGamepad(true);
			Hud()->SetPrompt(TEXT("Take the taxi"));
			Hud()->StartTimer(8.6f);
			Hud()->Say(TEXT("Aki"), TEXT("Got it."), 4);
		});
		Add(TEXT("Wanted"), 1.6f, [this]
		{
			Clear();
			UNeonPolice::Get(World())->SetWanted(2);
			Hud()->SetObjective(TEXT("Lose the police"));
		});
		Add(TEXT("Title"), 1.3f, [this]
		{
			Clear();
			Hud()->ShowTitle(TEXT("The Red Umbrella"), TEXT("Mission 1"), 4);
		});
		Add(TEXT("Hurt"), 0.35f, [this]
		{
			Clear();
			Hud()->ShowTitle(FString(), FString(), 0);
			Player()->Hurt(0.75f, Player()->GetActorLocation() + FVector(300, 0, 0));
			Hud()->FlashHurt(0.8f);
		});
		Add(TEXT("Cinema"), 1.6f, [this]
		{
			Clear();
			Player()->Heal();
			Hud()->bCinema = true;
			Hud()->Say(TEXT("Ren"), TEXT("You are late. The rain washed the address away, and I have been standing here for an hour. Do you know how long an hour is, out here?"), 6);
		});
		Add(TEXT("Drive"), 3, [this]
		{
			Clear();
			ANeonCharacter* Me = Player();
			if (ANeonVehicle* Car = ANeonVehicle::Spawn(World(), TEXT("Kitsune"), FTransform(Me->GetActorRotation(), Me->GetActorLocation() + Me->GetActorForwardVector() * 500)))
			{
				Me->EnterVehicle(Car, true);
				Car->TakeHit(0.45f, Car->GetActorLocation());
			}
			Hud()->SetObjective(TEXT("Drive to the garage"));
			FTransform Garage;
			if (const UNeonCity* City = UNeonCity::Get(World()); City && City->FindPlace(TEXT("Garage"), Garage))
			{
				Hud()->SetMarker(TEXT("TestGoal"), ENeonMarker::Goal, Garage.GetLocation(), TEXT("Garage"));
			}
		});
		const auto Menu = [this](const TCHAR* Name, ENeonMenu Which, float Seconds)
		{
			Add(Name, Seconds, [this, Which] { Interface()->CloseAll(); Interface()->Open(Which); });
		};
		Menu(TEXT("PauseMenu"), ENeonMenu::Pause, 1);
		Menu(TEXT("SettingsMenu"), ENeonMenu::Settings, 1);
		Menu(TEXT("MapMenu"), ENeonMenu::Map, 1.5f);
		Menu(TEXT("FailedMenu"), ENeonMenu::Failed, 1);
		Menu(TEXT("CreditsMenu"), ENeonMenu::Credits, 9);
		Menu(TEXT("MissionsMenu"), ENeonMenu::Missions, 1);
		Menu(TEXT("TitleMenu"), ENeonMenu::Title, 3);
	}

	bool Tick(float DeltaSeconds)
	{
		const UNeonLoading* Loading = UNeonLoading::Get(World());
		if (!World() || !World()->HasBegunPlay() || !Hud() || !Interface() || !Player() || (Loading && !Loading->IsDone()))
		{
			return true;
		}
		const double Now = FPlatformTime::Seconds();
		if (Started <= 0)
		{
			Started = Now + 3; // The city needs a moment to load.
		}
		if (Now < Started || !Steps.IsValidIndex(Index))
		{
			return true;
		}
		const FStep& Step = Steps[Index];
		if (StepSince <= 0)
		{
			UE_LOG(LogTemp, Display, TEXT("NEON interface %s"), *Step.Name);
			Step.Do();
			StepSince = Now;
			bTaken = false;
		}
		else if (!bTaken && Now - StepSince > Step.Seconds)
		{
			bTaken = true;
			Frames = 0;
			FScreenshotRequest::RequestScreenshot(Folder / Step.Name + TEXT(".png"), true, false);
		}
		else if (bTaken && ++Frames > 6)
		{
			StepSince = 0;
			if (++Index >= Steps.Num())
			{
				UE_LOG(LogTemp, Display, TEXT("NEON interface done, %d pictures"), Steps.Num());
				UKismetSystemLibrary::QuitGame(World(), World()->GetFirstPlayerController(), EQuitPreference::Quit, false);
			}
		}
		return true;
	}

	FString Folder;
	TArray<FStep> Steps;
	FTSTicker::FDelegateHandle Ticker;
	double Started = 0;
	double StepSince = 0;
	int32 Index = 0;
	int32 Frames = 0;
	bool bTaken = false;
};

static FDelayedAutoRegisterHelper StartInterfaceTest(EDelayedRegisterRunPhase::EndOfEngineInit, []
{
	FString Folder;
	if (FParse::Value(FCommandLine::Get(), TEXT("NeonInterfaceTest="), Folder))
	{
		static FNeonInterfaceTest Test(Folder);
	}
});

#endif
