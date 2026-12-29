#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonCrowd.h"
#include "NeonDriver.h"
#include "NeonGuard.h"
#include "NeonMission.h"
#include "NeonMissionSettings.h"
#include "NeonPolice.h"
#include "NeonTraffic.h"
#include "NeonVehicle.h"
#include "NeonWeather.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SLeafWidget.h"

static const TCHAR* const Tomoe = TEXT("Tomoe");
static const TCHAR* const Aki = TEXT("Aki");
static const TCHAR* const Ren = TEXT("Ren");
static const TCHAR* const Kurokawa = TEXT("Kurokawa");

static const FName KurokawaLook = TEXT("Business_Male_05");
static const FName GuestLook = TEXT("Business_Male_02");
static const FName GuardLook = TEXT("Security_Male_01");

static const FLinearColor Silver(0.55f, 0.57f, 0.6f);
static const FLinearColor Black(0.004f, 0.004f, 0.005f);

/** The way of the silver car through the district, in meters. It ends under the railway. */
static const FVector2D TailWay[] = {{260, 150}, {300, 28}, {150, 25}};

static constexpr int32 PhotoCount = 3;
/** The camera takes pictures of things this far away, in cm, and this near to the middle, in degrees */
static constexpr double PhotoNear = 500;
static constexpr double PhotoFar = 4800;
static constexpr double PhotoAngle = 6.5;

/** What the player sees while aiming: corners, a cross and a word at the bottom. */
class SNeonViewfinder : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SNeonViewfinder) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& Args) { SetVisibility(EVisibility::HitTestInvisible); }
	virtual FVector2D ComputeDesiredSize(float Scale) const override { return FVector2D(100, 100); }

	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& Culling, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool bEnabled) const override
	{
		const FVector2D Size = Geometry.GetLocalSize();
		const FVector2D Middle = Size / 2;
		const FVector2D Half(Size.Y * 0.62, Size.Y * 0.37);
		const FLinearColor White(1, 1, 1, 0.85f);
		const FLinearColor Color = bReady ? FLinearColor(0.15f, 1, 0.5f, 0.95f) : White;
		const auto Line = [&](const FVector2D& From, const FVector2D& To, const FLinearColor& Tint, float Width)
		{
			FSlateDrawElement::MakeLines(Out, Layer + 1, Geometry.ToPaintGeometry(), TArray<FVector2D>{From, To}, ESlateDrawEffect::None, Tint, true, Width);
		};
		// Four corners
		const double Arm = Size.Y * 0.06;
		for (const FVector2D& Side : {FVector2D(-1, -1), FVector2D(1, -1), FVector2D(-1, 1), FVector2D(1, 1)})
		{
			const FVector2D Corner = Middle + Half * Side;
			Line(Corner, Corner - FVector2D(Side.X * Arm, 0), White, 2);
			Line(Corner, Corner - FVector2D(0, Side.Y * Arm), White, 2);
		}
		// The part in the middle that has to be on the target
		const double Focus = Size.Y * 0.07;
		for (const FVector2D& Side : {FVector2D(-1, -1), FVector2D(1, -1), FVector2D(-1, 1), FVector2D(1, 1)})
		{
			const FVector2D Corner = Middle + Side * Focus;
			Line(Corner, Corner - FVector2D(Side.X * Focus * 0.45, 0), Color, 2.5f);
			Line(Corner, Corner - FVector2D(0, Side.Y * Focus * 0.45), Color, 2.5f);
		}
		const FSlateFontInfo Font = FCoreStyle::GetDefaultFontStyle("Bold", FMath::Max(8, FMath::RoundToInt(Size.Y / 60)));
		FSlateDrawElement::MakeText(Out, Layer + 1, Geometry.ToPaintGeometry(FVector2D(600, 60), FSlateLayoutTransform(Middle + FVector2D(-Half.X + 14, Half.Y - Size.Y * 0.05))), Text, Font, ESlateDrawEffect::None, Color);
		if (Flash > 0)
		{
			FSlateDrawElement::MakeBox(Out, Layer + 2, Geometry.ToPaintGeometry(), FCoreStyle::Get().GetBrush("GenericWhiteBox"), ESlateDrawEffect::None, FLinearColor(1, 1, 1, Flash));
		}
		return Layer + 2;
	}

	FString Text;
	bool bReady = false;
	float Flash = 0;
};

/**
 * 3. Tail Lights: follow the director's silver car without being noticed, photograph his deal, take his key,
 * and show everything on the screens above the crossing.
 */
class FNeonTailLights final : public FNeonMission
{
	enum EStage
	{
		Wait,
		Follow,
		Photos,
		Hunt,
		TakeDrive,
		Race,
		Finale,
		StageCount
	};

public:
	virtual FNeonMissionInfo Describe(const UObject* WorldContext) const override
	{
		FNeonMissionInfo Info;
		Info.Id = TEXT("TailLights");
		Info.Title = TEXT("Tail Lights");
		Info.Summary = TEXT("Director Kurokawa drives alone every night, with the key to everything in his pocket.");
		Info.Prompt = TEXT("Wait for the silver car");
		Info.Start = UNeonMissions::FindPlace(WorldContext, TEXT("TowerPlaza")).GetLocation();
		return Info;
	}
	virtual int32 GetStageCount() const override { return StageCount; }
	virtual int32 GetReward() const override { return Settings().TailLightsReward; }

protected:
	virtual FTransform GetStagePlace(int32 ForStage) const override
	{
		switch (ForStage)
		{
		case Wait:
		case Follow:
			return FTransform(GetPlace(TEXT("TowerPlaza")).GetRotation(), FindSidewalk(GetPlace(TEXT("TowerPlaza")).GetLocation(), 100));
		case Photos:
		case Hunt:
			return FTransform(GetPlace(TEXT("UnderTheRailway")).GetRotation(), FindSidewalk(GetMeeting() + FVector(-3500, 0, 0), 100));
		case TakeDrive:
		case Race:
			return CrashPlace.GetLocation().IsZero() ? GetPlace(TEXT("UnderTheRailway")) : FTransform(CrashPlace.GetRotation(), FindSidewalk(CrashPlace.GetLocation(), 100));
		default:
			return GetPlace(TEXT("ControlBox"));
		}
	}

