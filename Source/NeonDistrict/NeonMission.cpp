#include "NeonMission.h"

#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInterface.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonCrowd.h"
#include "NeonDriver.h"
#include "NeonGuard.h"
#include "NeonInteractions.h"
#include "NeonMissionSettings.h"
#include "NeonPolice.h"
#include "NeonTraffic.h"
#include "NeonVehicle.h"
#include "NeonWeather.h"

// ---- The way through the mission ----

void FNeonMission::Begin(UWorld* InWorld, int32 FirstStage)
{
	World = InWorld;
	CleanUp();
	ANeonCharacter* Player = GetPlayer();
	if (!Player)
	{
		return;
	}
	State = EState::Running;
	FailReason.Empty();
	const int32 First = FMath::Clamp(FirstStage, 0, GetStageCount() - 1);
	// The screen is black for a moment, so that nobody sees the jump.
	Hud().Fade(1, 0);
	Hud().Fade(0, 1.2f);
	Player->SetFrozen(false);
	Player->Heal();
	FTransform Where = GetStagePlace(First);
	Where.SetLocation(PutOnGround(Where.GetLocation()));
	Player->MoveTo(Where);
	if (APlayerController* Controller = World->GetFirstPlayerController())
	{
		Controller->SetControlRotation(FRotator(-8, Where.Rotator().Yaw, 0));
	}
	Enter(First, true);
}

void FNeonMission::Enter(int32 NewStage, bool bFresh)
{
	Stage = NewStage;
	NextStage = INDEX_NONE;
	StageSeconds = 0;
	AwaySeconds = 0;
	Warned.Empty();
	Later.Reset();
	Said.Reset();
	UE_LOG(LogTemp, Display, TEXT("NEON mission stage %d%s"), Stage, bFresh ? TEXT(" fresh") : TEXT(""));
	EnterStage(bFresh);
}

void FNeonMission::GoTo(int32 WantedStage)
{
	NextStage = WantedStage;
}

void FNeonMission::Complete()
{
	if (State == EState::Running)
	{
		State = EState::Done;
	}
}

void FNeonMission::Fail(const FString& Reason)
{
	if (State == EState::Running)
	{
		State = EState::Failed;
		FailReason = Reason;
	}
}

void FNeonMission::After(float Seconds, TFunction<void()> Action)
{
	Later.Add({StageSeconds + Seconds, MoveTemp(Action)});
}

void FNeonMission::Tick(float DeltaTime)
{
	if (State != EState::Running || !GetPlayer())
	{
		return;
	}
	// Each of these can end the stage or the mission, so look before the next one.
	const auto IsOver = [this] { return State != EState::Running || NextStage != INDEX_NONE; };

	TArray<TFunction<void()>> Now = MoveTemp(Actions);
	Actions.Reset();
	for (const TFunction<void()>& Action : Now)
	{
		if (!IsOver())
		{
			Action();
		}
	}
	if (!IsInScene() && !IsOver())
	{
		StageSeconds += DeltaTime;
		for (int32 Index = 0; Index < Later.Num() && !IsOver(); ++Index)
		{
			if (Later[Index].At <= StageSeconds)
			{
				const TFunction<void()> Action = MoveTemp(Later[Index].Action);
				Later.RemoveAt(Index--);
				Action();
			}
		}
	}
	if (!IsInScene() && !IsOver())
	{
		TickStage(DeltaTime);
	}
	TickAlways(DeltaTime);
	if (IsInScene())
	{
		// Nobody touches the pedals during a scene.
		if (ANeonVehicle* Car = GetPlayerCar())
		{
			Car->SetControls(0, 1, 0, true);
		}
		Hud().SetPrompt(TEXT("Skip"));
	}
	ShowObjective();
	if (State == EState::Running && NextStage != INDEX_NONE)
	{
		if (NextStage >= GetStageCount())
		{
			Complete();
		}
		else
		{
			Enter(NextStage, false);
		}
	}
}

