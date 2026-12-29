#include "Engine/World.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonCrowd.h"
#include "NeonDriver.h"
#include "NeonGuard.h"
#include "NeonMission.h"
#include "NeonMissionSettings.h"
#include "NeonPolice.h"
#include "NeonVehicle.h"

static const TCHAR* const Mio = TEXT("Mio");
static const TCHAR* const Tomoe = TEXT("Tomoe");
static const TCHAR* const Aki = TEXT("Aki");
static const TCHAR* const Ren = TEXT("Ren");
static const TCHAR* const Suit = TEXT("Man in black");
static const TCHAR* const Stranger = TEXT("Unknown number");

static const FName MioLook = TEXT("Female_Adult_02");
static const FName RenLook = TEXT("Male_Adult_18");
/** Women with other clothes under the same red umbrella. The first one is dressed in light colors too. */
static const FName DecoyLooks[] = {TEXT("Female_Adult_05"), TEXT("Female_Adult_09"), TEXT("Business_Female_01"), TEXT("Female_Adult_15")};
static const TCHAR* const DecoyLines[] = {
	TEXT("The package? Honey, I AM the package."),
	TEXT("My husband is right behind you."),
	TEXT("Free umbrella at the Sock Bank. You only need one sock."),
	TEXT("Nice try. I've got a whistle."),
};

/** Through the shopping street and the alleys behind it to the garage, in meters */
static const FVector2D EscapeWay[] = {{25.5, -23.5}, {48, -48}, {64, -66}, {93, -58}, {112, -51}, {130, -75}, {164, -67}, {205, -34}, {190, -3}, {199, 15}, {200, 33}, {285, 35}, {286, 54}, {266, 109}, {259, 139}, {250, 172}, {235, 213}};

/** Something Mio can see from where she walks */
struct FNeonLandmark
{
	double X;
	double Y;
	double Radius;
	const TCHAR* Text;
};
static const FNeonLandmark Landmarks[] = {
	{-36, 5, 16, TEXT("The stone fox is looking at me.")},
	{-20, 26, 22, TEXT("People wait for people here. The station is right behind me.")},
	{28, -26, 17, TEXT("Smells like fried things here. The shopping street starts at my left.")},
	{34, -6, 20, TEXT("I'm under the big screen. It's watching too.")},
	{-6, -50, 15, TEXT("Just passed the fish sign. The tuna looks tired.")},
	{4, 52, 24, TEXT("A train just went over my head.")},
	{0, 0, 20, TEXT("In the middle of the crossing. Everybody walks, nobody looks.")},
};

/**
 * 1. Red Umbrella: find Mio among five red umbrellas, run from two men in suits, and bring the case to the tower
 * with vans on the bumper.
 */
class FNeonUmbrella final : public FNeonMission
{
	enum EStage
	{
		Call,
		Find,
		Run,
		TakeCar,
		Deliver,
		StageCount
	};

	struct FLady
	{
		TWeakObjectPtr<ANeonPedestrian> Person;
		/** Decoys stop now and then. Mio never does. */
		float RestUntil = 0;
		float NextGoal = 0;
	};

public:
	virtual FNeonMissionInfo Describe(const UObject* WorldContext) const override
	{
		FNeonMissionInfo Info;
		Info.Id = TEXT("RedUmbrella");
		Info.Title = TEXT("Red Umbrella");
		Info.Summary = TEXT("A case that must not go over the net, a woman without a name, and a crossing full of umbrellas.");
		Info.Prompt = TEXT("Answer the phone");
		Info.Start = UNeonMissions::FindPlace(WorldContext, TEXT("FoxFriend")).GetLocation();
		return Info;
	}
	virtual int32 GetStageCount() const override { return StageCount; }
	virtual int32 GetReward() const override { return Settings().UmbrellaReward; }
	virtual FString GetDownReason() const override { return Stage == Run || Stage == TakeCar ? TEXT("They took the case.") : TEXT("You didn't make it."); }

protected:
	virtual FTransform GetStagePlace(int32 ForStage) const override
	{
		switch (ForStage)
		{
		case Call:
		case Find:
			return GetPlace(TEXT("FoxFriend"));
		case Run:
			return GetPlace(TEXT("Handover"));
		default:
		{
			// Beside the car, not in it
			const FTransform Garage = GetPlace(TEXT("Garage"));
			return FTransform(Garage.GetRotation(), PutOnGround(Garage.TransformPosition(FVector(60, 330, 0))));
		}
		}
	}

	virtual void EnterStage(bool bFresh) override
	{
		switch (Stage)
		{
		case Call:
			EnterCall();
			break;
		case Find:
			EnterFind();
			break;
		case Run:
			EnterRun();
			break;
		case TakeCar:
			EnterTakeCar(bFresh);
			break;
		default:
			EnterDeliver();
			break;
		}
	}

