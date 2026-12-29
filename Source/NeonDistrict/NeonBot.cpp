#include "NeonBot.h"

#if !UE_BUILD_SHIPPING

#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"
#include "InputKeyEventArgs.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/CommandLine.h"
#include "Misc/DelayedAutoRegister.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonCrowd.h"
#include "NeonFrameRecorder.h"
#include "NeonGame.h"
#include "NeonGameMode.h"
#include "NeonHudModel.h"
#include "NeonInteractions.h"
#include "NeonInterface.h"
#include "NeonMissions.h"
#include "NeonPlayerSettings.h"
#include "NeonPolice.h"
#include "NeonTraffic.h"
#include "NeonUserSettings.h"
#include "NeonVehicle.h"
#include "RHIGlobals.h"
#include "UnrealClient.h"

// How a careful person plays
static constexpr float LookSpeed = 300;      // degrees per second
static constexpr float StuckSeconds = 20;    // without getting nearer
static constexpr double DriveBrake = 450;    // cm per second, each second
static constexpr double DriveCorner = 520;   // the same sideways in corners
static constexpr double DrivePointStep = 150;

// The first map is loaded by then.
static FDelayedAutoRegisterHelper StartBot(EDelayedRegisterRunPhase::EndOfEngineInit, []
{
	FString Tours;
	if (FParse::Value(FCommandLine::Get(), TEXT("NeonBot="), Tours, false))
	{
		new FNeonBot(Tours); // It ends with the game.
	}
});

FNeonBot::FNeonBot(const FString& TourList)
{
	TourList.ParseIntoArray(Tours, TEXT(","));
	Folder = FPaths::ProjectSavedDir() / TEXT("Bot");
	FParse::Value(FCommandLine::Get(), TEXT("NeonBotOut="), Folder, false);
	FParse::Value(FCommandLine::Get(), TEXT("NeonBotMinutes="), MinutesPerTour);
	int32 Seed = 7;
	FParse::Value(FCommandLine::Get(), TEXT("NeonBotSeed="), Seed);
	Random.Initialize(Seed);
	bWatchScenes = FParse::Param(FCommandLine::Get(), TEXT("NeonBotScenes"));
	Script = RunTours();
	Waiting = Script.GetHandle();
	Print(FString::Printf(TEXT("start tours=%s seed=%d pictures=%s"), *TourList, Seed, GUsingNullRHI ? TEXT("no") : *Folder));
}

TStatId FNeonBot::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(FNeonBot, STATGROUP_Tickables);
}

void FNeonBot::Tick(float DeltaTime)
{
	if (bEnding)
	{
		return;
	}
	FrameSeconds = FMath::Max(DeltaTime, 0.001f);
	Clock += DeltaTime;
	if (FindGame())
	{
		Watch(DeltaTime);
	}
	if (Waiting)
	{
		const std::coroutine_handle<> Now = Waiting;
		Waiting = nullptr;
		Now.resume();
	}
	if (bEnding)
	{
		return;
	}
	if (Controller)
	{
		SendInput(DeltaTime);
	}
	if (Script.IsDone())
	{
		EndAll();
	}
}

// --- Output

void FNeonBot::Print(const FString& Text) const
{
	UE_LOG(LogTemp, Display, TEXT("NEON_BOT t=%.1f %s"), Clock, *Text);
}

void FNeonBot::Fail(const FString& Reason)
{
	Reasons.Add(Reason);
	Print(FString::Printf(TEXT("FAIL %s %s"), *Reason, *Describe()));
	TakePicture(TEXT("fail"));
}

void FNeonBot::Warn(const FString& Text)
{
	++Warnings;
	Print(FString::Printf(TEXT("ODD %s %s"), *Text, *Describe()));
}

void FNeonBot::GiveUp(const FString& Reason)
{
	if (bForgiving)
	{
		Warn(Reason);
	}
	else
	{
		Fail(Reason);
	}
}

void FNeonBot::TakePicture(const FString& Name)
{
	if (!GUsingNullRHI)
	{
		FScreenshotRequest::RequestScreenshot(Folder / FString::Printf(TEXT("%s-%02d-%s.png"), *Tour, ++Pictures, *Name), true, false);
	}
}

FString FNeonBot::Describe() const
{
	const FVector Here = GetPlace();
	FString Text = FString::Printf(TEXT("at=%.0f,%.0f,%.0f"), Here.X, Here.Y, Here.Z);
	if (City && City->IsReady())
	{
		Text += FString::Printf(TEXT(" street=\"%s\""), *City->GetStreetName(Here));
	}
	if (Player)
	{
		Text += FString::Printf(TEXT(" %s speed=%.0fkm/h health=%.2f"), Player->IsDriving() ? TEXT("car") : TEXT("foot"), Player->GetMovement().Size() * 0.036, Player->GetHealth());
	}
	if (Hud && Hud->GetTimer() >= 0)
	{
		Text += FString::Printf(TEXT(" timer=%.0f"), Hud->GetTimer());
	}
	if (Hud && Hud->BarShare >= 0)
	{
		Text += FString::Printf(TEXT(" %s=%.2f"), *Hud->BarLabel.Replace(TEXT(" "), TEXT("_")), Hud->BarShare);
	}
	if (Hud && !Hud->GetObjective().IsEmpty())
	{
		Text += FString::Printf(TEXT(" objective=\"%s\""), *Hud->GetObjective());
	}
	return Text;
}

void FNeonBot::EndTour()
{
	const double Average = Frames > 0 ? FrameTotal / Frames : 0;
	double MemoryGB = 0;
	if (World && World->GetGameInstance())
	{
		MemoryGB = World->GetGameInstance()->GetSubsystem<UNeonFrameRecorder>()->GetLastFrame().MemoryGB;
	}
	const bool bPassed = Reasons.IsEmpty();
	PassedTours += bPassed ? 1 : 0;
	if (!bPassed)
	{
		FailedTours.Add(Tour + TEXT(": ") + FString::Join(Reasons, TEXT("; ")));
	}
	// For Tests/play.sh. The reasons come last because they contain spaces.
	Print(FString::Printf(TEXT("RESULT tour=%s passed=%s seconds=%.0f frame_ms=%.2f worst_ms=%.0f slow_frames=%d memory_gb=%.2f grown_gb=%.2f odd=%d reasons=%s"), *Tour,
		bPassed ? TEXT("yes") : TEXT("no"), Clock - TourStart, Average, WorstFrame, SlowFrames, MemoryGB, MemoryGB - StartMemoryGB, Warnings,
		bPassed ? TEXT("none") : *FString::Join(Reasons, TEXT("; "))));
}

void FNeonBot::EndAll()
{
	bEnding = true;
	const bool bPassed = PassedTours == Tours.Num() && Tours.Num() > 0;
	UE_LOG(LogTemp, Display, TEXT("NEON_BOT_DONE passed=%s tours=%d of %d reasons=%s"), bPassed ? TEXT("yes") : TEXT("no"), PassedTours, Tours.Num(),
		FailedTours.IsEmpty() ? TEXT("none") : *FString::Join(FailedTours, TEXT(" | ")));
	GLog->Flush();
	if (Controller)
	{
		UKismetSystemLibrary::QuitGame(Controller, Controller, EQuitPreference::Quit, false);
	}
	else
	{
		FPlatformMisc::RequestExit(false);
	}
}

// --- Senses

bool FNeonBot::FindGame()
{
	World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
	if (World && (!World->HasBegunPlay() || World->bIsTearingDown))
	{
		World = nullptr;
	}
	Controller = World ? World->GetFirstPlayerController() : nullptr;
	Player = Controller ? Cast<ANeonCharacter>(Controller->GetPawn()) : nullptr;
	Car = Player ? Player->GetVehicle() : nullptr;
	City = UNeonCity::Get(World);
	Hud = UNeonHudModel::Get(World);
	Interface = UNeonInterface::Get(World);
	Missions = UNeonMissions::Get(World);
	Police = UNeonPolice::Get(World);
	return Player != nullptr;
}

FVector FNeonBot::GetPlace() const
{
	if (Car)
	{
		return Car->GetActorLocation();
	}
	return Player ? Player->GetActorLocation() : FVector::ZeroVector;
}

const FNeonMarker* FNeonBot::GetGoal() const
{
	return Hud ? Hud->FindMarker(TEXT("Goal")) : nullptr;
}

bool FNeonBot::HasUsefulPrompt() const
{
	if (!Hud || Hud->Prompt.IsEmpty())
	{
		return false;
	}
	for (const TCHAR* Other : {TEXT("Drive the "), TEXT("Take the "), TEXT("Hold: "), TEXT("Get out"), TEXT("Skip")})
	{
		if (Hud->Prompt.StartsWith(Other))
		{
			return false;
		}
	}
	return true;
}

TArray<FNeonBot::FEnemy> FNeonBot::GetEnemies(double Radius) const
{
	TArray<FEnemy> Enemies;
	if (Hud)
	{
		for (const FNeonMarker& Marker : Hud->GetMarkers())
		{
			const AActor* Actor = Marker.Actor.Get();
			if (Marker.Kind == ENeonMarker::Enemy && Actor && FVector::Dist2D(Actor->GetActorLocation(), GetPlace()) < Radius)
			{
				Enemies.Add({Actor->GetActorLocation(), Actor->GetActorForwardVector(), Actor->GetVelocity()});
			}
		}
	}
	return Enemies;
}

bool FNeonBot::IsUnguarded(const FVector& Place) const
{
	for (const FEnemy& Enemy : GetEnemies(7000))
	{
		const FVector Way = Place - Enemy.At;
		const bool bLeaves = Enemy.Velocity.Size2D() > 30 ? (Enemy.Velocity | Way) < 0 : (Enemy.Forward | Way.GetSafeNormal2D()) < 0.3;
		if (Way.Size2D() < 500 || (Way.Size2D() < 2600 && !bLeaves))
		{
			return false;
		}
	}
	return true;
}

bool FNeonBot::FindHideout(double Near, double Far, bool bByCar, FVector& Out)
{
	if (!City || !City->IsReady())
	{
		return false;
	}
	const FVector Here = GetPlace();
	const FVector Forward = Car ? Car->GetActorForwardVector() : Player->GetActorForwardVector();
	const TArray<FEnemy> Enemies = GetEnemies(30000);
	double Best = -BIG_NUMBER;
	for (int32 Try = 0; Try < 120; ++Try)
	{
		FVector At;
		if (bByCar)
		{
			const FNeonLane& Lane = City->GetLanes()[Random.RandHelper(City->GetLanes().Num())];
			if (Lane.Next.IsEmpty() || Lane.Points.IsEmpty())
			{
				continue;
			}
			At = Lane.Points[Lane.Points.Num() / 2];
		}
		else
		{
			At = City->GetWalkNodes()[Random.RandHelper(City->GetWalkNodes().Num())].At;
		}
		const double Distance = FVector::Dist2D(At, Here);
		if (Distance < Near || Distance > Far || At.Size2D() > 44000)
		{
			continue;
		}
		// Far from everybody who hunts, and rather ahead than behind
		double Score = ((At - Here).GetSafeNormal2D() | Forward) * Far * 0.2;
		for (const FEnemy& Enemy : Enemies)
		{
			Score += FMath::Min(FVector::Dist2D(Enemy.At, At), Far) / Enemies.Num();
		}
		if (Score > Best)
		{
			Best = Score;
			Out = At;
		}
	}
	return Best > -BIG_NUMBER;
}

bool FNeonBot::IsMenuOpen() const
{
	return Interface && Interface->IsOpen();
}

bool FNeonBot::CanAct() const
{
	return Player && !Player->IsBusy() && !Player->IsFrozen() && !IsMenuOpen();
}

static const TCHAR* GetMenuName(int32 Menu)
{
	static const TCHAR* Names[] = {TEXT("none"), TEXT("title"), TEXT("pause"), TEXT("settings"), TEXT("map"), TEXT("failed"), TEXT("credits"), TEXT("missions")};
	return Menu >= 0 && Menu < UE_ARRAY_COUNT(Names) ? Names[Menu] : TEXT("other");
}

