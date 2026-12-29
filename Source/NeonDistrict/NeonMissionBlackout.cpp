#include "Components/PointLightComponent.h"
#include "Engine/World.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonCrowd.h"
#include "NeonGuard.h"
#include "NeonMission.h"
#include "NeonMissionSettings.h"
#include "NeonPolice.h"
#include "NeonVehicle.h"
#include "NeonWeather.h"

static const TCHAR* const Tomoe = TEXT("Tomoe");
static const TCHAR* const Aki = TEXT("Aki");
static const TCHAR* const Ren = TEXT("Ren");

static const FName RenLook = TEXT("Male_Adult_18");
static const FName GuardLook = TEXT("Security_Male_01");

static constexpr int32 BoxCount = 3;
static const TCHAR* const BoxPlaces[BoxCount] = {TEXT("PowerBox1"), TEXT("PowerBox2"), TEXT("PowerBox3")};
static constexpr int32 GuardsAtBox[BoxCount] = {3, 2, 2};
/** The one with the quiet way through the alley behind it */
static constexpr int32 QuietBox = 1;

/** One round of a guard. All guards of a box leave it at the same time, which opens a window for the player. */
static constexpr float RoundSeconds = 42;

/** People who light their phones when the city goes dark */
static constexpr int32 PhoneLights = 14;

/**
 * 2. Blackout: cut three power boxes under the eyes of guards, then copy the evidence in the dark city,
 * and get away when the lights come back.
 */
class FNeonBlackout final : public FNeonMission
{
	enum EStage
	{
		Meet,
		Box1,
		Box2,
		Box3,
		Dark,
		Upload,
		Escape,
		Home,
		StageCount
	};

	struct FBox
	{
		TWeakObjectPtr<AActor> Prop;
		TArray<TWeakObjectPtr<UNeonGuard>> Guards;
		bool bGuarded = false;
	};

public:
	virtual FNeonMissionInfo Describe(const UObject* WorldContext) const override
	{
		FNeonMissionInfo Info;
		Info.Id = TEXT("Blackout");
		Info.Title = TEXT("Blackout");
		Info.Summary = TEXT("Three boxes feed the district. Without them nobody watches, for as long as it takes to copy the truth.");
		Info.Prompt = TEXT("Sit down with Ren");
		Info.Start = UNeonMissions::FindPlace(WorldContext, TEXT("RamenBar")).GetLocation();
		return Info;
	}
	virtual int32 GetStageCount() const override { return StageCount; }
	virtual int32 GetReward() const override { return Settings().BlackoutReward; }
	virtual FString GetDownReason() const override { return Stage == Escape || Stage == Home ? TEXT("You didn't make it home.") : TEXT("The guards got you."); }

protected:
	virtual FTransform GetStagePlace(int32 ForStage) const override
	{
		switch (ForStage)
		{
		case Meet:
		case Box1:
			return GetPlace(TEXT("RamenBar"));
		case Box2:
		case Box3:
		case Dark:
		{
			const FTransform Box = LastBox == INDEX_NONE ? GetPlace(TEXT("RamenBar")) : GetPlace(BoxPlaces[LastBox]);
			return FTransform(Box.GetRotation(), FindSidewalk(Box.GetLocation(), 100));
		}
		case Upload:
			return FTransform(GetPlace(TEXT("NetworkNode")).GetRotation(), FindSidewalk(GetNode() + FVector(-600, 400, 0), 100));
		default:
			return FTransform(GetPlace(TEXT("NetworkNode")).GetRotation(), FindSidewalk(GetNode(), 100));
		}
	}

	virtual void EnterStage(bool bFresh) override
	{
		if (Stage == Meet)
		{
			Cut = 0;
			LastBox = INDEX_NONE;
			EnterMeet();
		}
		else if (Stage <= Box3)
		{
			EnterBoxes(bFresh);
		}
		else if (Stage == Dark)
		{
			EnterDark(bFresh);
		}
		else if (Stage == Upload)
		{
			EnterUpload(bFresh);
		}
		else if (Stage == Escape)
		{
			EnterEscape();
		}
		else
		{
			EnterHome();
		}
	}

	virtual void TickStage(float DeltaTime) override
	{
		if (Stage >= Box1 && Stage <= Box3)
		{
			TickBoxes(DeltaTime);
		}
		else if (Stage == Dark)
		{
			TickDark(DeltaTime);
		}
		else if (Stage == Upload)
		{
			TickUpload(DeltaTime);
		}
		else if (Stage == Escape)
		{
			TickEscape(DeltaTime);
		}
		else if (Stage == Home)
		{
			TickHome(DeltaTime);
		}
	}

	virtual void TickAlways(float DeltaTime) override
	{
		if (bDark)
		{
			LightPhones(DeltaTime);
		}
		if (FlickerLeft > 0)
		{
			FlickerLeft -= DeltaTime;
			if (FlickerLeft <= 0 && !bDark)
			{
				SetCityPower(1, 0.5f);
			}
		}
	}

