#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"

#include "NeonCity.generated.h"

/** One lane in its direction of travel. Cars continue on one of the lanes in Next. */
struct FNeonLane
{
	int32 Id = 0;
	FName Road;
	TArray<FVector> Points;
	/** Distance from the start to each point, in cm. */
	TArray<float> Along;
	float Length = 0;
	float Width = 300;
	/** Usual speed in cm per second. */
	float Speed = 900;
	TArray<int32> Next;
	/** Neighbors with the same direction, or -1. */
	int32 Left = INDEX_NONE;
	int32 Right = INDEX_NONE;
	/** The end of the lane is a stop line, and this signal group has to be green to pass it. -1 without a traffic light. */
	int32 Signal = INDEX_NONE;
	bool bTurn = false;
};

/** A point that people walk through. Radius is the free space around it. */
struct FNeonWalkNode
{
	FVector At = FVector::ZeroVector;
	float Radius = 100;
	TArray<int32> Edges;
};

struct FNeonWalkEdge
{
	int32 A = 0;
	int32 B = 0;
	float Width = 200;
	/** On crosswalks: the signal group that has to be green. */
	int32 Signal = INDEX_NONE;

	int32 Other(int32 Node) const { return Node == A ? B : A; }
};

/** A traffic light that the player sees. */
struct FNeonSignalHead
{
	FTransform At;
	int32 Group = 0;
	bool bForPeople = false;
};

struct FNeonCrosswalk
{
	int32 Group = INDEX_NONE;
	FVector Corners[4];
};

struct FNeonStreet
{
	FString Name;
	TArray<FVector2D> Points;
};

enum class ENeonLight : uint8
{
	Red,
	Yellow,
	Green
};

/**
 * The plan of the city: lanes, sidewalks, traffic lights and named places from Content/City/city.json.
 * Everything that drives, walks or shows a map asks this class. It only works in the District map.
 */
UCLASS()
class UNeonCity : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UNeonCity* Get(const UObject* WorldContext);

	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** False in test maps without streets. */
	bool IsReady() const { return Lanes.Num() > 0; }

	// Lanes
	const TArray<FNeonLane>& GetLanes() const { return Lanes; }
	/** A place on a lane, measured from its start. OutDirection points along the lane. */
	FVector GetLanePoint(int32 Lane, float Along, FVector* OutDirection = nullptr) const;
	/** The nearest lane, or -1 if none is within MaxDistance. With a heading it prefers lanes that go that way. */
	int32 FindLane(const FVector& At, float& OutAlong, const FVector* Heading = nullptr, float MaxDistance = 3000) const;
	/** The fastest way from the start of one lane to another, both included. Empty if there is none. */
	TArray<int32> FindRoute(int32 From, int32 To) const;

	// Sidewalks
	const TArray<FNeonWalkNode>& GetWalkNodes() const { return Nodes; }
	const TArray<FNeonWalkEdge>& GetWalkEdges() const { return Edges; }
	int32 FindWalkNode(const FVector& At, float MaxDistance = 5000) const;
	/** Nodes from one to another, both included. Empty if there is no way. */
	TArray<int32> FindWalkRoute(int32 From, int32 To) const;

	// Traffic lights
	ENeonLight GetLight(int32 Group) const;
	/** 0 if it's green now. */
	float GetSecondsToGreen(int32 Group) const;
	/** Seconds of green that are left, 0 if it isn't green. */
	float GetGreenLeft(int32 Group) const;
	const TArray<FNeonSignalHead>& GetSignalHeads() const { return Heads; }
	const TArray<FNeonCrosswalk>& GetCrosswalks() const { return Crosswalks; }

	// Places
	/** For example "Crossing" or "PowerBox1". */
	bool FindPlace(FName Name, FTransform& Out) const;
	const TMap<FName, FTransform>& GetPlaces() const { return Places; }
	const TArray<FTransform>& GetParking() const { return Parking; }
	const TArray<FNeonStreet>& GetStreets() const { return Streets; }
	/** The street at a place, or empty. */
	FString GetStreetName(const FVector& At) const;
	/** Puts a point onto the ground below or above it. */
	bool FindGround(const FVector& At, FVector& Out, float Reach = 1500) const;

	/** The part of the city that the minimap picture shows, in cm. X is up on the picture, Y to the right. */
	FBox2D GetMapArea() const { return MapArea; }
	static FString GetFolder();

private:
	struct FPhase
	{
		TArray<int32> Green;
		float Seconds = 0;
	};
	struct FSignal
	{
		TArray<FPhase> Phases;
		float Cycle = 0;
	};
	struct FGroupState
	{
		int32 Signal = INDEX_NONE;
		ENeonLight Light = ENeonLight::Green;
		float ToGreen = 0;
		float GreenLeft = 0;
	};

	bool Load();
#if !UE_BUILD_SHIPPING
	/** -NeonCityTest: searches many routes and prints how many exist. */
	void Test() const;
#endif
	void BuildGrids();
	void UpdateLights();

	TArray<FNeonLane> Lanes;
	TArray<FNeonWalkNode> Nodes;
	TArray<FNeonWalkEdge> Edges;
	TArray<FNeonSignalHead> Heads;
	TArray<FNeonCrosswalk> Crosswalks;
	TArray<FSignal> Signals;
	TArray<FGroupState> Groups;
	TMap<FName, FTransform> Places;
	TArray<FTransform> Parking;
	TArray<FNeonStreet> Streets;
	FBox2D MapArea = FBox2D(ForceInit);
	double Clock = 0;

	// Lane pieces and walk nodes by 20 m squares, for fast searches
	TMap<FIntPoint, TArray<FIntPoint>> LaneGrid;
	TMap<FIntPoint, TArray<int32>> NodeGrid;
};