/** Reports what changed on the screen since the last frame, and things that should never happen. */
void FNeonBot::Watch(float DeltaTime)
{
	const double Now = FPlatformTime::Seconds();
	const double FrameMs = LastTickAt > 0 ? (Now - LastTickAt) * 1000 : 0;
	LastTickAt = Now;
	if (FrameMs > 0 && Clock - TourStart > 5)
	{
		++Frames;
		FrameTotal += FrameMs;
		WorstFrame = FMath::Max(WorstFrame, FrameMs);
		if (FrameMs > 100)
		{
			++SlowFrames;
			Print(FString::Printf(TEXT("slow frame ms=%.0f %s"), FrameMs, *Describe()));
		}
	}

	if (Hud)
	{
		if (Hud->GetObjective() != LastObjective)
		{
			LastObjective = Hud->GetObjective();
			Print(FString::Printf(TEXT("objective \"%s\" %s"), *LastObjective, *Describe()));
			TakePicture(TEXT("stage"));
		}
		const FString Title = Hud->GetTitle().Since >= 0 ? FString::Printf(TEXT("%s / %s / %.1f"), *Hud->GetTitle().Big, *Hud->GetTitle().Small, Hud->GetTitle().Since) : FString();
		if (Title != LastTitle)
		{
			LastTitle = Title;
			Print(FString::Printf(TEXT("title \"%s\""), *Title));
		}
		if (Hud->Prompt != LastPrompt)
		{
			LastPrompt = Hud->Prompt;
			Print(FString::Printf(TEXT("prompt \"%s\""), *LastPrompt));
		}
		const FNeonSubtitle* Line = Hud->GetSubtitle();
		const FString Said = Line ? Line->Speaker + TEXT(": ") + Line->Text : FString();
		if (Said != LastLine)
		{
			LastLine = Said;
			if (!Said.IsEmpty())
			{
				Print(FString::Printf(TEXT("dialog \"%s\""), *Said));
			}
		}
		const FString Notice = Hud->GetNotices().Num() > 0 ? FString::Printf(TEXT("%s %.1f"), *Hud->GetNotices().Last().Text, Hud->GetNotices().Last().Since) : FString();
		if (Notice != LastNotice)
		{
			LastNotice = Notice;
			if (!Notice.IsEmpty())
			{
				Print(FString::Printf(TEXT("notice \"%s\""), *Hud->GetNotices().Last().Text));
			}
		}
	}
	const int32 Menu = Interface ? static_cast<int32>(Interface->GetMenu()) : 0;
	if (Menu != LastMenu)
	{
		Print(FString::Printf(TEXT("menu %s -> %s"), GetMenuName(LastMenu), GetMenuName(Menu)));
		LastMenu = Menu;
	}
	const int32 Stars = Police ? Police->GetWanted() : 0;
	if (Stars != LastWanted)
	{
		Print(FString::Printf(TEXT("wanted %d -> %d %s"), LastWanted, Stars, *Describe()));
		LastWanted = Stars;
	}
	if (Player->IsDriving() != bWasDriving)
	{
		bWasDriving = Player->IsDriving();
		Print(FString::Printf(TEXT("%s %s"), bWasDriving ? TEXT("got in") : TEXT("got out"), *Describe()));
	}
	const bool bFailed = Missions && Missions->HasFailed();
	if (bFailed != bHadFailed)
	{
		bHadFailed = bFailed;
		if (bFailed)
		{
			Print(FString::Printf(TEXT("mission failed \"%s\" %s"), *Missions->GetFailReason(), *Describe()));
			TakePicture(TEXT("failed"));
		}
	}

	const FVector Here = GetPlace();
	if (Here.ContainsNaN() || Here.Z < -20000)
	{
		if (FallingSince < 0)
		{
			FallingSince = Clock;
			Fail(TEXT("fell out of the world"));
		}
	}
	else
	{
		FallingSince = -1;
	}
	const bool bFlipped = Car && Car->GetActorUpVector().Z < 0.3;
	if (!bFlipped)
	{
		FlippedSince = -1;
	}
	else if (FlippedSince < 0)
	{
		FlippedSince = Clock;
		Print(FString::Printf(TEXT("the car lies on its side or roof %s"), *Describe()));
	}
	else if (Clock - FlippedSince > 8 && Clock - FlippedSince < 8 + 2 * FrameSeconds)
	{
		Fail(TEXT("the car stays upside down for 8 seconds"));
	}

	if (Clock >= NextStatus)
	{
		NextStatus = Clock + 5;
		Print(FString::Printf(TEXT("status tour=%s %s"), *Tour, *Describe()));
	}
}

FString FNeonBot::DescribeBlockers(const FVector& Direction) const
{
	TArray<FString> Names;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(NeonBot), false, Player);
	const FVector From = GetPlace() + FVector(0, 0, Car ? 80 : 0);
	const float Size = Car ? 100 : 40;
	if (Car)
	{
		Params.AddIgnoredActor(Car);
	}
	TArray<FHitResult> Hits;
	World->SweepMultiByObjectType(Hits, From, From + Direction.GetSafeNormal() * (Car ? 500 : 150), FQuat::Identity, FCollisionObjectQueryParams(FCollisionObjectQueryParams::AllObjects), FCollisionShape::MakeSphere(Size), Params);
	for (const FHitResult& Hit : Hits)
	{
		Names.AddUnique(FString::Printf(TEXT("%s.%s"), *GetNameSafe(Hit.GetActor()), *GetNameSafe(Hit.GetComponent())));
	}
	return Names.IsEmpty() ? FString(TEXT("nothing")) : FString::Join(Names, TEXT(" + "));
}

FString FNeonBot::DescribeCar(const ANeonVehicle& Which) const
{
	const FTransform Frame = Which.GetActorTransform();
	FString Text = FString::Printf(TEXT("car=%s z=%.0f up=%.2f wheels_on_ground=%d gear=%d rpm=%.2f throttle=%.2f braking=%d physics=%d awake=%d health=%.2f ground"), *Which.GetKind().Name.ToString(), Frame.GetLocation().Z,
		Frame.GetUnitAxis(EAxis::Z).Z, Which.IsOnGround(), Which.GetGear(), Which.GetRpmShare(), Which.GetThrottle(), Which.IsBraking(), Which.HasPhysics(), Which.GetBody()->RigidBodyIsAwake(), Which.GetHealth());
	const FBox& Outside = Which.GetKind().Outside;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(NeonBot), false, &Which);
	Params.AddIgnoredActor(Player);
	for (const FVector& Corner : {FVector::ZeroVector, FVector(Outside.Max.X, Outside.Min.Y, 0), FVector(Outside.Max.X, Outside.Max.Y, 0), FVector(Outside.Min.X, Outside.Min.Y, 0), FVector(Outside.Min.X, Outside.Max.Y, 0)})
	{
		const FVector At = Frame.TransformPositionNoScale(Corner);
		FHitResult Hit;
		if (World->LineTraceSingleByChannel(Hit, At + FVector(0, 0, 250), At - FVector(0, 0, 250), ECC_Vehicle, Params))
		{
			Text += FString::Printf(TEXT(" %+.0f(%s)"), Hit.ImpactPoint.Z - At.Z, *GetNameSafe(Hit.GetActor()));
		}
		else
		{
			Text += TEXT(" none");
		}
	}
	return Text;
}

// --- Hands

void FNeonBot::Hold(const FKey& Key)
{
	Wanted.Add(Key);
}

void FNeonBot::LookAlong(const FVector& Direction, float PitchDegrees)
{
	if (Controller && !Direction.IsNearlyZero(0.01))
	{
		const FRotator View = Controller->GetControlRotation();
		// Quick at first, then gently, like a hand
		const float Share = 1 - FMath::Exp(-9 * FrameSeconds);
		const double Yaw = FMath::Clamp(FMath::FindDeltaAngleDegrees(View.Yaw, Direction.Rotation().Yaw) * Share, -LookSpeed * FrameSeconds, LookSpeed * FrameSeconds);
		const double Pitch = FMath::Clamp(FMath::FindDeltaAngleDegrees(View.Pitch, static_cast<double>(PitchDegrees)) * Share, -LookSpeed * FrameSeconds, LookSpeed * FrameSeconds);
		MouseMove = FVector2D(Yaw / MouseDegrees.X, Pitch / MouseDegrees.Y);
	}
}

void FNeonBot::LookAt(const FVector& Point)
{
	const FVector Direction = Point - (GetPlace() + FVector(0, 0, 60));
	LookAlong(Direction, Direction.Rotation().Pitch);
}

/** Presses the keys whose direction is nearest, seen from the camera. */
void FNeonBot::Move(const FVector& Direction, bool bRun)
{
	if (Controller && !Direction.IsNearlyZero(0.01))
	{
		const double Side = FMath::FindDeltaAngleDegrees(Controller->GetControlRotation().Yaw, Direction.Rotation().Yaw);
		if (FMath::Abs(Side) < 67.5)
		{
			Hold(EKeys::W);
		}
		if (FMath::Abs(Side) > 112.5)
		{
			Hold(EKeys::S);
		}
		if (FMath::Abs(Side) > 22.5 && FMath::Abs(Side) < 157.5)
		{
			Hold(Side > 0 ? EKeys::D : EKeys::A);
		}
		if (bRun)
		{
			Hold(EKeys::LeftShift);
		}
	}
}

void FNeonBot::SendKey(const FKey& Key, bool bDown)
{
	if (Key.IsMouseButton())
	{
		Controller->InputKey(FInputKeyEventArgs(GEngine->GameViewport->Viewport, IPlatformInputDeviceMapper::Get().GetDefaultInputDevice(), Key, bDown ? IE_Pressed : IE_Released, bDown ? 1.0f : 0.0f, false, FPlatformTime::Cycles64()));
		return;
	}
	// The way of a real key: Slate gives it to the menu, or to the game's viewport if no menu is open.
	const uint32* KeyCode = nullptr;
	const uint32* CharacterCode = nullptr;
	FInputKeyManager::Get().GetCodesFromKey(Key, KeyCode, CharacterCode);
	FSlateApplication& Slate = FSlateApplication::Get();
	const FKeyEvent Event(Key, FModifierKeysState(), Slate.GetUserIndexForKeyboard(), false, CharacterCode ? *CharacterCode : 0, KeyCode ? *KeyCode : 0);
	const bool bMenu = IsMenuOpen();
	if (bDown)
	{
		Slate.ProcessKeyDownEvent(Event);
	}
	else
	{
		Slate.ProcessKeyUpEvent(Event);
	}
	// Did the game get it? A menu keeps its keys. Without graphics the viewport has no size, and then it ignores every key.
	if (!bMenu && !IsMenuOpen() && Controller->IsInputKeyDown(Key) != bDown)
	{
		const FViewport* Viewport = GEngine->GameViewport->Viewport;
		if (++LostKeys == 1 && Viewport && Viewport->GetSizeXY().X > 0)
		{
			const TSharedPtr<SWidget> Focus = Slate.GetUserFocusedWidget(Slate.GetUserIndexForKeyboard());
			Warn(FString::Printf(TEXT("the key %s doesn't reach the game, focus=%s"), *Key.ToString(), Focus ? *Focus->ToString() : TEXT("nothing")));
		}
		Controller->InputKey(FInputKeyEventArgs(GEngine->GameViewport->Viewport, IPlatformInputDeviceMapper::Get().GetDefaultInputDevice(), Key, bDown ? IE_Pressed : IE_Released, bDown ? 1.0f : 0.0f, false, FPlatformTime::Cycles64()));
	}
}

void FNeonBot::SendAxis(const FKey& Key, float Amount, float DeltaTime)
{
	Controller->InputKey(FInputKeyEventArgs(GEngine->GameViewport->Viewport, IPlatformInputDeviceMapper::Get().GetDefaultInputDevice(), Key, Amount, DeltaTime, 1, FPlatformTime::Cycles64()));
}

