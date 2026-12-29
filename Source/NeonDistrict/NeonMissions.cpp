#include "NeonMissions.h"

#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "NeonAudio.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonCourier.h"
#include "NeonHudModel.h"
#include "NeonInteractions.h"
#include "NeonInterface.h"
#include "NeonLoading.h"
#include "NeonMission.h"
#include "NeonPolice.h"
#include "NeonVehicle.h"
#include "NeonWeather.h"
#include "TimerManager.h"

/** Places that the plan of the city doesn't name, in meters, and where they look to in degrees */
struct FNeonOwnPlace
{
	const TCHAR* Name;
	double X;
	double Y;
	double Yaw;
};
static const FNeonOwnPlace OwnPlaces[] = {
	// Next to the stone fox, not on it
	{TEXT("FoxFriend"), -33.2, 2.5, 60},
	// The corner below the big screen. The other end of this sidewalk is where the men in suits come from.
	{TEXT("Handover"), 20.5, -12, 240},
	// In front of the counter of Chidori-ashi, at the end of the shopping street
	{TEXT("RamenBar"), 22.6, -45.2, 84},
	{TEXT("NetworkNode"), 27.9, -13.5, 173},
	// The corner at the station, with a view of all screens
	{TEXT("ControlBox"), -17.5, 14.5, 180},
};

static constexpr int32 TrailLength = 90;
static constexpr double TrailStep = 120;

UNeonMissions* UNeonMissions::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UNeonMissions>() : nullptr;
}

TStatId UNeonMissions::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UNeonMissions, STATGROUP_Tickables);
}

bool UNeonMissions::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return Super::ShouldCreateSubsystem(Outer) && World && World->IsGameWorld();
}

void UNeonMissions::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Missions = {MakeUmbrellaMission(), MakeBlackoutMission(), MakeTailLightsMission()};
	Courier = MakeShared<FNeonCourier>();
}

void UNeonMissions::Deinitialize()
{
	// The world is going away with everything in it.
	Active = nullptr;
	Courier = nullptr;
	Missions.Empty();
	Super::Deinitialize();
}

FTransform UNeonMissions::FindPlace(const UObject* WorldContext, FName Name)
{
	const UNeonCity* City = UNeonCity::Get(WorldContext);
	FTransform Found;
	if (City && !City->FindPlace(Name, Found))
	{
		for (const FNeonOwnPlace& Place : OwnPlaces)
		{
			if (Name == Place.Name)
			{
				Found = FTransform(FRotator(0, Place.Yaw, 0), FVector(Place.X * 100, Place.Y * 100, 0));
				const int32 Node = City->FindWalkNode(Found.GetLocation(), 6000);
				if (Node != INDEX_NONE)
				{
					Found.SetLocation(FVector(Place.X * 100, Place.Y * 100, City->GetWalkNodes()[Node].At.Z));
				}
			}
		}
	}
	FVector Ground;
	if (City && City->FindGround(Found.GetLocation() + FVector(0, 0, 150), Ground, 1200))
	{
		Found.SetLocation(Ground);
	}
	return Found;
}

