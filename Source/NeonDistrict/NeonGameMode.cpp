#include "NeonGameMode.h"

#include "CollisionQueryParams.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "NeonAudio.h"
#include "NeonBenchmark.h"
#include "NeonCamera.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonCrowd.h"
#include "NeonGame.h"
#include "NeonHUD.h"
#include "NeonHudModel.h"
#include "NeonInterface.h"
#include "NeonMissions.h"
#include "NeonPictures.h"
#include "NeonPlayerController.h"
#include "NeonPlayerSettings.h"
#include "NeonPolice.h"
#include "NeonScreen.h"
#include "NeonSettings.h"
#include "NeonUserSettings.h"
#include "NeonVehicle.h"
#include "NeonWeather.h"
#include "UnrealClient.h"

#include <cstdio>

/**
 * -NeonSet="r.A=1;r.B=2" changes graphics settings, so that one packaged app can compare many of them.
 * Shipping builds ignore Unreal's own option for this.
 */
static void ApplySettingsFromCommandLine()
{
	FString Text;
	if (!FParse::Value(FCommandLine::Get(), TEXT("NeonSet="), Text, false))
	{
		return;
	}
	TArray<FString> Pairs;
	Text.ParseIntoArray(Pairs, TEXT(";"));
	for (const FString& Pair : Pairs)
	{
		FString Name;
		FString Value;
		IConsoleVariable* Variable = Pair.Split(TEXT("="), &Name, &Value) ? IConsoleManager::Get().FindConsoleVariable(*Name) : nullptr;
		const FString Before = Variable ? Variable->GetString() : FString();
		if (Variable)
		{
			Variable->Set(*Value, ECVF_SetByConsole);
		}
		// For the scripts in Tools
		std::printf("\nNEON_SET %s before=%s now=%s\n", TCHAR_TO_UTF8(*Pair), TCHAR_TO_UTF8(*Before), Variable ? TCHAR_TO_UTF8(*Variable->GetString()) : "unknown");
	}
	std::fflush(stdout);
}

static IConsoleVariable* GetScreenPercentage()
{
	return IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage"));
}

// The upscaler's size as a share of the window's. If it is below 100, Unreal stretches the picture afterwards.
static IConsoleVariable* GetStretchPercentage()
{
	return IConsoleManager::Get().FindConsoleVariable(TEXT("r.SecondaryScreenPercentage.GameViewport"));
}

static bool FitsScreen(const FNeonMode& Mode)
{
	const FNeonScreen Screen = FNeonScreen::Read();
	return Mode.Width <= Screen.Width && Mode.Height <= Screen.Height;
}

ANeonGameMode::ANeonGameMode()
{
	PrimaryActorTick.bCanEverTick = true;
	HUDClass = ANeonHUD::StaticClass();
	PlayerControllerClass = ANeonPlayerController::StaticClass();
	DefaultPawnClass = ANeonCharacter::StaticClass();
}

void ANeonGameMode::StartPlay()
{
	Super::StartPlay();
	ApplySettingsFromCommandLine();

	FString Name = UNeonUserSettings::Get()->Mode;
	FParse::Value(FCommandLine::Get(), TEXT("NeonMode="), Name);
	const int32 Found = GetDefault<UNeonSettings>()->Modes.IndexOfByPredicate([&Name](const FNeonMode& Mode) { return Mode.Name == Name; });
	ModeIndex = FMath::Max(Found, 0);
	FViewport::ViewportResizedEvent.AddUObject(this, &ANeonGameMode::OnViewportResized);

	bQuitAfterBenchmark = FParse::Param(FCommandLine::Get(), TEXT("NeonBenchmark"));
	if (!bQuitAfterBenchmark && !FitsScreen(GetMode()))
	{
		ModeIndex = 0; // The choice came from a larger screen.
	}

	const bool bSkipTitle = FParse::Param(FCommandLine::Get(), TEXT("NeonStart"));
	bTakesPictures = !bQuitAfterBenchmark && ANeonPictures::IsWanted();
	bSavesAlone = !bSkipTitle && !bTakesPictures && !bQuitAfterBenchmark;
	if (UNeonGame* Game = UNeonGame::Get(this))
	{
		Game->OnSaving.AddUObject(this, &ANeonGameMode::FillSave);
	}
	if (UNeonInterface* Interface = UNeonInterface::Get(this))
	{
		Interface->OnContinue.AddUObject(this, &ANeonGameMode::ContinueGame);
		Interface->OnNewGame.AddUObject(this, &ANeonGameMode::StartNewGame);
		Interface->OnStartMission.AddUObject(this, &ANeonGameMode::StartMission);
		Interface->OnLeaveToTitle.AddUObject(this, &ANeonGameMode::OpenTitle);
	}
	ParkCars();

	if (bQuitAfterBenchmark)
	{
		StartBenchmark();
		return;
	}
	ApplyMode(false);
	const UNeonCity* City = UNeonCity::Get(this);
	if (bTakesPictures)
	{
		GetWorld()->SpawnActor<ANeonPictures>();
	}
	else if (!bSkipTitle && City && City->IsReady())
	{
		OpenTitle();
	}
	else
	{
		BeginPlaying(GetPlace(TEXT("FoxStatue")));
	}
}

