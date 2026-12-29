#include "NeonMenus.h"

#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "InputCoreTypes.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonGame.h"
#include "NeonGameMode.h"
#include "NeonHudModel.h"
#include "NeonSettings.h"
#include "NeonStyle.h"
#include "NeonUserSettings.h"
#include "NeonVehicle.h"

using namespace NeonColor;

static constexpr float Left = 120;
static constexpr float SmallestScale = 0.0098f;
static constexpr float LargestScale = 0.075f;

void SNeonMenu::Construct(const FArguments& Arguments, UNeonInterface* NewOwner)
{
	Owner = NewOwner;
	SetCanTick(true);
	SetVisibility(EVisibility::Collapsed);
	Now = FPlatformTime::Seconds();
}

void SNeonMenu::Show(ENeonMenu NewMenu, bool bNew)
{
	Remembered.Add(Menu, Chosen);
	Now = FPlatformTime::Seconds();
	Menu = NewMenu;
	Question.Reset();
	Dragged = INDEX_NONE;
	bDraggingMap = false;
	StickStep = 0;
	Opened = Now;
	Scroll = 0;
	CreditsEnd = 100000; // until they were painted once
	SetVisibility(Menu == ENeonMenu::None ? EVisibility::Collapsed : EVisibility::Visible);
	Build();
	const int32* Before = bNew ? nullptr : Remembered.Find(Menu);
	Chosen = 0;
	if (Before && Items.IsValidIndex(*Before) && Items[*Before].bEnabled)
	{
		Chosen = *Before;
	}
	else if (Items.Num() > 0 && !Items[0].bEnabled)
	{
		Step(1);
	}
	if (Items.IsValidIndex(Chosen))
	{
		Items[Chosen].Lit = 1;
	}
	if (Menu == ENeonMenu::Map)
	{
		OpenMap();
	}
}

// ---- What the menus consist of ----

FNeonItem& SNeonMenu::Add(const FString& Label, const FString& Japanese, TFunction<void()> Do)
{
	FNeonItem& Item = Items.AddDefaulted_GetRef();
	Item.Label = Label;
	Item.Japanese = Japanese;
	Item.Do = MoveTemp(Do);
	return Item;
}

void SNeonMenu::Build()
{
	Items.Reset();
	Boxes.Reset();
	Tracks.Reset();
	if (!Owner.IsValid())
	{
		return;
	}
	switch (Menu)
	{
	case ENeonMenu::Title: BuildTitle(); break;
	case ENeonMenu::Pause: BuildPause(); break;
	case ENeonMenu::Settings: BuildSettings(); break;
	case ENeonMenu::Missions: BuildMissions(); break;
	case ENeonMenu::Map: BuildMap(); break;
	case ENeonMenu::Failed: BuildFailed(); break;
	default: break;
	}
}

void SNeonMenu::BuildTitle()
{
	UNeonInterface* Interface = Owner.Get();
	const UNeonGame* Game = UNeonGame::Get(Interface);
	const bool bHasSave = Game && Game->HasSave();
	if (bHasSave)
	{
		Add(TEXT("Continue"), TEXT("続きから"), [Interface] { Interface->Continue(); });
	}
	Add(TEXT("New game"), TEXT("最初から"), [this, Interface, bHasSave]
	{
		if (bHasSave)
		{
			Ask(TEXT("Start over? Your old deliveries will be forgotten."), TEXT("Start over"), [Interface] { Interface->NewGame(); });
		}
		else
		{
			Interface->NewGame();
		}
	});
	Add(TEXT("Missions"), TEXT("任務"), [Interface] { Interface->Open(ENeonMenu::Missions); });
	Add(TEXT("Settings"), TEXT("設定"), [Interface] { Interface->Open(ENeonMenu::Settings); });
	Add(TEXT("Credits"), TEXT("制作"), [Interface] { Interface->Open(ENeonMenu::Credits); });
	Add(TEXT("Quit"), TEXT("終了"), [Interface] { Interface->QuitGame(); });
}

void SNeonMenu::BuildPause()
{
	UNeonInterface* Interface = Owner.Get();
	const UNeonMissions* Missions = UNeonMissions::Get(Interface);
	Add(TEXT("Resume"), TEXT("再開"), [Interface] { Interface->Back(); });
	if (Missions && Missions->IsRunning())
	{
		Add(TEXT("Restart from checkpoint"), TEXT("やり直し"), [this, Interface]
		{
			Ask(TEXT("Go back to the last checkpoint?"), TEXT("Go back"), [Interface] { Interface->RestartCheckpoint(); });
		});
		Add(TEXT("Leave the mission"), TEXT("中止"), [this, Interface]
		{
			Ask(TEXT("Give up this mission? You can start it again later."), TEXT("Give up"), [Interface] { Interface->AbortMission(); });
		});
	}
	Add(TEXT("Map"), TEXT("地図"), [Interface] { Interface->Open(ENeonMenu::Map); });
	Add(TEXT("Settings"), TEXT("設定"), [Interface] { Interface->Open(ENeonMenu::Settings); });
	Add(TEXT("Save game"), TEXT("保存"), [this, Interface]
	{
		const bool bSaved = Interface->SaveGame();
		Items[Chosen].Label = bSaved ? TEXT("Saved") : TEXT("Could not save");
	});
	Add(TEXT("Leave to title"), TEXT("終了"), [this, Interface]
	{
		Ask(TEXT("Leave to the title screen? The game is saved first."), TEXT("Leave"), [Interface] { Interface->LeaveToTitle(); });
	});
}

void SNeonMenu::BuildFailed()
{
	UNeonInterface* Interface = Owner.Get();
	Add(TEXT("Try again"), TEXT("再挑戦"), [Interface] { Interface->RestartCheckpoint(); });
	Add(TEXT("Leave the mission"), TEXT("中止"), [Interface] { Interface->AbortMission(); });
}

void SNeonMenu::BuildMissions()
{
	UNeonInterface* Interface = Owner.Get();
	if (const UNeonMissions* Missions = UNeonMissions::Get(Interface))
	{
		for (const FNeonMissionInfo& Info : Missions->GetMissions())
		{
			FNeonItem& Item = Add(Info.Title, FString(), [Interface, Id = Info.Id] { Interface->StartMission(Id); });
			Item.bEnabled = Info.bOpen;
			Item.Mission = Info;
		}
	}
}

void SNeonMenu::BuildMap()
{
	const UNeonMissions* Missions = UNeonMissions::Get(Owner.Get());
	if (!Missions || Missions->IsRunning())
	{
		return; // One thing at a time: during a mission the map shows its goal.
	}
	for (const FNeonMissionInfo& Info : Missions->GetMissions())
	{
		FNeonItem& Item = Add(Info.Title, FString(), [this, At = FVector2D(Info.Start)] { PlaceWaypoint(At); });
		Item.bEnabled = Info.bOpen;
		Item.Mission = Info;
	}
}

void SNeonMenu::AddSlider(const FString& Label, const FString& Help, float* Value, float From, float To, float Step, TFunction<FString()> ShowValue)
{
	FNeonItem& Item = Items.AddDefaulted_GetRef();
	Item.Label = Label;
	Item.Help = Help;
	Item.Step = Step;
	Item.Get = [Value, From, To] { return FMath::Clamp((*Value - From) / (To - From), 0.0f, 1.0f); };
	Item.Set = [this, Value, From, To](float Share)
	{
		*Value = FMath::Lerp(From, To, FMath::Clamp(Share, 0.0f, 1.0f));
		SettingsChanged();
	};
	Item.Show = MoveTemp(ShowValue);
}

void SNeonMenu::AddSwitch(const FString& Label, const FString& Help, bool* Value)
{
	FNeonItem& Item = Items.AddDefaulted_GetRef();
	Item.Label = Label;
	Item.Help = Help;
	Item.IsOn = [Value] { return *Value; };
	Item.Do = [this, Value]
	{
		*Value = !*Value;
		SettingsChanged();
	};
}