	virtual void OnCleanUp() override
	{
		DropPhones();
		for (FBox& Box : Boxes)
		{
			Box = FBox();
		}
		Searchers.Reset();
		Car = nullptr;
		RenPerson = nullptr;
		NodeProp = nullptr;
		bDark = false;
		bPlugged = false;
		FlickerLeft = 0;
		Copied = 0;
	}

#if !UE_BUILD_SHIPPING
	virtual void SkipStage() override
	{
		if (Stage >= Box1 && Stage <= Box3)
		{
			for (int32 Index = 0; Index < BoxCount; ++Index)
			{
				if (!IsCut(Index))
				{
					CutBox(Index);
					return;
				}
			}
		}
		if (Stage == Home)
		{
			PlayEnd();
			return;
		}
		if (Stage == Escape)
		{
			if (UNeonPolice* Police = UNeonPolice::Get(World))
			{
				Police->SetWanted(0);
			}
		}
		Next();
	}
#endif

private:
	bool IsCut(int32 Box) const { return (Cut & (1 << Box)) != 0; }
	int32 CountCut() const { return FMath::CountBits64(static_cast<uint64>(Cut)); }
	FVector GetNode() const { return GetPlace(TEXT("NetworkNode")).GetLocation(); }

	void SetCityPower(float Target, float Seconds) const
	{
		if (ANeonWeather* Weather = ANeonWeather::Get(World))
		{
			Weather->SetPower(Target, Seconds);
		}
		if (UNeonAudio* Audio = UNeonAudio::Get(World); Audio && Audio->HasPower() != (Target > 0.5f) && Target != 0.35f)
		{
			Audio->SetPower(Target > 0.5f);
		}
	}

	void ParkCar(const FVector& Near)
	{
		if (Car.IsValid() && !Car->IsWrecked() && FVector::Dist2D(Car->GetActorLocation(), Near) < 6000)
		{
			return;
		}
		FTransform Where;
		if (FindParking(Near, Where))
		{
			if (Car.IsValid() && Car != GetPlayerCar())
			{
				Remove(Car.Get());
			}
			Car = SpawnCar(TEXT("Kitsune"), Where);
		}
		SetMarker(TEXT("Car"), ENeonMarker::Vehicle, Car.Get(), TEXT("Kitsune GT"));
	}

	// ---- Ramen ----

	void EnterMeet()
	{
		SetMusic(ENeonMusic::Calm, 0.3f);
		const FTransform Bar = GetPlace(TEXT("RamenBar"));
		const FVector AkiFeet = Bar.GetLocation();
		const FVector RenFeet = PutOnGround(Bar.TransformPosition(FVector(135, 0, 0)));
		RenPerson = SpawnPerson(RenLook, RenFeet, Bar.Rotator().Yaw + 180);
		SetPose(RenPerson.Get(), ENeonPose::Talk);
		TArray<FNeonShot> Shots;
		const FVector Middle = (AkiFeet + RenFeet) / 2 + FVector(0, 0, 135);
		const FVector Aside = Bar.GetUnitAxis(EAxis::Y);
		Shots.Add(Film(Middle + Aside * 620 + FVector(0, 0, 160), Middle + Aside * 380 + FVector(0, 0, 20), Middle, Middle, {}, 3, 50, 44));
		Shots.Append(FilmTalk(AkiFeet, RenFeet,
			{{Ren, TEXT("Order the spicy one. It keeps people away.")}, {Aki, TEXT("What do you really do up there, Ren?")}, {Ren, TEXT("I used to build weather stations. Then he asked if they work backwards.")}, {Aki, TEXT("Kurokawa makes the rain?")},
				{Ren, TEXT("Forty days. People stay under the roofs, right below his screens.")}, {Ren, TEXT("The proof is on the inside network. Cameras guard it. Cameras need power.")}}));
		Shots.Add(Film(Middle + Aside * 330 + FVector(0, 0, 40), Middle + Aside * 270 + FVector(0, 0, 30), Middle, Middle, {{Tomoe, TEXT("Three boxes feed the district. You cut, he copies, I worry.")}}, 2.5f, 46, 44));
		Shots.Append(FilmTalk(AkiFeet, RenFeet, {{Aki, TEXT("And the guards?")}, {Ren, TEXT("Two or three at each box. They're paid by the hour. Use that.")}}));
		PlayScene(MoveTemp(Shots), [this]
		{
			Hud().ShowTitle(TEXT("BLACKOUT"), TEXT("Mission 2"), 5);
			Next();
		});
	}

	// ---- Three power boxes ----