	virtual void TickStage(float DeltaTime) override
	{
		switch (Stage)
		{
		case Find:
			TickFind(DeltaTime);
			break;
		case Run:
			TickRun(DeltaTime);
			break;
		case TakeCar:
			TickSuits(DeltaTime);
			if (Car.IsValid() && GetPlayerCar() == Car)
			{
				Next();
			}
			else if (Car.IsValid() && Car->IsWrecked())
			{
				Fail(TEXT("The Kitsune is scrap."));
			}
			KeepNear(GetPlace(TEXT("Garage")).GetLocation(), 9000, DeltaTime, TEXT("Go back to the garage"), TEXT("You walked away from the only car."));
			break;
		case Deliver:
			TickDeliver(DeltaTime);
			break;
		default:
			break;
		}
	}

	virtual void OnCleanUp() override
	{
		Ladies.Reset();
		Suits.Reset();
		Vans.Reset();
		Car = nullptr;
		RenPerson = nullptr;
		LadiesAsked = 0;
	}

#if !UE_BUILD_SHIPPING
	virtual void SkipStage() override
	{
		switch (Stage)
		{
		case Find:
			PlayHandover();
			break;
		case Run:
			GetPlayer()->MoveTo(GetStagePlace(TakeCar));
			break;
		case TakeCar:
			PutIntoCar(Car.Get());
			break;
		case Deliver:
			PlayEnd();
			break;
		default:
			Next();
			break;
		}
	}
#endif

private:
	// ---- The call at the fox statue ----

	void EnterCall()
	{
		SetMusic(ENeonMusic::Calm, 0.3f);
		const FVector Feet = GetPlayerPlace();
		const FTransform Fox = GetPlace(TEXT("FoxFriend"));
		const double Yaw = Fox.Rotator().Yaw;
		TArray<FNeonShot> Shots;
		// From high above the crossing down to somebody with a phone next to a fox
		const FVector Crossing = GetPlace(TEXT("Crossing")).GetLocation();
		Shots.Add(Film(Crossing + FVector(1200, -800, 1500), Feet + Fox.GetUnitAxis(EAxis::X) * 900 + FVector(0, 0, 420), Crossing + FVector(-900, 200, 0), Feet + FVector(0, 0, 130), {}, 4.5f, 62, 46));
		Shots.Last().OnStart = [this] { SetPose(GetPlayer(), ENeonPose::Phone); };
		Shots.Add(FilmAround(Feet, Yaw + 30, Yaw + 12, 210, 158, {{Tomoe, TEXT("Moran. Tell me you're dry.")}, {Aki, TEXT("I'm standing next to a stone fox. We're both soaked.")}}));
		Shots.Add(FilmAround(Feet, Yaw - 62, Yaw - 48, 260, 120, {{Tomoe, TEXT("Good. The client only trusts wet people.")}, {Aki, TEXT("What is it this time?")}}));
		Shots.Add(FilmAround(Feet, Yaw + 14, Yaw + 4, 170, 156, {{Tomoe, TEXT("A case. Hand to hand. Nothing over the net, not even her name.")}, {Aki, TEXT("Then how do I find her?")}}));
		Shots.Add(Film(Feet - Fox.GetUnitAxis(EAxis::X) * 190 + Fox.GetUnitAxis(EAxis::Y) * 80 + FVector(0, 0, 178), Feet - Fox.GetUnitAxis(EAxis::X) * 230 + Fox.GetUnitAxis(EAxis::Y) * 60 + FVector(0, 0, 240), Feet + Fox.GetUnitAxis(EAxis::X) * 900 + FVector(0, 0, 150), Crossing + FVector(0, 0, 100), {{Tomoe, TEXT("Red umbrella. How many can there be?")}}, 3));
		Shots.Last().OnStart = [this] { SetPose(GetPlayer(), ENeonPose::Stand); };
		PlayScene(MoveTemp(Shots), [this] { Next(); });
	}

	// ---- Five red umbrellas ----