void SNeonMenu::BuildSettings()
{
	UNeonInterface* Interface = Owner.Get();
	UNeonUserSettings* Settings = UNeonUserSettings::Get();
	const auto Percent = [](const float* Value) { return [Value] { return FString::FromInt(FMath::RoundToInt32(*Value * 100)); }; };
	const auto Factor = [](const float* Value) { return [Value] { return FString::Printf(TEXT("%.1f"), *Value); }; };

	AddSlider(TEXT("Master volume"), TEXT("How loud everything is."), &Settings->MasterVolume, 0, 1, 0.05f, Percent(&Settings->MasterVolume));
	Items.Last().Group = TEXT("SOUND");
	AddSlider(TEXT("Music"), TEXT("The music, compared to everything else."), &Settings->MusicVolume, 0, 1, 0.05f, Percent(&Settings->MusicVolume));
	AddSlider(TEXT("Effects and voices"), TEXT("Rain, engines, steps and the city."), &Settings->EffectsVolume, 0, 1, 0.05f, Percent(&Settings->EffectsVolume));

	AddSlider(TEXT("Mouse sensitivity"), TEXT("How far the view turns when the mouse moves."), &Settings->MouseSensitivity, 0.2f, 3, 0.1f / 2.8f, Factor(&Settings->MouseSensitivity));
	Items.Last().Group = TEXT("CONTROLS");
	AddSlider(TEXT("Stick sensitivity"), TEXT("How fast the right stick turns the view."), &Settings->StickSensitivity, 0.2f, 3, 0.1f / 2.8f, Factor(&Settings->StickSensitivity));
	AddSwitch(TEXT("Invert Y"), TEXT("Moving the mouse or the stick away from you looks down instead of up."), &Settings->bInvertY);

	AddSlider(TEXT("Brightness"), TEXT("Turn it up until you can just about see the leftmost bar."), &Settings->Brightness, 0, 1, 0.05f, Percent(&Settings->Brightness));
	Items.Last().Group = TEXT("PICTURE");
	AddSlider(TEXT("Camera shake"), TEXT("How much hits, jumps and speed shake the camera."), &Settings->CameraShake, 0, 1, 0.1f, Percent(&Settings->CameraShake));
	AddSwitch(TEXT("Subtitles"), TEXT("Shows what people say."), &Settings->bSubtitles);
	AddSwitch(TEXT("Frame overlay"), TEXT("Frame rate and memory in the corner. The O key does the same while you play."), &Settings->bFrameOverlay);

	ANeonGameMode* Mode = Interface->GetWorld() ? Interface->GetWorld()->GetAuthGameMode<ANeonGameMode>() : nullptr;
	if (Mode && Mode->HasOtherMode())
	{
		FNeonItem& Item = Items.AddDefaulted_GetRef();
		Item.Label = TEXT("Screen mode");
		Item.Help = TEXT("4K is sharper, 1080p is smoother.");
		const TWeakObjectPtr<ANeonGameMode> Weak(Mode);
		Item.Show = [Weak] { return Weak.IsValid() ? Weak->GetMode().Name : FString(); };
		Item.Do = [Weak]
		{
			if (Weak.IsValid())
			{
				Weak->NextMode();
			}
		};
	}

	FNeonItem& Benchmark = Add(TEXT("Run benchmark"), FString(), [Interface] { Interface->RunBenchmark(); });
	Benchmark.Help = TEXT("A flight through the city that measures how smoothly the game runs. It takes about two minutes, and the result appears in the frame overlay.");
	Benchmark.Group = TEXT("SYSTEM");
	FNeonItem& Reset = Add(TEXT("Reset to defaults"), FString(), [this]
	{
		UNeonUserSettings::Get()->ResetChoices();
		SettingsChanged();
	});
	Reset.Help = TEXT("Puts everything on this page back to how it was at the beginning.");
}

void SNeonMenu::SettingsChanged()
{
	UNeonUserSettings::Get()->ApplyChoices(Owner.Get());
}

void SNeonMenu::Ask(const FString& NewQuestion, const FString& Yes, TFunction<void()> DoIt)
{
	Remembered.Add(Menu, Chosen);
	Question = NewQuestion;
	Items.Reset();
	Boxes.Reset();
	Tracks.Reset();
	Opened = Now;
	Add(Yes, TEXT("はい"), MoveTemp(DoIt));
	Add(TEXT("No, go back"), TEXT("いいえ"), [this] { GoBack(); });
	Chosen = 1; // The answer that changes nothing
	Items[1].Lit = 1;
}

// ---- Choosing ----

void SNeonMenu::Choose(int32 Index, bool bSound)
{
	if (Index == Chosen || !Items.IsValidIndex(Index) || !Items[Index].bEnabled)
	{
		return;
	}
	Chosen = Index;
	if (bSound && Owner.IsValid())
	{
		Owner->PlaySound(TEXT("Move"));
	}
	if (Menu == ENeonMenu::Map && Items[Index].Mission)
	{
		WantedAt = FVector2D(Items[Index].Mission->Start);
		WantedScale = FMath::Max(WantedScale, 0.024f);
	}
}

void SNeonMenu::Step(int32 Direction)
{
	for (int32 Count = 1; Count <= Items.Num(); ++Count)
	{
		const int32 Index = ((Chosen + Direction * Count) % Items.Num() + Items.Num()) % Items.Num();
		if (Items[Index].bEnabled)
		{
			Choose(Index);
			return;
		}
	}
}

void SNeonMenu::Change(int32 Direction)
{
	if (!Items.IsValidIndex(Chosen))
	{
		return;
	}
	const FNeonItem& Item = Items[Chosen];
	if (Item.Set)
	{
		// Always lands on whole steps, also after a slider was dragged.
		const float Before = Item.Get();
		Item.Set((FMath::RoundToFloat(Before / Item.Step) + Direction) * Item.Step);
		if (Item.Get() != Before)
		{
			Owner->PlaySound(TEXT("Move"));
		}
	}
	else if (Item.IsOn || (Item.Show && Item.Do))
	{
		Item.Do();
		Owner->PlaySound(TEXT("Move"));
	}
}

void SNeonMenu::Accept()
{
	if (Items.IsValidIndex(Chosen) && Items[Chosen].bEnabled && Items[Chosen].Do)
	{
		Owner->PlaySound(TEXT("Accept"));
		const TFunction<void()> Do = Items[Chosen].Do; // The lines may change while it runs.
		Do();
	}
}

void SNeonMenu::GoBack()
{
	if (!Question.IsEmpty())
	{
		Owner->PlaySound(TEXT("Back"));
		Question.Reset();
		Build();
		Chosen = FMath::Clamp(Remembered.FindRef(Menu), 0, FMath::Max(Items.Num() - 1, 0));
		Items[Chosen].Lit = 1;
		Opened = Now - 1;
	}
	else if (Menu != ENeonMenu::Title && Menu != ENeonMenu::Failed)
	{
		Owner->PlaySound(TEXT("Back"));
		Owner->Back();
	}
}

void SNeonMenu::PressKey(const FKey& Key, bool bRepeat)
{
	KeysDown.Add(Key);
	bMouse = false;
	const bool bMap = Menu == ENeonMenu::Map;
	if (Key == EKeys::Up || Key == EKeys::Gamepad_DPad_Up || (Key == EKeys::W && !bMap))
	{
		Step(-1);
	}
	else if (Key == EKeys::Down || Key == EKeys::Gamepad_DPad_Down || (Key == EKeys::S && !bMap))
	{
		Step(1);
	}
	else if (Key == EKeys::Left || Key == EKeys::Gamepad_DPad_Left || (Key == EKeys::A && !bMap))
	{
		Change(-1);
	}
	else if (Key == EKeys::Right || Key == EKeys::Gamepad_DPad_Right || (Key == EKeys::D && !bMap))
	{
		Change(1);
	}
	else if (bRepeat)
	{
		return; // Holding a button must not run through menus.
	}
	else if (Key == EKeys::Enter || Key == EKeys::SpaceBar || Key == EKeys::Gamepad_FaceButton_Bottom)
	{
		if (Menu == ENeonMenu::Credits)
		{
			GoBack();
		}
		else if (bMap)
		{
			Owner->PlaySound(TEXT("Accept"));
			PlaceWaypoint(View.At);
		}
		else
		{
			Accept();
		}
	}
	else if (Key == EKeys::Escape || Key == EKeys::BackSpace || Key == EKeys::Gamepad_FaceButton_Right)
	{
		GoBack();
	}
	else if (bMap && (Key == EKeys::M || Key == EKeys::Tab || Key == EKeys::Gamepad_Special_Left))
	{
		GoBack();
	}
	else if (Menu == ENeonMenu::Pause && Key == EKeys::Gamepad_Special_Right)
	{
		Question.Reset();
		GoBack();
	}
	else if (bMap && (Key == EKeys::X || Key == EKeys::Delete || Key == EKeys::Gamepad_FaceButton_Left))
	{
		Owner->ClearWaypoint();
		Owner->PlaySound(TEXT("Back"));
	}
}

void SNeonMenu::ReleaseKey(const FKey& Key)
{
	KeysDown.Remove(Key);
}

void SNeonMenu::ForgetKeys()
{
	KeysDown.Reset();
	LeftStick = RightStick = FVector2f::ZeroVector;
	Triggers = 0;
}

void SNeonMenu::MoveStick(const FKey& Axis, float Value)
{
	const float Strong = FMath::Abs(Value) < 0.2f ? 0 : Value;
	if (Axis == EKeys::Gamepad_LeftX)
	{
		LeftStick.X = Strong;
	}
	else if (Axis == EKeys::Gamepad_LeftY)
	{
		LeftStick.Y = Strong;
	}
	else if (Axis == EKeys::Gamepad_RightX)
	{
		RightStick.X = Strong;
	}
	else if (Axis == EKeys::Gamepad_RightY)
	{
		RightStick.Y = Strong;
	}
	else if (Axis == EKeys::Gamepad_LeftTriggerAxis || Axis == EKeys::Gamepad_RightTriggerAxis)
	{
		const float Side = Axis == EKeys::Gamepad_RightTriggerAxis ? 1 : -1;
		if (Strong > 0 || Triggers * Side > 0)
		{
			Triggers = Strong * Side;
		}
	}
	if (Strong != 0)
	{
		bMouse = false;
	}
}

