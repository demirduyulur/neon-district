#pragma once

#include "CoreMinimal.h"
#include "GameFramework/SaveGame.h"
#include "Subsystems/GameInstanceSubsystem.h"

#include "NeonGame.generated.h"

DECLARE_MULTICAST_DELEGATE(FNeonEvent);

/** What the save file holds. */
UCLASS()
class UNeonSave : public USaveGame
{
	GENERATED_BODY()

public:
	UPROPERTY()
	int32 Money = 0;

	/** Names of finished missions */
	UPROPERTY()
	TArray<FName> MissionsDone;

	UPROPERTY()
	bool bHasPlace = false;

	UPROPERTY()
	FTransform Place;

	/** The car the player left last, or None. */
	UPROPERTY()
	FName VehicleKind;

	UPROPERTY()
	FTransform VehiclePlace;

	UPROPERTY()
	FLinearColor VehiclePaint = FLinearColor::White;

	UPROPERTY()
	double SecondsPlayed = 0;

	UPROPERTY()
	FDateTime SavedAt;
};

/** The player's progress. It lives as long as the app does and writes the save file. */
UCLASS()
class UNeonGame : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	static UNeonGame* Get(const UObject* WorldContext);

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;

	bool HasSave() const;
	/** Forgets all progress, but only overwrites the file at the next Save. */
	void StartNew();
	/** False if there is no readable file. */
	bool Load();
	/** Asks the listeners of OnSaving for their part, then writes the file. */
	bool Save();
	/** Player and missions fill in their part here. */
	DECLARE_MULTICAST_DELEGATE_OneParam(FNeonSaving, UNeonSave&);
	FNeonSaving OnSaving;

	UNeonSave& GetProgress() const { return *Progress; }
	void AddMoney(int32 Yen);
	bool IsMissionDone(FName Mission) const { return Progress->MissionsDone.Contains(Mission); }
	void SetMissionDone(FName Mission) { Progress->MissionsDone.AddUnique(Mission); }

private:
	UPROPERTY()
	TObjectPtr<UNeonSave> Progress;

	double PlayingSince = 0;
};