	void EnterFind()
	{
		const FVector Middle = GetPlace(TEXT("Crossing")).GetLocation();
		Corners.Reset();
		for (const FNeonWalkNode& Node : City().GetWalkNodes())
		{
			if (FVector::Dist2D(Node.At, Middle) < 6500 && FMath::Abs(Node.At.Z - Middle.Z) < 500)
			{
				Corners.Add(Node.At);
			}
		}
		const int32 Red = FindUmbrella(TEXT("Red"));
		Ladies.Reset();
		for (int32 Index = 0; Index < 1 + UE_ARRAY_COUNT(DecoyLooks); ++Index)
		{
			// Mio starts on the far side, so that nobody finds her in the first second.
			FVector From = Middle;
			double Best = -1;
			for (int32 Try = 0; Try < 12 && Corners.Num() > 0; ++Try)
			{
				const FVector& Corner = Corners[FMath::RandHelper(Corners.Num())];
				const double Distance = FVector::Dist2D(Corner, GetPlayerPlace());
				if (Distance > 2000 && (Best < 0 || (Index == 0 && Distance > Best)))
				{
					Best = Distance;
					From = Corner;
				}
			}
			ANeonPedestrian* Person = SpawnPerson(Index == 0 ? MioLook : DecoyLooks[Index - 1], From, FMath::FRand() * 360);
			if (!Person)
			{
				continue;
			}
			Give(Person, ENeonThing::Umbrella, Red);
			SetPose(Person, ENeonPose::Umbrella);
			FLady& Lady = Ladies.AddDefaulted_GetRef();
			Lady.Person = Person;
			FNeonInteraction Use;
			Use.Prompt = TEXT("Ask about the case");
			Use.Actor = Person;
			Use.Radius = 230;
			AddUse(FName(TEXT("Lady"), Index), Use, [this, Index] { Ask(Index); });
		}
		LadiesAsked = 0;
		NextClue = 14;
		LastLandmark = INDEX_NONE;
		SetMusic(ENeonMusic::Calm, 0.6f);
		Hud().ShowTitle(TEXT("RED UMBRELLA"), TEXT("Mission 1"), 5);
		SetGoal(TEXT("Find the woman with the red umbrella and the white jacket"), Middle, FString(), 6500);
		Talk({{Aki, TEXT("Tomoe. I see five.")}, {Tomoe, TEXT("Huh. Must be a sale.")}, {Tomoe, TEXT("Her phone is whispering. Watch the bar. Full bar, right woman.")}});
		After(9, [this] { SendText(TEXT("White jacket. I don't stand still.")); });
	}

	void SendText(const TCHAR* Text)
	{
		PlaySound(TEXT("Message"));
		Hud().Say(Stranger, Text);
	}

	void Ask(int32 Index)
	{
		if (Index == 0)
		{
			PlayHandover();
			return;
		}
		RemoveUse(FName(TEXT("Lady"), Index));
		ANeonPedestrian* Person = Ladies.IsValidIndex(Index) ? Ladies[Index].Person.Get() : nullptr;
		if (Person)
		{
			Person->StopWalking();
			Person->Face(GetPlayerPlace());
			PlayGesture(Person, TEXT("Shrug"));
			Ladies[Index].RestUntil = StageSeconds + 4;
			Ladies[Index].NextGoal = 0;
		}
		Hud().SilenceAll();
		Hud().Say(TEXT("Woman"), DecoyLines[(Index - 1) % UE_ARRAY_COUNT(DecoyLines)]);
		++LadiesAsked;
		if (LadiesAsked == 1)
		{
			Talk({{Tomoe, TEXT("That's not her. That's a woman with a bad evening.")}});
		}
		else if (LadiesAsked == 3)
		{
			Talk({{Tomoe, TEXT("People are starting to look at you. Kurokawa's cameras too.")}});
		}
	}