	void EnterBoxes(bool bFresh)
	{
		// From the command line, the boxes before this stage count as cut.
		if (CountCut() != Stage - Box1)
		{
			Cut = (1 << (Stage - Box1)) - 1;
			LastBox = Stage - Box1 - 1;
		}
		static const TCHAR* const Shapes[] = {TEXT("/Game/City/Props/SM_PowerBox.SM_PowerBox"), TEXT("/Game/City/Props/SM_utility_box_01.SM_utility_box_01")};
		for (int32 Index = 0; Index < BoxCount; ++Index)
		{
			FBox& Box = Boxes[Index];
			const FTransform Place = GetPlace(BoxPlaces[Index]);
			for (const TCHAR* Shape : Shapes)
			{
				if (!Box.Prop.IsValid())
				{
					Box.Prop = SpawnProp(Shape, Place);
				}
			}
			if (!IsCut(Index))
			{
				FNeonInteraction Use;
				Use.Prompt = TEXT("Cut the power");
				Use.At = Place.GetLocation() + FVector(0, 0, 100);
				Use.Radius = 210;
				Use.HoldSeconds = Settings().CutSeconds;
				Use.OnStart = [this, At = Use.At]
				{
					PlaySound(TEXT("Wrench1"), At);
					GetPlayer()->PlayMove(TEXT("Work"));
				};
				AddUse(FName(TEXT("Box"), Index), Use, [this, Index] { CutBox(Index); });
			}
		}
		if (bFresh && !RenPerson.IsValid())
		{
			ParkCar(GetPlayerPlace());
		}
		else if (Stage == Box1)
		{
			ParkCar(GetPlayerPlace());
		}
		SetMusic(ENeonMusic::Tension, 0.2f);
		SetObjective(FString::Printf(TEXT("Cut the power boxes (%d of 3). Any order"), CountCut()));
		if (Stage == Box1)
		{
			Talk({{Tomoe, TEXT("Crouch and you're a shadow. Run and you're a parade.")}, {Tomoe, TEXT("If a flashlight finds you, leave the light. Then leave the place.")}});
		}
		else if (Stage == Box2)
		{
			Talk({{Ren, TEXT("One down. A karaoke bar just lost its best song.")}});
		}
		else
		{
			Talk({{Ren, TEXT("Two. The cameras run on batteries now. Barely.")}});
		}
	}

	/** A path along the sidewalk that starts near a place, without crosswalks. Paths with different numbers go different ways. */
	TArray<FVector> FindBeat(const FVector& From, double Length, int32 Number) const
	{
		const TArray<FNeonWalkNode>& Nodes = City().GetWalkNodes();
		const TArray<FNeonWalkEdge>& Edges = City().GetWalkEdges();
		TArray<TArray<int32>> Paths;
		TArray<TPair<TArray<int32>, double>> Open;
		const int32 Start = City().FindWalkNode(From, 3000);
		if (Start != INDEX_NONE)
		{
			Open.Emplace(TArray<int32>{Start}, 0.0);
		}
		for (int32 Round = 0; Open.Num() > 0 && Round < 400; ++Round)
		{
			const TPair<TArray<int32>, double> Path = Open.Pop();
			bool bEnd = true;
			for (const int32 EdgeIndex : Nodes[Path.Key.Last()].Edges)
			{
				const FNeonWalkEdge& Edge = Edges[EdgeIndex];
				const int32 To = Edge.A == Path.Key.Last() ? Edge.B : Edge.A;
				const double Longer = Path.Value + FVector::Dist2D(Nodes[Edge.A].At, Nodes[Edge.B].At);
				if (Edge.Signal == INDEX_NONE && !Path.Key.Contains(To) && Longer < Length)
				{
					bEnd = false;
					TPair<TArray<int32>, double>& More = Open.Add_GetRef(Path);
					More.Key.Add(To);
					More.Value = Longer;
				}
			}
			if (bEnd && Path.Value > Length * 0.35)
			{
				Paths.Add(Path.Key);
			}
		}
		// The first one is the longest straight line, each further one ends as far as possible from those before.
		TArray<FVector> Ends;
		TArray<FVector> Beat;
		for (int32 Turn = 0; Turn <= Number && Paths.Num() > 0; ++Turn)
		{
			int32 Best = 0;
			double BestScore = -1;
			for (int32 Index = 0; Index < Paths.Num(); ++Index)
			{
				const FVector End = Nodes[Paths[Index].Last()].At;
				double Score = FVector::Dist2D(End, From);
				for (const FVector& Other : Ends)
				{
					Score = FMath::Min(Score, FVector::Dist2D(End, Other));
				}
				if (Score > BestScore)
				{
					BestScore = Score;
					Best = Index;
				}
			}
			Ends.Add(Nodes[Paths[Best].Last()].At);
			Beat.Reset();
			for (const int32 Node : Paths[Best])
			{
				Beat.Add(PutOnGround(Nodes[Node].At));
			}
		}
		return Beat;
	}