	virtual void EnterStage(bool bFresh) override
	{
		switch (Stage)
		{
		case Wait:
			CrashPlace = FTransform::Identity;
			EnterWait();
			break;
		case Follow:
			EnterFollow();
			break;
		case Photos:
			EnterPhotos(bFresh);
			break;
		case Hunt:
			EnterHunt(bFresh);
			break;
		case TakeDrive:
			EnterTakeDrive(bFresh);
			break;
		case Race:
			EnterRace(bFresh);
			break;
		default:
			EnterFinale();
			break;
		}
	}

	virtual void TickStage(float DeltaTime) override
	{
		switch (Stage)
		{
		case Follow:
			TickFollow(DeltaTime);
			break;
		case Photos:
			TickPhotos(DeltaTime);
			break;
		case Hunt:
			TickHunt(DeltaTime);
			break;
		case TakeDrive:
			TickTakeDrive(DeltaTime);
			break;
		case Race:
			TickRace(DeltaTime);
			break;
		default:
			break;
		}
	}

	virtual void TickAlways(float DeltaTime) override
	{
		if (bCrowdLooksUp)
		{
			HoldPeople(GetPlace(TEXT("Crossing")).GetLocation(), 4500, 70, [this](ANeonPedestrian& Person, int32 Number)
			{
				Person.Face(GetScreens());
				if (Number % 4 == 0)
				{
					Give(&Person, ENeonThing::Phone);
					SetPose(&Person, ENeonPose::Picture);
				}
				else
				{
					SetPose(&Person, ENeonPose::Listen);
				}
			});
		}
	}

	virtual void OnCleanUp() override
	{
		StopAiming();
		if (Target.IsValid())
		{
			Target->OnHit.RemoveAll(this);
		}
		Target = nullptr;
		Car = nullptr;
		Director = nullptr;
		Guest = nullptr;
		Guards.Reset();
		Vans.Reset();
		VansSent = 0;
		Photo = 0;
		bCrowdLooksUp = false;
	}

#if !UE_BUILD_SHIPPING
	virtual void SkipStage() override
	{
		switch (Stage)
		{
		case Photos:
			PlayNoticed();
			break;
		case Hunt:
			Nerve = 0;
			break;
		case TakeDrive:
			PlayTakeDrive();
			break;
		default:
			Next();
			break;
		}
	}
#endif

private:
	/** Where the silver car stops */
	FVector GetMeeting() const { return FindCarStop(GetPlace(TEXT("UnderTheRailway")).GetLocation()); }
	/** The middle of the big screens above the crossing */
	FVector GetScreens() const { return GetPlace(TEXT("Crossing")).GetLocation() + FVector(2700, -800, 2200); }

	void NeedCar(const FVector& Near)
	{
		ANeonVehicle* Mine = GetPlayerCar();
		if (Mine && !Mine->IsWrecked())
		{
			return;
		}
		if (!Car.IsValid() || Car->IsWrecked() || FVector::Dist2D(Car->GetActorLocation(), Near) > 5000)
		{
			FTransform Where;
			if (FindParking(Near, Where))
			{
				Car = SpawnCar(TEXT("Kitsune"), Where);
			}
		}
	}

	void SpawnTarget(const FTransform& Where)
	{
		if (!Target.IsValid())
		{
			Target = SpawnCar(TEXT("Kitsune"), Where, &Silver);
			if (Target.IsValid())
			{
				Target->SetLights(true, false);
				Target->SetDriverVisible(true);
				Target->OnHit.AddRaw(this, &FNeonTailLights::OnTargetHit);
			}
		}
	}

	UNeonDriver* GetDriver() const { return Target.IsValid() ? UNeonDriver::Attach(Target.Get()) : nullptr; }

	// ---- In front of the tower ----

	FTransform GetTargetStart() const
	{
		const FVector Stop = FindCarStop(GetPlace(TEXT("TowerPlaza")).GetLocation());
		float Along = 0;
		const int32 Lane = City().FindLane(Stop, Along);
		FVector Direction = FVector::ForwardVector;
		const FVector At = Lane == INDEX_NONE ? Stop : City().GetLanePoint(Lane, Along, &Direction);
		return FTransform(Direction.Rotation(), At + FVector(0, 0, 25));
	}

	void EnterWait()
	{
		SetMusic(ENeonMusic::Tension, 0.1f);
		const FTransform Start = GetTargetStart();
		SpawnTarget(Start);
		const FVector Feet = GetPlayerPlace();
		const FVector There = Start.GetLocation();
		const FVector Ahead = Start.GetUnitAxis(EAxis::X);
		const FVector ToCar = (There - Feet).GetSafeNormal2D();
		TArray<FNeonShot> Shots;
		Shots.Add(Film(There - Ahead * 900 + FVector(0, 0, 70), There - Ahead * 560 + FVector(0, 0, 95), There + FVector(0, 0, 80), There + FVector(0, 0, 70), {{Tomoe, TEXT("There. Silver car, no plates. He thinks rules are weather.")}}, 3.5f, 50, 42));
		Shots.Add(Film(Feet + ToCar * 190 + FVector(0, 0, 160), Feet + ToCar * 165 + FVector(0, 0, 158), Feet + FVector(0, 0, 150), Feet + FVector(0, 0, 150), {{Aki, TEXT("To him they are.")}}, 2, 42, 40));
		Shots.Add(Film(Feet - ToCar * 170 + FVector(40, 40, 185), Feet - ToCar * 200 + FVector(40, 40, 190), There + FVector(0, 0, 100), There + FVector(0, 0, 100), {{Ren, TEXT("Every night at this hour he drives alone. I want to know where.")}, {Tomoe, TEXT("Follow him. Not too close, not too far. Like a good memory.")}}, 3, 50, 46));
		PlayScene(MoveTemp(Shots), [this]
		{
			Hud().ShowTitle(TEXT("TAIL LIGHTS"), TEXT("Mission 3"), 5);
			Next();
		});
	}