	void TickFind(float DeltaTime)
	{
		for (int32 Index = 0; Index < Ladies.Num(); ++Index)
		{
			FLady& Lady = Ladies[Index];
			ANeonPedestrian* Person = Lady.Person.Get();
			if (!Person || Corners.Num() == 0)
			{
				continue;
			}
			if (Index == 0 && Person->IsDown())
			{
				Fail(TEXT("The contact got hurt."));
				return;
			}
			const bool bArrived = Person->HasArrived() && StageSeconds > Lady.NextGoal - 40;
			if (Index > 0 && bArrived && Lady.RestUntil < StageSeconds && FMath::FRand() < 0.5f && StageSeconds > 5)
			{
				Lady.RestUntil = StageSeconds + FMath::FRandRange(5.0f, 11.0f);
			}
			if (StageSeconds > Lady.RestUntil && (bArrived || StageSeconds > Lady.NextGoal))
			{
				// Not a corner next door, otherwise she only turns on the spot
				FVector Goal = Corners[FMath::RandHelper(Corners.Num())];
				for (int32 Try = 0; Try < 8 && FVector::Dist2D(Goal, Person->GetActorLocation()) < 2500; ++Try)
				{
					Goal = Corners[FMath::RandHelper(Corners.Num())];
				}
				Person->WalkTo(Goal, Index == 0 ? 135 : 118);
				Lady.NextGoal = StageSeconds + 45;
			}
		}

		const ANeonPedestrian* Contact = Ladies.Num() > 0 ? Ladies[0].Person.Get() : nullptr;
		if (!Contact)
		{
			return;
		}
		const FVector There = Contact->GetActorLocation();
		const double Distance = FVector::Dist2D(There, GetPlayerPlace());
		// The signal trembles, so that the bar is a hint and not a compass.
		const float Signal = FMath::Pow(1 - FMath::Clamp((Distance - 300) / 6000, 0.0, 1.0), 1.6) + FMath::Sin(StageSeconds * 7) * 0.012f;
		Hud().SetBar(TEXT("Signal"), FMath::Clamp(Signal, 0.03f, 1.0f), FLinearColor(1, 0.12f, 0.2f));
		if (Distance < 700)
		{
			TalkOnce(TEXT("Near"), {{Tomoe, TEXT("The bar is full. She's right next to you. Be polite.")}});
		}

		if (StageSeconds > NextClue && !Hud().IsTalking())
		{
			NextClue = StageSeconds + 21;
			int32 Seen = INDEX_NONE;
			for (int32 Index = 0; Index < UE_ARRAY_COUNT(Landmarks) && Seen == INDEX_NONE; ++Index)
			{
				if (FVector::Dist2D(There, FVector(Landmarks[Index].X * 100, Landmarks[Index].Y * 100, 0)) < Landmarks[Index].Radius * 100)
				{
					Seen = Index;
				}
			}
			if (Seen != INDEX_NONE && Seen != LastLandmark)
			{
				LastLandmark = Seen;
				SendText(Landmarks[Seen].Text);
			}
			else
			{
				static const TCHAR* const Hints[] = {TEXT("I walk against the crowd. Old habit."), TEXT("You're looking at the wrong umbrella. I can feel it."), TEXT("I can't keep walking in circles.")};
				SendText(Hints[FMath::RandHelper(UE_ARRAY_COUNT(Hints))]);
			}
		}

		// After two minutes the map helps a little, later a lot.
		if (StageSeconds > 120)
		{
			TalkOnce(TEXT("Help"), {{Tomoe, TEXT("I've narrowed it down. It's on your map. You're welcome.")}});
			if (StageSeconds > NextCircle)
			{
				NextCircle = StageSeconds + 4;
				const float Radius = StageSeconds > 190 ? 1100 : 2400;
				MoveGoal(There + FVector(FMath::FRandRange(-0.4f, 0.4f), FMath::FRandRange(-0.4f, 0.4f), 0) * Radius, FString(), Radius);
			}
		}
		else
		{
			NextCircle = 0;
		}

		const float Left = Settings().FindSeconds - StageSeconds;
		if (Left < 60 && Hud().GetTimer() < 0)
		{
			Hud().StartTimer(Left);
			SendText(TEXT("One more minute, then I'm gone."));
		}
		if (Left <= 0)
		{
			Fail(TEXT("The contact is gone."));
			return;
		}
		KeepNear(GetPlace(TEXT("Crossing")).GetLocation(), 11000, DeltaTime, TEXT("Go back to the crossing"), TEXT("You left the crossing."));
	}

	// ---- The case ----