int32 FNeonMission::CountThings() const
{
	int32 Count = Uses.Num() + MarkerIds.Num();
	for (const TWeakObjectPtr<AActor>& Thing : Things)
	{
		Count += Thing.IsValid() ? 1 : 0;
	}
	return Count;
}

void FNeonMission::CleanUp()
{
	State = EState::Waiting;
	NextStage = INDEX_NONE;
	Later.Reset();
	Actions.Reset();
	if (ANeonScene* Playing = Scene.Get())
	{
		Playing->Destroy();
	}
	Scene = nullptr;
	OnCleanUp();
	ReleasePeople();

	UNeonInteractions* Interactions = UNeonInteractions::Get(World);
	for (auto& [Name, Id] : Uses)
	{
		if (Interactions)
		{
			Interactions->Remove(Id);
		}
	}
	Uses.Reset();

	ANeonCharacter* Player = GetPlayer();
	const TArray<TWeakObjectPtr<AActor>> Old = MoveTemp(Things);
	Things.Reset();
	for (const TWeakObjectPtr<AActor>& Thing : Old)
	{
		if (AActor* Actor = Thing.Get())
		{
			if (Player && Player->GetVehicle() == Actor)
			{
				Player->LeaveVehicle(true);
			}
			Actor->Destroy();
		}
	}

	if (UNeonHudModel* Model = UNeonHudModel::Get(World))
	{
		for (const FName& Id : MarkerIds)
		{
			Model->RemoveMarker(Id);
		}
		Model->SilenceAll();
		Model->SetObjective(FString());
		Model->SetBar(FString(), -1);
		Model->SetPrompt(FString());
		Model->StopTimer();
		Model->bCinema = false;
	}
	MarkerIds.Reset();
	Objective.Empty();
	Warned.Empty();

	// The city is as it always was.
	if (UNeonPolice* Police = UNeonPolice::Get(World))
	{
		Police->SetWanted(0);
		Police->SetActive(true);
	}
	if (UNeonTraffic* Traffic = UNeonTraffic::Get(World))
	{
		Traffic->SetDensity(1);
	}
	if (UNeonCrowd* Crowd = UNeonCrowd::Get(World))
	{
		Crowd->SetDensity(1);
	}
	if (ANeonWeather* Weather = ANeonWeather::Get(World))
	{
		if (Weather->GetPower() < 1)
		{
			Weather->SetPower(1, 0.5f);
		}
		Weather->SetBroadcast(false);
		Weather->SetRain(1);
	}
	if (UNeonAudio* Audio = UNeonAudio::Get(World); Audio && !Audio->HasPower())
	{
		Audio->SetPower(true);
	}
}

void FNeonMission::PlayScene(TArray<FNeonShot>&& Shots, TFunction<void()> OnDone)
{
	if (UNeonPolice* Police = UNeonPolice::Get(World))
	{
		Police->SetActive(false);
	}
	if (ANeonScene* Playing = Scene.Get())
	{
		Playing->Destroy();
	}
	Hud().SilenceAll();
	// The end of a scene is an action like any other: it runs at the start of the next frame.
	Scene = ANeonScene::Play(*World, MoveTemp(Shots), [this, OnDone = MoveTemp(OnDone)]
	{
		Actions.Add([this, OnDone]
		{
			if (UNeonPolice* Police = UNeonPolice::Get(World))
			{
				Police->SetActive(true);
			}
			if (OnDone)
			{
				OnDone();
			}
		});
	});
	ShowObjective();
}

#if !UE_BUILD_SHIPPING
void FNeonMission::SkipScene()
{
	if (ANeonScene* Playing = Scene.Get())
	{
		Playing->Skip();
	}
}
#endif