void SNeonMenu::Tick(const FGeometry& Geometry, const double SlateSeconds, const float SlateDelta)
{
	if (Menu == ENeonMenu::None || !Owner.IsValid())
	{
		return;
	}
	Now = FPlatformTime::Seconds();
	if (Owner->IsInputBlocked())
	{
		Opened = Now; // The loading screen still covers it. The show starts afterwards.
	}
	const float Delta = FMath::Min(SlateDelta, 0.1f);
	const FVector2f Size(Geometry.GetLocalSize());
	Width = Size.Y > 0 ? Size.X / Size.Y * FNeonPainter::Height : 1920;

	for (int32 Index = 0; Index < Items.Num(); ++Index)
	{
		Items[Index].Lit = FMath::FInterpTo(Items[Index].Lit, Index == Chosen ? 1.0f : 0.0f, Delta, 16);
	}

	if (Menu == ENeonMenu::Map)
	{
		UpdateMap(Delta);
	}
	else if (Menu == ENeonMenu::Credits)
	{
		const bool bFast = LeftStick.Y < 0 || KeysDown.Contains(EKeys::Down) || KeysDown.Contains(EKeys::S) || KeysDown.Contains(EKeys::Gamepad_DPad_Down);
		const bool bUp = LeftStick.Y > 0 || KeysDown.Contains(EKeys::Up) || KeysDown.Contains(EKeys::W) || KeysDown.Contains(EKeys::Gamepad_DPad_Up);
		// The last lines stop in the middle of the screen, and a moment later the credits close.
		const float End = CreditsEnd - 470;
		Scroll = FMath::Clamp(Scroll + (bFast ? 520 : bUp ? -520 : GetDefault<UNeonInterfaceSettings>()->CreditsSpeed) * Delta, 0.0f, End);
		if (Scroll < End)
		{
			CreditsOver = Now + 7;
		}
		else if (Now > CreditsOver)
		{
			Owner->Back();
		}
	}
	else
	{
		// The left stick moves like the arrow keys: once, and after a moment again and again.
		const int32 Direction = FMath::Abs(LeftStick.Y) > 0.55f ? (LeftStick.Y > 0 ? -1 : 1) : FMath::Abs(LeftStick.X) > 0.55f ? (LeftStick.X > 0 ? 2 : -2) : 0;
		if (Direction != StickStep)
		{
			StickStep = Direction;
			NextStickStep = Now;
			if (Direction != 0)
			{
				FMath::Abs(Direction) == 1 ? Step(Direction) : Change(Direction / 2);
				NextStickStep = Now + 0.36;
			}
		}
		else if (Direction != 0 && Now >= NextStickStep)
		{
			FMath::Abs(Direction) == 1 ? Step(Direction) : Change(Direction / 2);
			NextStickStep = Now + 0.09;
		}
	}
}

// ---- Mouse ----

FVector2f SNeonMenu::ToUnits(const FGeometry& Geometry, const FPointerEvent& Event) const
{
	const FVector2f Local(Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition()));
	return Local * (FNeonPainter::Height / FMath::Max(static_cast<float>(Geometry.GetLocalSize().Y), 1.0f));
}

int32 SNeonMenu::FindItem(const FVector2f& At) const
{
	return Boxes.IndexOfByPredicate([&At](const FBox2f& Box) { return Box.IsInside(At); });
}

FReply SNeonMenu::OnMouseMove(const FGeometry& Geometry, const FPointerEvent& Event)
{
	if (!Owner.IsValid() || Event.GetCursorDelta().IsNearlyZero())
	{
		return FReply::Handled(); // Unreal also reports a move when only the menu changed.
	}
	bMouse = true;
	Owner->SetUsingGamepad(false);
	Mouse = ToUnits(Geometry, Event);
	if (Items.IsValidIndex(Dragged) && Items[Dragged].Set && Tracks.IsValidIndex(Dragged))
	{
		const FBox2f& Track = Tracks[Dragged];
		const float Share = (Mouse.X - Track.Min.X) / FMath::Max(Track.GetSize().X, 1.0f);
		Items[Dragged].Set(FMath::RoundToFloat(Share / Items[Dragged].Step) * Items[Dragged].Step);
	}
	else if (bDraggingMap)
	{
		bDragMoved |= FVector2f::Distance(Mouse, DragStart) > 6;
		if (bDragMoved)
		{
			const FVector2f Way = (Mouse - DragStart) / View.Scale;
			WantedAt = View.At = DragAt - FVector2D(-Way.Y, Way.X);
		}
	}
	else if (Menu != ENeonMenu::Map)
	{
		Choose(FindItem(Mouse));
	}
	return FReply::Handled();
}

FReply SNeonMenu::OnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event)
{
	if (!Owner.IsValid() || Owner->IsInputBlocked())
	{
		return FReply::Handled();
	}
	bMouse = true;
	Mouse = ToUnits(Geometry, Event);
	if (Event.GetEffectingButton() == EKeys::RightMouseButton)
	{
		GoBack();
		return FReply::Handled();
	}
	if (Event.GetEffectingButton() != EKeys::LeftMouseButton)
	{
		return FReply::Handled();
	}
	if (Menu == ENeonMenu::Credits)
	{
		GoBack();
		return FReply::Handled();
	}
	const int32 Index = FindItem(Mouse);
	if (Index != INDEX_NONE && Items.IsValidIndex(Index) && Items[Index].bEnabled)
	{
		Choose(Index);
		if (Items[Index].Set)
		{
			if (Tracks.IsValidIndex(Index) && Mouse.X > Tracks[Index].Min.X - 20)
			{
				Dragged = Index;
				Items[Index].Set(FMath::RoundToFloat((Mouse.X - Tracks[Index].Min.X) / FMath::Max(Tracks[Index].GetSize().X, 1.0f) / Items[Index].Step) * Items[Index].Step);
				return FReply::Handled().CaptureMouse(AsShared());
			}
		}
		else
		{
			Accept();
		}
	}
	else if (Menu == ENeonMenu::Map && Index == INDEX_NONE)
	{
		bDraggingMap = true;
		bDragMoved = false;
		DragStart = Mouse;
		DragAt = View.At;
		return FReply::Handled().CaptureMouse(AsShared());
	}
	return FReply::Handled();
}

FReply SNeonMenu::OnMouseButtonDoubleClick(const FGeometry& Geometry, const FPointerEvent& Event)
{
	return OnMouseButtonDown(Geometry, Event);
}

FReply SNeonMenu::OnMouseButtonUp(const FGeometry& Geometry, const FPointerEvent& Event)
{
	if (bDraggingMap && !bDragMoved && Owner.IsValid())
	{
		Owner->PlaySound(TEXT("Accept"));
		PlaceWaypoint(View.ToCity(ToUnits(Geometry, Event)));
	}
	bDraggingMap = false;
	Dragged = INDEX_NONE;
	return FReply::Handled().ReleaseMouseCapture();
}

FReply SNeonMenu::OnMouseWheel(const FGeometry& Geometry, const FPointerEvent& Event)
{
	bMouse = true;
	if (Menu == ENeonMenu::Map)
	{
		Zoom(Event.GetWheelDelta(), ToUnits(Geometry, Event));
	}
	else if (Menu == ENeonMenu::Credits)
	{
		Scroll = FMath::Max(Scroll - Event.GetWheelDelta() * 60, 0.0f);
	}
	return FReply::Handled();
}

FCursorReply SNeonMenu::OnCursorQuery(const FGeometry& Geometry, const FPointerEvent& Event) const
{
	return FCursorReply::Cursor(Owner.IsValid() && Owner->IsUsingGamepad() ? EMouseCursor::None : bDraggingMap && bDragMoved ? EMouseCursor::GrabHandClosed : EMouseCursor::Default);
}

// ---- The large map ----

void SNeonMenu::OpenMap()
{
	const ANeonCharacter* Player = ANeonCharacter::Get(Owner.Get());
	View.At = WantedAt = Player ? FVector2D(Player->GetVehicle() ? Player->GetVehicle()->GetActorLocation() : Player->GetActorLocation()) : FVector2D::ZeroVector;
	View.Yaw = 0;
	WantedScale = 0.024f;
	View.Scale = 0.018f;
	View.Middle = FVector2f(Width / 2, FNeonPainter::Height / 2);
	Chosen = INDEX_NONE;
}