	void PlayHandover()
	{
		Hud().SetBar(FString(), -1);
		Hud().StopTimer();
		ClearGoal();
		for (int32 Index = 0; Index < Ladies.Num(); ++Index)
		{
			RemoveUse(FName(TEXT("Lady"), Index));
		}
		// A quiet corner instead of the middle of the road
		const FTransform Corner = GetPlace(TEXT("Handover"));
		const FVector Place = Corner.GetLocation();
		const FVector Ahead = Corner.GetUnitAxis(EAxis::X);
		GetPlayer()->MoveTo(Corner);
		FVector MioFeet = PutOnGround(Place + Ahead * 130);
		ANeonPedestrian* Contact = Ladies.Num() > 0 ? Ladies[0].Person.Get() : nullptr;
		if (Contact)
		{
			Remove(Contact);
		}
		Contact = SpawnPerson(MioLook, MioFeet, Corner.Rotator().Yaw + 180);
		Give(Contact, ENeonThing::Umbrella, FindUmbrella(TEXT("Red")));
		SetPose(Contact, ENeonPose::Umbrella);

		Hud().Fade(1, 0);
		Hud().Fade(0, 0.8f);
		SetMusic(ENeonMusic::Tension, 0.2f);
		TArray<FNeonShot> Shots = FilmTalk(Place, MioFeet,
			{{Mio, TEXT("Moran? You look like your voice mail.")}, {Aki, TEXT("You look like four other women.")}, {Mio, TEXT("That was the plan. My brother is Ren Sakaki. Remember the name.")},
				{Aki, TEXT("What's in the case?")}, {Mio, TEXT("The end of somebody's career. Keep it dry.")}, {Aki, TEXT("It has rained for forty days.")}});
		Shots[4].OnStart = [this, Person = TWeakObjectPtr<ANeonPedestrian>(Contact)]
		{
			PlayGesture(Person.Get(), TEXT("Take"));
			GetPlayer()->PlayMove(TEXT("Take"));
		};
		// Behind Aki two men in black come through the crowd.
		const FVector Behind = PutOnGround(Place - Ahead * 1500);
		const FVector Aside = Corner.GetUnitAxis(EAxis::Y);
		FNeonShot& Danger = Shots.Add_GetRef(Film(Place + Ahead * 210 + Aside * 70 + FVector(0, 0, 175), Place + Ahead * 170 + Aside * 50 + FVector(0, 0, 172), Behind + FVector(0, 0, 130), Behind + FVector(0, 0, 130), {{Mio, TEXT("Then run between the drops. Two suits, behind you. Go!")}}, 3, 44, 30));
		Danger.OnStart = [this, Behind, Aside, Place]
		{
			SpawnSuits(Behind, Aside, (Place - Behind).Rotation().Yaw);
			for (UNeonGuard* Guard : GetSuits())
			{
				Guard->GetPerson()->WalkTo(Place, 150);
			}
		};
		PlayScene(MoveTemp(Shots), [this, Person = TWeakObjectPtr<ANeonPedestrian>(Contact)]
		{
			if (Person.IsValid())
			{
				Person->WalkTo(GetPlace(TEXT("StationSquare")).GetLocation(), 160);
			}
			Next();
		});
	}

	void SpawnSuits(const FVector& Place, const FVector& Aside, double Yaw)
	{
		static const FName Looks[] = {TEXT("Business_Male_01"), TEXT("Business_Male_03")};
		Suits.Reset();
		for (int32 Index = 0; Index < 2; ++Index)
		{
			if (UNeonGuard* Guard = SpawnGuard(Looks[Index], Place + Aside * (Index * 170 - 85), Yaw, false))
			{
				Guard->Blow = 0.17f;
				Guard->GiveUpSeconds = BIG_NUMBER;
				Suits.Add(Guard);
			}
		}
	}

	TArray<UNeonGuard*> GetSuits() const
	{
		TArray<UNeonGuard*> Found;
		for (const TWeakObjectPtr<UNeonGuard>& Guard : Suits)
		{
			if (Guard.IsValid())
			{
				Found.Add(Guard.Get());
			}
		}
		return Found;
	}

	// ---- On foot, with two men behind ----

	FVector GetWaypoint(int32 Index) const { return GetSpot(EscapeWay[Index].X, EscapeWay[Index].Y); }

	void SpawnCarInGarage()
	{
		if (!Car.IsValid())
		{
			const FTransform Garage = GetPlace(TEXT("Garage"));
			Car = SpawnCar(TEXT("Kitsune"), FTransform(Garage.GetRotation(), Garage.GetLocation() + FVector(0, 0, 25)));
		}
	}

	void EnterRun()
	{
		SetPolice(false);
		SetMusic(ENeonMusic::Chase, 0.4f);
		SpawnCarInGarage();
		Waypoint = 0;
		ShownWaypoint = INDEX_NONE;
		if (GetSuits().Num() == 0)
		{
			const FTransform Corner = GetPlace(TEXT("Handover"));
			SpawnSuits(PutOnGround(Corner.TransformPosition(FVector(-1700, 0, 0))), Corner.GetUnitAxis(EAxis::Y), Corner.Rotator().Yaw);
		}
		// A head start for the player, who first has to understand where to go
		After(1.2f, [this]
		{
			for (UNeonGuard* Guard : GetSuits())
			{
				Guard->Hunt();
			}
			Hud().Say(Suit, TEXT("Stop! It's only a conversation!"));
			Hud().Say(Aki, TEXT("That's what the last one said."));
		});
		After(9, [this] { Talk({{Tomoe, TEXT("Shopping street, now. Suits hate crowds.")}}); });
		SetObjective(TEXT("Run! Get to the garage"));
	}