FVector UNeonMissions::GetFeet(const ANeonCharacter& Player)
{
	return Player.IsDriving() ? Player.GetVehicle()->GetActorLocation() : Player.GetActorLocation() - FVector(0, 0, Player.GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
}

TArray<FNeonMissionInfo> UNeonMissions::GetMissions() const
{
	TArray<FNeonMissionInfo> Infos;
	const UNeonGame* Game = UNeonGame::Get(this);
	bool bOpen = true;
	for (const TSharedRef<FNeonMission>& Mission : Missions)
	{
		FNeonMissionInfo& Info = Infos.Add_GetRef(Mission->Describe(this));
		Info.bDone = Game && Game->IsMissionDone(Info.Id);
		Info.bOpen = bOpen;
		bOpen &= Info.bDone;
	}
	return Infos;
}

TSharedPtr<FNeonMission> UNeonMissions::Find(FName Mission) const
{
	for (const TSharedRef<FNeonMission>& Known : Missions)
	{
		// "Umbrella" finds "RedUmbrella".
		if (Mission != NAME_None && Known->Describe(this).Id.ToString().Contains(Mission.ToString()))
		{
			return Known;
		}
	}
	return nullptr;
}

bool UNeonMissions::IsInScene() const
{
	return Active && Active->IsInScene();
}

int32 UNeonMissions::GetStage() const
{
	return Active ? Active->GetStage() : INDEX_NONE;
}

// ---- Start, fail, leave ----

void UNeonMissions::StartAt(FName Mission, int32 Stage)
{
	const TSharedPtr<FNeonMission> Found = Find(Mission);
	if (!Found || !ANeonCharacter::Get(this))
	{
		return;
	}
	if (IsRunning())
	{
		Abort();
	}
	HideStarts();
	Courier->Stop(*GetWorld());
	Active = Found;
	Running = Found->Describe(this).Id;
	Checkpoint = Stage;
	RestartFromCheckpoint();
}

void UNeonMissions::RestartFromCheckpoint()
{
	if (!Active)
	{
		return;
	}
	bFailed = false;
	FailReason.Empty();
	FailMenuIn = -1;
	bPlayerDown = false;
	bPlayerBusted = false;
	Trail.Reset();
	CalmDownIn = -1;
	if (UNeonInterface* Interface = UNeonInterface::Get(this); Interface && Interface->GetMenu() == ENeonMenu::Failed)
	{
		Interface->CloseAll();
	}
	Active->Begin(GetWorld(), Checkpoint);
}

void UNeonMissions::Abort()
{
	if (Active)
	{
		Active->CleanUp();
	}
	Active = nullptr;
	Running = NAME_None;
	const bool bWasFailed = bFailed;
	bFailed = false;
	FailReason.Empty();
	FailMenuIn = -1;
	if (UNeonAudio* Audio = UNeonAudio::Get(this))
	{
		Audio->SetMusic(ENeonMusic::Calm);
	}
	if (ANeonCharacter* Player = ANeonCharacter::Get(this))
	{
		Player->SetFrozen(false);
		if (bWasFailed)
		{
			Player->Heal();
		}
	}
	if (UNeonHudModel* Hud = UNeonHudModel::Get(this))
	{
		Hud->Fade(0, 0.8f);
	}
	if (UNeonInterface* Interface = UNeonInterface::Get(this); Interface && Interface->GetMenu() == ENeonMenu::Failed)
	{
		Interface->CloseAll();
	}
}

void UNeonMissions::ShowFailure()
{
	bFailed = true;
	FailReason = Active->GetFailReason();
	FailMenuIn = 2.6f;
	UE_LOG(LogTemp, Display, TEXT("NEON mission %s failed in stage %d: %s"), *Running.ToString(), Active->GetStage(), *FailReason);
	if (ANeonCharacter* Player = ANeonCharacter::Get(this))
	{
		Player->SetFrozen(true);
	}
	UNeonHudModel* Hud = UNeonHudModel::Get(this);
	Hud->SilenceAll();
	Hud->StopTimer();
	Hud->SetBar(FString(), -1);
	Hud->SetObjective(FString());
	Hud->ShowTitle(TEXT("MISSION FAILED"), FailReason, 4, FLinearColor(1, 0.16f, 0.12f));
	Hud->Fade(0.65f, 2);
	if (UNeonPolice* Police = UNeonPolice::Get(this))
	{
		Police->SetActive(false);
	}
	if (UNeonAudio* Audio = UNeonAudio::Get(this))
	{
		Audio->SetMusic(ENeonMusic::None);
		Audio->Play(TEXT("MissionFailed"));
	}
}

void UNeonMissions::FinishMission()
{
	const FNeonMissionInfo Info = Active->Describe(this);
	const int32 Reward = Active->GetReward();
	UE_LOG(LogTemp, Display, TEXT("NEON mission %s done, %d yen"), *Info.Id.ToString(), Reward);
	const bool bLast = &Missions.Last().Get() == Active.Get();
	Active->CleanUp();
	Active = nullptr;
	Running = NAME_None;
	if (UNeonAudio* Audio = UNeonAudio::Get(this))
	{
		Audio->SetMusic(bLast ? ENeonMusic::Credits : ENeonMusic::Calm);
		if (!bLast)
		{
			Audio->Play(TEXT("MissionDone"));
		}
	}
	if (ANeonCharacter* Player = ANeonCharacter::Get(this))
	{
		Player->Heal();
	}
	UNeonHudModel* Hud = UNeonHudModel::Get(this);
	if (UNeonGame* Game = UNeonGame::Get(this))
	{
		Game->AddMoney(Reward);
		Game->SetMissionDone(Info.Id);
		Game->Save();
		Hud->Notify(FString::Printf(TEXT("+ ¥%s"), *FText::AsNumber(Reward).ToString()));
	}
	if (bLast)
	{
		// The screens keep the evidence and the sky stays dry until the credits are over.
		if (ANeonWeather* Weather = ANeonWeather::Get(this))
		{
			Weather->SetBroadcast(true);
			Weather->SetRain(0);
		}
		CalmDownIn = 75;
		if (UNeonInterface* Interface = UNeonInterface::Get(this))
		{
			Interface->Open(ENeonMenu::Credits);
		}
	}
	else
	{
		Hud->ShowTitle(TEXT("MISSION COMPLETE"), FString::Printf(TEXT("%s  ·  ¥%s"), *Info.Title, *FText::AsNumber(Reward).ToString()), 6, FLinearColor(0.1f, 0.95f, 0.75f));
	}
}

// ---- Every frame ----

void UNeonMissions::WatchPlayer()
{
	ANeonCharacter* Player = ANeonCharacter::Get(this);
	if (Player && Watched != Player)
	{
		Watched = Player;
		Player->OnDown.AddUObject(this, &UNeonMissions::OnPlayerDown);
		if (UNeonPolice* Police = UNeonPolice::Get(this))
		{
			Police->OnBusted.RemoveAll(this);
			Police->OnBusted.AddUObject(this, &UNeonMissions::OnPlayerBusted);
		}
	}
}

void UNeonMissions::ReadCommandLine()
{
#if !UE_BUILD_SHIPPING
	const UNeonLoading* Loading = UNeonLoading::Get(this);
	if (!bCommandLineRead && GetWorld()->GetTimeSeconds() > 2 && (!Loading || Loading->IsDone()))
	{
		bCommandLineRead = true;
		FString Mission;
		int32 Stage = 0;
		FParse::Value(FCommandLine::Get(), TEXT("NeonStage="), Stage);
		if (FParse::Value(FCommandLine::Get(), TEXT("NeonMission="), Mission) && !FString(FCommandLine::Get()).Contains(TEXT("NeonMissionTest")))
		{
			if (UNeonInterface* Interface = UNeonInterface::Get(this))
			{
				Interface->CloseAll();
			}
			StartAt(FName(*Mission), Stage);
		}
	}
#endif
}

void UNeonMissions::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	const UNeonCity* City = UNeonCity::Get(this);
	if (!City || !City->IsReady() || !ANeonCharacter::Get(this) || !UNeonHudModel::Get(this))
	{
		return; // A test map without streets, or the player isn't there yet
	}
	WatchPlayer();
	TickTrail();
	ReadCommandLine();

	if (CalmDownIn > 0)
	{
		const UNeonInterface* Interface = UNeonInterface::Get(this);
		CalmDownIn -= Interface && Interface->IsOpen() ? 0 : DeltaTime;
		if (CalmDownIn <= 0)
		{
			if (ANeonWeather* Weather = ANeonWeather::Get(this))
			{
				Weather->SetBroadcast(false);
				Weather->SetRain(1);
			}
			if (!IsRunning())
			{
				UNeonHudModel::Get(this)->Say(TEXT("Tomoe"), TEXT("It's raining again. Real rain this time. I checked."));
			}
		}
	}

	if (!Active)
	{
		bPlayerDown = false;
		bPlayerBusted = false;
		TickOpenCity(DeltaTime);
		return;
	}
	if (bFailed)
	{
		if (FailMenuIn > 0)
		{
			FailMenuIn -= DeltaTime;
			if (FailMenuIn <= 0)
			{
				if (UNeonInterface* Interface = UNeonInterface::Get(this))
				{
					Interface->Open(ENeonMenu::Failed);
				}
			}
		}
		return;
	}

	if (bPlayerBusted || bPlayerDown)
	{
		Active->Fail(bPlayerBusted ? FString(TEXT("The police got you.")) : Active->GetDownReason());
	}
	bPlayerDown = false;
	bPlayerBusted = false;
	const TSharedPtr<FNeonMission> Current = Active;
	Current->Tick(DeltaTime);
	if (Active != Current)
	{
		return;
	}
	if (Current->GetState() == FNeonMission::EState::Failed)
	{
		ShowFailure();
	}
	else if (Current->GetState() == FNeonMission::EState::Done)
	{
		FinishMission();
	}
	else
	{
		Checkpoint = Current->GetStage();
	}
}