void ANeonGameMode::EndPlay(const EEndPlayReason::Type Reason)
{
	if (UNeonGame* Game = UNeonGame::Get(this))
	{
		// Cmd+Q or a closed window
		if (Reason == EEndPlayReason::Quit && bSavesAlone && CanSave())
		{
			Game->Save();
		}
		Game->OnSaving.RemoveAll(this);
	}
	if (UNeonInterface* Interface = UNeonInterface::Get(this))
	{
		Interface->OnContinue.RemoveAll(this);
		Interface->OnNewGame.RemoveAll(this);
		Interface->OnStartMission.RemoveAll(this);
		Interface->OnLeaveToTitle.RemoveAll(this);
	}
	FViewport::ViewportResizedEvent.RemoveAll(this);
	Super::EndPlay(Reason);
}

void ANeonGameMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	WatchPlayer();
	if (bTakesPictures)
	{
		HidePlayerForPictures();
		return;
	}
	if (IsBenchmarkRunning())
	{
		return;
	}
	const UNeonInterface* Interface = UNeonInterface::Get(this);
	if (bAtTitle && Interface && !Interface->IsOpen())
	{
		// Somebody closed the start screen without a choice, for example a test that starts a mission by itself.
		const UNeonMissions* Missions = UNeonMissions::Get(this);
		if (Missions && Missions->IsRunning())
		{
			LeaveTitle();
		}
		else
		{
			BeginPlaying(GetPlace(TEXT("FoxStatue")));
		}
	}
	UpdateComingBack(DeltaSeconds);
	UpdateSaving(DeltaSeconds);
	UpdateSound(DeltaSeconds);
}

// ---- The way through the game ----

ANeonCharacter* ANeonGameMode::GetPlayer() const
{
	return ANeonCharacter::Get(this);
}

ANeonCameraManager* ANeonGameMode::GetCamera() const
{
	const APlayerController* Player = GetWorld()->GetFirstPlayerController();
	return Player ? Cast<ANeonCameraManager>(Player->PlayerCameraManager) : nullptr;
}

FTransform ANeonGameMode::GetPlace(FName Name) const
{
	const UNeonCity* City = UNeonCity::Get(this);
	FTransform Place;
	if (City && City->FindPlace(Name, Place))
	{
		// The thing itself stands there, so the player gets the place in front of it.
		const FRotator Turn(0, Place.Rotator().Yaw, 0);
		return FTransform(Turn, Place.GetLocation() + Turn.Vector() * 260);
	}
	const ANeonCharacter* Player = GetPlayer(); // a test map
	return Player ? FTransform(Player->GetActorRotation(), Player->GetFeet()) : FTransform::Identity;
}