	void TickRun(float DeltaTime)
	{
		// Whoever knows a better way may take it: every later point counts too.
		for (int32 Index = UE_ARRAY_COUNT(EscapeWay) - 1; Index >= Waypoint; --Index)
		{
			if (IsNear(GetWaypoint(Index), 1000))
			{
				Waypoint = Index + 1;
			}
		}
		const FVector Garage = GetPlace(TEXT("Garage")).GetLocation();
		if (Waypoint >= UE_ARRAY_COUNT(EscapeWay) || IsNear(Garage, 3500))
		{
			Next();
			return;
		}
		if (Waypoint != ShownWaypoint)
		{
			ShownWaypoint = Waypoint;
			MoveGoal(GetWaypoint(Waypoint));
			switch (Waypoint)
			{
			case 3:
				TalkOnce(TEXT("Alley"), {{Tomoe, TEXT("Right, into the alley. Mind the bins.")}});
				break;
			case 6:
				TalkOnce(TEXT("Breath"), {{Tomoe, TEXT("If you're out of breath, think of your hourly rate.")}});
				break;
			case 9:
				TalkOnce(TEXT("Garage"), {{Tomoe, TEXT("There's a garage in the east. A red car. You'll like it.")}});
				break;
			case 13:
				TalkOnce(TEXT("Keys"), {{Tomoe, TEXT("The Kitsune is yours for tonight. The keys are in it. So is my last ticket.")}});
				break;
			default:
				break;
			}
		}
		TickSuits(DeltaTime);
		KeepNear(GetWaypoint(Waypoint), 24000, DeltaTime, TEXT("Follow the marker to the garage"), TEXT("You ran away from the job, too."), 20);
	}

	void TickSuits(float DeltaTime)
	{
		const bool bInCar = GetPlayerCar() != nullptr;
		const double Speed = GetPlayer()->GetMovement().Size2D();
		double Nearest = BIG_NUMBER;
		for (TWeakObjectPtr<UNeonGuard>& Weak : Suits)
		{
			UNeonGuard* Guard = Weak.Get();
			if (!Guard || Guard->GetMode() != ENeonGuardMode::Hunt)
			{
				continue;
			}
			const double Distance = Guard->GetDistanceToPlayer();
			Nearest = FMath::Min(Nearest, Distance);
			// They never give up, but they leave air to breathe.
			const float Fast = Settings().SuitSpeedFast;
			const float Normal = Settings().SuitSpeed;
			Guard->RunSpeed = Distance > 2200 || Speed < 250 ? Fast : Distance < 500 ? Normal * 0.92f : Normal;
			if (Distance > 5500 && !bInCar && StageSeconds > NextReturn)
			{
				NextReturn = StageSeconds + 3;
				BringBack(Weak);
			}
		}
		SetMusic(ENeonMusic::Chase, FMath::GetMappedRangeValueClamped(FVector2D(600, 3500), FVector2D(1, 0.35), Nearest));
	}

	/** Somebody who fell far behind shows up again on the player's own way, around a corner. */
	void BringBack(TWeakObjectPtr<UNeonGuard>& Weak)
	{
		const TArray<FVector>& Trail = UNeonMissions::Get(World)->GetTrail();
		UNeonRoads* Roads = UNeonRoads::Get(World);
		double Way = 0;
		for (int32 Index = Trail.Num() - 1; Index > 0; --Index)
		{
			Way += FVector::Dist(Trail[Index], Trail[Index - 1]);
			if (Way > 2800 && Roads && !Roads->IsInView(Trail[Index - 1] + FVector(0, 0, 100)))
			{
				ANeonPedestrian* Old = Weak->GetPerson();
				const FName Look = &Weak == &Suits[0] ? TEXT("Business_Male_01") : TEXT("Business_Male_03");
				Remove(Old);
				Weak = SpawnGuard(Look, Trail[Index - 1], (Trail[Index] - Trail[Index - 1]).Rotation().Yaw, false);
				if (Weak.IsValid())
				{
					Weak->Blow = 0.17f;
					Weak->GiveUpSeconds = BIG_NUMBER;
					Weak->Hunt();
				}
				return;
			}
		}
	}

	// ---- The Kitsune GT ----

	void EnterTakeCar(bool bFresh)
	{
		SetPolice(false);
		SpawnCarInGarage();
		NextReturn = 0;
		SetGoal(TEXT("Get into the Kitsune GT"), GetPlace(TEXT("Garage")).GetLocation(), TEXT("Kitsune GT"));
		if (Car.IsValid())
		{
			SetMarker(TEXT("Goal"), ENeonMarker::Goal, Car.Get(), TEXT("Kitsune GT"));
		}
		if (bFresh)
		{
			SetMusic(ENeonMusic::Chase, 0.5f);
			Talk({{Tomoe, TEXT("The Kitsune is yours for tonight. The keys are in it. So is my last ticket.")}});
			After(5, [this]
			{
				const FTransform Garage = GetPlace(TEXT("Garage"));
				const FVector From = FindSidewalk(Garage.TransformPosition(FVector(1500, -4500, 0)), 100);
				SpawnSuits(From, Garage.GetUnitAxis(EAxis::X), (Garage.GetLocation() - From).Rotation().Yaw);
				for (UNeonGuard* Guard : GetSuits())
				{
					Guard->Hunt();
				}
			});
		}
	}