void UNeonMissions::TickTrail()
{
	const ANeonCharacter* Player = ANeonCharacter::Get(this);
	if (Player->IsDriving())
	{
		Trail.Reset();
		return;
	}
	const FVector Feet = GetFeet(*Player);
	if (Trail.Num() == 0 || FVector::DistSquared(Trail.Last(), Feet) > FMath::Square(TrailStep))
	{
		// A jump to another place starts a new way.
		if (Trail.Num() > 0 && FVector::DistSquared(Trail.Last(), Feet) > FMath::Square(1500.0))
		{
			Trail.Reset();
		}
		if (Trail.Num() >= TrailLength)
		{
			Trail.RemoveAt(0);
		}
		Trail.Add(Feet);
	}
}

void UNeonMissions::HideStarts()
{
	UNeonHudModel* Hud = UNeonHudModel::Get(this);
	UNeonInteractions* Interactions = UNeonInteractions::Get(this);
	for (auto& [Id, Use] : Starts)
	{
		Hud->RemoveMarker(Id);
		Interactions->Remove(Use);
	}
	Starts.Reset();
}

void UNeonMissions::TickOpenCity(float DeltaTime)
{
	NextLook -= DeltaTime;
	if (NextLook <= 0)
	{
		NextLook = 1;
		for (const FNeonMissionInfo& Info : GetMissions())
		{
			if (Info.bOpen && !Info.bDone && !Starts.Contains(Info.Id))
			{
				UNeonHudModel::Get(this)->SetMarker(Info.Id, ENeonMarker::Mission, Info.Start, Info.Title);
				FNeonInteraction Use;
				Use.Prompt = Info.Prompt;
				Use.At = Info.Start;
				Use.Radius = 260;
				Use.IsPossible = [this]
				{
					const UNeonPolice* Police = UNeonPolice::Get(this);
					return !IsRunning() && !Courier->IsBusy() && (!Police || Police->GetWanted() == 0);
				};
				// The player's code is still busy with this key, so the mission starts in the next frame.
				Use.OnDone = [this, Id = Info.Id]
				{
					GetWorld()->GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(this, [this, Id] { Start(Id); }));
				};
				Starts.Add(Info.Id, UNeonInteractions::Get(this)->Add(Use));
			}
			else if ((!Info.bOpen || Info.bDone) && Starts.Contains(Info.Id))
			{
				HideStarts(); // The next look shows the others again.
				return;
			}
		}
		TickOwnCar();
	}
	Courier->Tick(*GetWorld(), DeltaTime);
}