void FNeonBot::SendInput(float DeltaTime)
{
	// Learns how far the view turns for a mouse move, because the game's sensitivity is a setting.
	const FRotator View = Controller->GetControlRotation();
	const FRotator Turned = (View - LastView).GetNormalized();
	LastView = View;
	if (FMath::Abs(MouseSent.X) > 3 && FMath::Abs(Turned.Yaw) > 0.02)
	{
		MouseDegrees.X = FMath::Lerp(MouseDegrees.X, FMath::Clamp(FMath::Abs(Turned.Yaw / MouseSent.X), 0.005, 3.0), 0.1);
	}
	if (FMath::Abs(MouseSent.Y) > 3 && FMath::Abs(Turned.Pitch) > 0.02 && FMath::Abs(View.Pitch) < 50)
	{
		// The player can turn the vertical axis around.
		MouseDegrees.Y = FMath::Clamp(FMath::Lerp(MouseDegrees.Y, Turned.Pitch / MouseSent.Y, 0.1), -3.0, 3.0);
		MouseDegrees.Y = FMath::Abs(MouseDegrees.Y) < 0.005 ? 0.005 : MouseDegrees.Y;
	}

	for (const FKey& Key : TArray<FKey>(Down.Array()))
	{
		if (!Wanted.Contains(Key))
		{
			SendKey(Key, false);
			Down.Remove(Key);
		}
	}
	for (const FKey& Key : Wanted)
	{
		// A menu that opened in between makes the game forget its keys, so a person would press again.
		if (!Down.Contains(Key))
		{
			SendKey(Key, true);
			Down.Add(Key);
		}
	}
	Wanted.Empty();

	MouseSent = FVector2D::ZeroVector;
	if (!MouseMove.IsNearlyZero(0.01) && !IsMenuOpen())
	{
		MouseSent = MouseMove;
		SendAxis(EKeys::MouseX, MouseMove.X, DeltaTime);
		SendAxis(EKeys::MouseY, MouseMove.Y, DeltaTime);
	}
	MouseMove = FVector2D::ZeroVector;
}

// --- Scripts

FNeonScript FNeonBot::Wait(double Seconds)
{
	const double Until = Clock + Seconds;
	while (Clock < Until)
	{
		co_await NextFrame();
		if (IsInterrupted())
		{
			co_return false;
		}
	}
	co_return true;
}

FNeonScript FNeonBot::Tap(FKey Key, double Seconds)
{
	const double Until = Clock + Seconds;
	do
	{
		Hold(Key);
		co_await NextFrame();
	}
	while (Clock < Until);
	co_await NextFrame();
	co_await NextFrame();
	co_return true;
}

FNeonScript FNeonBot::RunTours()
{
	// Loading, and the first frames of the game
	while (!Player || !Controller || Clock < 2)
	{
		co_await NextFrame();
		if (Clock > 90)
		{
			Reasons.Add(TEXT("no player after 90 seconds"));
			Print(TEXT("FAIL no player after 90 seconds"));
			co_return false;
		}
	}
	FSlateApplication::Get().SetAllUserFocusToGameViewport(); // A game without a window never got the focus from macOS.
	for (const FString& Name : TArray<FString>(Tours))
	{
		Tour = Name;
		TourStart = Clock;
		Reasons.Empty();
		Warnings = Frames = SlowFrames = 0;
		FrameTotal = WorstFrame = 0;
		StartMemoryGB = World->GetGameInstance()->GetSubsystem<UNeonFrameRecorder>()->GetLastFrame().MemoryGB;
		Print(FString::Printf(TEXT("tour %s begins %s"), *Tour, *Describe()));
		if (Name == TEXT("menus") || co_await StartPlaying())
		{
			if (!co_await RunTour(Name) && Reasons.IsEmpty())
			{
				Fail(TEXT("the tour stopped early"));
			}
		}
		EndTour();
	}
	co_return true;
}

FNeonScript FNeonBot::RunTour(FString Name)
{
	if (Name == TEXT("walk"))
	{
		co_return co_await TourWalk();
	}
	if (Name == TEXT("drive"))
	{
		co_return co_await TourDrive();
	}
	if (Name == TEXT("cars"))
	{
		co_return co_await TourCars();
	}
	if (Name == TEXT("chaos"))
	{
		co_return co_await TourChaos();
	}
	if (Name == TEXT("menus"))
	{
		co_return co_await TourMenus();
	}
	if (Name == TEXT("benchmark"))
	{
		co_return co_await TourBenchmark();
	}
	co_return co_await TourMission(Name);
}

/** Leaves the start screen, or whatever menu is open, the way a person does. */
FNeonScript FNeonBot::StartPlaying()
{
	const double Start = Clock;
	while (!CanAct())
	{
		co_await Wait(0.5);
		if (IsMenuOpen())
		{
			const ENeonMenu Menu = Interface->GetMenu();
			co_await Tap(Menu == ENeonMenu::Title ? EKeys::Enter : EKeys::Escape);
		}
		if (Clock - Start > 40)
		{
			Fail(FString::Printf(TEXT("can't start playing: menu=%s busy=%d frozen=%d"), GetMenuName(LastMenu), Player && Player->IsBusy(), Player && Player->IsFrozen()));
			co_return false;
		}
	}
	co_return true;
}

TArray<FNeonBot::FWalkStep> FNeonBot::PlanWalk(const FVector& Goal) const
{
	TArray<FWalkStep> Way;
	const FVector From = GetPlace();
	if (City && City->IsReady() && FVector::Dist2D(From, Goal) > 600)
	{
		const TArray<int32> Nodes = City->FindWalkRoute(City->FindWalkNode(From, 10000), City->FindWalkNode(Goal, 10000));
		for (int32 Index = 0; Index < Nodes.Num(); ++Index)
		{
			const FNeonWalkNode& Node = City->GetWalkNodes()[Nodes[Index]];
			FWalkStep& Step = Way.AddDefaulted_GetRef();
			Step.At = Node.At;
			Step.Reach = FMath::Clamp(Node.Radius * 0.6f, 60.0f, 160.0f);
			for (const int32 Edge : Node.Edges)
			{
				if (Index > 0 && City->GetWalkEdges()[Edge].Other(Nodes[Index]) == Nodes[Index - 1])
				{
					Step.Signal = City->GetWalkEdges()[Edge].Signal;
				}
			}
		}
		// Leaves out the first or the last node if it would mean walking back.
		if (Way.Num() > 1 && Way[1].Signal == INDEX_NONE && FVector::Dist2D(From, Way[1].At) < FVector::Dist2D(Way[0].At, Way[1].At))
		{
			Way.RemoveAt(0);
		}
		if (Way.Num() > 1 && FVector::Dist2D(Goal, Way.Last(1).At) < FVector::Dist2D(Way.Last().At, Way.Last(1).At))
		{
			Way.Pop();
		}
	}
	FWalkStep& End = Way.AddDefaulted_GetRef();
	End.At = Goal;
	End.Reach = 0;
	return Way;
}

/** The wanted direction, or the smallest turn away from it that is free for the next steps. */
FVector FNeonBot::FindFreeWay(const FVector& Direction)
{
	FCollisionQueryParams Params(SCENE_QUERY_STAT(NeonBot), false, Player);
	const FVector From = Player->GetActorLocation() + FVector(0, 0, 15);
	const auto IsFree = [&](double Angle)
	{
		const FVector Way = Direction.RotateAngleAxis(Angle, FVector::UpVector);
		FHitResult Hit;
		return !World->SweepSingleByChannel(Hit, From, From + Way * 150, FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(30, 62), Params) || Hit.ImpactNormal.Z > 0.7;
	};
	if (IsFree(0))
	{
		return Direction;
	}
	if (Clock > AvoidUntil)
	{
		// The side with the smaller detour, and then the same side for a while
		AvoidSide = 1;
		for (const double Angle : {30.0, 60.0, 90.0})
		{
			const bool bRight = IsFree(Angle);
			if (bRight || IsFree(-Angle))
			{
				AvoidSide = bRight ? 1 : -1;
				break;
			}
		}
	}
	AvoidUntil = Clock + 1;
	for (const double Angle : {25.0, 50.0, 75.0, 100.0, 130.0})
	{
		if (IsFree(Angle * AvoidSide))
		{
			return Direction.RotateAngleAxis(Angle * AvoidSide, FVector::UpVector);
		}
	}
	return Direction;
}

FNeonScript FNeonBot::WalkTo(FVector Goal, FWalkOptions Options)
{
	const double Start = Clock;
	for (int32 Try = 0; Try < 4; ++Try)
	{
		TArray<FWalkStep> Way = PlanWalk(Goal);
		double PlannedAt = Clock;
		if (Way.Num() == 1 && FVector::Dist2D(GetPlace(), Goal) > 3000)
		{
			Warn(FString::Printf(TEXT("no walk route to %.0f,%.0f, going straight"), Goal.X, Goal.Y));
		}
		int32 Next = 0;
		double Nearest = BIG_NUMBER;
		double NearestAt = Clock;
		double RedSince = -1;
		bool bStuck = false;
		while (!bStuck)
		{
			co_await NextFrame();
			if (!Player || Player->IsDriving() || IsMenuOpen() || IsInterrupted())
			{
				co_return false;
			}
			if (Options.IsEnough && Options.IsEnough())
			{
				co_return true;
			}
			const FVector Here = Player->GetActorLocation();
			if (const AActor* Leader = Options.Follow.Get(); Leader && FVector::Dist2D(Leader->GetActorLocation(), Goal) > 150 && Clock - PlannedAt > 0.5)
			{
				Goal = Leader->GetActorLocation();
				Way = PlanWalk(Goal);
				PlannedAt = NearestAt = Clock;
				Nearest = BIG_NUMBER;
				Next = 0;
			}
			if (FVector::Dist2D(Here, Goal) <= Options.Within && FMath::Abs(Here.Z - Goal.Z) < 300)
			{
				co_return true;
			}
			if (Clock - Start > Options.TimeLimit)
			{
				GiveUp(FString::Printf(TEXT("walked for %.0f seconds and didn't reach %.0f,%.0f,%.0f"), Clock - Start, Goal.X, Goal.Y, Goal.Z));
				co_return false;
			}
			if (!CanAct())
			{
				NearestAt += FrameSeconds;
				continue;
			}

			while (Next + 1 < Way.Num())
			{
				// Reached, or already past it on the way to the one after
				const FVector2D Leg(Way[Next + 1].At - Way[Next].At);
				const FVector2D Past(Here - Way[Next].At);
				const double Along = Past | Leg.GetSafeNormal();
				if (Past.Size() < Way[Next].Reach || (Along > 0 && Along < Leg.Size() && FMath::Abs(Past ^ Leg.GetSafeNormal()) < Way[Next].Reach * 1.5))
				{
					++Next;
				}
				else
				{
					break;
				}
			}

			const FVector To = Way[Next].At;
			const int32 Signal = Way[Next].Signal;
			if (Options.bObeyLights && Signal != INDEX_NONE && Next > 0 && FVector::Dist2D(Here, Way[Next - 1].At) < 300)
			{
				// Starts to cross if the green lasts long enough, or if it has just begun.
				const double Needed = FVector::Dist2D(Here, To) / (Options.bRun ? 400 : 150);
				const bool bGreen = City->GetLight(Signal) == ENeonLight::Green;
				if (!bGreen || (RedSince < 0 && City->GetGreenLeft(Signal) < Needed))
				{
					RedSince = RedSince < 0 ? Clock : RedSince;
					if (Clock - RedSince > 180)
					{
						GiveUp(FString::Printf(TEXT("the light of group %d never lets people cross"), Signal));
						Options.bObeyLights = false;
					}
					LookAlong(To - Here);
					NearestAt += FrameSeconds;
					continue;
				}
			}
			else
			{
				RedSince = -1;
			}

			double Left = FVector::Dist2D(Here, To);
			for (int32 Step = Next; Step + 1 < Way.Num(); ++Step)
			{
				Left += FVector::Dist2D(Way[Step].At, Way[Step + 1].At);
			}
			if (Left < Nearest - 100)
			{
				Nearest = Left;
				NearestAt = Clock;
			}
			const double Lost = Clock - NearestAt;
			if (Lost > StuckSeconds)
			{
				GiveUp(FString::Printf(TEXT("stuck on foot on the way to %.0f,%.0f, blocked by %s"), To.X, To.Y, *DescribeBlockers(To - Here)));
				bStuck = true;
				break;
			}

			FVector Direction = (To - Here).GetSafeNormal2D();
			if (Lost > 5 && FMath::Fmod(Lost, 4.0) < 1.5)
			{
				// Something isn't where it seems to be. A person would try from another side, or jump.
				Direction = Direction.RotateAngleAxis(FMath::Fmod(Lost, 8.0) < 4 ? 100 : -100, FVector::UpVector);
				if (FMath::Fmod(Lost, 4.0) > 1.2)
				{
					Hold(EKeys::SpaceBar);
				}
			}
			else
			{
				Direction = FindFreeWay(Direction);
			}
			LookAlong(Direction);
			Move(Direction, Options.bRun && Left > 400);
			if (Options.bSneak)
			{
				Hold(EKeys::LeftControl);
			}
		}

		// Steps back a little before the next try.
		const FVector Back = (Player->GetActorLocation() - Way[Next].At).GetSafeNormal2D().RotateAngleAxis(Random.FRandRange(-70, 70), FVector::UpVector);
		const double Until = Clock + 1.5;
		while (Clock < Until && CanAct())
		{
			LookAlong(Back);
			Move(Back, false);
			co_await NextFrame();
		}
	}
	co_return false;
}

