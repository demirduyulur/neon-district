#include "NeonCity.h"

#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

// Between two phases of a traffic light
static constexpr float YellowSeconds = 3;
static constexpr float AllRedSeconds = 2;
static constexpr double GridSize = 2000;

using FJsonList = TArray<TSharedPtr<FJsonValue>>;

static FIntPoint GetSquare(const FVector& At)
{
	return FIntPoint(FMath::FloorToInt32(At.X / GridSize), FMath::FloorToInt32(At.Y / GridSize));
}

static FVector ReadPoint(const TSharedPtr<FJsonValue>& Value)
{
	const FJsonList& Numbers = Value->AsArray();
	return FVector(Numbers[0]->AsNumber(), Numbers[1]->AsNumber(), Numbers.IsValidIndex(2) ? Numbers[2]->AsNumber() : 0);
}

static FTransform ReadSpot(const TSharedPtr<FJsonValue>& Value)
{
	const FJsonList& Numbers = Value->AsArray();
	return FTransform(FRotator(0, Numbers.IsValidIndex(3) ? Numbers[3]->AsNumber() : 0, 0), ReadPoint(Value));
}

static const FJsonList& GetList(const TSharedPtr<FJsonObject>& Object, const TCHAR* Name)
{
	static const FJsonList Nothing;
	const FJsonList* Found = nullptr;
	return Object->TryGetArrayField(Name, Found) ? *Found : Nothing;
}

UNeonCity* UNeonCity::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UNeonCity>() : nullptr;
}

FString UNeonCity::GetFolder()
{
	return FPaths::ProjectContentDir() / TEXT("City");
}

bool UNeonCity::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return Super::ShouldCreateSubsystem(Outer) && World && World->IsGameWorld();
}

TStatId UNeonCity::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UNeonCity, STATGROUP_Tickables);
}

void UNeonCity::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	if (GetWorld()->GetMapName().Contains(TEXT("District")) && Load())
	{
		BuildGrids();
		UpdateLights();
#if !UE_BUILD_SHIPPING
		if (FParse::Param(FCommandLine::Get(), TEXT("NeonCityTest")))
		{
			Test();
		}
#endif
	}
}

