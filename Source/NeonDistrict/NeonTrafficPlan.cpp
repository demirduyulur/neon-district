#include "NeonTrafficPlan.h"

#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "NeonCity.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

static constexpr float LimitStep = 200;
/** Sideways force in a curve that feels calm, in cm/s² */
static constexpr float CurveForce = 260;
static constexpr float CurveBrake = 180;
/** Middle lines closer than this only leave room for one car. */
static constexpr float ClashWidth = 250;
/** Less free road than this between two clashes, and a waiting car would block one of them. */
static constexpr float CarRoom = 700;

/** Points on a lane in even steps */
struct FLaneSteps
{
	TArray<FVector> At;
	float Step = 0;

	FLaneSteps(const FNeonLane& Lane, float WantedStep)
	{
		const int32 Count = FMath::Max(1, FMath::RoundToInt32(Lane.Length / WantedStep));
		Step = Lane.Length / Count;
		int32 Piece = 0;
		for (int32 Index = 0; Index <= Count; ++Index)
		{
			const float Along = Step * Index;
			while (Piece < Lane.Points.Num() - 2 && Lane.Along[Piece + 1] < Along)
			{
				++Piece;
			}
			const float Length = FMath::Max(Lane.Along[Piece + 1] - Lane.Along[Piece], 0.01f);
			At.Add(FMath::Lerp(Lane.Points[Piece], Lane.Points[Piece + 1], static_cast<double>(FMath::Clamp((Along - Lane.Along[Piece]) / Length, 0.0f, 1.0f))));
		}
	}
};

float FNeonLanePlan::GetLimit(float Along) const
{
	const float At = FMath::Clamp(Along / LimitStep, 0.0f, static_cast<float>(Limits.Num() - 1));
	const int32 Index = FMath::Min(FMath::FloorToInt32(At), Limits.Num() - 1);
	return FMath::Lerp(Limits[Index], Limits[FMath::Min(Index + 1, Limits.Num() - 1)], At - Index);
}

void FNeonTrafficPlan::Build(const TArray<FNeonLane>& Lanes, const TArray<FNeonCrosswalk>& Crosswalks)
{
	Plans.SetNum(Lanes.Num());
	for (const FNeonLane& Lane : Lanes)
	{
		for (const int32 Next : Lane.Next)
		{
			Plans[Next].Before.Add(Lane.Id);
		}
	}
	FindLimits(Lanes);
	FindZebras(Lanes, Crosswalks);
	FindClashes(Lanes);
	ReadYields();
	FindBlocks(Lanes);
	FindRoom(Lanes);
	FindSpots(Lanes);
}

void FNeonTrafficPlan::FindLimits(const TArray<FNeonLane>& Lanes)
{
	for (const FNeonLane& Lane : Lanes)
	{
		FNeonLanePlan& Plan = Plans[Lane.Id];
		const FVector2D First = FVector2D(Lane.Points[1] - Lane.Points[0]).GetSafeNormal();
		const FVector2D Last = FVector2D(Lane.Points.Last() - Lane.Points.Last(1)).GetSafeNormal();
		Plan.Turn = FMath::RadiansToDegrees(FMath::Atan2(First ^ Last, First | Last));

		const FLaneSteps Steps(Lane, 100);
		const int32 Count = FMath::CeilToInt32(Lane.Length / LimitStep) + 1;
		for (int32 Index = 0; Index < Count; ++Index)
		{
			// Direction 2 m before and after
			const int32 Middle = FMath::RoundToInt32(Index * LimitStep / Steps.Step);
			const int32 Reach = FMath::Max(1, FMath::RoundToInt32(200 / Steps.Step));
			const auto At = [&Steps](int32 Step) { return FVector2D(Steps.At[FMath::Clamp(Step, 0, Steps.At.Num() - 1)]); };
			const FVector2D Before = At(Middle) - At(Middle - Reach);
			const FVector2D After = At(Middle + Reach) - At(Middle);
			float Limit = Lane.Speed;
			if (!Before.IsNearlyZero() && !After.IsNearlyZero())
			{
				const double Angle = FMath::Abs(FMath::Atan2(Before ^ After, Before | After));
				const double Radius = (Before.Size() + After.Size()) / 2 / FMath::Max(Angle, 0.001);
				Limit = FMath::Min(Limit, FMath::Max(280.0f, FMath::Sqrt(CurveForce * static_cast<float>(Radius))));
			}
			Plan.Limits.Add(Limit);
		}
		for (int32 Index = Plan.Limits.Num() - 2; Index >= 0; --Index)
		{
			Plan.Limits[Index] = FMath::Min(Plan.Limits[Index], FMath::Sqrt(FMath::Square(Plan.Limits[Index + 1]) + 2 * CurveBrake * LimitStep));
		}
	}
}