void SNeonMenu::UpdateMap(float Delta)
{
	View.Middle = FVector2f(Width / 2, FNeonPainter::Height / 2);
	const auto IsDown = [this](const FKey& Key) { return KeysDown.Contains(Key) ? 1.0f : 0.0f; };
	FVector2f Move = LeftStick + RightStick;
	Move += FVector2f(IsDown(EKeys::D) - IsDown(EKeys::A), IsDown(EKeys::W) - IsDown(EKeys::S));
	Move = Move.GetClampedToMaxSize(1);
	if (!Move.IsNearlyZero())
	{
		WantedAt = View.At + FVector2D(Move.Y, Move.X) * (150 / View.Scale) * 0.12;
		Chosen = INDEX_NONE;
	}
	const float ZoomBy = Triggers + IsDown(EKeys::E) - IsDown(EKeys::Q) + IsDown(EKeys::Equals) - IsDown(EKeys::Hyphen) + IsDown(EKeys::Add) - IsDown(EKeys::Subtract);
	WantedScale = FMath::Clamp(WantedScale * FMath::Exp(ZoomBy * Delta * 2.2f), SmallestScale, LargestScale);

	if (const UNeonCity* City = UNeonCity::Get(Owner.Get()); City && City->IsReady())
	{
		const FBox2D Area = City->GetMapArea();
		WantedAt = FVector2D(FMath::Clamp(WantedAt.X, Area.Min.X, Area.Max.X), FMath::Clamp(WantedAt.Y, Area.Min.Y, Area.Max.Y));
	}
	View.At = FMath::Vector2DInterpTo(View.At, WantedAt, Delta, 9);
	View.Scale = FMath::FInterpTo(View.Scale, WantedScale, Delta, 10);
}

void SNeonMenu::Zoom(float Steps, const FVector2f& Around)
{
	// The place under the mouse stays where it is.
	const FVector2D Place = View.ToCity(Around);
	WantedScale = FMath::Clamp(WantedScale * FMath::Pow(1.18f, Steps), SmallestScale, LargestScale);
	const FVector2f Way = (Around - View.Middle) / WantedScale;
	WantedAt = Place - FVector2D(-Way.Y, Way.X);
}

void SNeonMenu::PlaceWaypoint(const FVector2D& Place)
{
	const UNeonHudModel* Hud = UNeonHudModel::Get(Owner.Get());
	const FNeonMarker* Before = Hud ? Hud->FindMarker(TEXT("Waypoint")) : nullptr;
	// The same place again takes it away.
	if (Before && FVector2D::Distance(FVector2D(Before->GetPlace()), Place) * View.Scale < 22)
	{
		Owner->ClearWaypoint();
	}
	else
	{
		Owner->SetWaypoint(Place);
	}
}

// ---- Painting ----

int32 SNeonMenu::OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& CullingRect, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool bParentEnabled) const
{
	if (Menu == ENeonMenu::None || !Owner.IsValid() || Owner->IsHidden())
	{
		return Layer;
	}
	FNeonPainter Painter(Geometry, Out, Layer);
	Boxes.SetNumZeroed(Items.Num());
	Tracks.SetNumZeroed(Items.Num());
	PaintBack(Painter);
	switch (Menu)
	{
	case ENeonMenu::Title: PaintTitle(Painter); break;
	case ENeonMenu::Pause: PaintPause(Painter); break;
	case ENeonMenu::Settings: PaintSettings(Painter); break;
	case ENeonMenu::Missions: PaintMissions(Painter); break;
	case ENeonMenu::Map: PaintMap(Painter); break;
	case ENeonMenu::Failed: PaintFailed(Painter); break;
	case ENeonMenu::Credits: PaintCredits(Painter); break;
	default: break;
	}
	Painter.Next();
	PaintHints(Painter);
	Painter.Next();
	return Painter.GetLayer();
}

float SNeonMenu::GetBlur() const
{
	const bool bBlur = Menu == ENeonMenu::Pause || Menu == ENeonMenu::Settings || Menu == ENeonMenu::Missions || Menu == ENeonMenu::Failed || Menu == ENeonMenu::Credits;
	return bBlur ? 9 : 0;
}

void SNeonMenu::PaintBack(FNeonPainter& Painter) const
{
	const float W = Painter.GetWidth();
	const float H = FNeonPainter::Height;
	if (Menu == ENeonMenu::Title)
	{
		// The city stays visible at the right.
		Painter.Gradient(0, 0, W * 0.34f, H, Fade(Glass, 0.93f), Fade(Glass, 0.72f));
		Painter.Gradient(W * 0.34f, 0, W * 0.36f, H, Fade(Glass, 0.72f), Fade(Glass, 0));
		Painter.Gradient(0, H - 200, W, 200, Fade(Glass, 0), Fade(Glass, 0.8f), true);
	}
	else if (Menu == ENeonMenu::Map)
	{
		Painter.Box(0, 0, W, H, FLinearColor::FromSRGBColor(FColor(9, 12, 24)));
	}
	else
	{
		Painter.Gradient(0, 0, W * 0.62f, H, Fade(Glass, 0.95f), Fade(Glass, 0.8f));
		Painter.Gradient(W * 0.62f, 0, W * 0.38f, H, Fade(Glass, 0.8f), Fade(Glass, 0.6f));
	}
	// Rain in the glass: a few thin lines that lean like everything else
	if (Menu != ENeonMenu::Map)
	{
		for (int32 Index = 0; Index < 26; ++Index)
		{
			const float Speed = 0.10f + 0.14f * NeonRandom(Index * 3);
			const float Run = static_cast<float>(FMath::Fmod(Now * Speed + NeonRandom(Index * 3 + 1), 1.0));
			const float X = NeonRandom(Index * 3 + 2) * (W + 260);
			const float Y = Run * (H + 300) - 150;
			const float Long = 60 + 90 * NeonRandom(Index * 7);
			Painter.Line(FVector2f(X - Y * FNeonPainter::Slant, Y), FVector2f(X - (Y - Long) * FNeonPainter::Slant, Y - Long), 1.2f, Fade(White, 0.09f), Fade(White, 0));
		}
	}
	Painter.Next();
}

void SNeonMenu::PaintHeader(FNeonPainter& Painter, float X, float Y, const FString& Words, const FString& Japanese) const
{
	const float Age = static_cast<float>(Now - Opened);
	// The word again as a large sign in the dark
	Painter.Text(Painter.GetWidth() - 70, 318, Japanese, ENeonFont::Poster, 270, Fade(White, 0.045f * NeonEase(Age / 0.6f)), ENeonAlign::Right);
	Painter.Next();
	Painter.Slab(X, Y - 96, 5, 26, Pink);
	Painter.Text(X + 18, Y - 76, Japanese, ENeonFont::Japanese, 18, Pink, ENeonAlign::Left, 120);
	Painter.ArrivingText(X, Y, Words, ENeonFont::Heavy, 104, White, Age);
	Painter.Line(FVector2f(X, Y + 20), FVector2f(X + 760 * NeonEase(Age / 0.5f), Y + 20), 1.5f, Fade(White, 0.45f), Fade(White, 0));
	Painter.Next();
}

void SNeonMenu::PaintItems(FNeonPainter& Painter, float X, float Y, float Wide, float Row, float Size) const
{
	const float Age = static_cast<float>(Now - Opened);
	for (int32 Index = 0; Index < Items.Num(); ++Index)
	{
		const FNeonItem& Item = Items[Index];
		const float Top = Y + Index * Row;
		const float In = NeonEase((Age - Index * 0.035f) / 0.28f);
		Painter.Alpha = In;
		Painter.Move = FVector2f((1 - In) * -36, 0);
		if (Item.Lit > 0.01f)
		{
			Painter.Slab(X - 14, Top + Row - 5, Wide * (0.35f + 0.65f * Item.Lit), -(Row - 10), Fade(Pink, 0.88f * Item.Lit), Fade(Pink, 0));
			Painter.Slab(X - 26, Top + Row - 5, 5, -(Row - 10), Fade(White, Item.Lit));
		}
		const float Line = Top + Row / 2 + Size * 0.32f;
		const FLinearColor Color = Item.bEnabled ? FMath::Lerp(Fade(White, 0.74f), White, Item.Lit) : Fade(Gray, 0.4f);
		const float LabelWide = Painter.Text(X + 10 + 12 * Item.Lit, Line, Item.Label, ENeonFont::Strong, Size, Color);
		if (Item.Lit > 0.01f && !Item.Japanese.IsEmpty())
		{
			Painter.Text(X + 10 + 12 * Item.Lit + LabelWide + 20, Line - 3, Item.Japanese, ENeonFont::Japanese, Size * 0.44f, Fade(White, 0.85f * Item.Lit));
		}
		Boxes[Index] = FBox2f(FVector2f(X - 40, Top), FVector2f(X + Wide, Top + Row));
	}
	Painter.Alpha = 1;
	Painter.Move = FVector2f::ZeroVector;
	Painter.Next();
}