bool UNeonCity::Load()
{
	FString Text;
	TSharedPtr<FJsonObject> Root;
	if (!FFileHelper::LoadFileToString(Text, *(GetFolder() / TEXT("city.json"))) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root)
	{
		return false;
	}

	for (const TSharedPtr<FJsonValue>& Value : GetList(Root, TEXT("lanes")))
	{
		const TSharedPtr<FJsonObject>& From = Value->AsObject();
		FNeonLane& Lane = Lanes.AddDefaulted_GetRef();
		Lane.Id = From->GetIntegerField(TEXT("id"));
		Lane.Road = FName(*From->GetStringField(TEXT("road")));
		for (const TSharedPtr<FJsonValue>& Point : GetList(From, TEXT("points")))
		{
			Lane.Points.Add(ReadPoint(Point));
			Lane.Length += Lane.Points.Num() > 1 ? FVector::Dist(Lane.Points.Last(), Lane.Points.Last(1)) : 0;
			Lane.Along.Add(Lane.Length);
		}
		Lane.Width = From->GetNumberField(TEXT("width"));
		Lane.Speed = From->GetNumberField(TEXT("speed"));
		for (const TSharedPtr<FJsonValue>& Next : GetList(From, TEXT("next")))
		{
			Lane.Next.Add(static_cast<int32>(Next->AsNumber()));
		}
		Lane.Left = From->GetIntegerField(TEXT("left"));
		Lane.Right = From->GetIntegerField(TEXT("right"));
		Lane.Signal = From->GetIntegerField(TEXT("signal"));
		Lane.bTurn = From->GetStringField(TEXT("kind")) == TEXT("turn");
		// The code uses the id as the index.
		if (Lane.Id != Lanes.Num() - 1 || Lane.Points.Num() < 2)
		{
			Lanes.Empty();
			return false;
		}
	}

	const TSharedPtr<FJsonObject>& Walk = Root->GetObjectField(TEXT("walk"));
	for (const TSharedPtr<FJsonValue>& Value : GetList(Walk, TEXT("nodes")))
	{
		FNeonWalkNode& Node = Nodes.AddDefaulted_GetRef();
		Node.At = ReadPoint(Value);
		Node.Radius = Value->AsArray()[3]->AsNumber();
	}
	for (const TSharedPtr<FJsonValue>& Value : GetList(Walk, TEXT("edges")))
	{
		const FJsonList& Numbers = Value->AsArray();
		FNeonWalkEdge& Edge = Edges.AddDefaulted_GetRef();
		Edge.A = static_cast<int32>(Numbers[0]->AsNumber());
		Edge.B = static_cast<int32>(Numbers[1]->AsNumber());
		Edge.Width = Numbers[2]->AsNumber();
		Edge.Signal = static_cast<int32>(Numbers[3]->AsNumber());
		Nodes[Edge.A].Edges.Add(Edges.Num() - 1);
		Nodes[Edge.B].Edges.Add(Edges.Num() - 1);
	}

	for (const TSharedPtr<FJsonValue>& Value : GetList(Root, TEXT("signals")))
	{
		FSignal& Signal = Signals.AddDefaulted_GetRef();
		for (const TSharedPtr<FJsonValue>& From : GetList(Value->AsObject(), TEXT("phases")))
		{
			FPhase& Phase = Signal.Phases.AddDefaulted_GetRef();
			Phase.Seconds = From->AsObject()->GetNumberField(TEXT("seconds"));
			Signal.Cycle += Phase.Seconds + YellowSeconds + AllRedSeconds;
			for (const TSharedPtr<FJsonValue>& Group : GetList(From->AsObject(), TEXT("green")))
			{
				const int32 Index = static_cast<int32>(Group->AsNumber());
				Phase.Green.Add(Index);
				Groups.SetNum(FMath::Max(Groups.Num(), Index + 1));
				Groups[Index].Signal = Signals.Num() - 1;
			}
		}
	}
	for (const TSharedPtr<FJsonValue>& Value : GetList(Root, TEXT("heads")))
	{
		const FJsonList& Numbers = Value->AsArray();
		FNeonSignalHead& Head = Heads.AddDefaulted_GetRef();
		Head.At = ReadSpot(Value);
		Head.Group = static_cast<int32>(Numbers[4]->AsNumber());
		Head.bForPeople = Numbers[5]->AsString() == TEXT("walk");
	}
	for (const TSharedPtr<FJsonValue>& Value : GetList(Root, TEXT("crosswalks")))
	{
		FNeonCrosswalk& Crosswalk = Crosswalks.AddDefaulted_GetRef();
		Crosswalk.Group = Value->AsObject()->GetIntegerField(TEXT("group"));
		const FJsonList& Corners = GetList(Value->AsObject(), TEXT("corners"));
		for (int32 Corner = 0; Corner < 4 && Corner < Corners.Num(); ++Corner)
		{
			Crosswalk.Corners[Corner] = ReadPoint(Corners[Corner]);
		}
	}

	for (const auto& [Name, Value] : Root->GetObjectField(TEXT("places"))->Values)
	{
		Places.Add(FName(*FString(Name)), ReadSpot(Value));
	}
	for (const TSharedPtr<FJsonValue>& Value : GetList(Root, TEXT("parking")))
	{
		Parking.Add(ReadSpot(Value));
	}
	for (const TSharedPtr<FJsonValue>& Value : GetList(Root, TEXT("streets")))
	{
		FNeonStreet& Street = Streets.AddDefaulted_GetRef();
		Street.Name = Value->AsObject()->GetStringField(TEXT("name"));
		for (const TSharedPtr<FJsonValue>& Point : GetList(Value->AsObject(), TEXT("points")))
		{
			Street.Points.Add(FVector2D(ReadPoint(Point)));
		}
	}
	const TSharedPtr<FJsonObject>& Map = Root->GetObjectField(TEXT("minimap"));
	const FJsonList& Min = GetList(Map, TEXT("min"));
	const FJsonList& Max = GetList(Map, TEXT("max"));
	MapArea = FBox2D(FVector2D(Min[0]->AsNumber(), Min[1]->AsNumber()), FVector2D(Max[0]->AsNumber(), Max[1]->AsNumber()));
	return Lanes.Num() > 0;
}

