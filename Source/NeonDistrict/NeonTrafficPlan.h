#pragma once

#include "CoreMinimal.h"

struct FNeonCrosswalk;
struct FNeonLane;

/** A place where another lane comes so close that only one car fits. */
struct FNeonClash
{
	enum class EKind : uint8
	{
		/** Both lanes start at the same point. */
		Split,
		/** Both lanes end at the same point. */
		Merge,
		Cross
	};
	EKind Kind = EKind::Cross;
	int32 Other = INDEX_NONE;
	/** On this lane, from its start */
	float From = 0;
	float To = 0;
	/** The same place on the other lane */
	float OtherFrom = 0;
	float OtherTo = 0;
	/** Cars of this lane let the other ones pass first. */
	bool bYield = false;
};

/** Clashes without room for a waiting car between them. A car enters only when it can drive through all of them. */
struct FNeonBlock
{
	float From = 0;
	float To = 0;
	/** Where the nose of a waiting car stops. Below 0 is on the lane before. */
	float Hold = 0;
	TArray<int32> Clashes;
};

/** A crosswalk that a lane passes. */
struct FNeonZebra
{
	int32 Crosswalk = INDEX_NONE;
	float From = 0;
	float To = 0;
};

/** What the traffic knows about one lane. */
struct FNeonLanePlan
{
	/** Highest speed every 2 m: slow before curves */
	TArray<float> Limits;
	TArray<FNeonClash> Clashes;
	TArray<FNeonBlock> Blocks;
	TArray<FNeonZebra> Zebras;
	TArray<int32> Before;
	/** Degrees from start to end, positive to the right */
	float Turn = 0;
	/** How far a car can go on from the end until a road leaves the city, up to 1 km */
	float Room = 0;

	float GetLimit(float Along) const;
};

/** Works out once what the traffic needs to know about the lanes. */
class FNeonTrafficPlan
{
public:
	/** Takes about a tenth of a second and only reads the lanes, so it can run on any thread. */
	void Build(const TArray<FNeonLane>& Lanes, const TArray<FNeonCrosswalk>& Crosswalks);

	const FNeonLanePlan& operator[](int32 Lane) const { return Plans[Lane]; }

	/** Places where a car can appear: lane and distance from its start. Busy roads have more of them. */
	TArray<TPair<int32, float>> Spots;

private:
	void FindLimits(const TArray<FNeonLane>& Lanes);
	void FindZebras(const TArray<FNeonLane>& Lanes, const TArray<FNeonCrosswalk>& Crosswalks);
	void FindClashes(const TArray<FNeonLane>& Lanes);
	void FindBlocks(const TArray<FNeonLane>& Lanes);
	void ReadYields();
	void FindRoom(const TArray<FNeonLane>& Lanes);
	void FindSpots(const TArray<FNeonLane>& Lanes);

	TArray<FNeonLanePlan> Plans;
};