TArray<FNeonShot> FNeonMission::FilmTalk(const FVector& Aki, const FVector& Other, std::initializer_list<FNeonLine> Lines) const
{
	// The camera always stays on the same side of the two, otherwise they seem to change places.
	const FVector Along = (Other - Aki).GetSafeNormal2D();
	const FVector Aside = FVector::CrossProduct(FVector::UpVector, Along);
	TArray<FNeonShot> Shots;
	FString Speaker;
	for (const FNeonLine& Line : Lines)
	{
		if (Shots.Num() > 0 && Line.Speaker == Speaker)
		{
			Shots.Last().Lines.Add(Line);
			continue;
		}
		Speaker = Line.Speaker;
		const bool bAki = Speaker == TEXT("Aki");
		const FVector Face = (bAki ? Aki : Other) + FVector(0, 0, 153);
		const FVector Listener = bAki ? Other : Aki;
		const FVector Behind = bAki ? Along : -Along;
		const FVector Camera = Listener + Behind * 95 + Aside * 62 + FVector(0, 0, 166);
		FNeonShot& Shot = Shots.AddDefaulted_GetRef();
		Shot.From = Camera;
		Shot.To = Camera - Behind * 22 - Aside * 6;
		Shot.LookFrom = Face - Aside * 8;
		Shot.LookTo = Face - Aside * 8;
		Shot.ViewFrom = 42;
		Shot.ViewTo = 39;
		Shot.Seconds = 1.5f;
		Shot.Lines.Add(Line);
	}
	return Shots;
}

FNeonShot FNeonMission::FilmAround(const FVector& Feet, double YawFrom, double YawTo, double Distance, double Height, std::initializer_list<FNeonLine> Lines, float Seconds)
{
	const FVector Look = Feet + FVector(0, 0, 138);
	FNeonShot Shot = Film(Feet + FRotator(0, YawFrom, 0).Vector() * Distance + FVector(0, 0, Height), Feet + FRotator(0, YawTo, 0).Vector() * Distance * 0.88 + FVector(0, 0, Height), Look, Look, Lines, Seconds, 48, 45);
	return Shot;
}

FNeonShot FNeonMission::Film(const FVector& From, const FVector& To, const FVector& LookFrom, const FVector& LookTo, std::initializer_list<FNeonLine> Lines, float Seconds, float ViewFrom, float ViewTo)
{
	FNeonShot Shot;
	Shot.From = From;
	Shot.To = To;
	Shot.LookFrom = LookFrom;
	Shot.LookTo = LookTo;
	Shot.Seconds = Seconds;
	Shot.ViewFrom = ViewFrom;
	Shot.ViewTo = ViewTo;
	Shot.Lines = Lines;
	return Shot;
}

// ---- The world ----

const UNeonMissionSettings& FNeonMission::Settings() const
{
	return *GetDefault<UNeonMissionSettings>();
}

ANeonCharacter* FNeonMission::GetPlayer() const
{
	return ANeonCharacter::Get(World);
}

ANeonVehicle* FNeonMission::GetPlayerCar() const
{
	const ANeonCharacter* Player = GetPlayer();
	return Player ? Player->GetVehicle() : nullptr;
}

FVector FNeonMission::GetPlayerPlace() const
{
	const ANeonCharacter* Player = GetPlayer();
	return Player ? UNeonMissions::GetFeet(*Player) : FVector::ZeroVector;
}

bool FNeonMission::IsNear(const FVector& At, float Radius) const
{
	const FVector Here = GetPlayerPlace();
	return FVector::DistSquared2D(Here, At) < FMath::Square(static_cast<double>(Radius)) && FMath::Abs(Here.Z - At.Z) < 800;
}

UNeonHudModel& FNeonMission::Hud() const
{
	return *UNeonHudModel::Get(World);
}

UNeonCity& FNeonMission::City() const
{
	return *UNeonCity::Get(World);
}

FVector FNeonMission::PutOnGround(const FVector& At) const
{
	FVector Ground;
	return City().FindGround(At + FVector(0, 0, 150), Ground, 1200) ? Ground : At;
}

FTransform FNeonMission::GetPlace(FName Name) const
{
	return UNeonMissions::FindPlace(World, Name);
}

FVector FNeonMission::GetSpot(double X, double Y) const
{
	// The nearest corner of a sidewalk knows about how high the ground is.
	FVector At(X * 100, Y * 100, 0);
	const int32 Node = City().FindWalkNode(FVector(At.X, At.Y, 300), 6000);
	if (Node != INDEX_NONE)
	{
		At.Z = City().GetWalkNodes()[Node].At.Z;
	}
	return PutOnGround(At);
}