void FNeonTrafficPlan::FindZebras(const TArray<FNeonLane>& Lanes, const TArray<FNeonCrosswalk>& Crosswalks)
{
	for (int32 Index = 0; Index < Crosswalks.Num(); ++Index)
	{
		const FVector* Corners = Crosswalks[Index].Corners;
		FBox Area(ForceInit);
		for (int32 Corner = 0; Corner < 4; ++Corner)
		{
			Area += Corners[Corner];
		}
		for (const FNeonLane& Lane : Lanes)
		{
			if (!FBox(Lane.Points).ExpandBy(FVector(10, 10, 300)).Intersect(Area))
			{
				continue;
			}
			const FLaneSteps Steps(Lane, 50);
			FNeonZebra Found;
			for (int32 Step = 0; Step < Steps.At.Num(); ++Step)
			{
				int32 Sides = 0;
				for (int32 Corner = 0; Corner < 4; ++Corner)
				{
					const FVector2D Edge(Corners[(Corner + 1) % 4] - Corners[Corner]);
					Sides += (Edge ^ FVector2D(Steps.At[Step] - Corners[Corner])) > 0 ? 1 : -1;
				}
				if (FMath::Abs(Sides) == 4 && FMath::Abs(Steps.At[Step].Z - Area.GetCenter().Z) < 300)
				{
					if (Found.Crosswalk == INDEX_NONE)
					{
						Found.Crosswalk = Index;
						Found.From = Step * Steps.Step;
					}
					Found.To = Step * Steps.Step;
				}
			}
			if (Found.Crosswalk != INDEX_NONE)
			{
				Plans[Lane.Id].Zebras.Add(Found);
			}
		}
	}
	for (FNeonLanePlan& Plan : Plans)
	{
		Plan.Zebras.Sort([](const FNeonZebra& A, const FNeonZebra& B) { return A.From < B.From; });
	}
}

void FNeonTrafficPlan::FindClashes(const TArray<FNeonLane>& Lanes)
{
	TArray<FLaneSteps> Steps;
	Steps.Reserve(Lanes.Num());
	TMap<FIntPoint, TArray<FIntPoint, TInlineAllocator<8>>> Grid;
	const auto GetSquare = [](const FVector& At) { return FIntPoint(FMath::FloorToInt32(At.X / ClashWidth), FMath::FloorToInt32(At.Y / ClashWidth)); };
	for (const FNeonLane& Lane : Lanes)
	{
		Steps.Emplace(Lane, 60);
		for (int32 Step = 0; Step < Steps.Last().At.Num(); ++Step)
		{
			Grid.FindOrAdd(GetSquare(Steps.Last().At[Step])).Add(FIntPoint(Lane.Id, Step));
		}
	}

	/** The part of another lane that is too close */
	struct FNear
	{
		int32 From = MAX_int32;
		int32 To = -1;
		int32 OtherFrom = MAX_int32;
		int32 OtherTo = -1;
	};
	for (const FNeonLane& Lane : Lanes)
	{
		TMap<int32, TArray<FNear, TInlineAllocator<2>>> Near;
		const TArray<FVector>& Mine = Steps[Lane.Id].At;
		for (int32 Step = 0; Step < Mine.Num(); ++Step)
		{
			const FIntPoint Middle = GetSquare(Mine[Step]);
			for (int32 Square = 0; Square < 9; ++Square)
			{
				const TArray<FIntPoint, TInlineAllocator<8>>* Items = Grid.Find(Middle + FIntPoint(Square % 3 - 1, Square / 3 - 1));
				for (int32 Index = 0; Items && Index < Items->Num(); ++Index)
				{
					const int32 Other = (*Items)[Index].X;
					const int32 OtherStep = (*Items)[Index].Y;
					const FVector Way = Steps[Other].At[OtherStep] - Mine[Step];
					if (Other == Lane.Id || Way.SizeSquared2D() > FMath::Square(ClashWidth) || FMath::Abs(Way.Z) > 250)
					{
						continue;
					}
					TArray<FNear, TInlineAllocator<2>>& Parts = Near.FindOrAdd(Other);
					// Two lanes can touch, part and touch again.
					if (Parts.IsEmpty() || Step > Parts.Last().To + 6)
					{
						Parts.AddDefaulted();
					}
					FNear& Part = Parts.Last();
					Part.From = FMath::Min(Part.From, Step);
					Part.To = FMath::Max(Part.To, Step);
					Part.OtherFrom = FMath::Min(Part.OtherFrom, OtherStep);
					Part.OtherTo = FMath::Max(Part.OtherTo, OtherStep);
				}
			}
		}
		for (const auto& [OtherId, Parts] : Near)
		{
			const FNeonLane& Other = Lanes[OtherId];
			// Lanes that follow each other or run side by side don't count.
			if (Lane.Next.Contains(OtherId) || Other.Next.Contains(Lane.Id) || Lane.Left == OtherId || Lane.Right == OtherId)
			{
				continue;
			}
			for (const FNear& Part : Parts)
			{
				FNeonClash& Clash = Plans[Lane.Id].Clashes.AddDefaulted_GetRef();
				Clash.Other = OtherId;
				Clash.From = FMath::Max(0.0f, (Part.From - 1) * Steps[Lane.Id].Step);
				Clash.To = FMath::Min(Lane.Length, (Part.To + 1) * Steps[Lane.Id].Step);
				Clash.OtherFrom = FMath::Max(0.0f, (Part.OtherFrom - 1) * Steps[OtherId].Step);
				Clash.OtherTo = FMath::Min(Other.Length, (Part.OtherTo + 1) * Steps[OtherId].Step);
				const bool bSameStart = FVector::Dist(Lane.Points[0], Other.Points[0]) < 60;
				const bool bSameEnd = FVector::Dist(Lane.Points.Last(), Other.Points.Last()) < 60;
				if (bSameStart && Part.From == 0 && Part.OtherFrom == 0)
				{
					Clash.Kind = FNeonClash::EKind::Split;
				}
				else if (bSameEnd && Part.To == Mine.Num() - 1 && Part.OtherTo == Steps[OtherId].At.Num() - 1)
				{
					Clash.Kind = FNeonClash::EKind::Merge;
				}
			}
		}
	}
}