	// ---- Not too close, not too far ----

	void EnterFollow()
	{
		const FTransform Start = GetTargetStart();
		SpawnTarget(Start);
		SetPolice(false);
		// The player sits in a car some way behind.
		FTransform Behind;
		if (!GetPlayerCar() && FindLanePlace(Start.GetLocation(), 2800, 6000, false, Behind))
		{
			if (Car.IsValid())
			{
				Remove(Car.Get());
			}
			Car = SpawnCar(TEXT("Kitsune"), Behind);
		}
		PutIntoCar(Car.Get());
		Noticed = 0;
		LostSeconds = 0;
		TailStep = 0;
		StillSeconds = 0;
		SetMusic(ENeonMusic::Tension, 0.3f);
		SetObjective(TEXT("Follow the silver car. Keep your distance"));
		SetMarker(TEXT("Goal"), ENeonMarker::Goal, Target.Get(), TEXT("Kurokawa"));
		After(2, [this] { SendTarget(); });
		// The story on the way. It pauses by itself while Tomoe has something urgent to say.
		After(9, [this] { Talk({{Ren, TEXT("The files go back four years. First they sold faces. Every camera, every face.")}, {Aki, TEXT("To whom?")}, {Ren, TEXT("Anybody with a budget. Shops. Landlords. The police.")}}); });
		After(29, [this] { Talk({{Tomoe, TEXT("My face too?")}, {Ren, TEXT("You're filed under difficult.")}, {Tomoe, TEXT("Finally, some recognition.")}}); });
		After(47, [this] { Talk({{Ren, TEXT("Then somebody noticed that people buy more when it rains.")}, {Ren, TEXT("Thirty-one percent more, if they walk below a screen.")}, {Aki, TEXT("So he ordered rain.")}}); });
		After(68, [this] { Talk({{Ren, TEXT("Silver salt, from the tower roof, every night at three. I built the pumps.")}, {Aki, TEXT("You?")}, {Ren, TEXT("I thought it was for farmers. I want to say that once, out loud.")}, {Tomoe, TEXT("Noted. Eyes on the road, Moran.")}}); });
		After(98, [this] { Talk({{Ren, TEXT("There's flood money too. The low streets go under, he buys them dry.")}, {Tomoe, TEXT("My sister lived in the low streets.")}, {Aki, TEXT("Then let's ruin his evening.")}}); });
	}

	/** Sends the silver car to its next corner. */
	void SendTarget()
	{
		if (UNeonDriver* Driver = GetDriver())
		{
			Driver->bMayReset = true;
			const bool bLast = TailStep >= UE_ARRAY_COUNT(TailWay);
			Driver->DriveTo(bLast ? GetMeeting() : FindCarStop(GetSpot(TailWay[TailStep].X, TailWay[TailStep].Y)), Settings().FollowSpeed, true);
		}
	}

	void TickFollow(float DeltaTime)
	{
		if (!Target.IsValid())
		{
			Next(); // It can't be missing, but then the meeting still takes place.
			return;
		}
		UNeonDriver* Driver = GetDriver();
		const FVector There = Target->GetActorLocation();
		const bool bLast = TailStep >= UE_ARRAY_COUNT(TailWay);
		if (StageSeconds > 3 && Driver)
		{
			// The next order comes before the car reaches the corner, so that it never stops there.
			if (!bLast && (Driver->HasArrived() || (Driver->GetWayLeft() > 0 && Driver->GetWayLeft() < 3500) || FVector::Dist2D(There, FindCarStop(GetSpot(TailWay[TailStep].X, TailWay[TailStep].Y))) < 2500))
			{
				++TailStep;
				SendTarget();
			}
			else if (bLast && (Driver->HasArrived() || (FVector::Dist2D(There, GetMeeting()) < 1200 && Target->GetSpeed() < 6)))
			{
				Next();
				return;
			}
			// Stuck behind something that never moves
			StillSeconds = Target->GetSpeed() < 3 ? StillSeconds + DeltaTime : 0;
			if (StillSeconds > 24)
			{
				StillSeconds = 10;
				if (UNeonTraffic* Traffic = UNeonTraffic::Get(World))
				{
					Traffic->ClearAround(There + Target->GetActorForwardVector() * 900, 700);
				}
				SendTarget();
			}
		}

		const double Distance = FVector::Dist2D(There, GetPlayerPlace());
		const float Near = Settings().FollowNear;
		if (Distance < Near)
		{
			// Waiting behind him at a red light is what everybody does.
			const float Calm = Target->GetSpeed() < 8 && Distance > 900 ? 0.35f : 1;
			Noticed += DeltaTime * Calm * FMath::Lerp(0.05f, 0.24f, static_cast<float>(1 - Distance / Near));
			TalkOnce(TEXT("Close"), {{Tomoe, TEXT("You could read his mail from there. Drop back.")}}, true);
		}
		else
		{
			Noticed = FMath::Max(0.0f, Noticed - DeltaTime * 0.07f);
		}
		if (Distance > Settings().FollowFar)
		{
			LostSeconds += DeltaTime;
			TalkOnce(TEXT("Far"), {{Tomoe, TEXT("He's a dot. Dots get away.")}}, true);
			SetObjective(TEXT("Get closer to the silver car!"));
			if (LostSeconds > (StageSeconds < 25 ? 25 : 11))
			{
				Fail(TEXT("You lost the silver car."));
				return;
			}
		}
		else
		{
			LostSeconds = 0;
			SetObjective(Distance < Near ? TEXT("Too close! Drop back") : TEXT("Follow the silver car. Keep your distance"));
		}
		if (Target->GetSpeed() < 3 && Distance < 7000 && StageSeconds > 20)
		{
			TalkOnce(TEXT("Lights"), {{Tomoe, TEXT("He stops at red lights. A man without hobbies.")}});
		}
		Hud().SetBar(TEXT("Noticed"), Noticed, Noticed > 0.6f ? FLinearColor(1, 0.08f, 0.05f) : FLinearColor(1, 0.75f, 0.1f));
		SetMusic(ENeonMusic::Tension, 0.3f + FMath::Min(Noticed, 1.0f) * 0.7f);
		if (Noticed >= 1)
		{
			Fail(TEXT("Kurokawa noticed you."));
		}
		else if (Target->IsWrecked())
		{
			Fail(TEXT("He won't meet anybody in a wreck."));
		}
		else if (StageSeconds > 420)
		{
			// The city can block a street for minutes. Then the meeting starts without the rest of the drive.
			Target->PlaceAt(FTransform(Target->GetActorRotation(), GetMeeting() + FVector(0, 0, 25)));
			Next();
		}
	}