void SNeonMenu::PaintLogo(FNeonPainter& Painter, float X, float Y, float Wide) const
{
	const FSlateBrush* Logo = FNeonStyle::Get().GetLogo();
	const float Age = static_cast<float>(Now - Opened);
	const float Scale = Wide / 2048;
	if (!Logo)
	{
		Painter.ArrivingText(X + 130 * Scale, Y + 480 * Scale, TEXT("AMAGIRI"), ENeonFont::Heavy, 480 * Scale, Pink, Age);
		Painter.ArrivingText(X + 130 * Scale, Y + 860 * Scale, TEXT("NIGHT COURIER"), ENeonFont::Heavy, 200 * Scale, Cyan, Age);
		return;
	}

	// Every tube switches on by itself, and one of them has seen better days. The numbers are places in the picture, see Tools/interface.
	static constexpr int32 Letters = 7;
	static constexpr float Middles[Letters] = {285, 614, 931, 1229, 1434, 1633, 1844};
	static constexpr float Rows[3] = {0, 664, 1024};
	const auto GetLight = [this, Age](int32 Tube)
	{
		const float Start = 0.12f + 0.11f * Tube + 0.2f * NeonRandom(Tube + 40);
		if (Age < Start)
		{
			return 0.07f;
		}
		if (Age < Start + 0.45f)
		{
			return NeonRandom(Tube * 31 + FMath::FloorToInt32(Age * 24)) > 0.45f ? 1.0f : 0.1f;
		}
		const float Hum = 0.96f + 0.04f * NeonRandom(Tube * 17 + FMath::FloorToInt32(Now * 30) % 1000);
		// The G has a loose contact.
		const double Turn = FMath::Fmod(Now, 7.3);
		return Tube == 3 && Turn < 0.5 ? (NeonRandom(FMath::FloorToInt32(Now * 22) % 5000) > 0.5f ? 0.25f : 0.9f) : Hum;
	};

	TArray<FVector2f, TInlineAllocator<24>> Points;
	TArray<FVector2f, TInlineAllocator<24>> Uvs;
	TArray<FLinearColor, TInlineAllocator<24>> Colors;
	TArray<uint32, TInlineAllocator<64>> Triangles;
	float Sum = 0;
	for (int32 Row = 0; Row < 2; ++Row)
	{
		const int32 Columns = Row == 0 ? Letters + 2 : 2;
		const uint32 Start = Points.Num();
		for (int32 Column = 0; Column < Columns; ++Column)
		{
			const float At = Column == 0 ? 0 : Column == Columns - 1 ? 2048 : Middles[Column - 1];
			const float Light = Row == 0 ? GetLight(FMath::Clamp(Column - 1, 0, Letters - 1)) : GetLight(Letters + 2);
			Sum += Row == 0 ? Light / Columns : 0;
			for (int32 Side = 0; Side < 2; ++Side)
			{
				Points.Add(FVector2f(X + At * Scale, Y + Rows[Row + Side] * Scale));
				Uvs.Add(FVector2f(At / 2048, Rows[Row + Side] / 1024));
				Colors.Add(FLinearColor(Light, Light, Light, 1));
			}
			if (Column > 0)
			{
				const uint32 Last = Start + Column * 2;
				Triangles.Append({Last - 2, Last, Last + 1, Last - 2, Last + 1, Last - 1});
			}
		}
	}
	// Light on the wall behind the tubes
	Painter.Glow(X + 260 * Scale, Y + 220 * Scale, 1500 * Scale, 220 * Scale, 190, Fade(Pink, 0.10f * Sum));
	Painter.Next();
	Painter.Picture(*Logo, Points, Uvs, Colors, Triangles, true);
	Painter.Next();
}

void SNeonMenu::PaintTitle(FNeonPainter& Painter) const
{
	PaintLogo(Painter, Left - 78, 78, 940);
	float Y = 1000 - Items.Num() * 60;
	if (!Question.IsEmpty())
	{
		Y = 700;
		Painter.ArrivingText(Left + 10, Y - 28, Question, ENeonFont::Strong, 34, White, static_cast<float>(Now - Opened));
	}
	PaintItems(Painter, Left, Y, 620, 60, 42);

	// What Continue continues
	const UNeonGame* Game = UNeonGame::Get(Owner.Get());
	if (Game && Question.IsEmpty() && Items.Num() > 0 && Items[0].Label == TEXT("Continue") && Items[0].Lit > 0.01f && Owner->GetSavedText().Len() > 0)
	{
		Painter.Text(Left + 330, Y + 30 + 9, Owner->GetSavedText(), ENeonFont::Text, 25, Fade(White, 0.8f * Items[0].Lit));
	}
}

void SNeonMenu::PaintPause(FNeonPainter& Painter) const
{
	PaintHeader(Painter, Left, 236, Question.IsEmpty() ? TEXT("PAUSED") : TEXT("ARE YOU SURE?"), Question.IsEmpty() ? TEXT("一時停止") : TEXT("確認"));
	float Y = 330;
	if (!Question.IsEmpty())
	{
		Painter.ArrivingText(Left + 10, Y, Question, ENeonFont::Strong, 34, White, static_cast<float>(Now - Opened));
		Y += 40;
	}
	PaintItems(Painter, Left, Y, 700, 68, 42);
	PaintSlip(Painter, Painter.GetWidth() - 120 - 640, 330, 640);
}

void SNeonMenu::PaintSlip(FNeonPainter& Painter, float X, float Y, float Wide) const
{
	const UNeonGame* Game = UNeonGame::Get(Owner.Get());
	const UNeonMissions* Missions = UNeonMissions::Get(Owner.Get());
	const UNeonHudModel* Hud = UNeonHudModel::Get(Owner.Get());
	const UNeonCity* City = UNeonCity::Get(Owner.Get());
	const ANeonCharacter* Player = ANeonCharacter::Get(Owner.Get());
	if (!Game)
	{
		return;
	}
	const float Age = static_cast<float>(Now - Opened);
	Painter.Alpha = NeonEase((Age - 0.08f) / 0.4f);
	Painter.Move = FVector2f((1 - Painter.Alpha) * 50, 0);

	int32 Done = 0;
	const TArray<FNeonMissionInfo> All = Missions ? Missions->GetMissions() : TArray<FNeonMissionInfo>();
	FString Current;
	for (const FNeonMissionInfo& Info : All)
	{
		Done += Info.bDone ? 1 : 0;
		if (Missions->GetRunning() == Info.Id)
		{
			Current = Info.Title;
		}
	}
	struct FRow
	{
		const TCHAR* Label;
		const TCHAR* Japanese;
		FString Value;
	};
	TArray<FRow> Rows;
	const FNeonProgressText Text = Owner->GetProgressText();
	const FString Street = City && City->IsReady() && Player ? City->GetStreetName(Player->GetActorLocation()) : FString();
	Rows.Add({TEXT("Courier"), TEXT("配達員"), TEXT("Aki Moran")});
	if (!Street.IsEmpty())
	{
		Rows.Add({TEXT("Location"), TEXT("現在地"), Street});
	}
	if (!Current.IsEmpty())
	{
		Rows.Add({TEXT("Mission"), TEXT("任務"), Current});
	}
	if (All.Num() > 0)
	{
		Rows.Add({TEXT("Missions done"), TEXT("完了"), FString::Printf(TEXT("%d of %d"), Done, All.Num())});
	}
	Rows.Add({TEXT("Earned"), TEXT("報酬"), Text.Money});
	Rows.Add({TEXT("On the road"), TEXT("勤務時間"), Text.Played});
	TArray<FString> Task;
	if (Hud && !Hud->GetObjective().IsEmpty())
	{
		Task = Painter.Wrap(Hud->GetObjective(), ENeonFont::Strong, 30, Wide - 96);
	}

	static constexpr float Row = 52;
	const float Tall = 128 + Rows.Num() * Row + (Task.Num() > 0 ? 62 + Task.Num() * 34 : 0) + 24;
	Painter.Panel(X, Y, Wide, Tall, Cyan);
	// Head with a bar code, like on every parcel
	Painter.Text(X + 34, Y + 52, TEXT("DELIVERY NOTE"), ENeonFont::Heavy, 46, White, ENeonAlign::Left, 20);
	Painter.Text(X + 34, Y + 82, TEXT("天霧ナイトクーリエ  夜間配達票"), ENeonFont::Japanese, 15, Cyan);
	float Bar = X + Wide - 226;
	for (int32 Index = 0; Bar < X + Wide - 56; ++Index)
	{
		const float Thick = 2 + FMath::FloorToFloat(NeonRandom(Index + 200) * 3) * 1.8f;
		Painter.Box(Bar, Y + 24, Thick, 54, Fade(White, 0.75f));
		Bar += Thick + 2.5f + FMath::FloorToFloat(NeonRandom(Index + 500) * 3) * 1.6f;
	}
	Painter.Line(FVector2f(X + 34, Y + 106), FVector2f(X + Wide - 60, Y + 106), 1.5f, Fade(White, 0.35f), Fade(White, 0.1f));
	float Line = Y + 128;
	for (const FRow& Entry : Rows)
	{
		Painter.Text(X + 34, Line + 34, Entry.Label, ENeonFont::Text, 27, Gray);
		Painter.Text(X + 206, Line + 32, Entry.Japanese, ENeonFont::Japanese, 13, Fade(Gray, 0.55f));
		Painter.Text(X + 290, Line + 34, Entry.Value, ENeonFont::Strong, 30, White);
		Line += Row;
	}
	if (Task.Num() > 0)
	{
		Painter.Line(FVector2f(X + 34, Line + 10), FVector2f(X + Wide - 100, Line + 10), 1.5f, Fade(White, 0.35f), Fade(White, 0.1f));
		Painter.Slab(X + 34, Line + 22, 4, 24, Pink);
		Painter.Text(X + 50, Line + 41, TEXT("NOW"), ENeonFont::Strong, 20, Pink, ENeonAlign::Left, 120);
		for (int32 Index = 0; Index < Task.Num(); ++Index)
		{
			Painter.Text(X + 34, Line + 80 + Index * 34, Task[Index], ENeonFont::Strong, 30, White);
		}
	}
	Painter.Alpha = 1;
	Painter.Move = FVector2f::ZeroVector;
	Painter.Next();
}

