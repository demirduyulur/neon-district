#include "NeonCourier.h"

#include "Engine/World.h"
#include "NeonAudio.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonGame.h"
#include "NeonHudModel.h"
#include "NeonInteractions.h"
#include "NeonMissionSettings.h"
#include "NeonMissions.h"
#include "NeonPolice.h"
#include "NeonVehicle.h"

// Where parcels wait: named places and how far beside them, so that no booth stands on top of another marker
static const TCHAR* const BoothPlaces[] = {TEXT("StationFront"), TEXT("EastAvenue"), TEXT("NorthAvenue"), TEXT("WestFork"), TEXT("BackAlley2")};
static const FName GoalId = TEXT("CourierGoal");

static void PlaySound(UWorld& World, FName Name)
{
	if (UNeonAudio* Audio = UNeonAudio::Get(&World))
	{
		Audio->Play(Name);
	}
}

void FNeonCourier::FindBooths(UWorld& World)
{
	const UNeonCity* City = UNeonCity::Get(&World);
	for (const TCHAR* Name : BoothPlaces)
	{
		FTransform Place;
		if (City->FindPlace(Name, Place))
		{
			FBooth& Booth = Booths.AddDefaulted_GetRef();
			Booth.Id = FName(FString(TEXT("Courier")) + Name);
			Booth.At = Place.GetLocation();
			City->FindGround(Place.GetLocation() + FVector(0, 0, 150), Booth.At, 1200);
		}
	}
}

void FNeonCourier::ShowBooths(UWorld& World)
{
	for (int32 Index = 0; Index < Booths.Num(); ++Index)
	{
		FBooth& Booth = Booths[Index];
		UNeonHudModel::Get(&World)->SetMarker(Booth.Id, ENeonMarker::Person, Booth.At, TEXT("Courier job"));
		FNeonInteraction Use;
		Use.Prompt = TEXT("Take a parcel");
		Use.At = Booth.At;
		Use.Radius = 220;
		Use.IsPossible = [this, &World]
		{
			const UNeonPolice* Police = UNeonPolice::Get(&World);
			return !bBusy && (!Police || Police->GetWanted() == 0);
		};
		Use.OnDone = [this, Index] { Wanted = Index; };
		Booth.Use = UNeonInteractions::Get(&World)->Add(Use);
	}
	bShown = true;
}

void FNeonCourier::HideBooths(UWorld& World)
{
	for (FBooth& Booth : Booths)
	{
		UNeonHudModel::Get(&World)->RemoveMarker(Booth.Id);
		UNeonInteractions::Get(&World)->Remove(Booth.Use);
	}
	bShown = false;
}

void FNeonCourier::Take(UWorld& World, const FVector& From)
{
	const UNeonCity* City = UNeonCity::Get(&World);
	const TArray<FNeonWalkNode>& Nodes = City->GetWalkNodes();
	const int32 Start = City->FindWalkNode(From, 6000);
	float Way = 0;
	for (int32 Try = 0; Try < 40 && Way == 0; ++Try)
	{
		const int32 Node = FMath::RandHelper(Nodes.Num());
		const double Distance = FVector::Dist2D(Nodes[Node].At, From);
		if (Nodes[Node].Radius < 150 || Distance < 18000 || Distance > 42000)
		{
			continue;
		}
		const TArray<int32> Route = City->FindWalkRoute(Start, Node);
		for (int32 Index = 1; Index < Route.Num(); ++Index)
		{
			Way += FVector::Dist2D(Nodes[Route[Index - 1]].At, Nodes[Route[Index]].At);
		}
		Goal = Nodes[Node].At;
	}
	if (Way == 0)
	{
		return;
	}
	City->FindGround(Goal + FVector(0, 0, 150), Goal, 1200);
	const UNeonMissionSettings& Settings = *GetDefault<UNeonMissionSettings>();
	Pay = Settings.CourierBase + FMath::RoundToInt(Way / 10000) * Settings.CourierPer100Meters;
	HideBooths(World);
	bBusy = true;
	++Jobs;

	UNeonHudModel* Hud = UNeonHudModel::Get(&World);
	const FString Street = City->GetStreetName(Goal);
	Hud->SetMarker(GoalId, ENeonMarker::Goal, Goal, Street);
	Hud->SetObjective(FString::Printf(TEXT("Bring the parcel to %s (¥%s)"), Street.IsEmpty() ? TEXT("the marked place") : *Street, *FText::AsNumber(Pay).ToString()));
	// Enough for somebody who jogs, comfortable with a car
	Hud->StartTimer(25 + Way / 480);
	static const TCHAR* const Lines[] = {
		TEXT("Small box, short way. It ticks a little. Probably a clock."),
		TEXT("Handle with care. Or at least quickly."),
		TEXT("The sender wrote \"don't smell it\". So don't."),
		TEXT("It's soup. Drive like you love soup."),
		TEXT("Fragile, says the label. So does mine."),
	};
	Hud->Say(TEXT("Tomoe"), Lines[Jobs % UE_ARRAY_COUNT(Lines)]);
	PlaySound(World, TEXT("Accept"));
}

void FNeonCourier::Deliver(UWorld& World)
{
	UNeonHudModel* Hud = UNeonHudModel::Get(&World);
	Stop(World);
	if (UNeonGame* Game = UNeonGame::Get(&World))
	{
		Game->AddMoney(Pay);
	}
	Hud->Notify(FString::Printf(TEXT("+ ¥%s"), *FText::AsNumber(Pay).ToString()));
	static const TCHAR* const Lines[] = {
		TEXT("Delivered. They even smiled. Suspicious."),
		TEXT("On time. I'll tell the others it can be done."),
		TEXT("Paid. Buy yourself a dry pair of socks."),
	};
	Hud->Say(TEXT("Tomoe"), Lines[Jobs % UE_ARRAY_COUNT(Lines)]);
	PlaySound(World, TEXT("Money"));
}

void FNeonCourier::Stop(UWorld& World)
{
	UNeonHudModel* Hud = UNeonHudModel::Get(&World);
	if (!Hud)
	{
		return;
	}
	if (bBusy)
	{
		Hud->RemoveMarker(GoalId);
		Hud->SetObjective(FString());
		Hud->StopTimer();
	}
	if (bShown)
	{
		HideBooths(World);
	}
	bBusy = false;
	Wanted = INDEX_NONE;
	Pause = 20;
}

void FNeonCourier::Tick(UWorld& World, float DeltaTime)
{
	if (Booths.Num() == 0)
	{
		FindBooths(World);
	}
	if (!bBusy)
	{
		Pause -= DeltaTime;
		if (!bShown && Pause <= 0)
		{
			ShowBooths(World);
		}
		if (Booths.IsValidIndex(Wanted))
		{
			Take(World, Booths[Wanted].At);
		}
		Wanted = INDEX_NONE;
		return;
	}
	const ANeonCharacter* Player = ANeonCharacter::Get(&World);
	const ANeonVehicle* Car = Player->GetVehicle();
	const double Distance = FVector::Dist2D(UNeonMissions::GetFeet(*Player), Goal);
	if (Distance < (Car ? 900 : 350) && (!Car || Car->GetSpeed() < 12))
	{
		Deliver(World);
	}
	else if (UNeonHudModel::Get(&World)->GetTimer() == 0)
	{
		Stop(World);
		UNeonHudModel::Get(&World)->Say(TEXT("Tomoe"), TEXT("Too late. They ordered again. From somebody else."));
		PlaySound(World, TEXT("MissionFailed"));
	}
}