	void PostGuards(int32 Index)
	{
		FBox& Box = Boxes[Index];
		Box.bGuarded = true;
		const FTransform Place = GetPlace(BoxPlaces[Index]);
		for (int32 Number = 0; Number < GuardsAtBox[Index]; ++Number)
		{
			TArray<FVector> Beat = FindBeat(Place.GetLocation(), 2600, Number);
			if (Beat.Num() < 2)
			{
				const FVector Side = Place.GetUnitAxis(EAxis::Y) * (Number % 2 ? 1 : -1);
				Beat = {PutOnGround(Place.GetLocation() + Side * 250 + Place.GetUnitAxis(EAxis::X) * 150), PutOnGround(Place.GetLocation() + Side * 1500 + Place.GetUnitAxis(EAxis::X) * 150)};
			}
			UNeonGuard* Guard = SpawnGuard(GuardLook, Beat[0], (Beat[1] - Beat[0]).Rotation().Yaw, true);
			if (!Guard)
			{
				continue;
			}
			// The third one keeps another rhythm, but never stands at the box for long.
			Guard->Patrol(Beat, RoundSeconds, Number < 2 ? 0 : RoundSeconds * 0.12f);
			Guard->RunSpeed = 430;
			Guard->Blow = 0.16f;
			Guard->OnAlarm = [this, Index, Guard] { RaiseAlarm(Index, *Guard); };
			Box.Guards.Add(Guard);
		}
	}

	void RaiseAlarm(int32 Index, const UNeonGuard& First)
	{
		PlaySound(TEXT("MusicHit"));
		for (const TWeakObjectPtr<UNeonGuard>& Guard : Boxes[Index].Guards)
		{
			if (Guard.IsValid() && Guard.Get() != &First && Guard->GetMode() != ENeonGuardMode::Hunt)
			{
				Guard->Search(GetPlayerPlace(), 330, 12);
			}
		}
		UNeonPolice* Police = UNeonPolice::Get(World);
		if (Police && Police->GetWanted() == 0)
		{
			Police->SetWanted(1);
			TalkOnce(TEXT("Alarm"), {{Tomoe, TEXT("They called it in. One star. Don't frame it, run.")}}, true);
		}
	}

	void DismissGuards(int32 Index)
	{
		for (const TWeakObjectPtr<UNeonGuard>& Guard : Boxes[Index].Guards)
		{
			if (Guard.IsValid())
			{
				Remove(Guard->GetPerson());
			}
		}
		for (int32 Number = 0; Number < Boxes[Index].Guards.Num(); ++Number)
		{
			RemoveMarker(GetGuardMarker(Index, Number));
		}
		Boxes[Index].Guards.Reset();
		Boxes[Index].bGuarded = false;
	}

	static FName GetGuardMarker(int32 Box, int32 Number) { return FName(TEXT("Guard"), Box * 10 + Number + 1); }

	void TickBoxes(float DeltaTime)
	{
		int32 Nearest = INDEX_NONE;
		double NearestDistance = BIG_NUMBER;
		float Suspicion = 0;
		bool bHunted = false;
		for (int32 Index = 0; Index < BoxCount; ++Index)
		{
			FBox& Box = Boxes[Index];
			const FVector Place = GetPlace(BoxPlaces[Index]).GetLocation();
			const double Distance = FVector::Dist2D(Place, GetPlayerPlace());
			if (!IsCut(Index) && Distance < NearestDistance)
			{
				NearestDistance = Distance;
				Nearest = Index;
			}
			// Guards only exist where the player can meet them.
			if (!Box.bGuarded && !IsCut(Index) && Distance < 9500)
			{
				PostGuards(Index);
			}
			else if (Box.bGuarded && Distance > (IsCut(Index) ? 8000 : 13000))
			{
				DismissGuards(Index);
			}
			for (int32 Number = 0; Number < Box.Guards.Num(); ++Number)
			{
				const UNeonGuard* Guard = Box.Guards[Number].Get();
				if (Guard && !Guard->IsDown())
				{
					Suspicion = FMath::Max(Suspicion, Guard->GetSuspicion());
					bHunted |= Guard->GetMode() == ENeonGuardMode::Hunt;
					if (Distance < 6000)
					{
						SetMarker(GetGuardMarker(Index, Number), ENeonMarker::Enemy, Guard->GetPerson());
					}
					else
					{
						RemoveMarker(GetGuardMarker(Index, Number));
					}
				}
				else
				{
					RemoveMarker(GetGuardMarker(Index, Number));
				}
			}
		}
		for (int32 Index = 0; Index < BoxCount; ++Index)
		{
			const FName Marker(TEXT("Box"), Index);
			if (IsCut(Index) || Index == Nearest)
			{
				RemoveMarker(Marker);
			}
			else
			{
				SetMarker(Marker, ENeonMarker::Goal, GetPlace(BoxPlaces[Index]).GetLocation(), TEXT("Power box"));
			}
		}
		if (Nearest != INDEX_NONE)
		{
			MoveGoal(GetPlace(BoxPlaces[Nearest]).GetLocation(), TEXT("Power box"));
			if (NearestDistance < 7000)
			{
				if (Nearest == QuietBox)
				{
					TalkOnce(TEXT("Quiet"), {{Tomoe, TEXT("This one has a back way. Nobody watches the bins.")}});
				}
				else
				{
					TalkOnce(TEXT("Ahead"), {{Tomoe, Nearest == 0 ? TEXT("Box ahead. Three flashlights. Watch the rhythm, then go.") : TEXT("Box ahead. Two flashlights. Watch the rhythm, then go.")}});
				}
			}
			if (Nearest == QuietBox && NearestDistance < 9000)
			{
				SetMarker(TEXT("QuietWay"), ENeonMarker::Person, GetPlace(TEXT("BackAlley2")).GetLocation(), TEXT("Quiet way"));
			}
			else
			{
				RemoveMarker(TEXT("QuietWay"));
			}
		}
		Hud().SetBar(TEXT("Noticed"), Suspicion > 0.03f ? Suspicion : -1, bHunted ? FLinearColor(1, 0.08f, 0.05f) : FLinearColor(1, 0.75f, 0.1f));
		SetMusic(bHunted ? ENeonMusic::Chase : ENeonMusic::Tension, bHunted ? 0.6f : 0.2f + Suspicion * 0.8f);
		KeepNear(GetPlace(TEXT("Crossing")).GetLocation(), 34000, DeltaTime, TEXT("Go back to the district"), TEXT("You left Ren waiting."), 25);
	}