FVector FNeonMission::FindSidewalk(const FVector& At, float MinRadius) const
{
	const TArray<FNeonWalkNode>& Nodes = City().GetWalkNodes();
	const TArray<FNeonWalkEdge>& Edges = City().GetWalkEdges();
	int32 Best = INDEX_NONE;
	double BestScore = FMath::Square(9000.0);
	for (int32 Index = 0; Index < Nodes.Num(); ++Index)
	{
		const double Score = FVector::DistSquared(Nodes[Index].At, At);
		if (Score < BestScore && Nodes[Index].Radius >= MinRadius && !Nodes[Index].Edges.ContainsByPredicate([&Edges](int32 Edge) { return Edges[Edge].Signal != INDEX_NONE; }))
		{
			BestScore = Score;
			Best = Index;
		}
	}
	return Best == INDEX_NONE ? At : PutOnGround(Nodes[Best].At);
}

// ---- What the player reads and hears ----

void FNeonMission::ShowObjective()
{
	// Scenes tell the story without tasks.
	Hud().SetObjective(IsInScene() || State != EState::Running ? FString() : AwaySeconds > 0 && !Warned.IsEmpty() ? Warned : Objective);
}

void FNeonMission::SetObjective(const FString& Text)
{
	if (Text != Objective && !Text.IsEmpty())
	{
		PlaySound(TEXT("Objective"));
	}
	Objective = Text;
}

void FNeonMission::SetGoal(const FString& Text, const FVector& At, const FString& Label, float Radius)
{
	SetObjective(Text);
	MoveGoal(At, Label, Radius);
}

void FNeonMission::MoveGoal(const FVector& At, const FString& Label, float Radius)
{
	SetMarker(TEXT("Goal"), ENeonMarker::Goal, At, Label, Radius);
}

void FNeonMission::ClearGoal()
{
	RemoveMarker(TEXT("Goal"));
}

void FNeonMission::SetMarker(FName Id, ENeonMarker Kind, const AActor* Actor, const FString& Label)
{
	MarkerIds.Add(Id);
	Hud().SetMarker(Id, Kind, Actor, Label);
}

void FNeonMission::SetMarker(FName Id, ENeonMarker Kind, const FVector& At, const FString& Label, float Radius)
{
	MarkerIds.Add(Id);
	Hud().SetMarker(Id, Kind, At, Label, Radius);
}

void FNeonMission::RemoveMarker(FName Id)
{
	MarkerIds.Remove(Id);
	Hud().RemoveMarker(Id);
}

void FNeonMission::Talk(std::initializer_list<FNeonLine> Lines, bool bUrgent)
{
	if (bUrgent)
	{
		Hud().SilenceAll();
	}
	for (const FNeonLine& Line : Lines)
	{
		Hud().Say(Line.Speaker, Line.Text);
	}
}

void FNeonMission::TalkOnce(FName Id, std::initializer_list<FNeonLine> Lines, bool bUrgent)
{
	if (!Said.Contains(Id))
	{
		Said.Add(Id);
		Talk(Lines, bUrgent);
	}
}

void FNeonMission::SetPolice(bool bActive) const
{
	if (UNeonPolice* Police = UNeonPolice::Get(World))
	{
		Police->SetActive(bActive);
	}
}

void FNeonMission::SetMusic(ENeonMusic Music, float Intensity) const
{
	if (UNeonAudio* Audio = UNeonAudio::Get(World))
	{
		Audio->SetMusic(Music);
		Audio->SetIntensity(Intensity);
	}
}

void FNeonMission::PlaySound(FName Name, const TOptional<FVector>& At, float Volume) const
{
	if (UNeonAudio* Audio = UNeonAudio::Get(World))
	{
		Audio->Play(Name, At, Volume);
	}
}

// ---- Things ----

void FNeonMission::Keep(AActor* Thing)
{
	if (Thing)
	{
		Things.RemoveAllSwap([](const TWeakObjectPtr<AActor>& Old) { return !Old.IsValid(); });
		Things.AddUnique(Thing);
	}
}