	void OnTargetHit(ANeonVehicle* Vehicle, AActor* Other, float Speed, const FVector& Where)
	{
		const bool bByPlayer = Other && (Other == GetPlayerCar() || Other == GetPlayer());
		if (Stage == Follow && bByPlayer && Speed > 6)
		{
			Noticed += 0.5f;
		}
		else if (Stage == Hunt && bByPlayer && StageSeconds > NextHit && Speed > 8)
		{
			NextHit = StageSeconds + 0.6f;
			Nerve -= FMath::Clamp(0.05f + Speed * 0.0032f, 0.05f, 0.26f);
			++Hits;
		}
	}

	// ---- Three photos ----

	void EnterPhotos(bool bFresh)
	{
		const FVector Meeting = GetMeeting();
		SetPolice(false);
		if (!Target.IsValid())
		{
			float Along = 0;
			FVector Direction = FVector::ForwardVector;
			const int32 Lane = City().FindLane(Meeting, Along);
			if (Lane != INDEX_NONE)
			{
				City().GetLanePoint(Lane, Along, &Direction);
			}
			SpawnTarget(FTransform(Direction.Rotation(), Meeting + FVector(0, 0, 25)));
		}
		if (UNeonDriver* Driver = GetDriver())
		{
			Driver->Stop();
		}
		if (Target.IsValid())
		{
			Target->SetDriverVisible(false);
		}
		if (bFresh)
		{
			NeedCar(GetPlayerPlace());
		}
		// They talk on the sidewalk next to the car.
		const FVector Side = FindSidewalk(Meeting, 120);
		const FVector Along = Target.IsValid() ? Target->GetActorForwardVector() : FVector::ForwardVector;
		Director = SpawnPerson(KurokawaLook, Side - Along * 75, Along.Rotation().Yaw);
		Guest = SpawnPerson(GuestLook, Side + Along * 75, Along.Rotation().Yaw + 180);
		SetPose(Director.Get(), ENeonPose::Talk);
		SetPose(Guest.Get(), ENeonPose::Listen);
		Guards.Reset();
		for (int32 Number = 0; Number < 2; ++Number)
		{
			const FVector From = FindSidewalk(Side + Along * (Number ? 700 : -700), 80);
			if (UNeonGuard* Guard = SpawnGuard(GuardLook, From, Along.Rotation().Yaw + Number * 180, true))
			{
				Guard->Patrol({From, FindSidewalk(Side + Along * (Number ? 2300 : -2300), 80)}, 36, Number * 9);
				Guard->OnAlarm = [this] { Fail(TEXT("They saw the camera.")); };
				Guards.Add(Guard);
			}
		}
		Photo = 0;
		Hud().SetBar(FString(), -1);
		SetMusic(ENeonMusic::Tension, 0.4f);
		Talk({{Tomoe, TEXT("He's stopping under the railway. Nobody parks there for the view.")}, {Aki, TEXT("Somebody's waiting for him.")}, {Ren, TEXT("I need three photos. His face, his guest, and what changes hands.")}}, true);
		ShowPhotoTask();
	}

	void ShowPhotoTask()
	{
		static const TCHAR* const Tasks[] = {TEXT("Photograph Kurokawa. Hold F or the right mouse button to aim"), TEXT("Photograph his guest"), TEXT("Photograph the envelope, both in one picture")};
		SetObjective(Tasks[FMath::Min(Photo, PhotoCount - 1)]);
		const AActor* Who = Photo == 1 ? Guest.Get() : Director.Get();
		if (Who)
		{
			SetMarker(TEXT("Goal"), ENeonMarker::Goal, Who, Photo == 1 ? TEXT("Guest") : TEXT("Kurokawa"));
		}
		else
		{
			MoveGoal(GetMeeting());
		}
	}

	bool IsAimKeyDown() const
	{
		const APlayerController* Controller = World->GetFirstPlayerController();
		return Controller && (Controller->IsInputKeyDown(EKeys::F) || Controller->IsInputKeyDown(EKeys::RightMouseButton) || Controller->IsInputKeyDown(EKeys::Gamepad_LeftTrigger));
	}

	bool IsShotKeyPressed() const
	{
		const APlayerController* Controller = World->GetFirstPlayerController();
		return Controller && (Controller->WasInputKeyJustPressed(EKeys::LeftMouseButton) || Controller->WasInputKeyJustPressed(EKeys::E) || Controller->WasInputKeyJustPressed(EKeys::Gamepad_RightTrigger));
	}

	void StartAiming()
	{
		if (Finder.IsValid())
		{
			return;
		}
		Finder = World->SpawnActor<ANeonViewfinder>();
		Keep(Finder.Get());
		if (APlayerController* Controller = World->GetFirstPlayerController())
		{
			Controller->SetViewTarget(Finder.Get());
		}
		if (UGameViewportClient* Viewport = World->GetGameViewport())
		{
			SAssignNew(Frame, SNeonViewfinder);
			Viewport->AddViewportWidgetContent(Frame.ToSharedRef(), 5);
		}
	}

