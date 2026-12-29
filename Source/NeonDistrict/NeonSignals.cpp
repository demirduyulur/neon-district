#include "NeonSignals.h"

#include "Components/AudioComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "NeonAudio.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonWeather.h"

/** In the last seconds the green man blinks. */
static constexpr float BlinkSeconds = 4;
static constexpr float MelodyReach = 3500;

ANeonSignals::ANeonSignals()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickInterval = 0.1f;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent->SetMobility(EComponentMobility::Static);
	const auto Make = [this](const TCHAR* Name)
	{
		UInstancedStaticMeshComponent* Part = CreateDefaultSubobject<UInstancedStaticMeshComponent>(Name);
		Part->SetupAttachment(RootComponent);
		Part->SetMobility(EComponentMobility::Static);
		Part->SetNumCustomDataFloats(3);
		Part->SetCanEverAffectNavigation(false);
		return Part;
	};
	CarHeads = Make(TEXT("CarHeads"));
	WalkHeads = Make(TEXT("WalkHeads"));
}

void ANeonSignals::BeginPlay()
{
	Super::BeginPlay();
	const UNeonCity* City = UNeonCity::Get(this);
	if (!City || !City->IsReady())
	{
		return;
	}
	CarHeads->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Game/City/Props/SM_SignalCar.SM_SignalCar")));
	WalkHeads->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Game/City/Props/SM_SignalWalk.SM_SignalWalk")));
	TArray<FTransform> Places[2];
	for (const FNeonSignalHead& Head : City->GetSignalHeads())
	{
		FHead& New = Heads.AddDefaulted_GetRef();
		New.Group = Head.Group;
		New.bForPeople = Head.bForPeople;
		New.At = Head.At.GetLocation();
		New.Instance = Places[Head.bForPeople ? 1 : 0].Add(Head.At);
	}
	CarHeads->AddInstances(Places[0], false, true, false);
	WalkHeads->AddInstances(Places[1], false, true, false);
}

void ANeonSignals::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	const UNeonCity* City = UNeonCity::Get(this);
	const ANeonWeather* Weather = ANeonWeather::Get(this);
	if (!City)
	{
		return;
	}
	const bool bPower = !Weather || Weather->GetPower() > 0.3f;
	const bool bBlink = FMath::Fmod(GetWorld()->GetTimeSeconds(), 0.7) < 0.4;
	bool bChanged[2] = {false, false};
	for (FHead& Head : Heads)
	{
		const ENeonLight Light = City->GetLight(Head.Group);
		uint8 Lamps = Light == ENeonLight::Red ? 1 : Light == ENeonLight::Yellow ? 2 : 4;
		if (Head.bForPeople)
		{
			// People have no yellow lamp. Their green blinks before it is over.
			const bool bEnds = Light == ENeonLight::Yellow || (Light == ENeonLight::Green && City->GetGreenLeft(Head.Group) < BlinkSeconds);
			Lamps = Light == ENeonLight::Red ? 1 : bEnds && !bBlink ? 0 : 4;
		}
		Lamps = bPower ? Lamps : 0;
		if (Lamps != Head.Lamps)
		{
			Head.Lamps = Lamps;
			const float Data[3] = {Lamps & 1 ? 1.0f : 0.0f, Lamps & 2 ? 1.0f : 0.0f, Lamps & 4 ? 1.0f : 0.0f};
			(Head.bForPeople ? WalkHeads : CarHeads)->SetCustomData(Head.Instance, MakeArrayView(Data, 3), false);
			bChanged[Head.bForPeople ? 1 : 0] = true;
		}
	}
	if (bChanged[0])
	{
		CarHeads->MarkRenderInstancesDirty();
	}
	if (bChanged[1])
	{
		WalkHeads->MarkRenderInstancesDirty();
	}
	PlayMelody();
}

void ANeonSignals::PlayMelody()
{
	const ANeonCharacter* Player = ANeonCharacter::Get(this);
	const UNeonCity* City = UNeonCity::Get(this);
	const ANeonWeather* Weather = ANeonWeather::Get(this);
	const bool bPower = !Weather || Weather->GetPower() > 0.3f;
	const auto MayWalk = [City, bPower](const FHead& Head)
	{
		return bPower && Head.bForPeople && City->GetLight(Head.Group) == ENeonLight::Green && City->GetGreenLeft(Head.Group) > 0.5f;
	};
	if (UAudioComponent* Sound = Melody.Get())
	{
		if (!Heads.IsValidIndex(MelodyHead) || !MayWalk(Heads[MelodyHead]) || !Player || FVector::Dist(Heads[MelodyHead].At, Player->GetActorLocation()) > MelodyReach * 1.3)
		{
			Sound->FadeOut(0.4f, 0);
			Melody.Reset();
		}
		return;
	}
	UNeonAudio* Audio = UNeonAudio::Get(this);
	if (!Player || !City || !Audio)
	{
		return;
	}
	MelodyHead = INDEX_NONE;
	double Nearest = MelodyReach;
	for (int32 Index = 0; Index < Heads.Num(); ++Index)
	{
		const double Distance = FVector::Dist(Heads[Index].At, Player->GetActorLocation());
		if (Distance < Nearest && MayWalk(Heads[Index]) && City->GetGreenLeft(Heads[Index].Group) > 2)
		{
			Nearest = Distance;
			MelodyHead = Index;
		}
	}
	if (MelodyHead != INDEX_NONE)
	{
		Melody = Audio->Play(TEXT("Crossing"), Heads[MelodyHead].At + FVector(0, 0, 240), 0.6f);
	}
}