bool FNeonBot::PlanDrive(const FVector& Goal, TArray<FDrivePoint>& Out) const
{
	Out.Empty();
	if (!City || !City->IsReady() || !Car)
	{
		return false;
	}
	const FVector Heading = Car->GetActorForwardVector();
	float From = 0;
	float To = 0;
	const int32 First = City->FindLane(Car->GetActorLocation(), From, &Heading, 6000);
	const int32 Last = City->FindLane(Goal, To, nullptr, 15000);
	if (First == INDEX_NONE || Last == INDEX_NONE)
	{
		return false;
	}
	const TArray<FNeonLane>& Lanes = City->GetLanes();
	TArray<int32> Route = {First};
	if (First != Last || To < From + 200)
	{
		if (First == Last)
		{
			// The goal is behind the car: once around the block
			double Best = BIG_NUMBER;
			for (const int32 Next : Lanes[First].Next)
			{
				const TArray<int32> Round = City->FindRoute(Next, Last);
				double Length = 0;
				for (const int32 Lane : Round)
				{
					Length += Lanes[Lane].Length;
				}
				if (Round.Num() > 0 && Length < Best)
				{
					Best = Length;
					Route = {First};
					Route.Append(Round);
				}
			}
		}
		else
		{
			Route = City->FindRoute(First, Last);
		}
		if (Route.Num() < 2)
		{
			return false;
		}
	}

	double Along = From;
	for (int32 Index = 0; Index < Route.Num(); ++Index)
	{
		const FNeonLane& Lane = Lanes[Route[Index]];
		const bool bLast = Index == Route.Num() - 1;
		const bool bSide = !bLast && !Lane.Next.Contains(Route[Index + 1]);
		// Changing to the lane beside this one takes a few meters.
		const double End = bLast ? To : bSide ? FMath::Min(Along + 300, static_cast<double>(Lane.Length)) : Lane.Length;
		for (double At = Along; At < End || At == Along; At += DrivePointStep)
		{
			Out.Add({City->GetLanePoint(Lane.Id, FMath::Min(At, End)), Lane.Speed, Lane.Id, INDEX_NONE});
		}
		if (bSide)
		{
			float Beside = 0;
			const FNeonLane& Side = Lanes[Route[Index + 1]];
			double Best = BIG_NUMBER;
			for (int32 Point = 0; Point + 1 < Side.Points.Num(); ++Point)
			{
				const FVector Near = FMath::ClosestPointOnSegment(Out.Last().At, Side.Points[Point], Side.Points[Point + 1]);
				if (FVector::Dist(Near, Out.Last().At) < Best)
				{
					Best = FVector::Dist(Near, Out.Last().At);
					Beside = Side.Along[Point] + FVector::Dist(Side.Points[Point], Near);
				}
			}
			const FVector Before = Out.Last().At;
			Along = FMath::Min(Beside + 1400.0, static_cast<double>(Side.Length));
			const FVector After = City->GetLanePoint(Side.Id, Along);
			for (double Way = DrivePointStep; Way < FVector::Dist(Before, After); Way += DrivePointStep)
			{
				Out.Add({FMath::Lerp(Before, After, Way / FVector::Dist(Before, After)), Lane.Speed, Side.Id, INDEX_NONE});
			}
		}
		else
		{
			Out.Last().Signal = bLast ? INDEX_NONE : Lane.Signal;
			Along = 0;
		}
	}
	// The last meters to a place beside the road
	const FVector Road = Out.Last().At;
	const double Rest = FVector::Dist2D(Road, Goal);
	if (Rest > DrivePointStep && Rest < 5000)
	{
		for (double Way = DrivePointStep; Way < Rest; Way += DrivePointStep)
		{
			Out.Add({FMath::Lerp(Road, Goal, Way / Rest), 500, INDEX_NONE, INDEX_NONE});
		}
	}

	// Slower in corners
	for (int32 Index = 3; Index + 3 < Out.Num(); ++Index)
	{
		const FVector2D In = FVector2D(Out[Index].At - Out[Index - 3].At);
		const FVector2D Off = FVector2D(Out[Index + 3].At - Out[Index].At);
		const double Turn = FMath::Abs(FMath::Atan2(In ^ Off, In | Off));
		const double Radius = (In.Size() + Off.Size()) / 2 / FMath::Max(Turn, 0.001);
		Out[Index].Speed = FMath::Min<double>(Out[Index].Speed * 1.0, FMath::Sqrt(DriveCorner * Radius));
	}
	return Out.Num() > 1;
}

void FNeonBot::Steer(double Curve)
{
	// What the car really does with the wheel where it is now
	const double Speed = Car->GetForwardSpeed() / 0.036;
	if (FMath::Abs(Wheel) > 0.2 && Speed > 400)
	{
		const double Turning = FMath::DegreesToRadians(Car->GetBody()->GetPhysicsAngularVelocityInDegrees().Z);
		FullCurve = FMath::Clamp(FMath::Lerp(FullCurve, Turning / Speed / Wheel, FMath::Min(FrameSeconds * 3, 0.3f)), 1 / 6000.0, 1 / 350.0);
	}
	else if (FMath::Abs(Speed) < 200)
	{
		FullCurve = 1 / 450.0;
	}
	double Wish = FMath::Clamp(Curve / FullCurve, -1.0, 1.0);
	if (Speed < -100)
	{
		Wish = -Wish; // Backwards, the other way round
	}

	// The keys turn the wheel at a fixed speed and it comes back by itself, so short taps hold it in between.
	const UNeonPlayerSettings& Tuning = *GetDefault<UNeonPlayerSettings>();
	const float Fast = FMath::Clamp(Car->GetSpeed() / 160, 0.0f, 1.0f);
	const float Reached = WheelKey * FMath::Lerp(1.0f, Tuning.KeySteerFastShare, Fast);
	const bool bBack = Reached * Wheel < 0 || FMath::Abs(Reached) < FMath::Abs(Wheel);
	Wheel = FMath::FInterpConstantTo(Wheel, static_cast<double>(Reached), FrameSeconds, bBack ? Tuning.KeySteerReturn : FMath::Lerp(Tuning.KeySteerSpeed, Tuning.KeySteerSpeedFast, Fast));
	WheelKey = FMath::Abs(Wish) > 0.02 && Wheel * FMath::Sign(Wish) < FMath::Abs(Wish) ? static_cast<int32>(FMath::Sign(Wish)) : 0;
	if (WheelKey != 0)
	{
		Hold(WheelKey > 0 ? EKeys::D : EKeys::A);
	}
}

FNeonScript FNeonBot::DriveTo(FVector Goal, FDriveOptions Options)
{
	const double Start = Clock;
	TArray<FDrivePoint> Way;
	int32 Next = 0;
	int32 Plans = 0;
	double PlannedAt = 0;
	bool bPlan = true;
	double Nearest = BIG_NUMBER;
	double NearestAt = Clock;
	double BackUntil = -1;
	int32 Backs = 0;
	double Offset = 0;
	double OffsetUntil = 0;
	double RedSince = -1;
	while (true)
	{
		co_await NextFrame();
		if (!Car || IsMenuOpen() || IsInterrupted())
		{
			co_return false;
		}
		if (Options.IsEnough && Options.IsEnough())
		{
			co_return true;
		}
		if (Clock - Start > Options.TimeLimit)
		{
			GiveUp(FString::Printf(TEXT("drove for %.0f seconds and didn't reach %.0f,%.0f"), Clock - Start, Goal.X, Goal.Y));
			co_return false;
		}
		if (!CanAct())
		{
			NearestAt += FrameSeconds;
			continue;
		}
		const FTransform Frame = Car->GetActorTransform();
		const FVector Here = Frame.GetLocation();
		const FVector Forward = Frame.GetUnitAxis(EAxis::X);
		const FVector Right = Frame.GetUnitAxis(EAxis::Y);
		const double Speed = Car->GetForwardSpeed() / 0.036;
		if (const AActor* Leader = Options.Follow.Get())
		{
			const FVector Now = Leader->GetActorLocation();
			if (FVector::Dist2D(Now, Goal) > 1200 && Clock - PlannedAt > 0.7)
			{
				Goal = Now;
				bPlan = true;
				Plans = 0;
			}
		}
		else if (FVector::Dist2D(Here, Goal) < Options.Within || (Way.Num() > 0 && Next >= Way.Num() - 2))
		{
			if (!Options.bStop || FMath::Abs(Speed) < 60)
			{
				co_return true;
			}
			Hold(Speed > 0 ? EKeys::S : EKeys::SpaceBar);
			continue;
		}

		if (bPlan)
		{
			bPlan = false;
			PlannedAt = Clock;
			if (++Plans > 12 || !PlanDrive(Goal, Way))
			{
				GiveUp(FString::Printf(TEXT("no lanes lead to %.0f,%.0f"), Goal.X, Goal.Y));
				co_return false;
			}
			Next = 0;
			Nearest = BIG_NUMBER;
		}
		for (int32 Index = Next; Index < FMath::Min(Next + 25, Way.Num()); ++Index)
		{
			if (FVector::Dist2D(Here, Way[Index].At) < FVector::Dist2D(Here, Way[Next].At))
			{
				Next = Index;
			}
		}
		if (FVector::Dist2D(Here, Way[Next].At) > 1500 && Clock > BackUntil && Clock - PlannedAt > 1)
		{
			Print(FString::Printf(TEXT("left the way, plans again %s"), *Describe()));
			bPlan = true;
			continue;
		}

		// How fast? Slower before corners, red lights and whatever is in front.
		const double Look = FMath::Max(1200.0, Speed * 0.5 + Speed * Speed / (2 * DriveBrake) + 800);
		const double Front = Car->GetKind().Outside.Max.X;
		const FVector Shift = Clock < OffsetUntil ? Right * Offset : FVector::ZeroVector;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(NeonBot), false, Player);
		Params.AddIgnoredActor(Car);
		double Limit = BIG_NUMBER;
		double Ahead = 0;
		double Gap = BIG_NUMBER;
		bool bRed = false;
		FString Blocker;
		double BlockerSpeed = 0;
		for (int32 Index = Next; Index + 1 < Way.Num() && Ahead < Look; ++Index)
		{
			Limit = FMath::Min(Limit, FMath::Sqrt(FMath::Square(Way[Index].Speed * Options.SpeedShare) + 2 * DriveBrake * Ahead));
			const ENeonLight Light = Options.bObeyLights && Index > Next ? City->GetLight(Way[Index].Signal) : ENeonLight::Green;
			if (Light != ENeonLight::Green)
			{
				// It's too late to stop for some yellow lights.
				const double Room = Ahead - Front - 100;
				if (Light == ENeonLight::Red || Room > Speed * Speed / (2 * DriveBrake * 1.5))
				{
					Limit = FMath::Min(Limit, FMath::Sqrt(2 * DriveBrake * FMath::Max(Room, 0.0)));
					bRed = true;
				}
			}
			if (Gap == BIG_NUMBER)
			{
				const FVector Lift = Shift + FVector(0, 0, 95);
				FHitResult Hit;
				if (World->SweepSingleByChannel(Hit, (Index == Next ? Here : Way[Index].At) + Lift, Way[Index + 1].At + Lift, FQuat::Identity, ECC_Vehicle, FCollisionShape::MakeSphere(75), Params) && Hit.ImpactNormal.Z < 0.7)
				{
					Gap = FMath::Max(0.0, Ahead + Hit.Distance - Front);
					Blocker = FString::Printf(TEXT("%s.%s"), *GetNameSafe(Hit.GetActor()), *GetNameSafe(Hit.GetComponent()));
					BlockerSpeed = Hit.GetActor() ? FMath::Max(0.0, Hit.GetActor()->GetVelocity() | Forward) : 0;
				}
			}
			Ahead += FVector::Dist2D(Way[Index].At, Way[Index + 1].At);
		}
		if (Gap < BIG_NUMBER)
		{
			Limit = FMath::Min(Limit, FMath::Sqrt(FMath::Square(BlockerSpeed) + 2 * DriveBrake * FMath::Max(Gap - 250, 0.0)));
		}
		double Left = FVector::Dist2D(Here, Way[Next].At);
		for (int32 Index = Next; Index + 1 < Way.Num(); ++Index)
		{
			Left += FVector::Dist2D(Way[Index].At, Way[Index + 1].At);
		}
		if (const AActor* Leader = Options.Follow.Get())
		{
			// As fast as the car in front, and a bit faster or slower to keep the distance
			const double Wrong = Left - Options.KeepDistance;
			Limit = FMath::Min(Limit, FMath::Max(0.0, Leader->GetVelocity().Size2D() + Wrong * 0.35));
		}
		if (bRed)
		{
			RedSince = RedSince < 0 ? Clock : RedSince;
			if (Clock - RedSince > 180)
			{
				GiveUp(TEXT("the traffic light never turns green"));
				Options.bObeyLights = false;
			}
		}
		else
		{
			RedSince = -1;
		}

		// No progress?
		if (Left < Nearest - 200)
		{
			Nearest = Left;
			NearestAt = Clock;
			Backs = 0;
		}
		if ((bRed && FMath::Abs(Speed) < 100) || (Options.Follow.IsValid() && Limit < 100) || BlockerSpeed > 50)
		{
			NearestAt = FMath::Min(NearestAt + FrameSeconds, Clock); // Waiting is fine.
		}
		const double Lost = Clock - NearestAt;
		if (Lost > StuckSeconds * 2.5)
		{
			GiveUp(FString::Printf(TEXT("stuck in the car, blocked by %s"), Blocker.IsEmpty() ? *DescribeBlockers(Forward) : *Blocker));
			co_return false;
		}
		if (Lost > 4 && Gap < 900 && Clock > OffsetUntil)
		{
			// Something stands in the way: around it, on the right first because cars drive on the left here
			Offset = Offset > 0 ? -300 : 300;
			OffsetUntil = Clock + 6;
			Print(FString::Printf(TEXT("drives around %s on the %s %s"), *Blocker, Offset > 0 ? TEXT("right") : TEXT("left"), *Describe()));
		}
		if (Lost > 7 + Backs * 6 && FMath::Abs(Speed) < 80 && Clock > BackUntil)
		{
			++Backs;
			BackUntil = Clock + 1.8;
			Print(FString::Printf(TEXT("backs up, blocked by %s %s"), Blocker.IsEmpty() ? *DescribeBlockers(Forward) : *Blocker, *Describe()));
			if (Backs == 1)
			{
				Print(DescribeCar(*Car));
			}
		}

		if (Hud && Hud->Prompt.StartsWith(TEXT("Hold: turn")) && Lost > 8 && FMath::Fmod(Lost, 12.0) > 8)
		{
			Hold(EKeys::E);
			continue;
		}

		// Aims at a place on the way that is further ahead at higher speed.
		const double Reach = FMath::Clamp(FMath::Abs(Speed) * 0.55, 550.0, 2000.0);
		int32 Aim = Next;
		for (double Length = 0; Aim + 1 < Way.Num() && Length < Reach; ++Aim)
		{
			Length += FVector::Dist2D(Way[Aim].At, Way[Aim + 1].At);
		}
		const FVector Target = Frame.InverseTransformPositionNoScale(Way[Aim].At + Shift);
		const double Curve = Target.X < 0 ? FMath::Sign(Target.Y) / 350 : 2 * Target.Y / FMath::Max(Target.SizeSquared2D(), 40000.0);
		if (Clock < BackUntil)
		{
			Hold(EKeys::S);
			Steer(Curve);
			continue;
		}
		Steer(Curve);
		if (Speed < Limit - 60)
		{
			Hold(EKeys::W);
		}
		else if (Speed > Limit + 120)
		{
			Hold(EKeys::S);
		}
	}
}