	void StopAiming()
	{
		if (Frame.IsValid())
		{
			if (UGameViewportClient* Viewport = World ? World->GetGameViewport() : nullptr)
			{
				Viewport->RemoveViewportWidgetContent(Frame.ToSharedRef());
			}
			Frame.Reset();
		}
		if (Finder.IsValid())
		{
			APlayerController* Controller = World->GetFirstPlayerController();
			if (Controller && Controller->GetViewTarget() == Finder.Get() && GetPlayer())
			{
				Controller->SetViewTarget(GetPlayer());
			}
			Remove(Finder.Get());
		}
		Finder = nullptr;
	}

	/** Whether this person is in the picture. The text says what's wrong. */
	bool IsInPicture(const AActor* Person, double Angle, FString& OutProblem) const
	{
		if (!Person)
		{
			return true;
		}
		const FVector Eye = GetPlayer()->GetPawnViewLocation();
		const FVector Look = World->GetFirstPlayerController()->GetControlRotation().Vector();
		const FVector Way = Person->GetActorLocation() + FVector(0, 0, 150) - Eye;
		const double Distance = Way.Size();
		if ((Look | (Way / Distance)) < FMath::Cos(FMath::DegreesToRadians(Angle)))
		{
			OutProblem = TEXT("NOT IN THE FRAME");
			return false;
		}
		if (Distance > PhotoFar)
		{
			OutProblem = TEXT("TOO FAR AWAY");
			return false;
		}
		if (Distance < PhotoNear)
		{
			OutProblem = TEXT("TOO CLOSE");
			return false;
		}
		FCollisionQueryParams Ignore(SCENE_QUERY_STAT(NeonPhoto), false, Person);
		Ignore.AddIgnoredActor(GetPlayer());
		FCollisionObjectQueryParams Solid(ECC_WorldStatic);
		Solid.AddObjectTypesToQuery(ECC_WorldDynamic);
		Solid.AddObjectTypesToQuery(ECC_Vehicle);
		if (World->LineTraceTestByObjectType(Eye, Eye + Way, Solid, Ignore))
		{
			OutProblem = TEXT("SOMETHING IS IN THE WAY");
			return false;
		}
		return true;
	}

	bool CanShoot(FString& OutProblem) const
	{
		if (Photo == 0)
		{
			return IsInPicture(Director.Get(), PhotoAngle, OutProblem);
		}
		if (Photo == 1)
		{
			return IsInPicture(Guest.Get(), PhotoAngle, OutProblem);
		}
		return IsInPicture(Director.Get(), 11, OutProblem) && IsInPicture(Guest.Get(), 11, OutProblem);
	}

	void TickPhotos(float DeltaTime)
	{
		float Suspicion = 0;
		for (int32 Number = 0; Number < Guards.Num(); ++Number)
		{
			const UNeonGuard* Guard = Guards[Number].Get();
			if (Guard)
			{
				Suspicion = FMath::Max(Suspicion, Guard->GetSuspicion());
				SetMarker(FName(TEXT("Guard"), Number + 1), ENeonMarker::Enemy, Guard->GetPerson());
			}
		}
		Hud().SetBar(TEXT("Noticed"), Suspicion > 0.03f ? Suspicion : -1);
		if (Director.IsValid() && (GetPlayerCar() ? FVector::Dist2D(Director->GetActorLocation(), GetPlayerPlace()) < 900 : FVector::Dist2D(Director->GetActorLocation(), GetPlayerPlace()) < 450))
		{
			Fail(TEXT("He saw your face."));
			return;
		}
		// Hands move all the time, so the third photo never needs luck.
		if (StageSeconds > NextGesture)
		{
			NextGesture = StageSeconds + 5;
			PlayGesture(Director.Get(), TEXT("Take"));
			PlayGesture(Guest.Get(), TEXT("Take"));
		}

		const bool bAim = IsAimKeyDown() && !GetPlayer()->IsDriving() && !GetPlayer()->IsBusy();
		if (bAim)
		{
			StartAiming();
		}
		else
		{
			StopAiming();
		}
		if (GetPlayer()->IsDriving())
		{
			SetObjective(TEXT("Get out and find a hidden place with a view"));
		}
		else
		{
			ShowPhotoTask();
		}
		if (Finder.IsValid())
		{
			FString Problem;
			const bool bReady = CanShoot(Problem);
			Hud().SetPrompt(bReady ? TEXT("Take the photo") : FString());
			if (Frame.IsValid())
			{
				Frame->bReady = bReady;
				Frame->Text = bReady ? TEXT("READY") : Problem;
				Frame->Flash = FMath::Max(0.0f, Frame->Flash - DeltaTime * 4);
			}
			if (IsShotKeyPressed())
			{
				Shoot(bReady);
			}
		}
		else if (StageSeconds > 25 && !GetPlayer()->IsDriving())
		{
			TalkOnce(TEXT("Aim"), {{Tomoe, TEXT("Your phone is the camera. Hold F, or the right mouse button. Then click.")}});
		}
		KeepNear(GetMeeting(), 14000, DeltaTime, TEXT("Go back to the railway"), TEXT("The meeting ended without you."));
	}

	void Shoot(bool bReady)
	{
		PlaySound(TEXT("Accept"));
		if (Frame.IsValid())
		{
			Frame->Flash = 0.8f;
		}
		if (!bReady)
		{
			return;
		}
		++Photo;
		switch (Photo)
		{
		case 1:
			Talk({{Ren, TEXT("That's him. Smiling. Keep that one for the screens.")}}, true);
			break;
		case 2:
			Talk({{Ren, TEXT("That's Isurugi. The police commissioner.")}, {Tomoe, TEXT("That explains my parking tickets.")}}, true);
			break;
		default:
			PlayNoticed();
			break;
		}
	}