void UNeonCity::BuildGrids()
{
	for (const FNeonLane& Lane : Lanes)
	{
		for (int32 Piece = 0; Piece + 1 < Lane.Points.Num(); ++Piece)
		{
			// Long pieces can cross several squares, so walk along them.
			const double Length = FVector::Dist2D(Lane.Points[Piece], Lane.Points[Piece + 1]);
			const int32 Steps = FMath::CeilToInt32(Length / (GridSize / 4)) + 1;
			for (int32 Step = 0; Step <= Steps; ++Step)
			{
				LaneGrid.FindOrAdd(GetSquare(FMath::Lerp(Lane.Points[Piece], Lane.Points[Piece + 1], static_cast<double>(Step) / Steps))).AddUnique(FIntPoint(Lane.Id, Piece));
			}
		}
	}
	for (int32 Node = 0; Node < Nodes.Num(); ++Node)
	{
		NodeGrid.FindOrAdd(GetSquare(Nodes[Node].At)).Add(Node);
	}
}

void UNeonCity::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (IsReady())
	{
		Clock += DeltaTime;
		UpdateLights();
	}
}

void UNeonCity::UpdateLights()
{
	for (FGroupState& State : Groups)
	{
		State.Light = ENeonLight::Red;
		State.ToGreen = BIG_NUMBER;
		State.GreenLeft = 0;
	}
	for (int32 Index = 0; Index < Signals.Num(); ++Index)
	{
		const FSignal& Signal = Signals[Index];
		if (Signal.Cycle <= 0)
		{
			continue;
		}
		// Neighbors don't switch at the same moment.
		const float Now = FMath::Fmod(Clock + Index * 13.0, static_cast<double>(Signal.Cycle));
		float Start = 0;
		for (const FPhase& Phase : Signal.Phases)
		{
			const float End = Start + Phase.Seconds;
			for (const int32 Group : Phase.Green)
			{
				FGroupState& State = Groups[Group];
				if (Now >= Start && Now < End)
				{
					State.Light = ENeonLight::Green;
					State.GreenLeft = End - Now;
				}
				else if (Now >= End && Now < End + YellowSeconds)
				{
					State.Light = ENeonLight::Yellow;
				}
				State.ToGreen = FMath::Min(State.ToGreen, State.Light == ENeonLight::Green ? 0 : FMath::Fmod(Start - Now + Signal.Cycle, Signal.Cycle));
			}
			Start = End + YellowSeconds + AllRedSeconds;
		}
	}
}

ENeonLight UNeonCity::GetLight(int32 Group) const
{
	return Groups.IsValidIndex(Group) ? Groups[Group].Light : ENeonLight::Green;
}

float UNeonCity::GetSecondsToGreen(int32 Group) const
{
	return Groups.IsValidIndex(Group) ? Groups[Group].ToGreen : 0;
}

float UNeonCity::GetGreenLeft(int32 Group) const
{
	return Groups.IsValidIndex(Group) ? Groups[Group].GreenLeft : BIG_NUMBER;
}

FVector UNeonCity::GetLanePoint(int32 LaneId, float Along, FVector* OutDirection) const
{
	const FNeonLane& Lane = Lanes[LaneId];
	const int32 Piece = FMath::Clamp(Algo::UpperBound(Lane.Along, Along) - 1, 0, Lane.Points.Num() - 2);
	const float Length = FMath::Max(Lane.Along[Piece + 1] - Lane.Along[Piece], 1.0f);
	const float Share = FMath::Clamp((Along - Lane.Along[Piece]) / Length, 0.0f, 1.0f);
	if (OutDirection)
	{
		// Turns gradually from the middle of one piece to the middle of the next, so that cars don't jerk at the points.
		const auto Direction = [&Lane](int32 Index) { return (Lane.Points[Index + 1] - Lane.Points[Index]).GetSafeNormal(); };
		const int32 Neighbor = FMath::Clamp(Share < 0.5f ? Piece - 1 : Piece + 1, 0, Lane.Points.Num() - 2);
		*OutDirection = FMath::Lerp(Direction(Piece), Direction(Neighbor), FMath::Abs(Share - 0.5f)).GetSafeNormal();
	}
	return FMath::Lerp(Lane.Points[Piece], Lane.Points[Piece + 1], static_cast<double>(Share));
}

