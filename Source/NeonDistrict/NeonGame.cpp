#include "NeonGame.h"

#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"

static const TCHAR* Slot = TEXT("Amagiri");

UNeonGame* UNeonGame::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World && World->GetGameInstance() ? World->GetGameInstance()->GetSubsystem<UNeonGame>() : nullptr;
}

void UNeonGame::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	StartNew();
}

bool UNeonGame::HasSave() const
{
	return UGameplayStatics::DoesSaveGameExist(Slot, 0);
}

void UNeonGame::StartNew()
{
	Progress = NewObject<UNeonSave>(this);
	PlayingSince = FPlatformTime::Seconds();
}

bool UNeonGame::Load()
{
	UNeonSave* Found = HasSave() ? Cast<UNeonSave>(UGameplayStatics::LoadGameFromSlot(Slot, 0)) : nullptr;
	if (Found)
	{
		Progress = Found;
		PlayingSince = FPlatformTime::Seconds();
	}
	return Found != nullptr;
}

bool UNeonGame::Save()
{
	OnSaving.Broadcast(*Progress);
	Progress->SecondsPlayed += FPlatformTime::Seconds() - PlayingSince;
	PlayingSince = FPlatformTime::Seconds();
	Progress->SavedAt = FDateTime::Now();
	return UGameplayStatics::SaveGameToSlot(Progress, Slot, 0);
}

void UNeonGame::AddMoney(int32 Yen)
{
	Progress->Money = FMath::Max(0, Progress->Money + Yen);
}