	void CutBox(int32 Index)
	{
		RemoveUse(FName(TEXT("Box"), Index));
		RemoveMarker(FName(TEXT("Box"), Index));
		RemoveMarker(TEXT("QuietWay"));
		Cut |= 1 << Index;
		LastBox = Index;
		const FVector At = GetPlace(BoxPlaces[Index]).GetLocation() + FVector(0, 0, 100);
		PlaySound(TEXT("Fuse1"), At);
		// The whole district blinks.
		if (CountCut() < BoxCount)
		{
			SetCityPower(0.35f, 0.08f);
			FlickerLeft = 0.45f;
		}
		Hud().SetBar(FString(), -1);
		for (const TWeakObjectPtr<UNeonGuard>& Guard : Boxes[Index].Guards)
		{
			if (Guard.IsValid() && Guard->GetMode() != ENeonGuardMode::Hunt)
			{
				Guard->Search(At, 200, 14);
			}
		}
		Next();
	}

	// ---- The lights go out ----

	void GoDark(float Seconds)
	{
		if (!bDark)
		{
			bDark = true;
			SetCityPower(0, Seconds);
			PlaySound(TEXT("PowerDown"));
		}
	}

	void EnterDark(bool bFresh)
	{
		Cut = (1 << BoxCount) - 1;
		SetPolice(false);
		if (UNeonPolice* Police = UNeonPolice::Get(World))
		{
			Police->SetWanted(0);
		}
		for (int32 Index = 0; Index < BoxCount; ++Index)
		{
			DismissGuards(Index);
		}
		ClearGoal();
		SpawnNode();
		if (bFresh)
		{
			// The scene was already on screen before the checkpoint.
			GoDark(0.1f);
			StartDark();
			return;
		}
		SetMusic(ENeonMusic::None);
		const FVector Middle = GetPlace(TEXT("Crossing")).GetLocation();
		const FVector Feet = GetPlayerPlace();
		TArray<FNeonShot> Shots;
		Shots.Add(Film(Middle + FVector(-3200, 2600, 1500), Middle + FVector(-2700, 2100, 1300), Middle + FVector(600, -500, 500), Middle + FVector(700, -600, 500), {{Ren, TEXT("Three... two...")}}, 2.4f, 66, 62));
		Shots.Add(Film(Middle + FVector(-2700, 2100, 1300), Middle + FVector(-2300, 1500, 1150), Middle + FVector(700, -600, 500), Middle + FVector(700, -600, 350), {{Tomoe, TEXT("Oh.")}}, 3.6f, 62, 62));
		Shots.Last().OnStart = [this] { GoDark(0.5f); };
		Shots.Add(Film(Middle + FVector(1500, 1900, 420), Middle + FVector(300, 700, 260), Middle + FVector(0, 0, 160), Middle + FVector(-900, -600, 120), {{Tomoe, TEXT("Forty days I've wished for one quiet minute. There it is.")}}, 5, 60, 55));
		Shots.Last().OnStart = [this]
		{
			if (ANeonWeather* Weather = ANeonWeather::Get(World))
			{
				Weather->Strike();
			}
		};
		Shots.Add(FilmAround(Feet, GetPlayer()->GetActorRotation().Yaw + 35, GetPlayer()->GetActorRotation().Yaw + 15, 260, 150, {{Ren, TEXT("The backup starts soon. The node is at the foot of the big screen. Go!")}}));
		PlayScene(MoveTemp(Shots), [this] { StartDark(); });
	}

	void StartDark()
	{
		SetPolice(false);
		SetMusic(ENeonMusic::Tension, 0.4f);
		SetGoal(TEXT("Reach the network node below the big screen"), GetNode(), TEXT("Network node"));
		SpawnSearchers();
		After(5, [this] { Talk({{Tomoe, TEXT("The guards can't see you either. Only what their lamps touch.")}}); });
	}