int32 UNeonCity::FindLane(const FVector& At, float& OutAlong, const FVector* Heading, float MaxDistance) const
{
	int32 Best = INDEX_NONE;
	double BestScore = BIG_NUMBER;
	const FIntPoint Middle = GetSquare(At);
	const int32 Reach = FMath::CeilToInt32(MaxDistance / GridSize);
	for (int32 X = -Reach; X <= Reach; ++X)
	{
		for (int32 Y = -Reach; Y <= Reach; ++Y)
		{
			const TArray<FIntPoint>* Pieces = LaneGrid.Find(Middle + FIntPoint(X, Y));
			for (int32 Index = 0; Pieces && Index < Pieces->Num(); ++Index)
			{
				const FNeonLane& Lane = Lanes[(*Pieces)[Index].X];
				const int32 Piece = (*Pieces)[Index].Y;
				const FVector Point = FMath::ClosestPointOnSegment(At, Lane.Points[Piece], Lane.Points[Piece + 1]);
				const double Distance = FVector::Dist(At, Point);
				double Score = Distance;
				if (Heading)
				{
					const FVector Direction = (Lane.Points[Piece + 1] - Lane.Points[Piece]).GetSafeNormal2D();
					Score += (1 - (Direction | Heading->GetSafeNormal2D())) * 400;
				}
				if (Distance <= MaxDistance && Score < BestScore)
				{
					BestScore = Score;
					Best = Lane.Id;
					OutAlong = Lane.Along[Piece] + FVector::Dist(Lane.Points[Piece], Point);
				}
			}
		}
	}
	return Best;
}

/** Shortest way through a graph, with a straight-line guess of what is left. */
template <typename FForEachNext>
static TArray<int32> FindWay(int32 From, int32 To, FForEachNext ForEachNext, TFunctionRef<double(int32)> Guess)
{
	struct FOpen
	{
		int32 Item;
		double Cost;
		bool operator<(const FOpen& Other) const { return Cost < Other.Cost; }
	};
	TMap<int32, double> Costs;
	TMap<int32, int32> Before;
	TArray<FOpen> Open;
	Costs.Add(From, 0);
	Open.HeapPush({From, Guess(From)});
	while (Open.Num() > 0)
	{
		FOpen Current;
		Open.HeapPop(Current);
		if (Current.Item == To)
		{
			TArray<int32> Way = {To};
			while (Way.Last() != From)
			{
				Way.Add(Before[Way.Last()]);
			}
			Algo::Reverse(Way);
			return Way;
		}
		const double Cost = Costs[Current.Item];
		if (Current.Cost > Cost + Guess(Current.Item) + 0.01)
		{
			continue; // A shorter way was found after this entry.
		}
		ForEachNext(Current.Item, [&](int32 Next, double Step)
		{
			const double* Known = Costs.Find(Next);
			if (!Known || Cost + Step < *Known)
			{
				Costs.Add(Next, Cost + Step);
				Before.Add(Next, Current.Item);
				Open.HeapPush({Next, Cost + Step + Guess(Next)});
			}
		});
	}
	return {};
}

TArray<int32> UNeonCity::FindRoute(int32 From, int32 To) const
{
	if (!Lanes.IsValidIndex(From) || !Lanes.IsValidIndex(To))
	{
		return {};
	}
	return FindWay(From, To, [this](int32 Lane, auto Visit)
	{
		for (const int32 Next : Lanes[Lane].Next)
		{
			Visit(Next, Lanes[Lane].Length);
		}
		// Changing lanes costs a little, so routes don't zigzag.
		for (const int32 Side : {Lanes[Lane].Left, Lanes[Lane].Right})
		{
			if (Side != INDEX_NONE)
			{
				Visit(Side, 600);
			}
		}
	}, [this, To](int32 Lane) { return FVector::Dist2D(Lanes[Lane].Points[0], Lanes[To].Points[0]) * 0.8; });
}

