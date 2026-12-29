#include "NeonInteractions.h"

#include "Engine/World.h"

UNeonInteractions* UNeonInteractions::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UNeonInteractions>() : nullptr;
}

int32 UNeonInteractions::Add(const FNeonInteraction& Interaction)
{
	Items.Add(++LastId, Interaction);
	return LastId;
}

void UNeonInteractions::Remove(int32& Id)
{
	Items.Remove(Id);
	Id = 0;
}

int32 UNeonInteractions::FindBest(const FVector& At, const FVector& Look, bool bInCar) const
{
	int32 Best = 0;
	double BestScore = BIG_NUMBER;
	for (const auto& [Id, Item] : Items)
	{
		const FVector Way = Item.GetPlace() - At;
		const double Distance = Way.Size2D();
		if (Distance > Item.Radius || FMath::Abs(Way.Z) > 250 || (bInCar && !Item.bFromCar) || (Item.IsPossible && !Item.IsPossible()))
		{
			continue;
		}
		// Things the player looks at win over things behind the back.
		const double Score = Distance - (Way.GetSafeNormal2D() | Look.GetSafeNormal2D()) * 60;
		if (Score < BestScore)
		{
			BestScore = Score;
			Best = Id;
		}
	}
	return Best;
}