	void SpawnNode()
	{
		if (!NodeProp.IsValid())
		{
			NodeProp = SpawnProp(TEXT("/Game/City/Props/SM_utility_box_02.SM_utility_box_02"), GetPlace(TEXT("NetworkNode")));
		}
	}

	void SpawnSearchers()
	{
		if (Searchers.Num() > 0)
		{
			return;
		}
		static const FVector2D Posts[] = {{-1500, -900}, {-900, 1500}, {900, 1900}, {-2300, 600}};
		for (const FVector2D& Post : Posts)
		{
			const FVector Feet = FindSidewalk(GetNode() + FVector(Post, 0), 100);
			UNeonGuard* Guard = SpawnGuard(GuardLook, Feet, FMath::FRand() * 360, true);
			if (!Guard)
			{
				continue;
			}
			Guard->bDark = true;
			Guard->RunSpeed = 420;
			Guard->Blow = 0.15f;
			Guard->GiveUpSeconds = 4;
			const TArray<FVector> Beat = FindBeat(Feet, 2200, Searchers.Num() % 2);
			if (Beat.Num() > 1)
			{
				Guard->Patrol(Beat, 34, Searchers.Num() * 7);
			}
			Searchers.Add(Guard);
		}
	}

	/** People stop, take out their phones and stand in small islands of light. */
	void LightPhones(float DeltaTime)
	{
		NextPhones -= DeltaTime;
		if (NextPhones > 0)
		{
			return;
		}
		NextPhones = 0.25f;
		HoldPeople(GetPlace(TEXT("Crossing")).GetLocation(), 4500, 60, [this](ANeonPedestrian& Person, int32 Number)
		{
			Give(&Person, ENeonThing::Phone);
			SetPose(&Person, Number % 5 == 0 ? ENeonPose::Picture : ENeonPose::Phone);
			if (Number < PhoneLights && Person.GetRootComponent())
			{
				UPointLightComponent* Light = NewObject<UPointLightComponent>(&Person);
				Light->SetupAttachment(Person.GetRootComponent());
				Light->SetRelativeLocation(FVector(48, 8, 138));
				Light->IntensityUnits = ELightUnits::Candelas;
				Light->Intensity = 9;
				Light->LightColor = FColor(190, 215, 255);
				Light->AttenuationRadius = 420;
				Light->RegisterComponent();
				Phones.Add(Light);
			}
		});
	}

	void DropPhones()
	{
		for (const TWeakObjectPtr<UPointLightComponent>& Light : Phones)
		{
			if (Light.IsValid())
			{
				Light->DestroyComponent();
			}
		}
		Phones.Reset();
		ReleasePeople();
	}

	void TickDark(float DeltaTime)
	{
		if (IsNear(GetNode(), 900))
		{
			Next();
			return;
		}
		ShowSearchers();
		KeepNear(GetNode(), 30000, DeltaTime, TEXT("Go to the network node"), TEXT("The lights came back without you."), 20);
		if (StageSeconds > 200)
		{
			Fail(TEXT("The lights came back too early."));
		}
		else if (StageSeconds > 140)
		{
			TalkOnce(TEXT("Hurry"), {{Ren, TEXT("One minute until the backup starts. Where are you?")}});
		}
	}

	float ShowSearchers()
	{
		float Suspicion = 0;
		bool bHunted = false;
		for (int32 Number = 0; Number < Searchers.Num(); ++Number)
		{
			const UNeonGuard* Guard = Searchers[Number].Get();
			if (Guard && !Guard->IsDown())
			{
				Suspicion = FMath::Max(Suspicion, Guard->GetSuspicion());
				bHunted |= Guard->GetMode() == ENeonGuardMode::Hunt;
				SetMarker(FName(TEXT("Searcher"), Number + 1), ENeonMarker::Enemy, Guard->GetPerson());
			}
			else
			{
				RemoveMarker(FName(TEXT("Searcher"), Number + 1));
			}
		}
		SetMusic(bHunted ? ENeonMusic::Chase : ENeonMusic::Tension, bHunted ? 0.7f : 0.4f + Suspicion * 0.6f);
		return Suspicion;
	}

	// ---- Sixty seconds ----

	void EnterUpload(bool bFresh)
	{
		SetPolice(false);
		SpawnNode();
		if (bFresh)
		{
			GoDark(0.1f);
			SpawnSearchers();
		}
		Copied = 0;
		OutsideSeconds = 0;
		bPlugged = false;
		SetGoal(TEXT("Plug into the network node"), GetNode(), TEXT("Network node"));
		FNeonInteraction Use;
		Use.Prompt = TEXT("Plug in");
		Use.At = GetNode() + FVector(0, 0, 90);
		Use.Radius = 230;
		Use.HoldSeconds = 2;
		Use.OnStart = [this] { GetPlayer()->PlayMove(TEXT("Work")); };
		AddUse(TEXT("Node"), Use, [this] { PlugIn(); });
	}