	void PlayNoticed()
	{
		StopAiming();
		ClearGoal();
		Hud().SetBar(FString(), -1);
		const FVector There = Director.IsValid() ? Director->GetActorLocation() : GetMeeting();
		const FVector Feet = GetPlayerPlace();
		const FVector ToPlayer = (Feet - There).GetSafeNormal2D();
		TArray<FNeonShot> Shots;
		Shots.Add(Film(Feet + FVector(0, 0, 190) + ToPlayer * 120, Feet + FVector(0, 0, 175), There + FVector(0, 0, 130), There + FVector(0, 0, 130), {{Ren, TEXT("An envelope. How old-fashioned.")}, {Tomoe, TEXT("The net remembers. Paper doesn't. Cameras do.")}}, 3, 40, 30));
		Shots.Add(Film(There + ToPlayer * 260 + FVector(0, 0, 160), There + ToPlayer * 215 + FVector(0, 0, 156), There + FVector(0, 0, 152), There + FVector(0, 0, 152), {{Kurokawa, TEXT("Who's there? Stop that courier!")}}, 2.4f, 42, 38));
		Shots.Last().OnStart = [this, Feet]
		{
			for (ANeonPedestrian* Person : {Director.Get(), Guest.Get()})
			{
				if (Person)
				{
					Person->Face(Feet);
					SetPose(Person, ENeonPose::Angry);
				}
			}
		};
		PlayScene(MoveTemp(Shots), [this] { Next(); });
	}

	// ---- He runs ----

	void EnterHunt(bool bFresh)
	{
		SetPolice(false);
		Remove(Director.Get());
		Remove(Guest.Get());
		for (const TWeakObjectPtr<UNeonGuard>& Guard : Guards)
		{
			if (Guard.IsValid())
			{
				Remove(Guard->GetPerson());
			}
		}
		for (int32 Number = 0; Number < 2; ++Number)
		{
			RemoveMarker(FName(TEXT("Guard"), Number + 1));
		}
		Guards.Reset();

		const FVector Meeting = GetMeeting();
		if (!Target.IsValid())
		{
			float Along = 0;
			FVector Direction = FVector::ForwardVector;
			const int32 Lane = City().FindLane(Meeting, Along);
			if (Lane != INDEX_NONE)
			{
				City().GetLanePoint(Lane, Along, &Direction);
			}
			SpawnTarget(FTransform(Direction.Rotation(), Meeting + FVector(0, 0, 25)));
		}
		// A cut in the film: Aki already sits in the car behind him.
		FTransform Behind;
		if (Target.IsValid() && !GetPlayerCar() && FindLanePlace(Target->GetActorLocation(), 2500, 5500, false, Behind))
		{
			if (Car.IsValid() && !Car->IsWrecked())
			{
				Car->PlaceAt(Behind);
			}
			else
			{
				Car = SpawnCar(TEXT("Kitsune"), Behind);
			}
			PutIntoCar(Car.Get());
			Hud().Fade(1, 0);
			Hud().Fade(0, 0.5f);
		}
		if (Target.IsValid())
		{
			Target->Repair();
			Target->SetDriverVisible(true);
		}
		Nerve = 1;
		Hits = 0;
		NextHit = 0;
		LostSeconds = 0;
		Vans.Reset();
		Vans.SetNum(2);
		VansSent = 0;
		NextVan = 18;
		SetMusic(ENeonMusic::Chase, 0.8f);
		SetObjective(TEXT("Stop the silver car. Ram it or box it in"));
		SetMarker(TEXT("Goal"), ENeonMarker::Goal, Target.Get(), TEXT("Kurokawa"));
		After(1.2f, [this]
		{
			if (UNeonDriver* Driver = GetDriver())
			{
				Driver->bMayReset = true;
				Driver->Flee(GetPlayerCar() ? static_cast<AActor*>(GetPlayerCar()) : GetPlayer(), Settings().FleeSkill);
			}
		});
		Talk({{Tomoe, TEXT("He's running. Ram him, box him in, I don't care. We need that drive.")}}, true);
	}

	void TickHunt(float DeltaTime)
	{
		if (!Target.IsValid())
		{
			Fail(TEXT("Kurokawa got away."));
			return;
		}
		UNeonDriver* Driver = GetDriver();
		AActor* Me = GetPlayerCar() ? static_cast<AActor*>(GetPlayerCar()) : GetPlayer();
		if (StageSeconds > 2 && Driver && Driver->GetOther() != Me)
		{
			Driver->Flee(Me, Settings().FleeSkill);
		}
		const double Distance = FVector::Dist2D(Target->GetActorLocation(), GetPlayerPlace());
		// Boxed in: he stands and the player is right there.
		if (StageSeconds > 6 && Target->GetSpeed() < 10 && Distance < 900)
		{
			Nerve -= DeltaTime * 0.11f;
		}
		Nerve = FMath::Min(Nerve, Target->IsWrecked() ? 0 : FMath::GetMappedRangeValueClamped(FVector2D(0.1, 0.7), FVector2D(0.1, 1), Target->GetHealth()));
		Hud().SetBar(TEXT("Kurokawa's car"), FMath::Max(Nerve, 0.0f), FLinearColor(0.75f, 0.8f, 0.9f));
		if (Nerve < 0.6f)
		{
			TalkOnce(TEXT("Bumper"), {{Aki, TEXT("His back bumper just retired.")}});
		}
		if (Nerve < 0.25f)
		{
			TalkOnce(TEXT("One"), {{Tomoe, TEXT("One more. Make it a good one.")}});
		}
		if (Nerve <= 0)
		{
			Next();
			return;
		}

		if (VansSent < Vans.Num() && StageSeconds > NextVan)
		{
			NextVan = StageSeconds + 1;
			if (StartHunter(Vans[VansSent], TEXT("Hako"), Black, Settings().FleeVanSkill, 6000))
			{
				SetMarker(FName(TEXT("Van"), VansSent), ENeonMarker::Enemy, Vans[VansSent].Car.Get());
				TalkOnce(TEXT("Vans"), {{Tomoe, TEXT("Two vans joining. His idea of friendship.")}});
				++VansSent;
				NextVan = StageSeconds + 22;
			}
		}
		for (int32 Index = 0; Index < Vans.Num(); ++Index)
		{
			if (TickHunter(Vans[Index], DeltaTime, 16000, 7) != 0)
			{
				RemoveMarker(FName(TEXT("Van"), Index));
			}
		}

		LostSeconds = Distance > 22000 ? LostSeconds + DeltaTime : 0;
		if (LostSeconds > 3)
		{
			SetObjective(TEXT("He's getting away!"));
		}
		else
		{
			SetObjective(TEXT("Stop the silver car. Ram it or box it in"));
		}
		if (LostSeconds > 14 || StageSeconds > 300)
		{
			Fail(TEXT("Kurokawa got away."));
		}
	}