void FNeonMission::Remove(AActor* Thing)
{
	if (Thing)
	{
		Things.Remove(Thing);
		Thing->Destroy();
	}
}

void FNeonMission::Release(AActor* Thing)
{
	Things.Remove(Thing);
}

static USkeletalMeshComponent* FindBody(const AActor* Person)
{
	return Person ? Person->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
}

void FNeonMission::SetPose(const AActor* Person, ENeonPose Pose)
{
	const USkeletalMeshComponent* Body = FindBody(Person);
	if (UNeonAnimInstance* Animation = Body ? Cast<UNeonAnimInstance>(Body->GetAnimInstance()) : nullptr)
	{
		Animation->SetPose(Pose);
	}
}

void FNeonMission::PlayGesture(const AActor* Person, FName Move)
{
	const USkeletalMeshComponent* Body = FindBody(Person);
	if (UNeonAnimInstance* Animation = Body ? Cast<UNeonAnimInstance>(Body->GetAnimInstance()) : nullptr)
	{
		Animation->PlayOnce(Move);
	}
}

void FNeonMission::Give(const AActor* Person, ENeonThing Thing, int32 Variant)
{
	const UNeonLooks* Looks = UNeonLooks::Get();
	if (USkeletalMeshComponent* Body = Looks ? FindBody(Person) : nullptr)
	{
		Looks->Give(Body, Thing, Variant);
	}
}

void FNeonMission::HoldPeople(const FVector& Center, float Radius, int32 Most, TFunctionRef<void(ANeonPedestrian& Person, int32 Number)> Change)
{
	UNeonCrowd* Crowd = UNeonCrowd::Get(World);
	if (!Crowd || Held.Num() >= Most)
	{
		return;
	}
	TArray<ANeonPedestrian*> People;
	Crowd->GetPeople(Center, Radius, People);
	for (ANeonPedestrian* Person : People)
	{
		if (Held.Num() < Most && !Person->bScripted && !Person->IsDown())
		{
			Person->bScripted = true;
			Person->StopWalking();
			Change(*Person, Held.Num());
			Held.Add(Person);
		}
	}
}

void FNeonMission::ReleasePeople()
{
	for (const TWeakObjectPtr<ANeonPedestrian>& Weak : Held)
	{
		if (ANeonPedestrian* Person = Weak.Get())
		{
			SetPose(Person, ENeonPose::Stand);
			Person->bScripted = false;
		}
	}
	Held.Reset();
}

int32 FNeonMission::FindUmbrella(const TCHAR* Color)
{
	const UNeonLooks* Looks = UNeonLooks::Get();
	const int32 Found = Looks ? Looks->UmbrellaColors.IndexOfByPredicate([Color](const TObjectPtr<UMaterialInterface>& Material) { return Material && Material->GetName().EndsWith(Color); }) : INDEX_NONE;
	return FMath::Max(Found, 0);
}

ANeonPedestrian* FNeonMission::SpawnPerson(FName Look, const FVector& Feet, double Yaw)
{
	UNeonCrowd* Crowd = UNeonCrowd::Get(World);
	ANeonPedestrian* Person = Crowd ? Crowd->SpawnPerson(Look, FTransform(FRotator(0, Yaw, 0), PutOnGround(Feet))) : nullptr;
	if (Person)
	{
		Person->bScripted = true;
		Keep(Person);
	}
	return Person;
}

UNeonGuard* FNeonMission::SpawnGuard(FName Look, const FVector& Feet, double Yaw, bool bLamp)
{
	return UNeonGuard::Make(SpawnPerson(Look, Feet, Yaw), bLamp);
}

ANeonVehicle* FNeonMission::SpawnCar(FName Kind, const FTransform& Where, const FLinearColor* Paint)
{
	if (UNeonTraffic* Traffic = UNeonTraffic::Get(World))
	{
		Traffic->ClearAround(Where.GetLocation(), 600);
	}
	ANeonVehicle* Car = ANeonVehicle::Spawn(World, Kind, Where, Paint);
	Keep(Car);
	return Car;
}

