// Tests for the missions without anybody at the keys. They aren't part of the build that people play.
//
//   play 200 LOG -NeonMissionTest=skip        every mission from start to end, each stage skipped after a moment
//   play 300 LOG -NeonMissionTest=break       every stage: fail, try again, leave, and look for things that stay behind
//   play 400 LOG -RenderOffscreen -NeonMissionTest=film -NeonFilm=/path      a picture of every shot of every scene and of the start of every stage
//   Add -NeonMission=Blackout to test only one, and -NeonStage=3 to begin there.
#include "CoreMinimal.h"

#if !UE_BUILD_SHIPPING

#include "Engine/Engine.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformMisc.h"
#include "Misc/CommandLine.h"
#include "Misc/DelayedAutoRegister.h"
#include "Misc/Parse.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonCrowd.h"
#include "NeonGuard.h"
#include "NeonHudModel.h"
#include "NeonInteractions.h"
#include "NeonInterface.h"
#include "NeonLoading.h"
#include "NeonMission.h"
#include "NeonPolice.h"
#include "NeonScene.h"
#include "NeonVehicle.h"
#include "NeonWeather.h"
#include "Tickable.h"
#include "UnrealClient.h"

class FNeonMissionsTest final : public FTickableGameObject
{
public:
	explicit FNeonMissionsTest(const FString& InKind)
		: Kind(InKind)
	{
	}

	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(FNeonMissionsTest, STATGROUP_Tickables); }
	virtual bool IsTickableWhenPaused() const override { return true; }

	virtual void Tick(float DeltaTime) override
	{
		World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
		if (!World)
		{
			for (const FWorldContext& Context : GEngine->GetWorldContexts())
			{
				World = Context.World() && Context.World()->IsGameWorld() ? Context.World() : World;
			}
		}
		Missions = World ? UNeonMissions::Get(World) : nullptr;
		const UNeonLoading* Loading = World ? UNeonLoading::Get(World) : nullptr;
		if (!Missions || !ANeonCharacter::Get(World) || (Loading && !Loading->IsDone()) || World->GetTimeSeconds() < 3)
		{
			return;
		}
		Seconds += DeltaTime;
		if (!bBegun)
		{
			bBegun = true;
			if (UNeonInterface* Interface = UNeonInterface::Get(World))
			{
				Interface->CloseAll();
			}
			FString Only;
			FParse::Value(FCommandLine::Get(), TEXT("NeonMission="), Only);
			FParse::Value(FCommandLine::Get(), TEXT("NeonStage="), FirstStage);
			for (const FNeonMissionInfo& Info : Missions->GetMissions())
			{
				if (Only.IsEmpty() || Info.Id.ToString().Contains(Only))
				{
					Ids.Add(Info.Id);
				}
			}
			CountWorld(ActorsBefore);
			Say(FString::Printf(TEXT("%s, %d missions"), *Kind, Ids.Num()));
			StartNext();
			return;
		}
		if (Kind == TEXT("break"))
		{
			TickBreak();
		}
		else if (Kind == TEXT("film") && TickFilm())
		{
			// A scene is on. It ends by itself.
		}
		else
		{
			TickSkip();
		}
	}