ANeonVehicle* FNeonBot::FindFreeCar(const FVector& Near, float Radius) const
{
	ANeonVehicle* Best = nullptr;
	double BestDistance = Radius;
	for (TActorIterator<ANeonVehicle> It(World); It; ++It)
	{
		const double Distance = FVector::Dist(It->GetActorLocation(), Near);
		if (Distance < BestDistance && *It != Car && !It->IsWrecked() && !It->IsHidden() && It->GetVelocity().Size() < 50)
		{
			BestDistance = Distance;
			Best = *It;
		}
	}
	return Best;
}

FNeonScript FNeonBot::GetIn(TWeakObjectPtr<ANeonVehicle> Target)
{
	for (int32 Try = 0; Try < 3; ++Try)
	{
		if (!Target.IsValid() || IsInterrupted())
		{
			co_return false;
		}
		FWalkOptions Options;
		Options.bObeyLights = !bForgiving;
		Options.Within = 130;
		if (!co_await WalkTo(Target->GetExit().GetLocation(), MoveTemp(Options)) || !Target.IsValid())
		{
			co_return false;
		}
		const double Until = Clock + 3;
		while (Clock < Until && Target.IsValid() && !(Hud && !Hud->Prompt.IsEmpty() && Clock > Until - 2.5))
		{
			LookAt(Target->GetActorLocation());
			co_await NextFrame();
		}
		if (Hud && Hud->Prompt.IsEmpty())
		{
			Warn(TEXT("no prompt beside a free car"));
		}
		co_await Tap(EKeys::E);
		const double Late = Clock + 8;
		while (Clock < Late && Player && (!Player->IsDriving() || Player->IsBusy()))
		{
			co_await NextFrame();
		}
		if (Player && Player->IsDriving())
		{
			co_return true;
		}
		Warn(TEXT("the car door didn't open"));
	}
	GiveUp(TEXT("can't get into a car"));
	co_return false;
}

FNeonScript FNeonBot::GetOut()
{
	for (int32 Try = 0; Try < 3 && Car; ++Try)
	{
		const double Until = Clock + 8;
		while (Car && Car->GetSpeed() > 4 && Clock < Until)
		{
			Hold(EKeys::SpaceBar);
			co_await NextFrame();
		}
		co_await Tap(EKeys::E);
		const double Late = Clock + 8;
		while (Clock < Late && Player && (Player->IsDriving() || Player->IsBusy()))
		{
			co_await NextFrame();
		}
	}
	if (Car)
	{
		GiveUp(TEXT("can't get out of the car"));
		co_return false;
	}
	co_return true;
}

// --- Tours

FNeonScript FNeonBot::TourWalk()
{
	const double End = Clock + MinutesPerTour * 60;
	if (!City || !City->IsReady())
	{
		Fail(TEXT("no city data"));
		co_return false;
	}
	TArray<FName> Names;
	City->GetPlaces().GetKeys(Names);
	int32 Reached = 0;
	while (Clock < End)
	{
		// The crossing again and again, because it is the busiest place, and other places in between
		FTransform Place;
		const FName Name = Reached % 3 == 0 || Names.IsEmpty() ? FName(TEXT("Crossing")) : Names[Random.RandHelper(Names.Num())];
		if (!City->FindPlace(Name, Place) || FVector::Dist2D(Place.GetLocation(), FVector::ZeroVector) > 45000)
		{
			++Reached;
			co_await NextFrame();
			continue;
		}
		// Places can be inside something. The sidewalk beside them is what counts.
		const int32 Node = City->FindWalkNode(Place.GetLocation(), 10000);
		const FVector Goal = Node != INDEX_NONE ? City->GetWalkNodes()[Node].At : Place.GetLocation();
		Print(FString::Printf(TEXT("walks to %s at %.0f,%.0f, %.0f m away"), *Name.ToString(), Goal.X, Goal.Y, FVector::Dist2D(Goal, GetPlace()) / 100));
		FWalkOptions Options;
		Options.Within = 250;
		Options.bRun = Random.FRand() < 0.6f;
		Options.IsEnough = [this, End] { return Clock > End; };
		if (co_await WalkTo(Goal, MoveTemp(Options)))
		{
			++Reached;
			TakePicture(Name.ToString());
			co_await Wait(1);
		}
		else if (!co_await StartPlaying())
		{
			co_return false;
		}
	}
	Print(FString::Printf(TEXT("reached %d places"), Reached));
	co_return true;
}

FNeonScript FNeonBot::TourDrive()
{
	if (!City || !City->IsReady())
	{
		Fail(TEXT("no city data"));
		co_return false;
	}
	// Four far corners of the streets make a loop.
	TArray<FVector> Corners;
	for (const FVector2D Side : {FVector2D(1, 0.3), FVector2D(-0.3, 1), FVector2D(-1, -0.3), FVector2D(0.3, -1)})
	{
		FVector Best = FVector::ZeroVector;
		double BestScore = -BIG_NUMBER;
		for (const FNeonLane& Lane : City->GetLanes())
		{
			const FVector Middle = City->GetLanePoint(Lane.Id, Lane.Length / 2);
			const double Score = FVector2D(Middle) | Side;
			if (Lane.Next.Num() > 0 && Lane.Length > 1500 && Score > BestScore && Middle.Size2D() < 45000)
			{
				BestScore = Score;
				Best = Middle;
			}
		}
		Corners.Add(Best);
	}
	for (int32 Loop = 0; Loop < 3; ++Loop)
	{
		if (Car && !co_await GetOut())
		{
			co_return false;
		}
		const TWeakObjectPtr<ANeonVehicle> Free = FindFreeCar(GetPlace(), 40000);
		if (!Free.IsValid())
		{
			Fail(TEXT("no free car within 400 m"));
			co_return false;
		}
		Print(FString::Printf(TEXT("loop %d with a %s"), Loop + 1, *Free->GetKind().Title));
		if (!co_await GetIn(Free))
		{
			co_return false;
		}
		TakePicture(TEXT("car"));
		for (int32 Corner = 0; Corner < Corners.Num(); ++Corner)
		{
			const FVector Goal = Corners[(Corner + Loop) % Corners.Num()];
			Print(FString::Printf(TEXT("drives to %.0f,%.0f"), Goal.X, Goal.Y));
			FDriveOptions Options;
			Options.bStop = false;
			Options.Within = 1000;
			Options.SpeedShare = 1 + Loop * 0.3f;
			if (!co_await DriveTo(Goal, MoveTemp(Options)) && !co_await StartPlaying())
			{
				co_return false;
			}
			if (!Car)
			{
				break; // Lost it, for example to the police.
			}
		}
	}
	co_return Car ? co_await GetOut() : true;
}

FNeonScript FNeonBot::TourCars()
{
	TSet<TWeakObjectPtr<ANeonVehicle>> Used;
	for (int32 Count = 0; Count < 10; ++Count)
	{
		TWeakObjectPtr<ANeonVehicle> Best;
		double BestDistance = 40000;
		for (TActorIterator<ANeonVehicle> It(World); It; ++It)
		{
			const double Distance = FVector::Dist(It->GetActorLocation(), GetPlace());
			if (Distance < BestDistance && !Used.Contains(*It) && !It->IsWrecked() && !It->IsHidden() && It->GetVelocity().Size() < 50)
			{
				BestDistance = Distance;
				Best = *It;
			}
		}
		if (!Best.IsValid())
		{
			Fail(FString::Printf(TEXT("only %d free cars within 400 m"), Count));
			co_return false;
		}
		Used.Add(Best);
		Print(FString::Printf(TEXT("car %d: %s"), Count + 1, *Best->GetKind().Title));
		if (!co_await GetIn(Best))
		{
			co_return false;
		}
		TakePicture(TEXT("in"));
		// A few meters, so that the exit is another one each time
		const double Until = Clock + 2;
		while (Clock < Until)
		{
			Hold(Count % 3 == 2 ? EKeys::S : EKeys::W);
			co_await NextFrame();
		}
		if (!co_await GetOut())
		{
			co_return false;
		}
		co_await Wait(0.5);
	}
	co_return true;
}