AActor* FNeonMission::SpawnProp(const TCHAR* Mesh, const FTransform& Where)
{
	UStaticMesh* Shape = LoadObject<UStaticMesh>(nullptr, Mesh);
	AStaticMeshActor* Prop = Shape ? World->SpawnActor<AStaticMeshActor>(Where.GetLocation(), Where.Rotator()) : nullptr;
	if (Prop)
	{
		UStaticMeshComponent* Body = Prop->GetStaticMeshComponent();
		Body->SetMobility(EComponentMobility::Movable);
		Body->SetStaticMesh(Shape);
		Body->SetCollisionProfileName(TEXT("BlockAll"));
		Prop->SetActorScale3D(Where.GetScale3D());
		Keep(Prop);
	}
	return Prop;
}

void FNeonMission::AddUse(FName Id, const FNeonInteraction& Use, TFunction<void()> Action)
{
	RemoveUse(Id);
	FNeonInteraction Mine = Use;
	Mine.OnDone = [this, Action = MoveTemp(Action)] { Actions.Add(Action); };
	if (UNeonInteractions* Interactions = UNeonInteractions::Get(World))
	{
		Uses.Add(Id, Interactions->Add(Mine));
	}
}

void FNeonMission::RemoveUse(FName Id)
{
	int32* Found = Uses.Find(Id);
	UNeonInteractions* Interactions = UNeonInteractions::Get(World);
	if (Found && Interactions)
	{
		Interactions->Remove(*Found);
		Uses.Remove(Id);
	}
}

// ---- Cars ----

FVector FNeonMission::FindCarStop(const FVector& At) const
{
	float Along = 0;
	const int32 Lane = City().FindLane(At, Along);
	return Lane == INDEX_NONE ? At : PutOnGround(City().GetLanePoint(Lane, Along));
}

double FNeonMission::MeasureDrive(const FVector& From, const FVector& To) const
{
	float Along = 0;
	const int32 First = City().FindLane(From, Along);
	const int32 Last = City().FindLane(To, Along);
	double Length = 0;
	if (First != INDEX_NONE && Last != INDEX_NONE)
	{
		for (const int32 Lane : City().FindRoute(First, Last))
		{
			Length += City().GetLanes()[Lane].Length;
		}
	}
	return FMath::Max(Length, FVector::Dist2D(From, To));
}

void FNeonMission::PutIntoCar(ANeonVehicle* Car)
{
	ANeonCharacter* Player = GetPlayer();
	if (Player && Car && Player->GetVehicle() != Car)
	{
		if (Player->IsDriving())
		{
			Player->LeaveVehicle(true);
		}
		Player->EnterVehicle(Car, true);
	}
}

bool FNeonMission::FindLanePlace(const FVector& Near, double MinDistance, double MaxDistance, bool bHidden, FTransform& Out) const
{
	const ANeonCharacter* Player = GetPlayer();
	const FVector Look = Player ? World->GetFirstPlayerController()->GetControlRotation().Vector() : FVector::ForwardVector;
	const FVector Moving = Player ? Player->GetMovement() : FVector::ZeroVector;
	UNeonRoads* Roads = UNeonRoads::Get(World);
	double BestScore = -BIG_NUMBER;
	for (const FNeonLane& Lane : City().GetLanes())
	{
		// The middle of the lane decides roughly. Turns are too short for a car that appears from nowhere.
		if (Lane.bTurn || Lane.Length < 900 || FVector::Dist2D(Lane.Points[Lane.Points.Num() / 2], Near) > MaxDistance + Lane.Length)
		{
			continue;
		}
		for (float Along = 450; Along < Lane.Length - 400; Along += 900)
		{
			FVector Direction;
			const FVector At = City().GetLanePoint(Lane.Id, Along, &Direction);
			const FVector Way = Near - At;
			const double Distance = Way.Size2D();
			if (Distance < MinDistance || Distance > MaxDistance || FMath::Abs(Way.Z) > 1500 || (Roads && !Roads->IsLoop(Lane.Id)))
			{
				continue;
			}
			// Behind the player, looking at the player, and near rather than far
			double Score = (Direction | Way.GetSafeNormal2D()) * 3000 + (Look.GetSafeNormal2D() | Way.GetSafeNormal2D()) * 2500 + (Moving.GetSafeNormal2D() | Way.GetSafeNormal2D()) * 1500 - Distance * 0.3;
			if (Score > BestScore && !(bHidden && Roads && Roads->IsInView(At + FVector(0, 0, 80))))
			{
				BestScore = Score;
				Out = FTransform(Direction.Rotation(), At + FVector(0, 0, 25));
			}
		}
	}
	return BestScore > -BIG_NUMBER / 2;
}