void UNeonMissions::TickOwnCar()
{
	// After the first mission the Kitsune GT waits in the garage whenever the player comes by without it.
	const UNeonGame* Game = UNeonGame::Get(this);
	const ANeonCharacter* Player = ANeonCharacter::Get(this);
	if (!Game || !Game->IsMissionDone(TEXT("RedUmbrella")) || Player->IsDriving())
	{
		return;
	}
	const FTransform Garage = FindPlace(this, TEXT("Garage"));
	const double Distance = FVector::Dist2D(GetFeet(*Player), Garage.GetLocation());
	const auto IsFar = [&OwnCar = OwnCar](const FVector& From, double Meters) { return FVector::Dist2D(OwnCar->GetActorLocation(), From) > Meters * 100; };
	if (OwnCar.IsValid() && Distance < 12000 && IsFar(GetFeet(*Player), 60) && (OwnCar->IsWrecked() || IsFar(Garage.GetLocation(), 15)))
	{
		OwnCar->Destroy();
	}
	if (!OwnCar.IsValid() && Distance > 2500 && Distance < 15000)
	{
		OwnCar = ANeonVehicle::Spawn(GetWorld(), TEXT("Kitsune"), FTransform(Garage.GetRotation(), Garage.GetLocation() + FVector(0, 0, 25)));
	}
}

#if !UE_BUILD_SHIPPING
void UNeonMissions::SkipStage()
{
	if (Active && !bFailed)
	{
		if (Active->IsInScene())
		{
			Active->SkipScene();
		}
		else
		{
			Active->SkipStage();
		}
	}
}
#endif