	// ---- The key drive ----

	void RemoveVans()
	{
		for (int32 Index = 0; Index < Vans.Num(); ++Index)
		{
			RemoveMarker(FName(TEXT("Van"), Index));
			if (Vans[Index].Car.IsValid() && Vans[Index].Car != GetPlayerCar())
			{
				Remove(Vans[Index].Car.Get());
			}
		}
		Vans.Reset();
	}

	void EnterTakeDrive(bool bFresh)
	{
		SetPolice(false);
		Hud().SetBar(FString(), -1);
		RemoveVans();
		if (!Target.IsValid())
		{
			FTransform Where;
			if (FindParking(GetPlayerPlace(), Where))
			{
				SpawnTarget(Where);
			}
		}
		if (UNeonDriver* Driver = GetDriver())
		{
			Driver->Stop();
		}
		if (Target.IsValid())
		{
			Target->SetDriverVisible(false);
			CrashPlace = Target->GetActorTransform();
		}
		if (bFresh)
		{
			NeedCar(GetPlayerPlace());
		}
		const FTransform Where = CrashPlace;
		const FVector Aside = FTransform(FRotator(0, Where.Rotator().Yaw, 0)).GetUnitAxis(EAxis::Y);
		const FVector Feet = PutOnGround(Where.GetLocation() + Aside * 210);
		Director = SpawnPerson(KurokawaLook, Feet, Aside.Rotation().Yaw);
		SetPose(Director.Get(), ENeonPose::Angry);
		SetMusic(ENeonMusic::Tension, 0.5f);
		SetGoal(TEXT("Get out and take the key drive"), Feet, TEXT("Kurokawa"));
		if (Director.IsValid())
		{
			SetMarker(TEXT("Goal"), ENeonMarker::Goal, Director.Get(), TEXT("Kurokawa"));
		}
		FNeonInteraction Use;
		Use.Prompt = TEXT("Take the key drive");
		Use.At = Feet;
		Use.Actor = Director.Get();
		Use.Radius = 260;
		AddUse(TEXT("Drive"), Use, [this] { PlayTakeDrive(); });
	}

	void TickTakeDrive(float DeltaTime)
	{
		if (Director.IsValid())
		{
			Director->Face(GetPlayerPlace());
			if (Director->IsDown() && StageSeconds > 2)
			{
				// Lying on the ground he can't stop anybody from taking it.
				TalkOnce(TEXT("Down"), {{Tomoe, TEXT("He's having a rest. The drive is in his coat.")}});
			}
		}
		KeepNear(CrashPlace.GetLocation(), 9000, DeltaTime, TEXT("Go back to Kurokawa"), TEXT("Kurokawa walked away with the drive."));
	}

	void PlayTakeDrive()
	{
		RemoveUse(TEXT("Drive"));
		ClearGoal();
		if (GetPlayerCar())
		{
			GetPlayer()->LeaveVehicle(true);
		}
		const FVector HisFeet = Director.IsValid() ? Director->GetActorLocation() : PutOnGround(CrashPlace.GetLocation() + FVector(0, 210, 0));
		const FVector Away = Target.IsValid() ? (HisFeet - Target->GetActorLocation()).GetSafeNormal2D() : FVector::ForwardVector;
		const FVector AkiFeet = PutOnGround(HisFeet + Away * 140);
		GetPlayer()->MoveTo(FTransform((HisFeet - AkiFeet).Rotation(), AkiFeet));
		if (Director.IsValid())
		{
			Director->Face(AkiFeet);
		}
		TArray<FNeonShot> Shots = FilmTalk(AkiFeet, HisFeet,
			{{Kurokawa, TEXT("Do you know who I am?")}, {Aki, TEXT("You're the weather. Give me the drive.")}, {Kurokawa, TEXT("Nobody will believe you.")}, {Aki, TEXT("They don't have to. They only have to look up.")}});
		Shots[1].OnStart = [this] { GetPlayer()->PlayMove(TEXT("Take")); };
		PlayScene(MoveTemp(Shots), [this] { Next(); });
	}

	// ---- A hundred seconds ----

	void EnterRace(bool bFresh)
	{
		if (bFresh)
		{
			NeedCar(GetPlayerPlace());
		}
		const FVector Box = GetPlace(TEXT("ControlBox")).GetLocation();
		SpawnControlBox();
		SetPolice(true);
		if (UNeonPolice* Police = UNeonPolice::Get(World))
		{
			Police->SetWanted(3);
		}
		SetMusic(ENeonMusic::Finale, 0.8f);
		SetGoal(TEXT("Get to the control box at the crossing"), Box, TEXT("Control box"));
		// He can crash anywhere. From the far end of the city the way is longer.
		Hud().StartTimer(FMath::Max(Settings().RaceSeconds, 40 + MeasureDrive(GetPlayerPlace(), Box) / 900));
		Talk({{Ren, TEXT("The signal box at the crossing runs all the screens. Plug in the drive.")}, {Tomoe, TEXT("A hundred seconds until he locks everything. And the whole police. No pressure.")}, {Tomoe, TEXT("That was a lie. Pressure.")}}, true);
		FNeonInteraction Use;
		Use.Prompt = TEXT("Plug in the key drive");
		Use.At = Box + FVector(0, 0, 90);
		Use.Radius = 230;
		Use.HoldSeconds = 3;
		Use.OnStart = [this] { GetPlayer()->PlayMove(TEXT("Work")); };
		AddUse(TEXT("ControlBox"), Use, [this] { Next(); });
	}

	void SpawnControlBox()
	{
		if (!BoxProp.IsValid())
		{
			BoxProp = SpawnProp(TEXT("/Game/City/Props/SM_utility_box_01.SM_utility_box_01"), GetPlace(TEXT("ControlBox")));
		}
	}