private:
	void Say(const FString& Text) const { UE_LOG(LogTemp, Display, TEXT("NEON missiontest %6.1f %s"), Seconds, *Text); }
	void Problem(const FString& Text)
	{
		++Problems;
		UE_LOG(LogTemp, Display, TEXT("NEON missiontest %6.1f PROBLEM %s"), Seconds, *Text);
	}

	void StartNext()
	{
		if (!Ids.IsValidIndex(Mission))
		{
			Say(FString::Printf(TEXT("finished, %d problems"), Problems));
			FPlatformMisc::RequestExit(false);
			Ids.Reset();
			return;
		}
		Say(FString::Printf(TEXT("start %s"), *Ids[Mission].ToString()));
		Stage = FirstStage;
		Step = 0;
		LastStage = -1;
		Missions->StartAt(Ids[Mission], Stage);
		Until = Seconds + 1.5;
	}

	void CountWorld(TMap<FName, int32>& Out) const
	{
		Out.Reset();
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			// The crowd and the traffic come and go by themselves.
			const ANeonPedestrian* Person = Cast<ANeonPedestrian>(*It);
			if ((Person && (Person->bScripted || Person->FindComponentByClass<UNeonGuard>())) || It->IsA<ANeonVehicle>() || It->IsA<ANeonScene>() || It->IsA<ANeonViewfinder>() || It->IsA<AStaticMeshActor>())
			{
				++Out.FindOrAdd(It->GetClass()->GetFName());
			}
		}
	}

	/** Looks whether everything is as it was before the mission. */
	void CheckClean(const TCHAR* When)
	{
		TMap<FName, int32> Now;
		CountWorld(Now);
		for (const auto& [Name, Count] : Now)
		{
			const int32 Before = ActorsBefore.FindRef(Name);
			if (Count > Before)
			{
				Problem(FString::Printf(TEXT("%s: %d more of %s"), When, Count - Before, *Name.ToString()));
			}
		}
		ActorsBefore = Now;
		const UNeonHudModel* Hud = UNeonHudModel::Get(World);
		const ANeonCharacter* Player = ANeonCharacter::Get(World);
		const APlayerController* Controller = World->GetFirstPlayerController();
		const ANeonWeather* Weather = ANeonWeather::Get(World);
		const auto Check = [&](bool bGood, const TCHAR* What)
		{
			if (!bGood)
			{
				Problem(FString::Printf(TEXT("%s: %s"), When, What));
			}
		};
		Check(!Player->IsFrozen(), TEXT("the player is frozen"));
		Check(Controller->GetViewTarget() == Player, TEXT("the camera isn't on the player"));
		Check(!Hud->bCinema, TEXT("black bars"));
		Check(Hud->GetObjective().IsEmpty(), TEXT("an objective is left"));
		Check(Hud->GetTimer() < 0, TEXT("a timer runs"));
		Check(Hud->BarShare < 0, TEXT("a bar is left"));
		Check(!Hud->FindMarker(TEXT("Goal")), TEXT("a goal is left"));
		Check(!Weather || Weather->GetPower() > 0.99f, TEXT("no power"));
		Check(!UNeonPolice::Get(World) || UNeonPolice::Get(World)->GetWanted() == 0, TEXT("police"));
		FVector Ground;
		Check(UNeonCity::Get(World)->FindGround(UNeonMissions::GetFeet(*Player) + FVector(0, 0, 100), Ground), TEXT("no ground below the player"));
	}

	void TakePicture(const FString& Name) const
	{
		FString Folder;
		FParse::Value(FCommandLine::Get(), TEXT("NeonFilm="), Folder);
		FScreenshotRequest::RequestScreenshot(Folder / FString::Printf(TEXT("%s_%d_%s.png"), *Ids[Mission].ToString(), Missions->GetStage(), *Name), true, false);
	}

	/** One picture in the second half of every shot */
	bool TickFilm()
	{
		TActorIterator<ANeonScene> Scene(World);
		if (!Missions->IsInScene() || !Scene)
		{
			if (Missions->IsRunning() && Seconds > Until - 0.5 && PictureStage != Missions->GetStage())
			{
				PictureStage = Missions->GetStage();
				TakePicture(TEXT("play"));
			}
			return false;
		}
		Until = Seconds + 3;
		const int32 Id = Scene->GetUniqueID() * 100 + Scene->GetShot();
		if (Id != PictureShot && Scene->GetShare() > 0.55f)
		{
			PictureShot = Id;
			TakePicture(FString::Printf(TEXT("scene%d"), Scene->GetShot()));
		}
		return true;
	}

	void TickSkip()
	{
		if (Missions->HasFailed())
		{
			Problem(FString::Printf(TEXT("%s failed: %s"), *Ids[Mission].ToString(), *Missions->GetFailReason()));
			Missions->Abort();
			++Mission;
			StartNext();
			return;
		}
		if (!Missions->IsRunning())
		{
			if (Seconds > Until)
			{
				Say(FString::Printf(TEXT("%s is over"), *Ids[Mission].ToString()));
				if (UNeonInterface* Interface = UNeonInterface::Get(World))
				{
					Interface->CloseAll();
				}
				// The player keeps the car.
				++ActorsBefore.FindOrAdd(ANeonVehicle::StaticClass()->GetFName());
				CheckClean(TEXT("after the end"));
				++Mission;
				StartNext();
			}
			return;
		}
		if (Missions->GetStage() != LastStage)
		{
			LastStage = Missions->GetStage();
			Until = Seconds + 3;
		}
		if (Seconds > Until)
		{
			Until = Seconds + 3;
			const UNeonHudModel* Hud = UNeonHudModel::Get(World);
			const FVector Feet = UNeonMissions::GetFeet(*ANeonCharacter::Get(World));
			const FNeonMarker* Goal = Hud->FindMarker(TEXT("Goal"));
			Say(FString::Printf(TEXT("%s stage %d scene %d things %d at %.0f %.0f %.0f m, goal %.0f m away, \"%s\""), *Ids[Mission].ToString(), LastStage, Missions->IsInScene(), Missions->GetMission()->CountThings(), Feet.X / 100, Feet.Y / 100,
				Feet.Z / 100, Goal ? FVector::Dist2D(Goal->GetPlace(), Feet) / 100 : -1, *Hud->GetObjective()));
			Missions->SkipStage();
		}
	}

	/** Every stage: starts there, fails, tries again, leaves, starts twice. */
	void TickBreak()
	{
		if (Seconds < Until)
		{
			return;
		}
		Until = Seconds + 1.5;
		FNeonMission* Current = Missions->GetMission();
		switch (Step++)
		{
		case 0:
			if (!Current || Missions->GetStage() < Stage)
			{
				Problem(FString::Printf(TEXT("stage %d didn't start"), Stage));
			}
			else
			{
				Current->Fail(TEXT("Test"));
			}
			break;
		case 1:
			if (!Missions->HasFailed())
			{
				Problem(FString::Printf(TEXT("stage %d didn't fail"), Stage));
			}
			break;
		case 2:
			Missions->RestartFromCheckpoint();
			break;
		case 3:
			if (Missions->HasFailed() || !Missions->IsRunning() || (UNeonInterface::Get(World) && UNeonInterface::Get(World)->IsOpen()))
			{
				Problem(FString::Printf(TEXT("stage %d didn't begin again"), Stage));
			}
			Missions->RestartFromCheckpoint();
			Missions->RestartFromCheckpoint();
			break;
		case 4:
			// The player dies in the middle of it.
			ANeonCharacter::Get(World)->Hurt(5, FVector::ZeroVector);
			break;
		case 5:
			Say(FString::Printf(TEXT("%s stage %d: %s"), *Ids[Mission].ToString(), Stage, Missions->HasFailed() ? *Missions->GetFailReason() : TEXT("still runs after dying")));
			Missions->RestartFromCheckpoint();
			break;
		case 6:
			Missions->Abort();
			break;
		default:
			CheckClean(*FString::Printf(TEXT("%s stage %d"), *Ids[Mission].ToString(), Stage));
			++Stage;
			Step = 0;
			Missions->StartAt(Ids[Mission], Stage);
			if (Missions->GetMission() && Stage >= Missions->GetMission()->GetStageCount())
			{
				Missions->Abort();
				++Mission;
				StartNext();
			}
			break;
		}
	}

	FString Kind;
	UWorld* World = nullptr;
	UNeonMissions* Missions = nullptr;
	TArray<FName> Ids;
	bool bBegun = false;
	double Seconds = 0;
	double Until = 0;
	int32 Mission = 0;
	int32 Stage = 0;
	int32 FirstStage = 0;
	int32 LastStage = -1;
	int32 Step = 0;
	int32 Problems = 0;
	int32 PictureShot = -1;
	int32 PictureStage = -1;
	TMap<FName, int32> ActorsBefore;
};

static TUniquePtr<FNeonMissionsTest> Test;
static FDelayedAutoRegisterHelper Register(EDelayedRegisterRunPhase::EndOfEngineInit, []
{
	FString Kind;
	if (FParse::Value(FCommandLine::Get(), TEXT("NeonMissionTest="), Kind))
	{
		Test = MakeUnique<FNeonMissionsTest>(Kind);
	}
});

#endif