void ANeonGameMode::OpenTitle()
{
	bAtTitle = true;
	ComeBackIn = -1;
	FailedFor = 0;
	if (UNeonMissions* Missions = UNeonMissions::Get(this); Missions && Missions->IsRunning())
	{
		Missions->Abort();
	}
	if (UNeonPolice* Police = UNeonPolice::Get(this))
	{
		Police->SetWanted(0);
	}
	if (ANeonCharacter* Player = GetPlayer())
	{
		// Waits near the crossing, so that cars and people move there while the camera flies over it.
		Player->StandUp();
		Player->MoveTo(GetPlace(TEXT("FoxStatue")));
		Player->SetFrozen(true);
	}
	if (UNeonHudModel* Hud = UNeonHudModel::Get(this))
	{
		Hud->SetObjective(FString());
		Hud->SetPrompt(FString());
		Hud->SilenceAll();
		Hud->StopTimer();
		Hud->Fade(1, 0);
		Hud->Fade(0, 1.5f);
	}
	if (ANeonCameraManager* Camera = GetCamera())
	{
		Camera->SetFlight(true);
	}
	if (UNeonAudio* Audio = UNeonAudio::Get(this))
	{
		Audio->SetMusic(ENeonMusic::Menu);
	}
	if (UNeonInterface* Interface = UNeonInterface::Get(this); Interface && Interface->GetMenu() != ENeonMenu::Title)
	{
		Interface->Open(ENeonMenu::Title);
	}
}

void ANeonGameMode::LeaveTitle()
{
	bAtTitle = false;
	SinceSave = 0;
	if (UNeonInterface* Interface = UNeonInterface::Get(this))
	{
		Interface->CloseAll();
	}
	if (ANeonCameraManager* Camera = GetCamera(); Camera && Camera->IsFlying())
	{
		Camera->SetFlight(false);
	}
	APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	if (Controller && Controller->GetPawn() && Controller->GetViewTarget() != Controller->GetPawn())
	{
		Controller->SetViewTarget(Controller->GetPawn());
	}
}

void ANeonGameMode::BeginPlaying(const FTransform& Where)
{
	LeaveTitle();
	ComeBackIn = -1;
	if (UNeonMissions* Missions = UNeonMissions::Get(this); Missions && Missions->IsRunning())
	{
		Missions->Abort();
	}
	if (UNeonPolice* Police = UNeonPolice::Get(this))
	{
		Police->SetWanted(0);
		Police->SetActive(true);
	}
	if (ANeonCharacter* Player = GetPlayer())
	{
		Player->StandUp();
		Player->SetFrozen(false);
		Player->MoveTo(Where);
	}
	if (UNeonHudModel* Hud = UNeonHudModel::Get(this))
	{
		Hud->Fade(1, 0);
		Hud->Fade(0, 1.6f);
	}
	if (UNeonAudio* Audio = UNeonAudio::Get(this))
	{
		Audio->SetMusic(ENeonMusic::Calm);
	}
}

void ANeonGameMode::StartNewGame()
{
	if (UNeonGame* Game = UNeonGame::Get(this))
	{
		Game->StartNew();
	}
	ParkCars();
	BeginPlaying(GetPlace(TEXT("FoxStatue")));
}

void ANeonGameMode::ContinueGame()
{
	UNeonGame* Game = UNeonGame::Get(this);
	if (!Game || !Game->Load())
	{
		StartNewGame();
		return;
	}
	ParkCars();
	const UNeonSave& Save = Game->GetProgress();
	if (Save.VehicleKind != NAME_None)
	{
		Park(Save.VehicleKind, Save.VehiclePlace, &Save.VehiclePaint);
	}
	BeginPlaying(Save.bHasPlace ? Save.Place : GetPlace(TEXT("FoxStatue")));
}

void ANeonGameMode::StartMission(FName Mission)
{
	UNeonGame* Game = UNeonGame::Get(this);
	if (bAtTitle && Game)
	{
		Game->Load(); // Money and finished missions
	}
	LeaveTitle();
	ComeBackIn = -1;
	if (ANeonCharacter* Player = GetPlayer())
	{
		Player->StandUp();
		Player->SetFrozen(false);
	}
	if (UNeonPolice* Police = UNeonPolice::Get(this))
	{
		Police->SetWanted(0);
		Police->SetActive(true);
	}
	if (UNeonMissions* Missions = UNeonMissions::Get(this))
	{
		Missions->Start(Mission);
	}
}