	void TickRace(float DeltaTime)
	{
		const float Left = Hud().GetTimer();
		if (Left <= 0)
		{
			Fail(TEXT("He locked the screens."));
			return;
		}
		if (Left < 25)
		{
			TalkOnce(TEXT("Left"), {{Ren, TEXT("Twenty-five seconds. Now would be good.")}}, true);
		}
		SetMusic(ENeonMusic::Finale, FMath::GetMappedRangeValueClamped(FVector2D(60, 10), FVector2D(0.7, 1), Left));
		if (GetPlayerCar() && IsNear(GetPlace(TEXT("ControlBox")).GetLocation(), 1500))
		{
			SetObjective(TEXT("Get out and run to the control box"));
		}
		else
		{
			SetObjective(TEXT("Get to the control box at the crossing"));
		}
	}

	// ---- Look up ----

	void EnterFinale()
	{
		SpawnControlBox();
		Hud().StopTimer();
		ClearGoal();
		RemoveUse(TEXT("ControlBox"));
		if (UNeonPolice* Police = UNeonPolice::Get(World))
		{
			Police->SetWanted(0);
		}
		SetPolice(false);
		SetMusic(ENeonMusic::Finale, 1);

		const FVector Middle = GetPlace(TEXT("Crossing")).GetLocation();
		const FVector Screens = GetScreens();
		const FVector ToScreens = (Screens - Middle).GetSafeNormal2D();
		const FVector Side = FVector::CrossProduct(FVector::UpVector, ToScreens);
		const FVector Feet = GetPlayerPlace();
		TArray<FNeonShot> Shots;
		// Aki pulls the switch
		Shots.Add(FilmAround(Feet, GetPlayer()->GetActorRotation().Yaw + 140, GetPlayer()->GetActorRotation().Yaw + 120, 260, 165, {}, 1.6f));
		Shots.Add(Film(Middle - ToScreens * 1500 + FVector(0, 0, 180), Middle - ToScreens * 900 + FVector(0, 0, 210), Screens, Screens + FVector(0, 0, 100), {{Kurokawa, TEXT("People buy when it rains. So let it rain.")}}, 4.5f, 62, 56));
		Shots.Last().OnStart = [this]
		{
			bCrowdLooksUp = true;
			if (ANeonWeather* Weather = ANeonWeather::Get(World))
			{
				Weather->SetBroadcast(true);
			}
			PlaySound(TEXT("Glitch1"));
		};
		Shots.Add(Film(Middle + ToScreens * 700 + Side * 500 + FVector(0, 0, 170), Middle + ToScreens * 300 + Side * 900 + FVector(0, 0, 190), Middle - ToScreens * 600 + FVector(0, 0, 150), Middle - ToScreens * 500 + FVector(0, 0, 150), {{TEXT("Voice in the crowd"), TEXT("Is that... is that our street?")}, {TEXT("Another voice"), TEXT("He ordered this?")}}, 4, 48, 44));
		Shots.Add(Film(Middle - ToScreens * 2600 + FVector(0, 0, 500), Middle - ToScreens * 1200 + Side * 1500 + FVector(0, 0, 1100), Screens, Screens, {{Ren, TEXT("It's out. Nobody can put that back in the box.")}}, 5, 64, 60));
		Shots.Last().OnStart = [this]
		{
			if (ANeonWeather* Weather = ANeonWeather::Get(World))
			{
				Weather->SetRain(0);
			}
		};
		Shots.Add(FilmAround(Feet, GetPlayer()->GetActorRotation().Yaw + 160, GetPlayer()->GetActorRotation().Yaw + 190, 230, 120, {{Tomoe, TEXT("Moran. Look up.")}, {Aki, TEXT("What am I looking at?")}, {Tomoe, TEXT("Nothing. No rain. Nothing at all.")}, {Aki, TEXT("Forty days.")}}));
		// The long flight over the crossing
		Shots.Add(Film(Middle - ToScreens * 1000 + Side * 1800 + FVector(0, 0, 700), Middle - ToScreens * 5200 - Side * 2600 + FVector(0, 0, 5200), Middle + FVector(0, 0, 300), Middle + ToScreens * 2500 + FVector(0, 0, 1200), {{Tomoe, TEXT("Take the night off.")}, {Tomoe, TEXT("Kidding. I've got a parcel for the east side.")}}, 13, 64, 70));
		Shots.Last().OnStart = [this] { Hud().ShowTitle(TEXT("AMAGIRI"), TEXT("The rain stopped at 3:12 a.m."), 9, FLinearColor(0.1f, 0.95f, 0.85f)); };
		PlayScene(MoveTemp(Shots), [this] { Complete(); });
	}

	TWeakObjectPtr<ANeonVehicle> Target;
	TWeakObjectPtr<ANeonVehicle> Car;
	TWeakObjectPtr<ANeonPedestrian> Director;
	TWeakObjectPtr<ANeonPedestrian> Guest;
	TWeakObjectPtr<AActor> BoxProp;
	TArray<TWeakObjectPtr<UNeonGuard>> Guards;

	// Following
	float Noticed = 0;
	float LostSeconds = 0;
	float StillSeconds = 0;
	int32 TailStep = 0;

	// Photos
	int32 Photo = 0;
	float NextGesture = 0;
	TWeakObjectPtr<ANeonViewfinder> Finder;
	TSharedPtr<SNeonViewfinder> Frame;

	// Chase
	/** 1 fresh, 0 he gives up */
	float Nerve = 1;
	int32 Hits = 0;
	float NextHit = 0;
	TArray<FNeonHunter> Vans;
	int32 VansSent = 0;
	float NextVan = 0;
	/** Where he had to stop. Checkpoints start there. */
	FTransform CrashPlace = FTransform::Identity;

	bool bCrowdLooksUp = false;
};

TSharedRef<FNeonMission> MakeTailLightsMission()
{
	return MakeShared<FNeonTailLights>();
}