bool FNeonMission::FindParking(const FVector& Near, FTransform& Out) const
{
	float Along = 0;
	const int32 Lane = City().FindLane(Near, Along, nullptr, 9000);
	if (Lane == INDEX_NONE)
	{
		return false;
	}
	FVector Direction;
	const FVector At = City().GetLanePoint(Lane, Along, &Direction);
	// Cars drive on the left here, so the curb is on the left too.
	const FVector Left = FVector::CrossProduct(Direction, FVector::UpVector).GetSafeNormal2D();
	Out = FTransform(Direction.Rotation(), PutOnGround(At + Left * 90) + FVector(0, 0, 25));
	return true;
}

bool FNeonMission::StartHunter(FNeonHunter& Hunter, FName Kind, const FLinearColor& Paint, float Skill, double Distance)
{
	FTransform Where;
	if (!FindLanePlace(GetPlayerPlace(), Distance, Distance * 2, true, Where))
	{
		return false;
	}
	ANeonVehicle* Car = SpawnCar(Kind, Where, &Paint);
	if (!Car)
	{
		return false;
	}
	Hunter = FNeonHunter();
	Hunter.Car = Car;
	Hunter.Skill = Skill;
	Car->SetLights(true, false);
	Car->SetDriverVisible(true);
	if (UNeonDriver* Driver = UNeonDriver::Attach(Car))
	{
		Driver->Chase(GetPlayerCar() ? static_cast<AActor*>(GetPlayerCar()) : GetPlayer(), Skill);
	}
	return true;
}

int32 FNeonMission::TickHunter(FNeonHunter& Hunter, float DeltaTime, float LostDistance, float LostSeconds)
{
	ANeonVehicle* Car = Hunter.Car.Get();
	if (Hunter.bBeaten || !Car)
	{
		return 0;
	}
	UNeonDriver* Driver = UNeonDriver::Attach(Car);
	AActor* Target = GetPlayerCar() ? static_cast<AActor*>(GetPlayerCar()) : GetPlayer();
	if (Car->IsWrecked())
	{
		Hunter.bBeaten = true;
		if (Driver)
		{
			Driver->Stop();
		}
		return 2;
	}
	// The player can change cars.
	if (Driver && Driver->GetOther() != Target)
	{
		Driver->Chase(Target, Hunter.Skill);
	}
	const double Distance = FVector::Dist2D(Car->GetActorLocation(), GetPlayerPlace());
	Hunter.AwaySeconds = Distance > LostDistance ? Hunter.AwaySeconds + DeltaTime : FMath::Max(0.0f, Hunter.AwaySeconds - DeltaTime * 2);
	if (Hunter.AwaySeconds > LostSeconds)
	{
		Hunter.bBeaten = true;
		if (Driver)
		{
			Driver->Cruise();
		}
		return 1;
	}
	return 0;
}

void FNeonMission::KeepNear(const FVector& Center, float Radius, float DeltaTime, const TCHAR* Warning, const TCHAR* Reason, float Patience)
{
	if (FVector::Dist2D(GetPlayerPlace(), Center) < Radius)
	{
		AwaySeconds = 0;
		return;
	}
	if (AwaySeconds == 0)
	{
		Warned = Warning;
		PlaySound(TEXT("Warning"));
	}
	AwaySeconds += DeltaTime;
	if (AwaySeconds > Patience)
	{
		Fail(Reason);
	}
}