	void PlugIn()
	{
		RemoveUse(TEXT("Node"));
		bPlugged = true;
		NextOrder = StageSeconds + 5;
		PlaySound(TEXT("Accept"));
		SetGoal(TEXT("Stay inside the circle until the copy is done"), GetNode(), FString(), Settings().LinkRadius);
		Talk({{Ren, TEXT("Copying. Sixty seconds. Stay inside the circle or the link breaks.")}}, true);
	}

	void TickUpload(float DeltaTime)
	{
		const float Suspicion = ShowSearchers();
		if (!bPlugged)
		{
			Hud().SetBar(TEXT("Noticed"), Suspicion > 0.03f ? Suspicion : -1);
			KeepNear(GetNode(), 12000, DeltaTime, TEXT("Go back to the network node"), TEXT("The lights came back without you."));
			return;
		}
		const float Before = Copied;
		if (IsNear(GetNode(), Settings().LinkRadius))
		{
			OutsideSeconds = 0;
			Copied += DeltaTime / Settings().LinkSeconds;
			SetObjective(TEXT("Stay inside the circle until the copy is done"));
		}
		else
		{
			OutsideSeconds += DeltaTime;
			Copied = FMath::Max(0.0f, Copied - (OutsideSeconds > 3 ? DeltaTime / Settings().LinkSeconds * 0.7f : 0));
			SetObjective(TEXT("Get back into the circle!"));
			if (OutsideSeconds > 1.5f)
			{
				TalkOnce(TEXT("Outside"), {{Ren, TEXT("I'm losing you. Get back!")}}, true);
			}
			if (OutsideSeconds > 20)
			{
				Fail(TEXT("The link broke."));
				return;
			}
		}
		Hud().SetBar(TEXT("Copying"), Copied, FLinearColor(0.1f, 0.85f, 1));
		const auto Passes = [&](float Share) { return Before < Share && Copied >= Share; };
		if (Passes(0.45f))
		{
			TalkOnce(TEXT("Half"), {{Ren, TEXT("Halfway. There's a folder called Weather. He didn't even hide it.")}});
		}
		else if (Passes(0.2f))
		{
			TalkOnce(TEXT("Move"), {{Tomoe, TEXT("Lamps from the left. Move, but not far.")}});
		}
		else if (Passes(0.85f))
		{
			TalkOnce(TEXT("Almost"), {{Ren, TEXT("Almost... almost...")}});
		}
		SendSearchers();
		if (Copied >= 1)
		{
			Next();
		}
	}

	/** Two of the guards always walk to where the player was some seconds ago, the others somewhere into the circle. */
	void SendSearchers()
	{
		if (StageSeconds < NextOrder)
		{
			return;
		}
		NextOrder = StageSeconds + 7;
		const TArray<FVector>& Trail = UNeonMissions::Get(World)->GetTrail();
		const FVector Old = Trail.Num() > 0 ? Trail[FMath::Max(0, Trail.Num() - 7)] : GetPlayerPlace();
		for (int32 Number = 0; Number < Searchers.Num(); ++Number)
		{
			UNeonGuard* Guard = Searchers[Number].Get();
			if (!Guard || Guard->GetMode() == ENeonGuardMode::Hunt)
			{
				continue;
			}
			const bool bHot = (Number + Orders) % 2 == 0;
			const FVector Around = bHot ? Old : GetNode();
			const float Away = bHot ? FMath::FRandRange(300.0f, 700.0f) : FMath::FRandRange(500.0f, Settings().LinkRadius);
			Guard->Search(PutOnGround(Around + FRotator(0, FMath::FRand() * 360, 0).Vector() * Away), 210, 9);
		}
		++Orders;
	}

	// ---- The lights come back ----

	void EnterEscape()
	{
		DropPhones();
		RemoveMarkersOfSearchers();
		bDark = false;
		SetCityPower(1, 0.7f);
		PlaySound(TEXT("PowerUp"));
		Hud().SetBar(FString(), -1);
		for (const TWeakObjectPtr<UNeonGuard>& Guard : Searchers)
		{
			if (Guard.IsValid())
			{
				Guard->bDark = false;
			}
		}
		After(12, [this]
		{
			for (const TWeakObjectPtr<UNeonGuard>& Guard : Searchers)
			{
				if (Guard.IsValid())
				{
					Remove(Guard->GetPerson());
				}
			}
			Searchers.Reset();
		});
		ParkCar(GetNode());
		SetPolice(true);
		if (UNeonPolice* Police = UNeonPolice::Get(World))
		{
			Police->SetWanted(3);
		}
		SetMusic(ENeonMusic::Chase, 1);
		SetObjective(TEXT("Lose the police"));
		ClearGoal();
		Talk({{Ren, TEXT("I have it all. And the lights are coming back. Sorry.")}, {Tomoe, TEXT("Three stars. That's every police car with a driver. Get out of there.")}, {Tomoe, TEXT("Your Kitsune is parked around the corner. I paid the meter. You owe me 300.")}}, true);
	}