void SNeonMenu::PaintSettings(FNeonPainter& Painter) const
{
	const float Age = static_cast<float>(Now - Opened);
	PaintHeader(Painter, Left, 166, TEXT("SETTINGS"), TEXT("設定"));
	static constexpr float Row = 47;
	static constexpr float Size = 30;
	static constexpr float Wide = 960;
	static constexpr float TrackX = Left + 400;
	static constexpr float TrackWide = 380;
	float Top = 208;
	for (int32 Index = 0; Index < Items.Num(); ++Index)
	{
		const FNeonItem& Item = Items[Index];
		if (!Item.Group.IsEmpty())
		{
			Top += Index > 0 ? 14 : 0;
			Painter.Text(Left + 10, Top + 21, Item.Group, ENeonFont::Strong, 19, Pink, ENeonAlign::Left, 200);
			Painter.Line(FVector2f(Left + 150, Top + 15), FVector2f(Left + Wide - 80, Top + 15), 1, Fade(White, 0.22f), Fade(White, 0));
			Top += 28;
		}
		const float In = NeonEase((Age - Index * 0.02f) / 0.25f);
		Painter.Alpha = In;
		if (Item.Lit > 0.01f)
		{
			Painter.Slab(Left - 14, Top + 3, Wide, Row - 6, Fade(Pink, 0.55f * Item.Lit), Fade(Pink, 0.05f * Item.Lit));
			Painter.Slab(Left - 26, Top + 3, 5, Row - 6, Fade(White, Item.Lit));
		}
		const float Line = Top + Row / 2 + Size * 0.32f;
		const FLinearColor Color = FMath::Lerp(Fade(White, 0.78f), White, Item.Lit);
		Painter.Text(Left + 10 + 8 * Item.Lit, Line, Item.Label, ENeonFont::Strong, Size, Color);
		if (Item.Set)
		{
			// Twenty small plates, like the damage of a car
			const float Share = Item.Get();
			for (int32 Plate = 0; Plate < 20; ++Plate)
			{
				const bool bOn = Share * 20 > Plate + 0.01f;
				Painter.Slab(TrackX + Plate * TrackWide / 20, Top + 14, TrackWide / 20 - 5, Row - 28, bOn ? Color : Fade(White, 0.13f));
			}
			Painter.Text(TrackX + TrackWide + 84, Line, Item.Show(), ENeonFont::Strong, Size, Color, ENeonAlign::Right);
			Tracks[Index] = FBox2f(FVector2f(TrackX, Top), FVector2f(TrackX + TrackWide, Top + Row));
		}
		else if (Item.IsOn)
		{
			const bool bOn = Item.IsOn();
			Painter.Slab(TrackX, Top + 9, 76, Row - 18, bOn ? Fade(White, 0.1f) : Fade(White, 0.85f));
			Painter.Slab(TrackX + 81, Top + 9, 76, Row - 18, bOn ? Cyan : Fade(White, 0.1f));
			Painter.Text(TrackX + 41, Line - 2, TEXT("OFF"), ENeonFont::Strong, 23, bOn ? Fade(White, 0.6f) : Glass, ENeonAlign::Middle);
			Painter.Text(TrackX + 122, Line - 2, TEXT("ON"), ENeonFont::Strong, 23, bOn ? Glass : Fade(White, 0.6f), ENeonAlign::Middle);
		}
		else if (Item.Show)
		{
			Painter.Icon(ENeonIcon::Chevron, FVector2f(TrackX + 8, Top + Row / 2), 15, Color, 180);
			Painter.Text(TrackX + 88, Line, Item.Show(), ENeonFont::Strong, Size, Color, ENeonAlign::Middle);
			Painter.Icon(ENeonIcon::Chevron, FVector2f(TrackX + 168, Top + Row / 2), 15, Color);
		}
		Boxes[Index] = FBox2f(FVector2f(Left - 40, Top), FVector2f(Left + Wide, Top + Row));
		Top += Row;
	}
	Painter.Alpha = 1;

	// What the chosen line does
	const float X = Left + Wide + 70;
	const float PanelWide = Painter.GetWidth() - 120 - X;
	if (!Items.IsValidIndex(Chosen) || PanelWide < 240)
	{
		return;
	}
	const FNeonItem& Item = Items[Chosen];
	const TArray<FString> Lines = Painter.Wrap(Item.Help, ENeonFont::Text, 28, PanelWide - 84);
	const bool bBrightness = Item.Label == TEXT("Brightness");
	const bool bSubtitles = Item.Label == TEXT("Subtitles");
	const float Tall = 108 + Lines.Num() * 34 + (bBrightness ? 132 : bSubtitles ? 104 : 0);
	const float Y = 402;
	Painter.Panel(X, Y, PanelWide, Tall, Pink);
	Painter.Text(X + 32, Y + 56, Item.Label, ENeonFont::Strong, 36, White);
	for (int32 Index = 0; Index < Lines.Num(); ++Index)
	{
		Painter.Text(X + 32, Y + 98 + Index * 34, Lines[Index], ENeonFont::Text, 28, Gray);
	}
	const float Below = Y + 100 + Lines.Num() * 34;
	if (bBrightness)
	{
		static constexpr int32 Bars = 9;
		const float Part = (PanelWide - 100) / Bars;
		Painter.Box(X + 32, Below, Part * Bars, 84, FLinearColor::Black);
		for (int32 Index = 0; Index < Bars; ++Index)
		{
			const float Gray_ = FMath::Pow((Index + 0.35f) / (Bars - 0.65f), 2.4f);
			Painter.Box(X + 32 + Part * Index + 3, Below + 6, Part - 6, 72, FLinearColor(Gray_, Gray_, Gray_));
		}
	}
	else if (bSubtitles && Item.IsOn())
	{
		Painter.Text(X + 32, Below + 24, TEXT("TOMOE"), ENeonFont::Strong, 20, Cyan, ENeonAlign::Left, 140);
		Painter.Text(X + 32, Below + 60, TEXT("Still raining. Perfect weather."), ENeonFont::Text, 30, White);
	}
	Painter.Next();
}

void SNeonMenu::PaintMissions(FNeonPainter& Painter) const
{
	const float Age = static_cast<float>(Now - Opened);
	PaintHeader(Painter, Left, 236, TEXT("MISSIONS"), TEXT("配達任務"));
	if (Items.IsEmpty())
	{
		Painter.Text(Left + 10, 330, TEXT("No deliveries tonight."), ENeonFont::Text, 34, Gray);
		return;
	}
	static constexpr float Wide = 1120;
	static constexpr float Tall = 176;
	for (int32 Index = 0; Index < Items.Num(); ++Index)
	{
		const FNeonItem& Item = Items[Index];
		const FNeonMissionInfo& Info = Item.Mission.GetValue();
		const float Y = 306 + Index * (Tall + 20);
		const float In = NeonEase((Age - 0.05f - Index * 0.06f) / 0.35f);
		Painter.Alpha = In * (Item.bEnabled ? 1 : 0.55f);
		Painter.Move = FVector2f((1 - In) * -50, 0);
		Painter.Panel(Left, Y, Wide, Tall, Item.bEnabled ? Pink : Gray);
		if (Item.Lit > 0.01f)
		{
			Painter.Gradient(Left, Y, Wide * 0.7f, Tall, Fade(Pink, 0.42f * Item.Lit), Fade(Pink, 0));
			Painter.Box(Left - 12, Y, 5, Tall, Fade(White, Item.Lit));
		}
		Painter.Text(Left + 40, Y + 122, FString::Printf(TEXT("%02d"), Index + 1), ENeonFont::Heavy, 128, Fade(White, 0.3f + 0.6f * Item.Lit));
		Painter.Text(Left + 210, Y + 60, Info.Title, ENeonFont::Strong, 42, White);
		const TArray<FString> Lines = Painter.Wrap(Item.bEnabled ? Info.Summary : FString(TEXT("Finish the mission before this one first.")), ENeonFont::Text, 27, 620);
		for (int32 Line = 0; Line < FMath::Min(Lines.Num(), 3); ++Line)
		{
			Painter.Text(Left + 210, Y + 98 + Line * 32, Lines[Line], ENeonFont::Text, 27, FMath::Lerp(Gray, White, Item.Lit * 0.7f));
		}
		const FVector2f Badge(Left + Wide - 160, Y + 62);
		const ENeonIcon Icon = !Item.bEnabled ? ENeonIcon::Lock : Info.bDone ? ENeonIcon::Check : ENeonIcon::Mission;
		const FLinearColor Color = !Item.bEnabled ? Gray : Info.bDone ? Cyan : Pink;
		Painter.Icon(Icon, Badge, 44, Color);
		Painter.Text(Badge.X, Badge.Y + 62, !Item.bEnabled ? TEXT("LOCKED") : Info.bDone ? TEXT("DELIVERED") : TEXT("OPEN"), ENeonFont::Strong, 21, Color, ENeonAlign::Middle, 100);
		Boxes[Index] = FBox2f(FVector2f(Left - 20, Y), FVector2f(Left + Wide, Y + Tall));
	}
	Painter.Alpha = 1;
	Painter.Move = FVector2f::ZeroVector;
	Painter.Next();
}