	void EnterDeliver()
	{
		SetPolice(false);
		SpawnCarInGarage();
		PutIntoCar(Car.Get());
		for (UNeonGuard* Guard : GetSuits())
		{
			Guard->Rest();
			Guard->GetPerson()->StopWalking();
			SetPose(Guard->GetPerson(), ENeonPose::Angry);
		}
		After(25, [this]
		{
			for (UNeonGuard* Guard : GetSuits())
			{
				Remove(Guard->GetPerson());
			}
		});

		Plaza = FindCarStop(GetPlace(TEXT("TowerPlaza")).GetLocation());
		const FVector RenFeet = FindSidewalk(GetPlace(TEXT("TowerPlaza")).GetLocation(), 100);
		RenPerson = SpawnPerson(RenLook, RenFeet, (Plaza - RenFeet).Rotation().Yaw);
		Give(RenPerson.Get(), ENeonThing::Umbrella, FindUmbrella(TEXT("Black")));
		SetPose(RenPerson.Get(), ENeonPose::Umbrella);

		Vans.Reset();
		Vans.SetNum(2);
		VansSent = 0;
		NextVan = 7;
		SetMusic(ENeonMusic::Chase, 0.4f);
		SetGoal(TEXT("Bring the case to Kurokawa Tower"), Plaza, TEXT("Kurokawa Tower"));
		TimeLeft = Settings().DeliverBase + MeasureDrive(GetPlayerPlace(), Plaza) / Settings().DeliverSpeed;
		Hud().StartTimer(TimeLeft);
		Talk({{Tomoe, TEXT("Kurokawa Tower. Side entrance on the plaza. The man there is called Ren.")}, {Tomoe, TEXT("I bought you four minutes without police. Don't ask what it cost.")}}, true);
	}

	void TickDeliver(float DeltaTime)
	{
		if (!Car.IsValid() || Car->IsWrecked())
		{
			Fail(TEXT("The Kitsune is scrap. So is the case."));
			return;
		}
		const bool bInside = GetPlayerCar() == Car;
		SetObjective(bInside ? TEXT("Bring the case to Kurokawa Tower") : TEXT("Get back into the Kitsune. The case is in it."));
		if (bInside)
		{
			MoveGoal(Plaza, TEXT("Kurokawa Tower"));
		}
		else
		{
			SetMarker(TEXT("Goal"), ENeonMarker::Goal, Car.Get(), TEXT("Kitsune GT"));
		}
		KeepNear(Car->GetActorLocation(), 9000, DeltaTime, TEXT("Go back to the Kitsune"), TEXT("You left the case behind."));

		TickVans(DeltaTime);
		bool bHunted = false;
		for (const FNeonHunter& Van : Vans)
		{
			bHunted |= Van.Car.IsValid() && !Van.bBeaten && FVector::Dist2D(Van.Car->GetActorLocation(), GetPlayerPlace()) < 6500;
		}
		SetMusic(ENeonMusic::Chase, bHunted ? 0.9f : 0.35f);

		const bool bThere = bInside && IsNear(Plaza, 1400);
		if (bThere && bHunted)
		{
			// Nobody loses the mission while waiting at the door.
			Hud().StartTimer(TimeLeft);
			TalkOnce(TEXT("Tail"), {{Tomoe, TEXT("Not with them on your tail. Lose them first.")}}, true);
			SetObjective(TEXT("Shake off the van first"));
			return;
		}
		TimeLeft = Hud().GetTimer();
		if (bThere && Car->GetSpeed() < 15)
		{
			PlayEnd();
			return;
		}
		if (TimeLeft < 45)
		{
			TalkOnce(TEXT("Time"), {{Tomoe, TEXT("Forty-five seconds. Ren isn't the waiting kind.")}});
		}
		if (Car->GetHealth() < 0.4f)
		{
			TalkOnce(TEXT("Damage"), {{Tomoe, TEXT("The car sounds like a kitchen falling down stairs. Careful.")}});
		}
		if (TimeLeft <= 0)
		{
			Fail(TEXT("Ren couldn't wait any longer."));
		}
	}