FNeonScript FNeonBot::TourChaos()
{
	static const FKey Often[] = {EKeys::W, EKeys::W, EKeys::W, EKeys::A, EKeys::D, EKeys::S, EKeys::LeftShift, EKeys::SpaceBar, EKeys::E, EKeys::F};
	static const FKey Seldom[] = {EKeys::C, EKeys::LeftControl, EKeys::LeftAlt, EKeys::Q, EKeys::R, EKeys::T, EKeys::G, EKeys::H, EKeys::V, EKeys::X, EKeys::Z, EKeys::Tab, EKeys::M,
		EKeys::L, EKeys::N, EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Up, EKeys::Down, EKeys::Left, EKeys::Right, EKeys::LeftMouseButton, EKeys::RightMouseButton};
	const double End = Clock + MinutesPerTour * 60;
	TMap<FKey, double> Pressed;
	FVector2D Turn = FVector2D::ZeroVector;
	double TurnUntil = 0;
	double MenuSince = -1;
	while (Clock < End)
	{
		if (IsMenuOpen())
		{
			// Enter could hit "Quit", so it only plays with the arrows and leaves.
			MenuSince = MenuSince < 0 ? Clock : MenuSince;
			co_await Tap(Random.FRand() < 0.5f ? EKeys::Down : Random.FRand() < 0.5f ? EKeys::Right : EKeys::Tab);
			if (Clock - MenuSince > 1.5)
			{
				co_await Tap(Interface->GetMenu() == ENeonMenu::Title || Interface->GetMenu() == ENeonMenu::Failed ? EKeys::Enter : EKeys::Escape);
			}
			if (Clock - MenuSince > 30)
			{
				Fail(FString::Printf(TEXT("can't leave the menu %s"), GetMenuName(LastMenu)));
				co_return false;
			}
			continue;
		}
		MenuSince = -1;
		if (Random.FRand() < FrameSeconds * 5)
		{
			const FKey Key = Random.FRand() < 0.8f ? Often[Random.RandHelper(UE_ARRAY_COUNT(Often))] : Seldom[Random.RandHelper(UE_ARRAY_COUNT(Seldom))];
			Pressed.Add(Key, Clock + (Random.FRand() < 0.5f ? 0.08 : Random.FRandRange(0.3f, 4.0f)));
		}
		for (auto It = Pressed.CreateIterator(); It; ++It)
		{
			if (Clock < It.Value())
			{
				Hold(It.Key());
			}
			else
			{
				It.RemoveCurrent();
			}
		}
		if (Clock > TurnUntil)
		{
			TurnUntil = Clock + Random.FRandRange(0.2f, 2.0f);
			Turn = Random.FRand() < 0.5f ? FVector2D::ZeroVector : FVector2D(Random.FRandRange(-900, 900), Random.FRandRange(-250, 250));
		}
		MouseMove = Turn * FrameSeconds;
		co_await NextFrame();
	}
	co_return true;
}

// --- Missions

FNeonScript FNeonBot::UsePrompt()
{
	const FString Text = Hud ? Hud->Prompt : FString();
	Print(FString::Printf(TEXT("uses \"%s\" %s"), *Text, *Describe()));
	const double Until = Clock + 14;
	do
	{
		Hold(EKeys::E);
		co_await NextFrame();
	}
	while (Clock < Until && !IsInterrupted() && CanAct() && Hud && Hud->Prompt == Text);
	co_await NextFrame();
	co_await NextFrame();
	co_return true;
}

FNeonScript FNeonBot::PassScene()
{
	const double Start = Clock;
	const bool bWatch = bWatchScenes || Scenes == 0;
	++Scenes;
	while (Missions && Missions->IsInScene())
	{
		co_await NextFrame();
		if (!bWatch && Clock - Start > 3 && FMath::Fmod(Clock, 1.0) < 0.1)
		{
			Hold(EKeys::E);
		}
		if (Clock - Start > 120)
		{
			Fail(TEXT("a scene doesn't end within 2 minutes"));
			co_return false;
		}
	}
	Print(FString::Printf(TEXT("scene over after %.1f s (%s)"), Clock - Start, bWatch ? TEXT("watched") : TEXT("skipped")));
	co_return true;
}

FNeonScript FNeonBot::TryAgain()
{
	const double Start = Clock;
	while (Missions && Missions->HasFailed())
	{
		co_await NextFrame();
		if (IsMenuOpen())
		{
			for (double Until = Clock + 1; Clock < Until;)
			{
				co_await NextFrame();
			}
			TakePicture(TEXT("failedmenu"));
			Hold(EKeys::Enter); // "Try again" is the first line.
			co_await NextFrame();
			for (double Until = Clock + 1; Clock < Until;)
			{
				co_await NextFrame();
			}
		}
		if (Clock - Start > 25)
		{
			Fail(TEXT("no way to try again after the mission failed"));
			co_return false;
		}
	}
	co_return true;
}

FNeonScript FNeonBot::GoTo(FVector Place, float Within)
{
	const double Distance = FVector::Dist2D(GetPlace(), Place);
	const bool bHurry = Hud && (Hud->GetTimer() >= 0 || GetEnemies(15000).Num() > 0);
	if (Car)
	{
		if (Distance > 1200 + Within)
		{
			FDriveOptions Options;
			Options.Within = FMath::Max(Within, 900.0f);
			Options.bObeyLights = !bHurry;
			Options.SpeedShare = bHurry ? 1.9f : 1.4f;
			Options.IsEnough = [this, Place]
			{
				const FNeonMarker* Goal = GetGoal();
				return Goal && Interrupt && FVector::Dist2D(Goal->GetPlace(), Place) > 3000;
			};
			co_return co_await DriveTo(Place, MoveTemp(Options));
		}
		co_return co_await GetOut(); // The last meters on foot
	}
	const TWeakObjectPtr<ANeonVehicle> Free = Distance > 25000 ? FindFreeCar(GetPlace(), Distance * 0.4) : nullptr;
	if (Free.IsValid())
	{
		co_return co_await GetIn(Free);
	}
	FWalkOptions Options;
	Options.Within = Within;
	Options.bObeyLights = !bForgiving;
	Options.IsEnough = [this, Place]
	{
		const FNeonMarker* Goal = GetGoal();
		return Interrupt && ((HasUsefulPrompt() && FVector::Dist2D(GetPlace(), Place) < 500) || (Goal && FVector::Dist2D(Goal->GetPlace(), Place) > 300));
	};
	co_return co_await WalkTo(Place, MoveTemp(Options));
}

FNeonScript FNeonBot::FollowGoal()
{
	const FNeonMarker* Goal = GetGoal();
	if (!Goal)
	{
		if (HasUsefulPrompt())
		{
			co_return co_await UsePrompt();
		}
		if (Clock - IdleSince > 30)
		{
			IdleSince = Clock;
			Warn(TEXT("30 seconds without a goal on the screen"));
		}
		co_await NextFrame();
		co_return false;
	}
	const FVector Place = Goal->GetPlace();
	const TWeakObjectPtr<ANeonVehicle> GoalCar = const_cast<ANeonVehicle*>(Cast<ANeonVehicle>(Goal->Actor.Get()));
	const double Distance = FVector::Dist2D(Place, GetPlace());
	if (GoalCar.IsValid() && GoalCar != Car)
	{
		if (Car && !co_await GetOut())
		{
			co_return false;
		}
		co_return co_await GetIn(GoalCar);
	}
	if (HasUsefulPrompt() && Distance < 600)
	{
		co_return co_await UsePrompt();
	}
	if (Distance > (Car ? 1000 : 130))
	{
		IdleSince = Clock;
		if (co_await GoTo(Place, Car ? 900 : 110))
		{
			co_return true;
		}
		co_await NextFrame();
		co_return false;
	}
	// There. Something should happen now.
	if (Car && Car->GetSpeed() > 3)
	{
		Hold(EKeys::SpaceBar);
	}
	else if (Clock - IdleSince > 6 && Car)
	{
		co_await GetOut();
	}
	else if (Clock - IdleSince > 25)
	{
		IdleSince = Clock;
		Warn(TEXT("25 seconds at the goal and nothing happens"));
		FVector Aside = Place + FRotator(0, Random.FRandRange(0, 360), 0).Vector() * 400;
		co_await WalkTo(Aside, 100);
	}
	else if (!Car)
	{
		LookAt(Place);
	}
	co_await NextFrame();
	co_return true;
}

FNeonScript FNeonBot::FindContact()
{
	TSet<TWeakObjectPtr<ANeonPedestrian>> Asked;
	while (!IsInterrupted())
	{
		co_await NextFrame();
		if (!CanAct())
		{
			continue;
		}
		// The bar says how near the right woman is, so whoever is that far away fits. The first one is just the nearest.
		const double Share = Hud ? FMath::Clamp(Hud->BarShare, 0.0f, 1.0f) : 0;
		const double Expected = 300 + 6000 * (1 - FMath::Pow(Share, 1 / 1.6));
		TWeakObjectPtr<ANeonPedestrian> Best;
		double BestScore = BIG_NUMBER;
		for (TActorIterator<ANeonPedestrian> It(World); It; ++It)
		{
			if (It->bScripted && !It->IsHidden() && !Asked.Contains(*It))
			{
				const double Distance = FVector::Dist2D(It->GetActorLocation(), GetPlace());
				const double Score = Asked.IsEmpty() ? Distance : FMath::Abs(Distance - Expected);
				if (Score < BestScore)
				{
					BestScore = Score;
					Best = *It;
				}
			}
		}
		if (!Best.IsValid())
		{
			if (Clock - IdleSince > 20)
			{
				IdleSince = Clock;
				Warn(TEXT("nobody left to ask"));
				Asked.Empty();
			}
			continue;
		}
		IdleSince = Clock;
		FWalkOptions Options;
		Options.Within = 60;
		Options.Follow = Best;
		Options.TimeLimit = 40;
		Options.bObeyLights = false;
		Options.IsEnough = [this] { return HasUsefulPrompt(); };
		co_await WalkTo(Best->GetActorLocation(), MoveTemp(Options));
		if (HasUsefulPrompt())
		{
			// The prompt belongs to whoever is nearest.
			TWeakObjectPtr<ANeonPedestrian> Nearest = Best;
			for (TActorIterator<ANeonPedestrian> It(World); It; ++It)
			{
				if (It->bScripted && Nearest.IsValid() && FVector::Dist2D(It->GetActorLocation(), GetPlace()) < FVector::Dist2D(Nearest->GetActorLocation(), GetPlace()))
				{
					Nearest = *It;
				}
			}
			Asked.Add(Nearest);
			co_await UsePrompt();
			co_await Wait(0.8);
		}
		else if (Best.IsValid() && FVector::Dist2D(Best->GetActorLocation(), GetPlace()) < 200)
		{
			Warn(TEXT("stands beside a woman with a red umbrella and gets no prompt"));
			Asked.Add(Best);
		}
	}
	co_return true;
}

FNeonScript FNeonBot::CutPower(FVector Box)
{
	if (FVector::Dist2D(GetPlace(), Box) > 3200)
	{
		co_return co_await GoTo(Box, 2300);
	}
	if (Car)
	{
		co_return co_await GetOut();
	}
	const auto GetNoticed = [this] { return Hud && Hud->BarLabel == TEXT("Noticed") ? Hud->BarShare : 0; };
	const double Start = Clock;
	while (!IsInterrupted() && Clock - Start < 70 && !IsUnguarded(Box))
	{
		co_await NextFrame();
		if (GetNoticed() > 0.4)
		{
			Print(TEXT("somebody looks this way, steps back"));
			co_await RunFrom(4);
		}
		LookAt(Box);
	}
	Print(FString::Printf(TEXT("goes to the box after %.0f s of waiting, %d guards"), Clock - Start, GetEnemies(7000).Num()));
	FWalkOptions Options;
	Options.Within = 110;
	Options.bRun = false;
	Options.bObeyLights = false;
	Options.TimeLimit = 60;
	Options.IsEnough = [this] { return HasUsefulPrompt(); };
	co_await WalkTo(Box, MoveTemp(Options));
	if (HasUsefulPrompt())
	{
		co_await UsePrompt();
	}
	else if (!IsInterrupted() && FVector::Dist2D(GetPlace(), Box) < 150)
	{
		Warn(TEXT("stands at the power box and gets no prompt"));
		co_await RunFrom(2);
	}
	co_return true;
}