void ANeonGameMode::ParkCars()
{
	// Whatever waits from before goes, unless the player sits in it or sees it.
	const ANeonCharacter* Player = GetPlayer();
	for (const TWeakObjectPtr<ANeonVehicle>& Car : ParkedCars)
	{
		if (Car.IsValid() && !(Player && Player->GetVehicle() == Car))
		{
			Car->Destroy();
		}
	}
	ParkedCars.Reset();

	const UNeonCity* City = UNeonCity::Get(this);
	if (!City || !City->IsReady())
	{
		return;
	}
	// The nearest parking places that are empty
	const FVector Fox = GetPlace(TEXT("FoxStatue")).GetLocation();
	TArray<FTransform> Places = City->GetParking();
	Places.Sort([&Fox](const FTransform& A, const FTransform& B) { return FVector::DistSquared2D(A.GetLocation(), Fox) < FVector::DistSquared2D(B.GetLocation(), Fox); });
	int32 Next = 0;
	for (const FName Kind : {FName(TEXT("Taxi")), FName(TEXT("Hako"))})
	{
		while (Places.IsValidIndex(Next) && !Park(Kind, Places[Next++]))
		{
		}
	}
}

ANeonVehicle* ANeonGameMode::Park(FName Kind, const FTransform& Where, const FLinearColor* Paint)
{
	// Never into something that stands there
	const FBox Outside = ANeonVehicle::FindKind(Kind).Outside;
	const FCollisionObjectQueryParams Things(FCollisionObjectQueryParams::AllObjects);
	const FVector Middle = Where.TransformPosition(Outside.GetCenter() + FVector(0, 0, 40));
	if (GetWorld()->OverlapAnyTestByObjectType(Middle, Where.GetRotation(), Things, FCollisionShape::MakeBox(Outside.GetExtent() - FVector(5, 5, 15))))
	{
		return nullptr;
	}
	FTransform Place = Where;
	Place.AddToTranslation(FVector(0, 0, 12));
	ANeonVehicle* Car = ANeonVehicle::Spawn(GetWorld(), Kind, Place, Paint);
	if (Car)
	{
		Car->SetControls(0, 1, 0, true);
		ParkedCars.Add(Car);
	}
	return Car;
}

// ---- Caught or down ----

void ANeonGameMode::WatchPlayer()
{
	ANeonCharacter* Player = GetPlayer();
	if (Player && Watched != Player)
	{
		Watched = Player;
		Player->OnDown.AddUObject(this, &ANeonGameMode::OnPlayerDown);
		if (UNeonPolice* Police = UNeonPolice::Get(this))
		{
			Police->OnBusted.RemoveAll(this);
			Police->OnBusted.AddUObject(this, &ANeonGameMode::OnPlayerBusted);
		}
	}
}

void ANeonGameMode::OnPlayerDown()
{
	StartComingBack(TEXT("YOU ARE DOWN"), TEXT("Somebody calls for help."));
}

void ANeonGameMode::OnPlayerBusted()
{
	StartComingBack(TEXT("BUSTED"), TEXT("The police got you."));
}

void ANeonGameMode::StartComingBack(const TCHAR* Title, const TCHAR* Text)
{
	// A mission fails and asks by itself what to do.
	const UNeonMissions* Missions = UNeonMissions::Get(this);
	if (IsComingBack() || bAtTitle || (Missions && Missions->IsRunning()))
	{
		return;
	}
	ComeBackIn = 4.2f;
	if (ANeonCharacter* Player = GetPlayer())
	{
		Player->SetFrozen(true);
	}
	if (UNeonPolice* Police = UNeonPolice::Get(this))
	{
		Police->SetWanted(0);
		Police->SetActive(false);
	}
	if (UNeonHudModel* Hud = UNeonHudModel::Get(this))
	{
		Hud->ShowTitle(Title, Text, 3.8f, FLinearColor(1, 0.16f, 0.12f));
		Hud->Fade(1, 3.4f);
	}
}