	void RemoveMarkersOfSearchers()
	{
		for (int32 Number = 0; Number < Searchers.Num(); ++Number)
		{
			RemoveMarker(FName(TEXT("Searcher"), Number + 1));
		}
	}

	void TickEscape(float DeltaTime)
	{
		const UNeonPolice* Police = UNeonPolice::Get(World);
		if (StageSeconds > 3 && (!Police || Police->GetWanted() == 0))
		{
			Next();
			return;
		}
		SetMusic(ENeonMusic::Chase, Police && Police->IsSeen() ? 1 : 0.5f);
		if (GetPlayerCar() == Car)
		{
			RemoveMarker(TEXT("Car"));
		}
		if (StageSeconds > 70)
		{
			TalkOnce(TEXT("Advice"), {{Tomoe, TEXT("Break the line of sight, then stop being interesting. Alleys help.")}});
		}
	}

	void EnterHome()
	{
		SetPolice(true);
		SetMusic(ENeonMusic::Calm, 0.5f);
		if (!GetPlayerCar())
		{
			ParkCar(GetPlayerPlace());
		}
		SetGoal(TEXT("Drive to the garage"), GetPlace(TEXT("Garage")).GetLocation(), TEXT("Garage"));
		Talk({{Tomoe, TEXT("They lost you. So did I for a moment. Bring it home.")}});
		const FTransform Garage = GetPlace(TEXT("Garage"));
		const FVector Feet = PutOnGround(Garage.TransformPosition(FVector(120, 330, 0)));
		RenPerson = SpawnPerson(RenLook, Feet, Garage.Rotator().Yaw);
		SetPose(RenPerson.Get(), ENeonPose::Wait);
	}

	void TickHome(float DeltaTime)
	{
		const UNeonPolice* Police = UNeonPolice::Get(World);
		if (Police && Police->GetWanted() > 0)
		{
			SetObjective(TEXT("Lose the police first"));
			SetMusic(ENeonMusic::Chase, 0.7f);
			return;
		}
		SetObjective(TEXT("Drive to the garage"));
		SetMusic(ENeonMusic::Calm, 0.5f);
		const FVector Garage = GetPlace(TEXT("Garage")).GetLocation();
		const ANeonVehicle* Mine = GetPlayerCar();
		if (IsNear(Garage, Mine ? 1300 : 600) && (!Mine || Mine->GetSpeed() < 15))
		{
			PlayEnd();
		}
	}

	void PlayEnd()
	{
		ClearGoal();
		if (GetPlayerCar())
		{
			GetPlayer()->LeaveVehicle(true);
		}
		const FTransform Garage = GetPlace(TEXT("Garage"));
		const FVector RenFeet = RenPerson.IsValid() ? RenPerson->GetActorLocation() : PutOnGround(Garage.TransformPosition(FVector(120, 330, 0)));
		const FVector AkiFeet = PutOnGround(RenFeet + Garage.GetUnitAxis(EAxis::X) * 150);
		GetPlayer()->MoveTo(FTransform((RenFeet - AkiFeet).Rotation(), AkiFeet));
		if (RenPerson.IsValid())
		{
			RenPerson->Face(AkiFeet);
			SetPose(RenPerson.Get(), ENeonPose::Talk);
		}
		Hud().Fade(1, 0);
		Hud().Fade(0, 0.8f);
		TArray<FNeonShot> Shots = FilmTalk(AkiFeet, RenFeet,
			{{Ren, TEXT("It's all here. And it's all encrypted.")}, {Aki, TEXT("That sounds like the bad half of a sentence.")}, {Ren, TEXT("The key is on one drive. Kurokawa carries it himself.")}});
		const FVector Middle = (AkiFeet + RenFeet) / 2 + FVector(0, 0, 130);
		const FVector Out = Garage.GetUnitAxis(EAxis::X);
		Shots.Add(Film(Middle + Out * 420 + FVector(0, 0, 30), Middle + Out * 900 + FVector(0, 0, 260), Middle, Middle, {{Tomoe, TEXT("He has a silver car and no friends. I like our chances.")}}, 4, 46, 52));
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

	/** Checkpoints remember which boxes are cut, one bit each. */
	int32 Cut = 0;
	int32 LastBox = INDEX_NONE;
	FBox Boxes[BoxCount];
	float FlickerLeft = 0;

	bool bDark = false;
	TArray<TWeakObjectPtr<UPointLightComponent>> Phones;
	float NextPhones = 0;
	TArray<TWeakObjectPtr<UNeonGuard>> Searchers;
	TWeakObjectPtr<AActor> NodeProp;
	bool bPlugged = false;
	/** 0 to 1 */
	float Copied = 0;
	float OutsideSeconds = 0;
	float NextOrder = 0;
	int32 Orders = 0;

	TWeakObjectPtr<ANeonVehicle> Car;
	TWeakObjectPtr<ANeonPedestrian> RenPerson;
};

TSharedRef<FNeonMission> MakeBlackoutMission()
{
	return MakeShared<FNeonBlackout>();
}