FNeonScript FNeonBot::StayInCircle(FVector Middle, double Radius)
{
	FVector Spot = GetPlace();
	double NextLook = 0;
	while (!IsInterrupted() && Hud && Hud->BarLabel == TEXT("Copying"))
	{
		co_await NextFrame();
		if (!CanAct())
		{
			continue;
		}
		const FVector Here = GetPlace();
		if (Clock > NextLook)
		{
			NextLook = Clock + 0.6;
			const TArray<FEnemy> Enemies = GetEnemies(6000);
			double Best = -BIG_NUMBER;
			for (int32 Try = 0; Try < 25; ++Try)
			{
				const FVector At = Try == 0 ? Spot : Middle + FRotator(0, Try * 45, 0).Vector() * Radius * (0.25 + 0.28 * (Try / 8 % 3)) + FVector(0, 0, 90);
				FHitResult Hit;
				const FCollisionQueryParams Params(SCENE_QUERY_STAT(NeonBot), false, Player);
				if (Try > 0 && World->SweepSingleByChannel(Hit, Here + FVector(0, 0, 15), FVector(At.X, At.Y, Here.Z + 15), FQuat::Identity, ECC_WorldStatic, FCollisionShape::MakeSphere(30), Params))
				{
					continue;
				}
				double Score = Try == 0 ? 150 : 0;
				double Nearest = 2500;
				for (const FEnemy& Enemy : Enemies)
				{
					const FVector Way = At - Enemy.At;
					// Their lamps shine forward.
					const double Facing = Enemy.Forward | Way.GetSafeNormal2D();
					Nearest = FMath::Min(Nearest, Way.Size2D() * (Facing > 0.7 ? 0.5 : 1));
				}
				Score += Nearest - FVector::Dist2D(At, Here) * 0.3;
				if (Score > Best)
				{
					Best = Score;
					Spot = At;
				}
			}
		}
		const FVector Way = Spot - Here;
		if (Way.Size2D() > 90)
		{
			const FVector Direction = FindFreeWay(Way.GetSafeNormal2D());
			LookAlong(Direction);
			Move(Direction, false);
		}
	}
	co_return true;
}

/** Away from everybody with a red marker, on foot */
FNeonScript FNeonBot::RunFrom(double Seconds)
{
	const double Until = Clock + Seconds;
	FVector Place;
	while (Clock < Until && !IsInterrupted() && !Car)
	{
		co_await NextFrame();
		if (FindHideout(2500, 9000, false, Place))
		{
			FWalkOptions Options;
			Options.bObeyLights = false;
			Options.TimeLimit = 60;
			Options.IsEnough = [this, Until] { return Clock > Until; };
			co_await WalkTo(Place, MoveTemp(Options));
		}
	}
	co_return true;
}

FNeonScript FNeonBot::LosePolice()
{
	const double Start = Clock;
	Print(FString::Printf(TEXT("loses the police %s"), *Describe()));
	const auto IsQuiet = [this] { return !Police || Police->GetWanted() == 0; };
	while (!IsInterrupted() && !IsQuiet() && Clock - Start < 240)
	{
		co_await NextFrame();
		if (!CanAct())
		{
			continue;
		}
		FVector Place;
		if (Car)
		{
			// Out of sight and nobody near: engine off and wait. Otherwise far away, fast.
			if (!Police->IsSeen() && Police->GetEscapeShare() > 0.05f && GetEnemies(9000).IsEmpty())
			{
				Hold(Car->GetSpeed() > 3 ? EKeys::SpaceBar : EKeys::Q);
				continue;
			}
			if (FindHideout(20000, 60000, true, Place))
			{
				FDriveOptions Options;
				Options.bObeyLights = false;
				Options.SpeedShare = 2.3f;
				Options.bStop = false;
				Options.TimeLimit = 60;
				Options.IsEnough = [this, IsQuiet] { return IsQuiet() || (!Police->IsSeen() && Police->GetEscapeShare() > 0.15f && GetEnemies(11000).IsEmpty()); };
				co_await DriveTo(Place, MoveTemp(Options));
			}
			continue;
		}
		const TWeakObjectPtr<ANeonVehicle> Free = FindFreeCar(GetPlace(), 7000);
		if (Free.IsValid())
		{
			co_await GetIn(Free);
			continue;
		}
		if (FindHideout(6000, 20000, false, Place))
		{
			FWalkOptions Options;
			Options.bObeyLights = false;
			Options.TimeLimit = 60;
			Options.IsEnough = [this, IsQuiet] { return IsQuiet() || (!Police->IsSeen() && Police->GetEscapeShare() > 0.3f && GetEnemies(5000).IsEmpty()); };
			co_await WalkTo(Place, MoveTemp(Options));
		}
	}
	if (IsQuiet())
	{
		Print(FString::Printf(TEXT("lost the police after %.0f s %s"), Clock - Start, *Describe()));
	}
	else if (!IsInterrupted())
	{
		Warn(FString::Printf(TEXT("still wanted after %.0f s"), Clock - Start));
	}
	co_return true;
}

/** Does the next sensible thing. The caller asks again and again. */
FNeonScript FNeonBot::PlayStage(FString Mission)
{
	const bool bBoxes = Mission == TEXT("Blackout") && MissionStage >= 1 && MissionStage <= 3;
	if (Hud && Hud->BarLabel == TEXT("Signal") && Hud->BarShare >= 0)
	{
		co_return co_await FindContact();
	}
	if (Police && Police->GetWanted() > 0)
	{
		co_return co_await LosePolice();
	}
	if (Hud && Hud->BarLabel == TEXT("Copying") && Hud->BarShare >= 0 && GetGoal())
	{
		const FVector Middle = GetGoal()->GetPlace();
		co_return co_await StayInCircle(Middle, FMath::Max(GetGoal()->Radius, 600.0f));
	}
	if (bBoxes && GetGoal())
	{
		const FVector Box = GetGoal()->GetPlace();
		co_return co_await CutPower(Box);
	}
	if (Car && Hud && Hud->GetObjective().Contains(TEXT("Shake off")))
	{
		FVector Place;
		if (FindHideout(20000, 60000, true, Place))
		{
			FDriveOptions Options;
			Options.bObeyLights = false;
			Options.SpeedShare = 2.3f;
			Options.bStop = false;
			Options.TimeLimit = 40;
			Options.IsEnough = [this] { return GetEnemies(14000).IsEmpty(); };
			co_return co_await DriveTo(Place, MoveTemp(Options));
		}
	}
	co_return co_await FollowGoal();
}

FNeonScript FNeonBot::PlayMission(FName Mission)
{
	TMap<int32, int32> Fails;
	const double Start = Clock;
	double BusySince = Clock;
	MissionStage = INDEX_NONE;
	Interrupt = [this] { return !Missions || !Missions->IsRunning() || Missions->HasFailed() || Missions->IsInScene() || Missions->GetStage() != MissionStage; };
	while (Missions && Missions->IsRunning())
	{
		if (Missions->GetStage() != MissionStage)
		{
			if (MissionStage != INDEX_NONE)
			{
				Print(FString::Printf(TEXT("stage %d took %.0f s"), MissionStage, Clock - StageSince));
			}
			MissionStage = Missions->GetStage();
			Print(FString::Printf(TEXT("stage %d of %s begins %s"), MissionStage, *Mission.ToString(), *Describe()));
			TakePicture(FString::Printf(TEXT("stage%d"), MissionStage));
			StageSince = IdleSince = BusySince = Clock;
		}
		if (Missions->HasFailed())
		{
			const int32 Count = ++Fails.FindOrAdd(MissionStage);
			const FString Reason = Missions->GetFailReason();
			if (Count >= 4)
			{
				Fail(FString::Printf(TEXT("failed 4 times in stage %d: %s"), MissionStage, *Reason));
				co_return false;
			}
			if (!co_await TryAgain())
			{
				co_return false;
			}
			StageSince = IdleSince = BusySince = Clock;
		}
		else if (Missions->IsInScene())
		{
			if (!co_await PassScene())
			{
				co_return false;
			}
			StageSince = IdleSince = BusySince = Clock;
		}
		else if (IsMenuOpen())
		{
			Hold(EKeys::Escape);
			co_await NextFrame();
			co_await NextFrame();
		}
		else if (!CanAct())
		{
			if (Clock - BusySince > 20)
			{
				Fail(FString::Printf(TEXT("the player can't move for 20 seconds: busy=%d frozen=%d down=%d"), Player && Player->IsBusy(), Player && Player->IsFrozen(), Player && Player->IsDown()));
				co_return false;
			}
		}
		else
		{
			BusySince = Clock;
			if (Clock - StageSince > 600)
			{
				Fail(FString::Printf(TEXT("stage %d takes longer than 10 minutes"), MissionStage));
				co_return false;
			}
			co_await PlayStage(Mission.ToString());
			BusySince = Clock;
		}
		co_await NextFrame();
	}
	Interrupt = nullptr;
	const UNeonGame* Game = World ? UNeonGame::Get(World) : nullptr;
	if (!Game || !Game->IsMissionDone(Mission))
	{
		Fail(TEXT("the mission ended without being done"));
		co_return false;
	}
	int32 Total = 0;
	for (const TPair<int32, int32>& Count : Fails)
	{
		Total += Count.Value;
	}
	Print(FString::Printf(TEXT("mission %s finished in %.0f s, failed %d times on the way"), *Mission.ToString(), Clock - Start, Total));
	TakePicture(TEXT("done"));
	co_await Wait(4);
	co_return true;
}

FNeonScript FNeonBot::TourMission(FString Name)
{
	FString Number;
	int32 First = 0;
	if (Name.Split(TEXT("@"), &Name, &Number))
	{
		First = FCString::Atoi(*Number);
	}
	const TArray<FNeonMissionInfo> All = Missions ? Missions->GetMissions() : TArray<FNeonMissionInfo>();
	const FNeonMissionInfo* Info = All.FindByPredicate([&Name](const FNeonMissionInfo& One) { return One.Id.ToString().Contains(Name); });
	if (!Info)
	{
		Fail(TEXT("no such mission"));
		co_return false;
	}
	const FNeonMissionInfo Chosen = *Info;
	bForgiving = true;
	if (Chosen.bOpen && First == 0)
	{
		Print(FString::Printf(TEXT("goes to the start of %s, %.0f m away"), *Chosen.Title, FVector::Dist2D(Chosen.Start, GetPlace()) / 100));
		const double Start = Clock;
		while (!Missions->IsRunning() && Clock - Start < 240)
		{
			if (HasUsefulPrompt() && FVector::Dist2D(GetPlace(), Chosen.Start) < 500)
			{
				co_await UsePrompt();
				co_await Wait(1);
			}
			else if (FVector::Dist2D(GetPlace(), Chosen.Start) > 120)
			{
				co_await GoTo(Chosen.Start, 100);
			}
			co_await NextFrame();
		}
		if (!Missions->IsRunning())
		{
			Fail(TEXT("the mission doesn't start at its marker"));
		}
	}
	if (!Missions->IsRunning())
	{
		Print(FString::Printf(TEXT("starts %s in stage %d without going there"), *Chosen.Title, First));
		Missions->StartAt(Chosen.Id, First);
	}
	const bool bDone = co_await PlayMission(Chosen.Id);
	Interrupt = nullptr;
	bForgiving = false;
	co_return bDone;
}

// --- Menus

FNeonScript FNeonBot::PressTimes(FKey Key, int32 Times)
{
	for (int32 Time = 0; Time < Times; ++Time)
	{
		co_await Tap(Key, 0.06);
	}
	co_return true;
}