void FNeonTrafficPlan::ReadYields()
{
	// UNeonCity leaves this list out, because only the traffic needs it.
	FString Text;
	TSharedPtr<FJsonObject> Root;
	const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
	if (!FFileHelper::LoadFileToString(Text, *(UNeonCity::GetFolder() / TEXT("city.json"))) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root || !Root->TryGetArrayField(TEXT("lanes"), Values))
	{
		return;
	}
	for (int32 Lane = 0; Lane < FMath::Min(Values->Num(), Plans.Num()); ++Lane)
	{
		const TArray<TSharedPtr<FJsonValue>>* First = nullptr;
		if ((*Values)[Lane]->AsObject()->TryGetArrayField(TEXT("yield"), First))
		{
			for (FNeonClash& Clash : Plans[Lane].Clashes)
			{
				Clash.bYield = First->ContainsByPredicate([&Clash](const TSharedPtr<FJsonValue>& Value) { return static_cast<int32>(Value->AsNumber()) == Clash.Other; });
			}
		}
	}
}

void FNeonTrafficPlan::FindBlocks(const TArray<FNeonLane>& Lanes)
{
	for (const FNeonLane& Lane : Lanes)
	{
		FNeonLanePlan& Plan = Plans[Lane.Id];
		Plan.Clashes.Sort([](const FNeonClash& A, const FNeonClash& B) { return A.From < B.From; });
		for (int32 Index = 0; Index < Plan.Clashes.Num(); ++Index)
		{
			const FNeonClash& Clash = Plan.Clashes[Index];
			if (Clash.Kind == FNeonClash::EKind::Split)
			{
				continue;
			}
			if (Plan.Blocks.IsEmpty() || Clash.From - Plan.Blocks.Last().To > CarRoom)
			{
				FNeonBlock& Block = Plan.Blocks.AddDefaulted_GetRef();
				Block.From = Clash.From;
				Block.To = Clash.To;
			}
			Plan.Blocks.Last().To = FMath::Max(Plan.Blocks.Last().To, Clash.To);
			Plan.Blocks.Last().Clashes.Add(Index);
		}
		for (FNeonBlock& Block : Plan.Blocks)
		{
			// A waiting car doesn't stand on a crosswalk, and near the start it stays behind the stop line.
			Block.Hold = Block.From - 60;
			for (int32 Index = Plan.Zebras.Num() - 1; Index >= 0; --Index)
			{
				if (Plan.Zebras[Index].From < Block.Hold + 40 && Plan.Zebras[Index].To > Block.Hold - 560)
				{
					Block.Hold = Plan.Zebras[Index].From - 80;
				}
			}
			if (Block.Hold < 350)
			{
				Block.Hold = -40;
			}
		}
	}
}

void FNeonTrafficPlan::FindRoom(const TArray<FNeonLane>& Lanes)
{
	bool bChanged = true;
	for (int32 Round = 0; bChanged && Round < 200; ++Round)
	{
		bChanged = false;
		for (const FNeonLane& Lane : Lanes)
		{
			float Room = 0;
			for (const int32 Next : Lane.Next)
			{
				Room = FMath::Max(Room, FMath::Min(100000.0f, Lanes[Next].Length + Plans[Next].Room));
			}
			if (Room > Plans[Lane.Id].Room + 1)
			{
				Plans[Lane.Id].Room = Room;
				bChanged = true;
			}
		}
	}
}

void FNeonTrafficPlan::FindSpots(const TArray<FNeonLane>& Lanes)
{
	for (const FNeonLane& Lane : Lanes)
	{
		if (Lane.bTurn || Lane.Next.IsEmpty() || Plans[Lane.Id].Room < 20000)
		{
			continue;
		}
		const float Step = Lane.Speed > 1200 ? 700 : Lane.Speed > 900 ? 1000 : 1700;
		for (float Along = 500; Along < Lane.Length - 700; Along += Step)
		{
			Spots.Emplace(Lane.Id, Along);
		}
	}
}