	void TickVans(float DeltaTime)
	{
		static const FLinearColor Black(0.004f, 0.004f, 0.005f);
		if (VansSent < Vans.Num() && StageSeconds > NextVan)
		{
			NextVan = StageSeconds + 1;
			if (StartHunter(Vans[VansSent], TEXT("Hako"), Black, Settings().VanSkill, 6000))
			{
				SetMarker(FName(TEXT("Van"), VansSent), ENeonMarker::Enemy, Vans[VansSent].Car.Get());
				if (VansSent == 0)
				{
					TalkOnce(TEXT("Van1"), {{Tomoe, TEXT("Black van behind you. It's not delivering anything.")}, {Aki, TEXT("Neither am I, if this goes on.")}});
				}
				else
				{
					TalkOnce(TEXT("Van2"), {{Tomoe, TEXT("A second one. You're popular.")}});
				}
				++VansSent;
				NextVan = StageSeconds + 50;
			}
		}
		for (int32 Index = 0; Index < Vans.Num(); ++Index)
		{
			const int32 Result = TickHunter(Vans[Index], DeltaTime, 13000, 5);
			if (Result == 0)
			{
				continue;
			}
			RemoveMarker(FName(TEXT("Van"), Index));
			NextVan = FMath::Min(NextVan, StageSeconds + 8);
			if (Result == 2)
			{
				Talk({{Tomoe, TEXT("That was a rental. I hope.")}});
			}
			else
			{
				TalkOnce(TEXT("Lost"), {{Tomoe, TEXT("He's gone. Breathe out. Not for long.")}});
			}
		}
	}

	void PlayEnd()
	{
		Hud().StopTimer();
		ClearGoal();
		for (int32 Index = 0; Index < Vans.Num(); ++Index)
		{
			RemoveMarker(FName(TEXT("Van"), Index));
			if (Vans[Index].Car.IsValid() && !Vans[Index].bBeaten)
			{
				Remove(Vans[Index].Car.Get());
			}
		}
		if (GetPlayerCar())
		{
			GetPlayer()->LeaveVehicle(true);
		}
		const FVector RenFeet = RenPerson.IsValid() ? RenPerson->GetActorLocation() : FindSidewalk(GetPlace(TEXT("TowerPlaza")).GetLocation(), 100);
		const FVector ToCar = (Plaza - RenFeet).GetSafeNormal2D();
		const FVector AkiFeet = PutOnGround(RenFeet + ToCar * 150);
		GetPlayer()->MoveTo(FTransform((-ToCar).Rotation(), AkiFeet));
		if (RenPerson.IsValid())
		{
			RenPerson->Face(AkiFeet);
		}
		Hud().Fade(1, 0);
		Hud().Fade(0, 0.8f);
		SetMusic(ENeonMusic::Calm, 0.4f);
		TArray<FNeonShot> Shots = FilmTalk(AkiFeet, RenFeet,
			{{Ren, TEXT("You're late.")}, {Aki, TEXT("I'm wet, chased and dented. Late is the good news.")}, {Ren, TEXT("With this I can open every door in that tower.")}, {Ren, TEXT("The cameras. The screens. The clouds.")},
				{Aki, TEXT("The clouds?")}, {Ren, TEXT("Next time. Eat something first. Ramen. Tomorrow night.")}});
		// Up along the tower into the rain
		const FVector Back = AkiFeet + ToCar * 900 + FVector(0, 0, 160);
		Shots.Add(Film(Back, Back + ToCar * 500 + FVector(0, 0, 420), RenFeet + FVector(0, 0, 140), RenFeet - ToCar * 1500 + FVector(0, 0, 3200), {{Tomoe, TEXT("Money's in. Keep the car, the owner moved to a dry country.")}}, 5, 60, 70));
		PlayScene(MoveTemp(Shots), [this]
		{
			if (Car.IsValid())
			{
				Car->Repair();
				Release(Car.Get());
				UNeonMissions::Get(World)->SetOwnCar(Car.Get());
			}
			Complete();
		});
	}

	TArray<FLady> Ladies;
	TArray<FVector> Corners;
	int32 LadiesAsked = 0;
	int32 LastLandmark = INDEX_NONE;
	float NextClue = 0;
	float NextCircle = 0;

	TArray<TWeakObjectPtr<UNeonGuard>> Suits;
	int32 Waypoint = 0;
	int32 ShownWaypoint = INDEX_NONE;
	float NextReturn = 0;

	TWeakObjectPtr<ANeonVehicle> Car;
	TWeakObjectPtr<ANeonPedestrian> RenPerson;
	FVector Plaza = FVector::ZeroVector;
	TArray<FNeonHunter> Vans;
	int32 VansSent = 0;
	float NextVan = 0;
	float TimeLeft = 0;
};

TSharedRef<FNeonMission> MakeUmbrellaMission()
{
	return MakeShared<FNeonUmbrella>();
}