void ANeonGameMode::UpdateComingBack(float DeltaSeconds)
{
	if (IsComingBack())
	{
		ComeBackIn -= DeltaSeconds;
		if (ComeBackIn < 0)
		{
			UNeonGame* Game = UNeonGame::Get(this);
			const int32 Bill = Game ? FMath::Min(GetDefault<UNeonPlayerSettings>()->ComeBackPrice, Game->GetProgress().Money) : 0;
			BeginPlaying(GetPlace(TEXT("PoliceBox")));
			UNeonHudModel* Hud = UNeonHudModel::Get(this);
			if (Bill > 0 && Hud)
			{
				Game->AddMoney(-Bill);
				Hud->Notify(FString::Printf(TEXT("- ¥%s"), *FText::AsNumber(Bill).ToString()));
			}
		}
		return;
	}

	// A failed mission opens a menu. If that never happens, the player would lie there forever.
	UNeonMissions* Missions = UNeonMissions::Get(this);
	const UNeonInterface* Interface = UNeonInterface::Get(this);
	const ANeonCharacter* Player = GetPlayer();
	const bool bMission = Missions && Missions->IsRunning();
	const bool bWaits = (bMission && Missions->HasFailed()) || (!bMission && !bAtTitle && Player && Player->IsDown());
	FailedFor = bWaits && !(Interface && Interface->IsOpen()) ? FailedFor + DeltaSeconds : 0;
	if (FailedFor > 9)
	{
		FailedFor = 0;
		if (bMission)
		{
			Missions->RestartFromCheckpoint();
		}
		else
		{
			BeginPlaying(GetPlace(TEXT("PoliceBox")));
		}
	}
}

// ---- Saving ----

bool ANeonGameMode::CanSave() const
{
	const ANeonCharacter* Player = GetPlayer();
	const UNeonMissions* Missions = UNeonMissions::Get(this);
	const UNeonPolice* Police = UNeonPolice::Get(this);
	return Player && !bAtTitle && !IsComingBack() && !Player->IsDown() && !IsBenchmarkRunning() && !(Missions && Missions->IsRunning()) && !(Police && Police->GetWanted() > 0);
}

void ANeonGameMode::UpdateSaving(float DeltaSeconds)
{
	SinceSave += DeltaSeconds;
	if (bSavesAlone && SinceSave > GetDefault<UNeonPlayerSettings>()->AutosaveSeconds && CanSave())
	{
		SinceSave = 0;
		if (UNeonGame* Game = UNeonGame::Get(this))
		{
			Game->Save();
		}
	}
}

void ANeonGameMode::FillSave(UNeonSave& Save)
{
	const ANeonCharacter* Player = GetPlayer();
	if (!Player || bAtTitle || IsBenchmarkRunning())
	{
		return;
	}
	SinceSave = 0;
	Save.bHasPlace = true;
	Save.Place = Player->GetSafePlace();
	const ANeonVehicle* Car = Player->GetVehicle() ? Player->GetVehicle() : Player->GetLastVehicle();
	Save.VehicleKind = NAME_None;
	if (Car && !Car->IsWrecked() && Car->GetActorUpVector().Z > 0.8)
	{
		Save.VehicleKind = Car->GetKind().Name;
		Save.VehiclePlace = Car->GetActorTransform();
		Save.VehiclePaint = Car->GetPaint();
	}
}

// ---- Around the player ----

void ANeonGameMode::UpdateSound(float DeltaSeconds)
{
	UNeonAudio* Audio = UNeonAudio::Get(this);
	const ANeonCharacter* Player = GetPlayer();
	if (!Audio || !Player)
	{
		return;
	}
	// Counting people is cheap, but not every frame.
	NextCrowdCount -= DeltaSeconds;
	if (NextCrowdCount <= 0)
	{
		NextCrowdCount = 0.5f;
		TArray<ANeonPedestrian*> People;
		if (const UNeonCrowd* Crowd = UNeonCrowd::Get(this))
		{
			Crowd->GetPeople(Player->GetActorLocation(), 2500, People);
		}
		CrowdShare = FMath::Clamp(People.Num() / 30.0f, 0.0f, 1.0f);
	}
	const ANeonWeather* Weather = ANeonWeather::Get(this);
	Audio->SetAmbience(Weather ? Weather->GetRain() : 1, CrowdShare, Player->IsDriving(), Weather && Weather->GetShelter() > 0.6f);
}