int32 UNeonCity::FindWalkNode(const FVector& At, float MaxDistance) const
{
	int32 Best = INDEX_NONE;
	double BestDistance = MaxDistance;
	const FIntPoint Middle = GetSquare(At);
	const int32 Reach = FMath::CeilToInt32(MaxDistance / GridSize);
	for (int32 X = -Reach; X <= Reach; ++X)
	{
		for (int32 Y = -Reach; Y <= Reach; ++Y)
		{
			const TArray<int32>* Found = NodeGrid.Find(Middle + FIntPoint(X, Y));
			for (int32 Index = 0; Found && Index < Found->Num(); ++Index)
			{
				const double Distance = FVector::Dist(At, Nodes[(*Found)[Index]].At);
				if (Distance < BestDistance)
				{
					BestDistance = Distance;
					Best = (*Found)[Index];
				}
			}
		}
	}
	return Best;
}

TArray<int32> UNeonCity::FindWalkRoute(int32 From, int32 To) const
{
	if (!Nodes.IsValidIndex(From) || !Nodes.IsValidIndex(To))
	{
		return {};
	}
	return FindWay(From, To, [this](int32 Node, auto Visit)
	{
		for (const int32 Edge : Nodes[Node].Edges)
		{
			const int32 Other = Edges[Edge].Other(Node);
			Visit(Other, FVector::Dist(Nodes[Node].At, Nodes[Other].At));
		}
	}, [this, To](int32 Node) { return FVector::Dist(Nodes[Node].At, Nodes[To].At); });
}

bool UNeonCity::FindPlace(FName Name, FTransform& Out) const
{
	const FTransform* Found = Places.Find(Name);
	if (Found)
	{
		Out = *Found;
	}
	return Found != nullptr;
}

FString UNeonCity::GetStreetName(const FVector& At) const
{
	const FString* Best = nullptr;
	double BestDistance = 2500;
	for (const FNeonStreet& Street : Streets)
	{
		for (int32 Piece = 0; Piece + 1 < Street.Points.Num(); ++Piece)
		{
			const double Distance = FVector2D::Distance(FVector2D(At), FMath::ClosestPointOnSegment2D(FVector2D(At), Street.Points[Piece], Street.Points[Piece + 1]));
			if (Distance < BestDistance)
			{
				BestDistance = Distance;
				Best = &Street.Name;
			}
		}
	}
	return Best ? *Best : FString();
}

bool UNeonCity::FindGround(const FVector& At, FVector& Out, float Reach) const
{
	FHitResult Hit;
	if (GetWorld()->LineTraceSingleByObjectType(Hit, At + FVector(0, 0, Reach), At - FVector(0, 0, Reach), FCollisionObjectQueryParams(ECC_WorldStatic)))
	{
		Out = Hit.ImpactPoint;
		return true;
	}
	return false;
}

#if !UE_BUILD_SHIPPING
void UNeonCity::Test() const
{
	// Can every lane be reached from every other one, and how long does the search take?
	FRandomStream Dice(7);
	int32 Found = 0;
	int32 Walks = 0;
	int32 DeadEnds = 0;
	double Slowest = 0;
	double Total = 0;
	const int32 Tries = 300;
	for (int32 Try = 0; Try < Tries; ++Try)
	{
		const double Begun = FPlatformTime::Seconds();
		const bool bRoute = FindRoute(Dice.RandHelper(Lanes.Num()), Dice.RandHelper(Lanes.Num())).Num() > 0;
		const double Middle = FPlatformTime::Seconds();
		const bool bWalk = FindWalkRoute(Dice.RandHelper(Nodes.Num()), Dice.RandHelper(Nodes.Num())).Num() > 0;
		Slowest = FMath::Max3(Slowest, Middle - Begun, FPlatformTime::Seconds() - Middle);
		Total += FPlatformTime::Seconds() - Begun;
		Found += bRoute;
		Walks += bWalk;
	}
	for (const FNeonLane& Lane : Lanes)
	{
		DeadEnds += Lane.Next.IsEmpty();
	}
	UE_LOG(LogTemp, Display, TEXT("NEON_CITY lanes=%d dead_ends=%d nodes=%d edges=%d signals=%d places=%d parking=%d routes=%d/%d walks=%d/%d average_ms=%.3f slowest_ms=%.3f"),
		Lanes.Num(), DeadEnds, Nodes.Num(), Edges.Num(), Signals.Num(), Places.Num(), Parking.Num(), Found, Tries, Walks, Tries, Total / Tries * 1000, Slowest * 1000);
}
#endif