FNeonScript FNeonBot::PickLine(int32 Steps, ENeonMenu Expected)
{
	const int32 Before = static_cast<int32>(Interface->GetMenu());
	co_await PressTimes(EKeys::Down, Steps);
	co_await Wait(0.2);
	co_await Tap(EKeys::Enter, 0.06);
	for (double Until = Clock + 3; Clock < Until && Interface && Interface->GetMenu() != Expected;)
	{
		co_await NextFrame();
	}
	co_await Wait(0.4);
	if (!Interface || Interface->GetMenu() != Expected)
	{
		Fail(FString::Printf(TEXT("a line of the menu %s leads to %s instead of %s"), GetMenuName(Before), GetMenuName(Interface ? static_cast<int32>(Interface->GetMenu()) : -1), GetMenuName(static_cast<int32>(Expected))));
		co_return false;
	}
	TakePicture(FString::Printf(TEXT("menu-%s"), GetMenuName(static_cast<int32>(Expected))));
	co_return true;
}

FNeonScript FNeonBot::GoBackTo(ENeonMenu Expected, FKey Key)
{
	const int32 Before = static_cast<int32>(Interface->GetMenu());
	co_await Tap(Key, 0.06);
	co_await Wait(0.5);
	if (!Interface || Interface->GetMenu() != Expected)
	{
		Fail(FString::Printf(TEXT("%s in the menu %s leads to %s instead of %s"), *Key.ToString(), GetMenuName(Before), GetMenuName(Interface ? static_cast<int32>(Interface->GetMenu()) : -1), GetMenuName(static_cast<int32>(Expected))));
		co_return false;
	}
	co_return true;
}

FNeonScript FNeonBot::PickAndConfirm(int32 Steps, ENeonMenu Expected)
{
	co_await PressTimes(EKeys::Down, Steps);
	co_await Tap(EKeys::Enter, 0.06);
	co_await Wait(0.5);
	TakePicture(TEXT("menu-question"));
	// "No" is chosen first, "Yes" stands above it.
	co_await Tap(EKeys::Up, 0.06);
	co_return co_await PickLine(0, Expected);
}

FNeonScript FNeonBot::TrySettings()
{
	const auto Read = []
	{
		const UNeonUserSettings& Now = *UNeonUserSettings::Get();
		return TArray<float>{Now.MasterVolume, Now.MusicVolume, Now.EffectsVolume, Now.MouseSensitivity, Now.StickSensitivity, Now.bInvertY ? 1.0f : 0.0f, Now.Brightness, Now.CameraShake, Now.bSubtitles ? 1.0f : 0.0f, Now.bFrameOverlay ? 1.0f : 0.0f};
	};
	static const TCHAR* const Names[] = {TEXT("master volume"), TEXT("music"), TEXT("effects"), TEXT("mouse"), TEXT("stick"), TEXT("invert Y"), TEXT("brightness"), TEXT("camera shake"), TEXT("subtitles"), TEXT("overlay")};
	co_await Wait(0.4);
	const TArray<float> Before = Read();
	for (int32 Line = 0; Line < UE_ARRAY_COUNT(Names); ++Line)
	{
		const bool bSwitch = Line == 5 || Line >= 8;
		const float Old = Read()[Line];
		FKey Back = bSwitch ? EKeys::Enter : EKeys::Right;
		co_await PressTimes(bSwitch ? EKeys::Enter : EKeys::Left, bSwitch ? 1 : 3);
		if (Read()[Line] == Old && !bSwitch)
		{
			Back = EKeys::Left;
			co_await PressTimes(EKeys::Right, 3);
		}
		const float New = Read()[Line];
		if (New == Old)
		{
			Fail(FString::Printf(TEXT("the setting %s doesn't change"), Names[Line]));
		}
		Print(FString::Printf(TEXT("setting %s %.2f -> %.2f"), Names[Line], Old, New));
		co_await PressTimes(Back, bSwitch ? 1 : 3);
		if (FMath::Abs(Read()[Line] - Old) > 0.01f)
		{
			Warn(FString::Printf(TEXT("the setting %s was %.2f and is %.2f after going back"), Names[Line], Old, Read()[Line]));
		}
		co_await Tap(EKeys::Down, 0.06);
	}
	TakePicture(TEXT("menu-settings-end"));
	co_return true;
}

FNeonScript FNeonBot::CheckControl(FString When)
{
	for (double Until = Clock + 15; Clock < Until && !CanAct();)
	{
		co_await NextFrame();
	}
	const FVector From = GetPlace();
	const FVector2D Before = FVector2D(Controller->GetControlRotation().Yaw, 0);
	// Forward, and to the side if a wall is there
	for (const FKey& Key : {EKeys::W, EKeys::D, EKeys::S})
	{
		for (double Until = Clock + 1.2; Clock < Until;)
		{
			Hold(Key);
			MouseMove = FVector2D(200 * FrameSeconds, 0);
			co_await NextFrame();
		}
		if (FVector::Dist2D(From, GetPlace()) > 150)
		{
			break;
		}
	}
	if (FVector::Dist2D(From, GetPlace()) < 100)
	{
		Fail(FString::Printf(TEXT("the player can't walk %s: busy=%d frozen=%d menu=%s paused=%d"), *When, Player && Player->IsBusy(), Player && Player->IsFrozen(), GetMenuName(LastMenu), World && World->IsPaused()));
		co_return false;
	}
	if (FMath::Abs(FMath::FindDeltaAngleDegrees(Before.X, Controller->GetControlRotation().Yaw)) < 1)
	{
		Fail(FString::Printf(TEXT("the mouse doesn't turn the view %s"), *When));
	}
	Print(FString::Printf(TEXT("the player has control %s %s"), *When, *Describe()));
	co_return true;
}

FNeonScript FNeonBot::TourMenus()
{
	for (double Until = Clock + 15; Clock < Until && Interface && Interface->GetMenu() != ENeonMenu::Title;)
	{
		co_await NextFrame();
	}
	if (!Interface || Interface->GetMenu() != ENeonMenu::Title)
	{
		Fail(TEXT("the game doesn't begin with the start screen"));
		co_return false;
	}
	co_await Wait(1);
	TakePicture(TEXT("menu-title"));
	const UNeonGame* Game = UNeonGame::Get(World);
	const bool bSaved = Game->HasSave();
	Print(FString::Printf(TEXT("start screen, saved game: %s"), bSaved ? TEXT("yes") : TEXT("no")));

	// Continue (only with a saved game), New game, Missions, Settings, Credits, Quit
	co_await PickLine(bSaved ? 2 : 1, ENeonMenu::Missions);
	co_await GoBackTo(ENeonMenu::Title);
	co_await PickLine(1, ENeonMenu::Settings);
	co_await TrySettings();
	co_await GoBackTo(ENeonMenu::Title);
	co_await PickLine(1, ENeonMenu::Credits);
	co_await Wait(4);
	co_await GoBackTo(ENeonMenu::Title);
	co_await PressTimes(EKeys::Up, 3);
	if (!(bSaved ? co_await PickAndConfirm(0, ENeonMenu::None) : co_await PickLine(0, ENeonMenu::None)))
	{
		co_return false;
	}
	if (!co_await CheckControl(TEXT("after New game")))
	{
		co_return false;
	}

	// Resume, Map, Settings, Save game, Leave to title
	co_await GoBackTo(ENeonMenu::Pause);
	const double PausedAt = World->GetTimeSeconds();
	co_await Wait(1);
	if (World->GetTimeSeconds() - PausedAt > 0.2)
	{
		Warn(TEXT("the game goes on behind the pause menu"));
	}
	co_await PickLine(0, ENeonMenu::None);
	co_await CheckControl(TEXT("after Resume"));
	co_await GoBackTo(ENeonMenu::Pause);
	co_await PickLine(1, ENeonMenu::Map);
	co_await GoBackTo(ENeonMenu::Pause);
	co_await PickLine(1, ENeonMenu::Settings);
	co_await GoBackTo(ENeonMenu::Pause);
	co_await PickLine(1, ENeonMenu::Pause);
	if (!Game->HasSave())
	{
		Fail(TEXT("there is no saved game after Save game"));
	}
	co_await GoBackTo(ENeonMenu::None);
	co_await CheckControl(TEXT("after the pause menu"));

	// The large map: move, zoom, set a destination and remove it
	co_await GoBackTo(ENeonMenu::Map, EKeys::M);
	for (const FKey& Key : {EKeys::W, EKeys::D, EKeys::E, EKeys::S, EKeys::A, EKeys::Q})
	{
		co_await Tap(Key, 0.7);
	}
	TakePicture(TEXT("menu-map"));
	const int32 MarkersBefore = Hud->GetMarkers().Num();
	co_await Tap(EKeys::Enter, 0.06);
	co_await Wait(0.3);
	const int32 MarkersAfter = Hud->GetMarkers().Num();
	Print(FString::Printf(TEXT("markers before and after setting a destination: %d, %d"), MarkersBefore, MarkersAfter));
	co_await GoBackTo(ENeonMenu::None, EKeys::M);
	co_await CheckControl(TEXT("after the map"));
	co_await GoBackTo(ENeonMenu::Map, EKeys::M);
	co_await Tap(EKeys::X, 0.06);
	co_await GoBackTo(ENeonMenu::None);

	// To the start screen and back into the same place
	co_await Wait(1);
	const FVector Left = GetPlace();
	co_await GoBackTo(ENeonMenu::Pause);
	if (!co_await PickAndConfirm(4, ENeonMenu::Title))
	{
		co_return false;
	}
	co_await Wait(2);
	if (!co_await PickLine(0, ENeonMenu::None))
	{
		co_return false;
	}
	co_await Wait(2);
	if (FVector::Dist(Left, GetPlace()) > 500)
	{
		Fail(FString::Printf(TEXT("Continue brings the player %.0f m away from where the game was left"), FVector::Dist(Left, GetPlace()) / 100));
	}
	co_await CheckControl(TEXT("after Continue"));

	// A mission from the start screen, back to its checkpoint, and out of it
	co_await GoBackTo(ENeonMenu::Pause);
	if (!co_await PickAndConfirm(4, ENeonMenu::Title))
	{
		co_return false;
	}
	co_await PickLine(2, ENeonMenu::Missions);
	co_await PickLine(0, ENeonMenu::None);
	co_await Wait(2);
	if (!Missions || !Missions->IsRunning())
	{
		Fail(TEXT("the mission menu doesn't start the first mission"));
		co_return false;
	}
	for (double Until = Clock + 10; Clock < Until && Missions->IsInScene();)
	{
		co_await Tap(EKeys::E);
		co_await Wait(0.8);
	}
	co_await GoBackTo(ENeonMenu::Pause);
	co_await PickAndConfirm(1, ENeonMenu::None);
	co_await Wait(2);
	if (!Missions->IsRunning())
	{
		Fail(TEXT("the mission is over after Restart from checkpoint"));
	}
	co_await GoBackTo(ENeonMenu::Pause);
	co_await PickAndConfirm(2, ENeonMenu::None);
	co_await Wait(1);
	if (Missions->IsRunning())
	{
		Fail(TEXT("the mission still runs after Leave the mission"));
	}
	co_await CheckControl(TEXT("after leaving a mission"));
	co_return true;
}

/** Overlay, benchmark, and then the game has to go on where it was. */
FNeonScript FNeonBot::TourBenchmark()
{
	const ANeonGameMode* Mode = World->GetAuthGameMode<ANeonGameMode>();
	co_await Tap(EKeys::O);
	co_await Wait(0.5);
	const FVector Before = GetPlace();
	co_await Tap(EKeys::B);
	co_await Wait(1);
	if (!Mode || !Mode->IsBenchmarkRunning())
	{
		Fail(TEXT("B doesn't start the benchmark while the overlay is shown"));
		co_return false;
	}
	const double Start = Clock;
	while (Mode->IsBenchmarkRunning() && Clock - Start < 400)
	{
		co_await NextFrame();
	}
	Print(FString::Printf(TEXT("the benchmark took %.0f s: %s"), Clock - Start, *Mode->GetBenchmarkSummary()));
	co_await Wait(1);
	if (FVector::Dist(Before, GetPlace()) > 300)
	{
		Fail(FString::Printf(TEXT("the benchmark leaves the player %.0f m away"), FVector::Dist(Before, GetPlace()) / 100));
	}
	co_await Tap(EKeys::O);
	co_return co_await CheckControl(TEXT("after the benchmark"));
}

#endif