void ANeonGameMode::HidePlayerForPictures()
{
	// Traffic and people stay near the player, so it comes along unseen, below the camera.
	const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	ANeonCharacter* Player = GetPlayer();
	if (!Player || !Controller || !Controller->PlayerCameraManager)
	{
		return;
	}
	if (!Player->IsHidden())
	{
		Player->SetActorHiddenInGame(true);
		Player->SetActorEnableCollision(false);
		Player->SetFrozen(true);
		Player->GetCharacterMovement()->DisableMovement();
	}
	const FVector Camera = Controller->PlayerCameraManager->GetCameraLocation();
	if (FVector::DistSquared2D(Camera, Player->GetActorLocation()) > FMath::Square(100.0))
	{
		FVector Ground = Camera - FVector(0, 0, 200);
		if (const UNeonCity* City = UNeonCity::Get(this))
		{
			City->FindGround(Camera, Ground, 6000);
		}
		Player->SetActorLocation(Ground + FVector(0, 0, 90));
	}
}

// ---- Screen modes and benchmark ----

const FNeonMode& ANeonGameMode::GetMode() const
{
	return GetDefault<UNeonSettings>()->Modes[ModeIndex];
}

int32 ANeonGameMode::FindNextMode() const
{
	const TArray<FNeonMode>& Modes = GetDefault<UNeonSettings>()->Modes;
	for (int32 Step = 1; Step < Modes.Num(); ++Step)
	{
		const int32 Next = (ModeIndex + Step) % Modes.Num();
		if (FitsScreen(Modes[Next]))
		{
			return Next;
		}
	}
	return ModeIndex;
}

void ANeonGameMode::NextMode()
{
	if (!IsBenchmarkRunning() && HasOtherMode())
	{
		ModeIndex = FindNextMode();
		ApplyMode(false);
	}
}

void ANeonGameMode::ApplyMode(bool bForBenchmark)
{
	UNeonUserSettings::Get()->ApplyMode(GetMode(), bForBenchmark);
	StretchPicture();
}

void ANeonGameMode::OnViewportResized(FViewport* Viewport, uint32 Unused)
{
	StretchPicture();
}

void ANeonGameMode::StretchPicture() const
{
	int32 Width = 0;
	int32 Height = 0;
	// While the game quits, the window can still change after the player is gone.
	if (const APlayerController* Player = GetWorld()->GetFirstPlayerController())
	{
		Player->GetViewportSize(Width, Height);
	}
	if (Width > 0 && Height > 0)
	{
		// By the number of pixels, so that wide and upright screens get as many as the mode promises
		const float Share = FMath::Sqrt(static_cast<float>(GetMode().Width * GetMode().Height) / (Width * Height));
		GetStretchPercentage()->Set(100 * FMath::Min(Share, 1.0f), ECVF_SetByCode);
	}
}

bool ANeonGameMode::GetPicture(FIntPoint& OutSize, float& OutPercent) const
{
	int32 Width = 0;
	int32 Height = 0;
	GetWorld()->GetFirstPlayerController()->GetViewportSize(Width, Height);
	const float Stretch = GetStretchPercentage()->GetFloat() / 100;
	OutSize = FIntPoint(FMath::RoundToInt(Width * Stretch), FMath::RoundToInt(Height * Stretch));
	OutPercent = GetScreenPercentage()->GetFloat();

	const FNeonMode& Mode = GetMode();
	return OutSize.X == Mode.Width && OutSize.Y == Mode.Height && FMath::IsNearlyEqual(OutPercent, Mode.ScreenPercentage, 0.1f);
}

void ANeonGameMode::StartBenchmark()
{
	if (!IsBenchmarkRunning())
	{
		ApplyMode(true);
		Benchmark = GetWorld()->SpawnActor<ANeonBenchmark>();
	}
}

bool ANeonGameMode::IsBenchmarkRunning() const
{
	return Benchmark.IsValid();
}

int32 ANeonGameMode::GetBenchmarkMinutesLeft() const
{
	return IsBenchmarkRunning() ? Benchmark->GetMinutesLeft() : 0;
}

void ANeonGameMode::OnBenchmarkDone(const FString& Summary, bool bPassed)
{
	BenchmarkSummary = Summary;
	bBenchmarkPassed = bPassed;
	if (bQuitAfterBenchmark)
	{
		UKismetSystemLibrary::QuitGame(this, GetWorld()->GetFirstPlayerController(), EQuitPreference::Quit, false);
	}
	else
	{
		ApplyMode(false);
		if (bAtTitle)
		{
			OpenTitle(); // The benchmark was started from there.
		}
	}
}