void SNeonMenu::PaintFailed(FNeonPainter& Painter) const
{
	const float Age = static_cast<float>(Now - Opened);
	const float X = Painter.GetWidth() / 2;
	const UNeonMissions* Missions = UNeonMissions::Get(Owner.Get());
	const FString Reason = Missions ? Missions->GetFailReason() : FString();
	const float Half = 176 * NeonEase(Age / 0.35f);
	Painter.Box(0, 400 - Half, Painter.GetWidth(), Half * 2, Fade(FLinearColor::Black, 0.55f));
	Painter.Line(FVector2f(0, 400 - Half), FVector2f(Painter.GetWidth(), 400 - Half), 2, Fade(Pink, 0.1f), Pink);
	Painter.Line(FVector2f(0, 400 + Half), FVector2f(Painter.GetWidth(), 400 + Half), 2, Pink, Fade(Pink, 0.1f));
	Painter.Next();
	Painter.Text(X, 480, TEXT("配達失敗"), ENeonFont::Poster, 300, Fade(Pink, 0.07f), ENeonAlign::Middle);
	Painter.Next();
	Painter.ArrivingText(X, 432, TEXT("DELIVERY FAILED"), ENeonFont::Heavy, 190, Pink, Age, ENeonAlign::Middle);
	Painter.Text(X, 512, Reason, ENeonFont::Strong, 36, Fade(White, FMath::Clamp((Age - 0.3f) / 0.3f, 0.0f, 1.0f)), ENeonAlign::Middle);
	Painter.Next();
	PaintItems(Painter, X - 250, 640, 560, 70, 44);
}

/** One line of the credits. */
struct FNeonCredit
{
	enum class EKind : uint8
	{
		Head,
		Name,
		Small
	};
	EKind Kind;
	const TCHAR* Text;
};

static const TArray<FNeonCredit>& GetCredits()
{
	using enum FNeonCredit::EKind;
	static const TArray<FNeonCredit> Credits = {
		{Head, TEXT("THE CITY")},
		{Name, TEXT("Streets and buildings from Project PLATEAU")},
		{Small, TEXT("3D city model of Shibuya City, 2023, by the Ministry of Land, Infrastructure, Transport and Tourism of Japan (MLIT) and Shibuya City. Licensed under CC BY 4.0. Edited: new facades, signs, names and shops. Amagiri is a made-up place.")},
		{Head, TEXT("THE RED COUPE")},
		{Name, TEXT("Based on a glTF sample model of the Khronos Group")},
		{Small, TEXT("By Darmstadt Graphics Group GmbH and Eric Chadwick. Licensed under CC BY 4.0. Changed: body, paint, lights, interior and wheels.")},
		{Head, TEXT("THE PEOPLE")},
		{Name, TEXT("Microsoft Rocketbox avatar library")},
		{Small, TEXT("Copyright (c) 2020 Microsoft Corporation. MIT License. Changed: clothes, faces and umbrellas.")},
		{Head, TEXT("SURFACES AND SKIES")},
		{Name, TEXT("ambientCG  ·  Poly Haven")},
		{Small, TEXT("Released under CC0. Thank you for giving them away.")},
		{Head, TEXT("LETTERS")},
		{Name, TEXT("Teko and Rajdhani")},
		{Small, TEXT("Indian Type Foundry. SIL Open Font License 1.1.")},
		{Name, TEXT("Dela Gothic One")},
		{Small, TEXT("The Dela Gothic Project Authors. SIL Open Font License 1.1.")},
		{Name, TEXT("Noto Sans JP")},
		{Small, TEXT("The Noto Project Authors. SIL Open Font License 1.1.")},
		{Head, TEXT("ENGINE")},
		{Name, TEXT("Unreal Engine")},
		{Small, TEXT("This game uses Unreal® Engine. Unreal® is a trademark or registered trademark of Epic Games, Inc. in the United States of America and elsewhere. Unreal® Engine, Copyright 1998 to 2026, Epic Games, Inc. All rights reserved.")},
		{Head, TEXT("MIT LICENSE")},
		{Small, TEXT("Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the \"Software\"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions: The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software. THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.")},
		{Head, TEXT("THANK YOU FOR PLAYING")},
		{Name, TEXT("Get home dry.")},
	};
	return Credits;
}

void SNeonMenu::PaintCredits(FNeonPainter& Painter) const
{
	const float X = Painter.GetWidth() / 2;
	float Y = 330 - Scroll;
	Painter.BeginClip(0, 0, Painter.GetWidth(), FNeonPainter::Height - 90);
	if (Y > -620)
	{
		PaintLogo(Painter, X - 480, Y - 230, 960);
	}
	Y += 420;
	const auto Soft = [](float At) { return FMath::Clamp(FMath::Min((At + 20) / 120, (FNeonPainter::Height - 110 - At) / 140), 0.0f, 1.0f); };
	for (const FNeonCredit& Credit : GetCredits())
	{
		if (Credit.Kind == FNeonCredit::EKind::Head)
		{
			Y += 74;
			if (Y > -40 && Y < FNeonPainter::Height)
			{
				Painter.Text(X, Y, Credit.Text, ENeonFont::Strong, 23, Fade(Pink, Soft(Y)), ENeonAlign::Middle, 220);
			}
			Y += 16;
		}
		else if (Credit.Kind == FNeonCredit::EKind::Name)
		{
			Y += 46;
			if (Y > -40 && Y < FNeonPainter::Height)
			{
				Painter.Text(X, Y, Credit.Text, ENeonFont::Strong, 42, Fade(White, Soft(Y)), ENeonAlign::Middle);
			}
		}
		else
		{
			for (const FString& Line : Painter.Wrap(Credit.Text, ENeonFont::Text, 26, 900))
			{
				Y += 34;
				if (Y > -40 && Y < FNeonPainter::Height)
				{
					Painter.Text(X, Y, Line, ENeonFont::Text, 26, Fade(Gray, Soft(Y)), ENeonAlign::Middle);
				}
			}
		}
	}
	Painter.EndClip();
	CreditsEnd = Y + Scroll;
}

