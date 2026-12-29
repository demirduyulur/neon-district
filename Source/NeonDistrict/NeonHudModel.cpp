#include "NeonHudModel.h"

#include "Engine/World.h"

UNeonHudModel* UNeonHudModel::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UNeonHudModel>() : nullptr;
}

bool UNeonHudModel::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return Super::ShouldCreateSubsystem(Outer) && World && World->IsGameWorld();
}

TStatId UNeonHudModel::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UNeonHudModel, STATGROUP_Tickables);
}

double UNeonHudModel::Now() const
{
	return GetWorld()->GetTimeSeconds();
}

void UNeonHudModel::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	while (Lines.Num() > 0 && Lines[0].Until <= Now())
	{
		Lines.RemoveAt(0);
	}
	Notices.RemoveAll([this](const FNotice& Notice) { return Now() - Notice.Since > 5; });
	Markers.RemoveAll([](const FNeonMarker& Marker) { return Marker.Actor.IsStale(); });
	FadeNow = FMath::FInterpConstantTo(FadeNow, FadeTo, DeltaTime, FadeSpeed);
	Hurt = FMath::Max(0, Hurt - DeltaTime * 1.5f);
}

void UNeonHudModel::SetObjective(const FString& Text)
{
	if (Text != Objective)
	{
		Objective = Text;
		ObjectiveSince = Now();
	}
}

FNeonMarker& UNeonHudModel::GetOrAddMarker(FName Id)
{
	FNeonMarker* Found = Markers.FindByPredicate([Id](const FNeonMarker& Marker) { return Marker.Id == Id; });
	FNeonMarker& Marker = Found ? *Found : Markers.AddDefaulted_GetRef();
	Marker.Id = Id;
	return Marker;
}

void UNeonHudModel::SetMarker(FName Id, ENeonMarker Kind, const FVector& At, const FString& Label, float Radius)
{
	FNeonMarker& Marker = GetOrAddMarker(Id);
	Marker.Kind = Kind;
	Marker.At = At;
	Marker.Actor = nullptr;
	Marker.Label = Label;
	Marker.Radius = Radius;
}

void UNeonHudModel::SetMarker(FName Id, ENeonMarker Kind, const AActor* Actor, const FString& Label, float Radius)
{
	SetMarker(Id, Kind, Actor ? Actor->GetActorLocation() : FVector::ZeroVector, Label, Radius);
	GetOrAddMarker(Id).Actor = Actor;
}

void UNeonHudModel::RemoveMarker(FName Id)
{
	Markers.RemoveAll([Id](const FNeonMarker& Marker) { return Marker.Id == Id; });
}

void UNeonHudModel::RemoveMarkers(ENeonMarker Kind)
{
	Markers.RemoveAll([Kind](const FNeonMarker& Marker) { return Marker.Kind == Kind; });
}

const FNeonMarker* UNeonHudModel::FindMarker(FName Id) const
{
	return Markers.FindByPredicate([Id](const FNeonMarker& Marker) { return Marker.Id == Id; });
}

float UNeonHudModel::Say(const FString& Speaker, const FString& Text, float Seconds)
{
	FNeonSubtitle& Line = Lines.AddDefaulted_GetRef();
	Line.Speaker = Speaker;
	Line.Text = Text;
	Line.From = Lines.Num() > 1 ? Lines[Lines.Num() - 2].Until + 0.25 : Now();
	Line.Until = Line.From + (Seconds > 0 ? Seconds : FMath::Clamp(1.2f + Text.Len() * 0.055f, 2.0f, 8.0f));
	return Line.Until - Now();
}

const FNeonSubtitle* UNeonHudModel::GetSubtitle() const
{
	return Lines.Num() > 0 && Lines[0].From <= Now() ? &Lines[0] : nullptr;
}

void UNeonHudModel::Notify(const FString& Text)
{
	Notices.Add({Text, Now()});
}

void UNeonHudModel::ShowTitle(const FString& Big, const FString& Small, float Seconds, FLinearColor Color)
{
	Title = {Big, Small, Color, Now(), Seconds};
}

void UNeonHudModel::StartTimer(float Seconds)
{
	TimerEnd = Now() + Seconds;
}

float UNeonHudModel::GetTimer() const
{
	return TimerEnd < 0 ? -1 : FMath::Max(0.0, TimerEnd - Now());
}

void UNeonHudModel::SetBar(const FString& Label, float Share, FLinearColor Color)
{
	BarLabel = Label;
	BarShare = Share;
	BarColor = Color;
}

void UNeonHudModel::SetPrompt(const FString& Text, float Hold)
{
	Prompt = Text;
	PromptHold = Hold;
}

void UNeonHudModel::Fade(float To, float Seconds)
{
	FadeTo = To;
	FadeSpeed = Seconds > 0 ? 1 / Seconds : BIG_NUMBER;
	if (Seconds <= 0)
	{
		FadeNow = To;
	}
}
