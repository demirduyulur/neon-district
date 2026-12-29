#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"

#include "NeonHudModel.generated.h"

enum class ENeonMarker : uint8
{
	/** Where the current objective is */
	Goal,
	/** A mission starts here */
	Mission,
	Enemy,
	Person,
	Vehicle,
};

/** Something the minimap and the screen point at. */
struct FNeonMarker
{
	FName Id;
	ENeonMarker Kind = ENeonMarker::Goal;
	FString Label;
	FVector At = FVector::ZeroVector;
	/** If set, the marker follows it. */
	TWeakObjectPtr<const AActor> Actor;
	/** Above 0, the minimap shows a circle of this size instead of a point: "somewhere in here". */
	float Radius = 0;

	FVector GetPlace() const { return Actor.IsValid() ? Actor->GetActorLocation() : At; }
};

struct FNeonSubtitle
{
	FString Speaker;
	FString Text;
	/** In world seconds */
	double From = 0;
	double Until = 0;
};

/**
 * Everything the game wants to tell the player. Missions, police and the player write here, and the interface draws it.
 * So game code never touches widgets.
 */
UCLASS()
class UNeonHudModel : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UNeonHudModel* Get(const UObject* WorldContext);

	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** The task at the top left, for example "Drive to the garage". Empty hides it. */
	void SetObjective(const FString& Text);
	const FString& GetObjective() const { return Objective; }
	double GetObjectiveSince() const { return ObjectiveSince; }

	void SetMarker(FName Id, ENeonMarker Kind, const FVector& At, const FString& Label = FString(), float Radius = 0);
	void SetMarker(FName Id, ENeonMarker Kind, const AActor* Actor, const FString& Label = FString(), float Radius = 0);
	void RemoveMarker(FName Id);
	void RemoveMarkers(ENeonMarker Kind);
	const TArray<FNeonMarker>& GetMarkers() const { return Markers; }
	const FNeonMarker* FindMarker(FName Id) const;

	/** A line of dialog. Lines wait for each other. Seconds 0 picks a time that fits the length. Returns when the line ends, in seconds from now. */
	float Say(const FString& Speaker, const FString& Text, float Seconds = 0);
	void SilenceAll() { Lines.Empty(); }
	/** The line that is on screen now, or null. */
	const FNeonSubtitle* GetSubtitle() const;
	bool IsTalking() const { return Lines.Num() > 0; }

	/** A small message at the side, for example "+ 5,000 yen". */
	void Notify(const FString& Text);
	struct FNotice
	{
		FString Text;
		double Since = 0;
	};
	const TArray<FNotice>& GetNotices() const { return Notices; }

	/** Big letters in the middle: the name of a mission, "Mission complete", "Busted". */
	void ShowTitle(const FString& Big, const FString& Small, float Seconds = 4, FLinearColor Color = FLinearColor(1, 0.1f, 0.35f));
	struct FTitle
	{
		FString Big;
		FString Small;
		FLinearColor Color;
		double Since = -1;
		float Seconds = 0;
	};
	const FTitle& GetTitle() const { return Title; }

	/** A countdown at the top. It runs by itself. GetTimer returns -1 without one. */
	void StartTimer(float Seconds);
	void StopTimer() { TimerEnd = -1; }
	float GetTimer() const;

	/** A bar with a word, for example how much a guard has noticed (0 to 1). Below 0 hides it. */
	void SetBar(const FString& Label, float Share, FLinearColor Color = FLinearColor(1, 0.75f, 0.1f));
	FString BarLabel;
	float BarShare = -1;
	FLinearColor BarColor;

	/** What a key would do right now, for example "Open the power box". Hold is 0 to 1 while the player holds the key. */
	void SetPrompt(const FString& Text, float Hold = 0);
	FString Prompt;
	float PromptHold = 0;

	/** Black bars at the top and bottom for scenes. */
	bool bCinema = false;

	/** 0 clear, 1 black. Moves there in this many seconds. */
	void Fade(float To, float Seconds);
	float GetFade() const { return FadeNow; }

	/** Short red flash when the player is hurt, 0 to 1. Fades by itself. */
	void FlashHurt(float Strength) { Hurt = FMath::Max(Hurt, Strength); }
	float GetHurt() const { return Hurt; }

private:
	double Now() const;
	FNeonMarker& GetOrAddMarker(FName Id);

	FString Objective;
	double ObjectiveSince = 0;
	TArray<FNeonMarker> Markers;
	TArray<FNeonSubtitle> Lines;
	TArray<FNotice> Notices;
	FTitle Title;
	double TimerEnd = -1;
	float FadeNow = 0;
	float FadeTo = 0;
	float FadeSpeed = 0;
	float Hurt = 0;
};