void SNeonMenu::PaintMap(FNeonPainter& Painter) const
{
	const float W = Painter.GetWidth();
	const float H = FNeonPainter::Height;
	const float Age = static_cast<float>(Now - Opened);
	const UNeonCity* City = UNeonCity::Get(Owner.Get());
	const UNeonHudModel* Hud = UNeonHudModel::Get(Owner.Get());
	const ANeonCharacter* Player = ANeonCharacter::Get(Owner.Get());
	const FNeonMap& Map = Owner->GetMap();
	Map.PaintBox(Painter, View, FVector2f::ZeroVector, FVector2f(W, H), 1.25f * NeonEase(Age / 0.3f));
	Painter.Next();
	Map.PaintRoute(Painter, View, 0, 6, Now);
	Painter.Next();

	// Names of places, from the plan of the city
	struct FPlaceName
	{
		const TCHAR* Id;
		const TCHAR* Name;
		const TCHAR* Japanese;
	};
	static const FPlaceName Names[] = {
		{TEXT("Crossing"), TEXT("Amagiri Crossing"), TEXT("天霧交差点")}, {TEXT("StationSquare"), TEXT("Station Square"), TEXT("駅前広場")},
		{TEXT("ShoppingStreetGate"), TEXT("Shopping Street"), TEXT("天霧センター街")}, {TEXT("TowerPlaza"), TEXT("Tower Plaza"), TEXT("塔前広場")},
		{TEXT("Garage"), TEXT("Garage"), TEXT("整備工場")}, {TEXT("PoliceBox"), TEXT("Police Box"), TEXT("交番")},
		{TEXT("UnderTheRailway"), TEXT("Railway Arches"), TEXT("高架下")}, {TEXT("NorthAvenue"), TEXT("North Avenue"), TEXT("北大通り")},
	};
	if (City && City->IsReady())
	{
		for (const FPlaceName& Place : Names)
		{
			FTransform At;
			if (City->FindPlace(Place.Id, At))
			{
				const FVector2f Spot = View.ToScreen(FVector2D(At.GetLocation()));
				if (Spot.X > -200 && Spot.X < W + 200 && Spot.Y > -60 && Spot.Y < H + 60)
				{
					Painter.OutlinedText(Spot.X, Spot.Y - 2, Place.Name, ENeonFont::Strong, 24, Fade(White, 0.9f), ENeonAlign::Middle);
					Painter.OutlinedText(Spot.X, Spot.Y + 19, Place.Japanese, ENeonFont::Japanese, 13, Fade(Gray, 0.9f), ENeonAlign::Middle);
				}
			}
		}
	}
	Painter.Next();

	// Missions, then everything else that the minimap also shows
	for (int32 Index = 0; Index < Items.Num(); ++Index)
	{
		const FNeonItem& Item = Items[Index];
		const FVector2f Spot = View.ToScreen(FVector2D(Item.Mission->Start));
		Painter.Disc(Spot, 22 + 5 * Item.Lit, Fade(Glass, 0.9f));
		Painter.Icon(Item.bEnabled ? ENeonIcon::Mission : ENeonIcon::Lock, Spot, 27 + 6 * Item.Lit, Item.bEnabled ? Cyan : Gray);
	}
	if (Hud)
	{
		for (const FNeonMarker& Marker : Hud->GetMarkers())
		{
			if (Marker.Kind == ENeonMarker::Mission && Items.Num() > 0)
			{
				continue;
			}
			const FVector2f Spot = View.ToScreen(FVector2D(Marker.GetPlace()));
			const bool bGoal = Marker.Kind == ENeonMarker::Goal;
			const FLinearColor Color = bGoal ? Pink : Marker.Kind == ENeonMarker::Enemy ? PoliceRed : Cyan;
			const ENeonIcon Icon = Marker.Id == TEXT("Waypoint") ? ENeonIcon::Waypoint : bGoal ? ENeonIcon::Goal : Marker.Kind == ENeonMarker::Enemy ? ENeonIcon::Enemy : Marker.Kind == ENeonMarker::Person ? ENeonIcon::Person : Marker.Kind == ENeonMarker::Vehicle ? ENeonIcon::Vehicle : ENeonIcon::Mission;
			if (Marker.Radius > 0)
			{
				Painter.Disc(Spot, Marker.Radius * View.Scale, Fade(Color, 0.18f));
				Painter.Arc(Spot, Marker.Radius * View.Scale, 0, 360, 2, Color);
			}
			Painter.Disc(Spot, 20, Fade(Glass, 0.85f));
			Painter.Icon(Icon, Spot, 27, Color);
			if (!Marker.Label.IsEmpty())
			{
				Painter.OutlinedText(Spot.X, Spot.Y + 44, Marker.Label, ENeonFont::Strong, 23, White, ENeonAlign::Middle);
			}
		}
	}
	if (Player)
	{
		const AActor* Body = Player->GetVehicle() ? static_cast<const AActor*>(Player->GetVehicle()) : Player;
		const FVector2f Spot = View.ToScreen(FVector2D(Body->GetActorLocation()));
		const float Beat = static_cast<float>(FMath::Fmod(Now, 1.6) / 1.6);
		Painter.Arc(Spot, 16 + 34 * Beat, 0, 360, 2, Fade(White, 0.7f * (1 - Beat)));
		Painter.Icon(ENeonIcon::Player, Spot, 42, Fade(FLinearColor::Black, 0.75f), Body->GetActorRotation().Yaw);
		Painter.Icon(ENeonIcon::Player, Spot, 33, White, Body->GetActorRotation().Yaw);
	}
	Painter.Next();

	// Where Enter or A puts the waypoint
	if (!bMouse)
	{
		const FVector2f Middle = View.Middle;
		Painter.Arc(Middle, 26, 0, 360, 2, White);
		for (const FVector2f Way : {FVector2f(1, 0), FVector2f(-1, 0), FVector2f(0, 1), FVector2f(0, -1)})
		{
			Painter.Line(Middle + Way * 18, Middle + Way * 38, 2, White);
		}
	}

	// The panel at the left
	Painter.Gradient(0, 0, 560, H, Fade(Glass, 0.95f), Fade(Glass, 0));
	Painter.Gradient(0, H - 130, W, 130, Fade(Glass, 0), Fade(Glass, 0.9f), true);
	Painter.Next();
	PaintHeader(Painter, 70, 176, TEXT("AMAGIRI"), TEXT("天霧区 地図"));
	float Y = 226;
	if (Items.Num() > 0)
	{
		Painter.Text(70, Y + 22, TEXT("MISSIONS"), ENeonFont::Strong, 20, Cyan, ENeonAlign::Left, 160);
		Y += 38;
		for (int32 Index = 0; Index < Items.Num(); ++Index)
		{
			const FNeonItem& Item = Items[Index];
			const FNeonMissionInfo& Info = Item.Mission.GetValue();
			static constexpr float Row = 60;
			if (Item.Lit > 0.01f)
			{
				Painter.Slab(58, Y + 4, 430, Row - 8, Fade(Pink, 0.8f * Item.Lit), Fade(Pink, 0));
			}
			Painter.Icon(!Info.bOpen ? ENeonIcon::Lock : Info.bDone ? ENeonIcon::Check : ENeonIcon::Mission, FVector2f(94, Y + Row / 2), 25, !Info.bOpen ? Gray : Cyan);
			Painter.Text(126, Y + Row / 2 + 10, Info.Title, ENeonFont::Strong, 31, Info.bOpen ? White : Fade(Gray, 0.6f));
			Boxes[Index] = FBox2f(FVector2f(50, Y), FVector2f(490, Y + Row));
			Y += Row;
		}
	}
	else if (Hud && !Hud->GetObjective().IsEmpty())
	{
		Painter.Text(70, Y + 22, TEXT("OBJECTIVE"), ENeonFont::Strong, 20, Pink, ENeonAlign::Left, 160);
		Y += 62;
		for (const FString& Line : Painter.Wrap(Hud->GetObjective(), ENeonFont::Strong, 32, 400))
		{
			Painter.Text(70, Y, Line, ENeonFont::Strong, 32, White);
			Y += 38;
		}
	}

	// How long 100 meters are
	const float Ruler = 10000 * View.Scale;
	const FVector2f End(W - 70, H - 96);
	Painter.Line(End - FVector2f(Ruler, 0), End, 2, White);
	Painter.Line(End - FVector2f(Ruler, 7), End - FVector2f(Ruler, -1), 2, White);
	Painter.Line(End - FVector2f(0, 7), End + FVector2f(0, 1), 2, White);
	Painter.Text(End.X - Ruler / 2, End.Y - 12, TEXT("100 m"), ENeonFont::Strong, 22, White, ENeonAlign::Middle);
	Painter.Next();
}

void SNeonMenu::PaintHints(FNeonPainter& Painter) const
{
	const bool bGamepad = Owner->IsUsingGamepad();
	struct FHint
	{
		FKey Key;
		const TCHAR* Text;
	};
	TArray<FHint> Hints;
	const FKey Yes = bGamepad ? EKeys::Gamepad_FaceButton_Bottom : EKeys::Enter;
	const FKey No = bGamepad ? EKeys::Gamepad_FaceButton_Right : EKeys::Escape;
	switch (Menu)
	{
	case ENeonMenu::Title:
	case ENeonMenu::Failed:
		Hints.Add({Yes, TEXT("Select")});
		break;
	case ENeonMenu::Credits:
		Hints.Add({No, TEXT("Back")});
		break;
	case ENeonMenu::Map:
		Hints.Add({bGamepad ? EKeys::Gamepad_LeftThumbstick : bMouse ? EKeys::Mouse2D : EKeys::W, TEXT("Move")});
		Hints.Add({bGamepad ? EKeys::Gamepad_RightTrigger : bMouse ? EKeys::MouseWheelAxis : EKeys::E, TEXT("Zoom")});
		Hints.Add({bMouse && !bGamepad ? EKeys::LeftMouseButton : Yes, TEXT("Set waypoint")});
		Hints.Add({bGamepad ? EKeys::Gamepad_FaceButton_Left : EKeys::X, TEXT("Remove")});
		Hints.Add({No, TEXT("Back")});
		break;
	default:
		Hints.Add({Yes, TEXT("Select")});
		Hints.Add({No, TEXT("Back")});
		break;
	}
	static constexpr float Size = 34;
	const float Y = 1020;
	float X = Painter.GetWidth() - 70;
	for (int32 Index = Hints.Num() - 1; Index >= 0; --Index)
	{
		const float Wide = Painter.Measure(Hints[Index].Text, ENeonFont::Strong, 25);
		X -= Wide;
		Painter.OutlinedText(X, Y + 8, Hints[Index].Text, ENeonFont::Strong, 25, Fade(White, 0.85f));
		X -= Painter.MeasureKey(Hints[Index].Key, Size) + 11;
		Painter.Key(X, Y, Hints[Index].Key, Size, Fade(White, 0.85f));
		X -= 36;
	}
}
