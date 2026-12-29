#include "NeonAudio.h"

#include "AudioDevice.h"
#include "AudioMixerBlueprintLibrary.h"
#include "Components/AudioComponent.h"
#include "Engine/ObjectLibrary.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/ConfigCacheIni.h"
#include "NeonUserSettings.h"
#include "Quartz/AudioMixerClockHandle.h"
#include "Quartz/QuartzSubsystem.h"
#include "Sound/ReverbEffect.h"
#include "Sound/SoundSubmix.h"
#include "Sound/SoundWave.h"
#include "SubmixEffects/AudioMixerSubmixEffectDynamicsProcessor.h"
#include "TimerManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogNeonAudio, Log, All);

// Cars that can be heard at the same time, besides the player's. Each one needs three or four voices.
static constexpr int32 MaxCars = 5;
static constexpr double CarReach = 9000; // cm

/** A piece of music. The tempos are the ones in Tools/sound/songs.py. */
struct FNeonPiece
{
	const TCHAR* Name;
	float BeatsPerMinute;
};

static const FNeonPiece& GetPiece(ENeonMusic Music)
{
	static const FNeonPiece Pieces[] = {
		{TEXT(""), 60}, {TEXT("MusicMenu"), 72}, {TEXT("MusicCalm"), 84}, {TEXT("MusicTension"), 96},
		{TEXT("MusicChase"), 140}, {TEXT("MusicFinale"), 96}, {TEXT("MusicCredits"), 104}};
	return Pieces[static_cast<int32>(Music)];
}

/** One kind of engine. The revs of the loops are the ones in Tools/sound/cars.py. */
struct FNeonEngineLoops
{
	const TCHAR* Name; // the loops are Name1 to Name4
	float Rpm[4];
	float RedLine;
	float TopSpeed; // km/h in the highest gear
	int32 Gears;
	float Volume;
	const TCHAR* Horn;
};

static const FNeonEngineLoops& GetLoops(ENeonEngine Engine)
{
	static const FNeonEngineLoops All[] = {
		{TEXT("Sport"), {950, 2600, 4600, 6800}, 7400, 265, 6, 1.0f, TEXT("Horn1")},
		{TEXT("Taxi"), {750, 1700, 2900, 4300}, 5200, 170, 5, 0.75f, TEXT("Horn2")},
		{TEXT("Van"), {800, 1600, 2600, 3700}, 4400, 140, 5, 0.85f, TEXT("Horn3")}};
	return All[static_cast<int32>(Engine)];
}

float FNeonDoppler::Update(const FVector& Source, const FVector& Listener, float DeltaSeconds)
{
	const double Distance = FVector::Distance(Source, Listener);
	if (LastDistance >= 0 && DeltaSeconds > 0.001f)
	{
		const float Now = (Distance - LastDistance) / DeltaSeconds;
		// Faster than 430 km/h means that the camera jumped.
		if (FMath::Abs(Now) < 12000)
		{
			Speed = FMath::FInterpTo(Speed, Now, DeltaSeconds, 8.0f);
		}
	}
	LastDistance = Distance;
	return FMath::Clamp(34300 / (34300 + Speed), 0.75f, 1.35f);
}

// ---- The sounds ----

UNeonAudio* UNeonAudio::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UNeonAudio>() : nullptr;
}

bool UNeonAudio::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UNeonAudio::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UNeonAudio, STATGROUP_Tickables);
}

void UNeonAudio::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	bSilent = GetWorld()->GetAudioDeviceRaw() == nullptr;
	if (bSilent)
	{
		return;
	}
	UObjectLibrary* Library = UObjectLibrary::CreateLibrary(USoundWave::StaticClass(), false, false);
	Library->LoadAssetsFromPath(TEXT("/Game/Audio"));
	TArray<USoundWave*> Waves;
	Library->GetObjects(Waves);
	for (USoundWave* Wave : Waves)
	{
		const FString Name = Wave->GetName();
		Sounds.FindOrAdd(*Name).Waves.Add(Wave);
		int32 End = Name.Len();
		while (End > 1 && FChar::IsDigit(Name[End - 1]))
		{
			--End;
		}
		if (End < Name.Len())
		{
			Sounds.FindOrAdd(*Name.Left(End)).Waves.Add(Wave);
		}
	}
	MusicSubmix = LoadObject<USoundSubmix>(nullptr, TEXT("/Game/Audio/Mix/Music.Music"));
	EffectsSubmix = LoadObject<USoundSubmix>(nullptr, TEXT("/Game/Audio/Mix/Effects.Effects"));
	UE_LOG(LogNeonAudio, Log, TEXT("%d sounds"), Waves.Num());
}

void UNeonAudio::OnWorldBeginPlay(UWorld& World)
{
	Super::OnWorldBeginPlay(World);

	LastTick = FPlatformTime::Seconds();
	if (bSilent)
	{
		return;
	}
	// Many loud things at once must not distort.
	FSubmixEffectDynamicsProcessorSettings Settings;
	Settings.DynamicsProcessorType = ESubmixEffectDynamicsProcessorType::Limiter;
	Settings.PeakMode = ESubmixEffectDynamicsPeakMode::Peak;
	Settings.LinkMode = ESubmixEffectDynamicsChannelLinkMode::Peak;
	Settings.ThresholdDb = -3;
	Settings.KneeBandwidthDb = 3;
	Settings.LookAheadMsec = 5;
	Settings.AttackTimeMsec = 2;
	Settings.ReleaseTimeMsec = 160;
	// Unreal keeps everything a few dB below full on this platform. With a limiter that isn't needed.
	float Headroom = 0;
	GConfig->GetFloat(TEXT("Audio"), TEXT("PlatformHeadroomDB"), Headroom, GEngineIni);
	Settings.InputGainDb = -Headroom;
	Limiter = NewObject<USubmixEffectDynamicsProcessorPreset>(this);
	Limiter->SetSettings(Settings);
	UAudioMixerBlueprintLibrary::AddMasterSubmixEffect(&World, Limiter);

	// Walls on both sides of the street throw the sound back.
	StreetEcho = NewObject<UReverbEffect>(this);
	StreetEcho->Density = 0.7f;
	StreetEcho->Diffusion = 0.8f;
	StreetEcho->Gain = 0.32f;
	StreetEcho->GainHF = 0.6f;
	StreetEcho->ReflectionsGain = 0.25f;
	StreetEcho->ReflectionsDelay = 0.03f;
	StreetEcho->LateGain = 0.9f;
	StreetEcho->LateDelay = 0.045f;
	StreetEcho->DecayTime = 2.1f;
	StreetEcho->DecayHFRatio = 0.55f;
	StreetEcho->AirAbsorptionGainHF = 0.98f;

	const TCHAR* Names[LayerCount] = {TEXT("Rain"), TEXT("RainRoof"), TEXT("RainUmbrella"), TEXT("City"), TEXT("Crowd")};
	for (int32 Index = 0; Index < LayerCount; ++Index)
	{
		Layers[Index].Part = MakeLoop(Names[Index], nullptr);
	}
	if (const UNeonUserSettings* Choices = UNeonUserSettings::Get())
	{
		MasterVolume = Choices->MasterVolume;
		MusicVolume = Choices->MusicVolume;
		EffectsVolume = Choices->EffectsVolume;
	}
	ApplyVolumes();
}

void UNeonAudio::Deinitialize()
{
	// The audio device outlives the map, and it would collect one limiter for each.
	if (Limiter)
	{
		UAudioMixerBlueprintLibrary::RemoveMasterSubmixEffect(GetWorld(), Limiter);
	}
	Super::Deinitialize();
}

USoundWave* UNeonAudio::Pick(FName Sound, float& Volume, float& Pitch)
{
	if (bSilent)
	{
		return nullptr;
	}
	FNeonSound* Found = Sounds.Find(Sound);
	if (!Found)
	{
		UE_LOG(LogNeonAudio, Warning, TEXT("There is no sound %s in /Game/Audio"), *Sound.ToString());
		return nullptr;
	}
	const int32 Count = Found->Waves.Num();
	if (Count == 1)
	{
		return Found->Waves[0];
	}
	// Never the same one twice in a row, and never exactly the same
	Found->Last = Found->Last == INDEX_NONE ? FMath::RandHelper(Count) : (Found->Last + 1 + FMath::RandHelper(Count - 1)) % Count;
	Volume *= FMath::FRandRange(0.85f, 1.0f);
	Pitch *= FMath::FRandRange(0.96f, 1.04f);
	return Found->Waves[Found->Last];
}

UAudioComponent* UNeonAudio::Play(FName Sound, const TOptional<FVector>& Location, float Volume, float Pitch)
{
	USoundWave* Wave = Pick(Sound, Volume, Pitch);
	if (!Wave)
	{
		return nullptr;
	}
	if (!Location.IsSet())
	{
		// A mission and the blackout itself may both want the same sound.
		double& LastTime = Sounds[Sound].LastTime;
		const double Now = FPlatformTime::Seconds();
		if (Now - LastTime < 0.25)
		{
			return nullptr;
		}
		LastTime = Now;
		static const FName Stingers[] = {TEXT("MissionDone"), TEXT("MissionFailed"), TEXT("Objective")};
		if (MakeArrayView(Stingers).Contains(Sound))
		{
			DuckUntil = GetClock() + Wave->GetDuration() * 0.7;
		}
		return UGameplayStatics::SpawnSound2D(GetWorld(), Wave, Volume, Pitch);
	}
	UAudioComponent* Part = UGameplayStatics::SpawnSoundAtLocation(GetWorld(), Wave, Location.GetValue(), FRotator::ZeroRotator, Volume, Pitch);
	if (Part && bInsideCar)
	{
		Part->SetLowPassFilterEnabled(true);
		Part->SetLowPassFilterFrequency(2200);
	}
	return Part;
}

UAudioComponent* UNeonAudio::PlayOn(FName Sound, USceneComponent* Parent, float Volume, float Pitch)
{
	USoundWave* Wave = Pick(Sound, Volume, Pitch);
	return Wave && Parent ? UGameplayStatics::SpawnSoundAttached(Wave, Parent, NAME_None, FVector::ZeroVector, EAttachLocation::SnapToTarget, true, Volume, Pitch) : nullptr;
}

UAudioComponent* UNeonAudio::MakeLoop(FName Sound, USceneComponent* Parent)
{
	float Volume = 1;
	float Pitch = 1;
	USoundWave* Wave = Pick(Sound, Volume, Pitch);
	if (!Wave)
	{
		return nullptr;
	}
	AActor* Owner = Parent ? Parent->GetOwner() : GetWorld()->GetWorldSettings();
	UAudioComponent* Loop = NewObject<UAudioComponent>(Owner);
	Loop->bAutoActivate = false;
	Loop->bAllowSpatialization = Parent != nullptr;
	// What surrounds the player goes on behind the pause menu.
	Loop->bIsUISound = Parent == nullptr;
	Loop->bEnableLowPassFilter = true;
	Loop->SetSound(Wave);
	if (Parent)
	{
		Loop->SetupAttachment(Parent);
	}
	Loop->RegisterComponentWithWorld(GetWorld());
	return Loop;
}

void UNeonAudio::DriveLoop(UAudioComponent* Loop, float Volume, float Pitch, float Cutoff)
{
	if (!Loop)
	{
		return;
	}
	if (Volume < 0.004f)
	{
		if (Loop->IsPlaying())
		{
			Loop->Stop();
		}
		return;
	}
	Loop->SetVolumeMultiplier(Volume);
	Loop->SetPitchMultiplier(Pitch);
	Loop->SetLowPassFilterFrequency(Cutoff);
	if (!Loop->IsPlaying())
	{
		// Anywhere in the loop, so that two of the same kind don't sound like one
		Loop->Play(FMath::FRand() * Loop->Sound->GetDuration());
	}
}

// ---- Every frame ----

double UNeonAudio::GetClock() const
{
	// The audio device counts what it has computed. Music has to follow that, or it drifts away from its own beat.
	const FAudioDevice* Device = GetWorld()->GetAudioDeviceRaw();
	return Device ? Device->GetInterpolatedAudioClock() : 0;
}

void UNeonAudio::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	// The music also moves on while the game is paused, so this has its own clock.
	const double Now = FPlatformTime::Seconds();
	const float DeltaSeconds = FMath::Min(Now - LastTick, 0.1);
	LastTick = Now;
	if (bSilent)
	{
		return;
	}
	if (const APlayerController* Player = GetWorld()->GetFirstPlayerController())
	{
		FVector Front;
		FVector Right;
		Player->GetAudioListenerPosition(Listener, Front, Right);
	}
	UpdateAmbience(DeltaSeconds);
	UpdateMusic(DeltaSeconds);
	if (!GetWorld()->IsPaused())
	{
		UpdateThunder(DeltaSeconds);
	}
	if (Now >= NextCarChoice)
	{
		NextCarChoice = Now + 0.25;
		ChooseCars();
	}
}

void UNeonAudio::SetAmbience(float Rain, float Crowd, bool bNewInsideCar, bool bNewUnderRoof)
{
	RainShare = FMath::Clamp(Rain, 0.0f, 1.0f);
	CrowdShare = FMath::Clamp(Crowd, 0.0f, 1.0f);
	bInsideCar = bNewInsideCar;
	bUnderRoof = bNewUnderRoof;
}

void UNeonAudio::UpdateAmbience(float DeltaSeconds)
{
	Layers[Rain].Target = RainShare * (bInsideCar ? 0.3f : bUnderRoof ? 0.55f : 1.0f);
	Layers[Rain].TargetCutoff = bInsideCar ? 900 : bUnderRoof ? 3500 : 20000;
	Layers[RainRoof].Target = bInsideCar ? RainShare : 0;
	Layers[RainUmbrella].Target = bUmbrella && !bInsideCar && !bUnderRoof ? RainShare : 0;
	Layers[City].Target = (bInsideCar ? 0.45f : 1.0f) * (bPower ? 1.0f : 0.4f);
	Layers[City].TargetCutoff = bInsideCar ? 700 : bUnderRoof ? 6000 : 20000;
	Layers[Crowd].Target = CrowdShare * (bInsideCar ? 0.3f : 1.0f);
	Layers[Crowd].TargetCutoff = bInsideCar ? 800 : 20000;
	for (FNeonLayer& Layer : Layers)
	{
		Layer.Volume = FMath::FInterpTo(Layer.Volume, Layer.Target, DeltaSeconds, 2.5f);
		// In octaves, as ears hear it
		Layer.Cutoff = FMath::Pow(2.0f, FMath::FInterpTo(FMath::Log2(Layer.Cutoff), FMath::Log2(Layer.TargetCutoff), DeltaSeconds, 4.0f));
		DriveLoop(Layer.Part, Layer.Volume, 1, Layer.Cutoff);
	}
}

void UNeonAudio::UpdateThunder(float DeltaSeconds)
{
	if (RainShare < 0.5f)
	{
		return;
	}
	ThunderWait -= DeltaSeconds;
	if (ThunderWait > 0)
	{
		return;
	}
	if (!bFlashed)
	{
		// Light first. The farther away, the longer the thunder takes.
		ThunderStrength = FMath::FRand() * FMath::FRand();
		ThunderWait = FMath::Lerp(5.0f, 0.7f, ThunderStrength);
		OnLightning.Broadcast(ThunderStrength);
	}
	else
	{
		if (UAudioComponent* Thunder = Play(TEXT("Thunder"), {}, FMath::Lerp(0.35f, 1.0f, ThunderStrength), FMath::Lerp(0.85f, 1.0f, ThunderStrength)))
		{
			Thunder->SetLowPassFilterEnabled(true);
			Thunder->SetLowPassFilterFrequency(bInsideCar ? 500 : FMath::Lerp(900.0f, 9000.0f, ThunderStrength));
		}
		ThunderWait = FMath::FRandRange(50.0f, 150.0f);
	}
	bFlashed = !bFlashed;
}

void UNeonAudio::SetPower(bool bOn)
{
	if (bPower == bOn)
	{
		return;
	}
	bPower = bOn;
	Play(bOn ? TEXT("PowerUp") : TEXT("PowerDown"));
	for (const TWeakObjectPtr<ANeonSoundSpot>& Spot : Spots)
	{
		if (Spot.IsValid() && Spot->bNeedsPower)
		{
			Spot->SetOn(bOn);
		}
	}
}

void UNeonAudio::AddSpot(ANeonSoundSpot* Spot)
{
	Spots.AddUnique(Spot);
	Spot->SetOn(bPower || !Spot->bNeedsPower);
}

void UNeonAudio::RemoveSpot(ANeonSoundSpot* Spot)
{
	Spots.RemoveSwap(Spot);
}

void UNeonAudio::AddCar(UNeonEngineSound* Car)
{
	Cars.AddUnique(Car);
}

void UNeonAudio::RemoveCar(UNeonEngineSound* Car)
{
	Cars.RemoveSwap(Car);
}

void UNeonAudio::ChooseCars()
{
	TArray<TPair<double, UNeonEngineSound*>, TInlineAllocator<64>> Near;
	for (const TWeakObjectPtr<UNeonEngineSound>& Weak : Cars)
	{
		UNeonEngineSound* Car = Weak.Get();
		if (!Car)
		{
			continue;
		}
		if (Car->bPlayerCar)
		{
			Car->SetAudible(true);
			continue;
		}
		const double Distance = FVector::Distance(Car->GetComponentLocation(), Listener);
		if (Car->IsRunning() && Distance < CarReach)
		{
			Near.Emplace(Distance, Car);
		}
		else
		{
			Car->SetAudible(false);
		}
	}
	Near.Sort([](const TPair<double, UNeonEngineSound*>& A, const TPair<double, UNeonEngineSound*>& B) { return A.Key < B.Key; });
	for (int32 Index = 0; Index < Near.Num(); ++Index)
	{
		Near[Index].Value->SetAudible(Index < MaxCars);
	}
}

// ---- Volume ----

void UNeonAudio::ApplyVolumes()
{
	// Squared, because then the middle of a slider sounds half as loud.
	const UWorld* World = GetWorld();
	const float Master = FMath::Square(MasterVolume);
	const float Effects = Master * FMath::Square(EffectsVolume);
	if (MusicSubmix)
	{
		MusicSubmix->SetSubmixOutputVolume(World, Master * FMath::Square(MusicVolume) * Duck);
	}
	if (EffectsSubmix)
	{
		EffectsSubmix->SetSubmixOutputVolume(World, Effects);
	}
	if (StreetEcho)
	{
		// The echo has its own way to the speakers, past the effects group.
		UGameplayStatics::ActivateReverbEffect(World, StreetEcho, TEXT("NeonStreet"), 1, Effects, 0.2f);
	}
}

void UNeonAudio::SetMasterVolume(float Volume)
{
	MasterVolume = FMath::Clamp(Volume, 0.0f, 1.0f);
	ApplyVolumes();
}

void UNeonAudio::SetMusicVolume(float Volume)
{
	MusicVolume = FMath::Clamp(Volume, 0.0f, 1.0f);
	ApplyVolumes();
}

void UNeonAudio::SetEffectsVolume(float Volume)
{
	EffectsVolume = FMath::Clamp(Volume, 0.0f, 1.0f);
	ApplyVolumes();
}

// ---- Music ----

void UNeonAudio::SetMusic(ENeonMusic State)
{
	if (State == WantedMusic)
	{
		return;
	}
	WantedMusic = State;
	SwitchTime = GetClock();
	if (Music == ENeonMusic::None)
	{
		return;
	}
	// The new piece starts one of its own beats after the switch. That has to fall on a beat of the old one, or on a bar if there's time.
	const double OldBeat = 60 / GetPiece(Music).BeatsPerMinute;
	const double Step = State == ENeonMusic::Chase || State == ENeonMusic::None ? OldBeat : OldBeat * 4;
	const double Lead = State == ENeonMusic::None ? 0 : 60 / GetPiece(State).BeatsPerMinute;
	const double Earliest = SwitchTime + Lead - MusicStart;
	SwitchTime = MusicStart + FMath::CeilToDouble(Earliest / Step) * Step - Lead;
}

void UNeonAudio::StartMusic()
{
	const bool bUrgent = WantedMusic == ENeonMusic::Chase;
	for (UAudioComponent* Old : {MusicBase.Get(), MusicHigh.Get()})
	{
		if (Old)
		{
			Old->FadeOut(bUrgent ? 0.6f : 3.5f, 0, EAudioFaderCurve::Sin);
		}
	}
	MusicBase = nullptr;
	MusicHigh = nullptr;
	UQuartzSubsystem* Quartz = UQuartzSubsystem::Get(GetWorld());
	if (MusicClock && Quartz)
	{
		UQuartzClockHandle* OldClock = MusicClock;
		Quartz->DeleteClockByHandle(GetWorld(), OldClock);
	}
	MusicClock = nullptr;
	Music = WantedMusic;
	const FNeonPiece& Piece = GetPiece(Music);
	const FNeonSound* Base = Sounds.Find(Piece.Name);
	if (Music == ENeonMusic::None || !Base)
	{
		return;
	}
	if (const FNeonSound* Hit = Sounds.Find(TEXT("MusicHit")); bUrgent && Hit && FPlatformTime::Seconds() - Hit->LastTime > 2)
	{
		// A short rise that hits on the first beat
		Play(TEXT("MusicHit"));
	}
	const FNeonSound* High = Sounds.Find(*(FString(Piece.Name) + TEXT("High")));
	MusicBase = UGameplayStatics::CreateSound2D(GetWorld(), Base->Waves[0]);
	MusicHigh = High ? UGameplayStatics::CreateSound2D(GetWorld(), High->Waves[0]) : nullptr;
	HighVolume = 0;
	if (MusicHigh)
	{
		MusicHigh->SetVolumeMultiplier(HighVolume);
	}
	MusicStart = GetClock() + 60 / Piece.BeatsPerMinute;
	const float FadeIn = bUrgent ? 0.02f : 1.5f;

	// Both layers have to start with the same sample. Only the clock of the audio thread can promise that.
	if (Quartz && Quartz->IsQuartzEnabled())
	{
		FQuartzClockSettings Settings;
		MusicClock = Quartz->CreateNewClock(GetWorld(), *FString::Printf(TEXT("NeonMusic%d"), ++ClockCount), Settings, true);
	}
	if (MusicClock)
	{
		UQuartzClockHandle* Clock = MusicClock;
		FQuartzQuantizationBoundary NextBeat(EQuartzCommandQuantization::Beat, 1, EQuarztQuantizationReference::BarRelative, false);
		Clock->SetBeatsPerMinute(GetWorld(), FQuartzQuantizationBoundary(), FOnQuartzCommandEventBP(), Clock, Piece.BeatsPerMinute);
		Clock->StartClock(GetWorld(), Clock);
		MusicBase->PlayQuantized(GetWorld(), Clock, NextBeat, FOnQuartzCommandEventBP(), 0, FadeIn, 1, EAudioFaderCurve::Sin);
		if (MusicHigh)
		{
			MusicHigh->PlayQuantized(GetWorld(), Clock, NextBeat, FOnQuartzCommandEventBP(), 0, FadeIn, 1, EAudioFaderCurve::Sin);
		}
	}
	else
	{
		MusicBase->FadeIn(FadeIn, 1, 0, EAudioFaderCurve::Sin);
		if (MusicHigh)
		{
			MusicHigh->FadeIn(FadeIn, 1, 0, EAudioFaderCurve::Sin);
		}
	}
}

void UNeonAudio::UpdateMusic(float DeltaSeconds)
{
	const double Now = GetClock();
	if (WantedMusic != Music && Now >= SwitchTime)
	{
		StartMusic();
	}
	if (MusicHigh)
	{
		// Danger comes quickly and leaves slowly.
		const float Target = FMath::SmoothStep(0.2f, 0.85f, Intensity);
		HighVolume = FMath::FInterpTo(HighVolume, Target, DeltaSeconds, Target > HighVolume ? 1.8f : 0.5f);
		MusicHigh->SetVolumeMultiplier(HighVolume);
	}
	Duck = FMath::FInterpTo(Duck, Now < DuckUntil ? 0.3f : 1.0f, DeltaSeconds, Now < DuckUntil ? 8.0f : 1.5f);
	if (FMath::Abs(Duck - AppliedDuck) > 0.005f)
	{
		AppliedDuck = Duck;
		ApplyVolumes();
	}
}

// ---- Cars ----

UNeonEngineSound::UNeonEngineSound()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false;
}

void UNeonEngineSound::BeginPlay()
{
	Super::BeginPlay();
	if (UNeonAudio* Audio = UNeonAudio::Get(this); Audio && !Audio->IsSilent())
	{
		Audio->AddCar(this);
	}
}

void UNeonEngineSound::EndPlay(const EEndPlayReason::Type Reason)
{
	if (UNeonAudio* Audio = UNeonAudio::Get(this))
	{
		Audio->RemoveCar(this);
	}
	for (UAudioComponent* Loop : Loops)
	{
		UNeonAudio::DriveLoop(Loop, 0, 1);
	}
	UNeonAudio::DriveLoop(Spray, 0, 1);
	UNeonAudio::DriveLoop(Squeal, 0, 1);
	Super::EndPlay(Reason);
}

void UNeonEngineSound::SetRunning(bool bOn)
{
	bRunning = bOn;
	if (bOn)
	{
		TargetRpm = FMath::Max(TargetRpm, GetLoops(Engine).Rpm[0]);
		SetComponentTickEnabled(bAudible);
	}
}

void UNeonEngineSound::SetAudible(bool bOn)
{
	bAudible = bOn;
	if (bOn && bRunning)
	{
		SetComponentTickEnabled(true);
	}
}

void UNeonEngineSound::SetState(float RpmShare, float Throttle, float SpeedKmh, float Slip)
{
	const FNeonEngineLoops& Kind = GetLoops(Engine);
	TargetRpm = FMath::Lerp(Kind.Rpm[0], Kind.RedLine, FMath::Clamp(RpmShare, 0.0f, 1.0f));
	TargetSlip = FMath::Clamp(Slip, 0.0f, 1.0f);
	Speed = FMath::Abs(SpeedKmh);

	// Letting go at high revs makes a sports car pop.
	const float NewThrottle = FMath::Clamp(Throttle, 0.0f, 1.0f);
	if (Engine == ENeonEngine::Sport && TargetThrottle > 0.6f && NewThrottle < 0.15f && RpmShare > 0.55f && PopsLeft == 0)
	{
		PopsLeft = FMath::RandRange(1, 4);
		PopWait = 0.12f;
	}
	TargetThrottle = NewThrottle;
}

void UNeonEngineSound::SetSpeed(float SpeedKmh, float Throttle, float Slip)
{
	const FNeonEngineLoops& Kind = GetLoops(Engine);
	const auto GetShare = [&Kind, SpeedKmh](int32 InGear) { return FMath::Abs(SpeedKmh) / (Kind.TopSpeed * FMath::Pow((InGear + 1.0f) / Kind.Gears, 1.35f)); };
	const int32 OldGear = Gear;
	while (Gear < Kind.Gears - 1 && GetShare(Gear) > 0.55f + 0.3f * Throttle)
	{
		++Gear;
	}
	while (Gear > 0 && GetShare(Gear) < 0.26f + 0.2f * Throttle && GetShare(Gear - 1) < 0.5f + 0.25f * Throttle)
	{
		--Gear;
	}
	if (Gear > OldGear)
	{
		GearDip = 0.6f;
	}
	const float Idle = Kind.Rpm[0] / Kind.RedLine;
	SetState((GetShare(Gear) - Idle) / (1 - Idle), Throttle, SpeedKmh, Slip);
}

void UNeonEngineSound::PlayGearChange()
{
	GearDip = 1;
	if (UNeonAudio* Audio = bAudible ? UNeonAudio::Get(this) : nullptr)
	{
		Audio->PlayOn(TEXT("GearChange"), this, bPlayerCar ? 1.0f : 0.4f);
	}
}

void UNeonEngineSound::PlayHorn()
{
	if (UNeonAudio* Audio = UNeonAudio::Get(this))
	{
		Audio->PlayOn(GetLoops(Engine).Horn, this, 1, FMath::FRandRange(0.97f, 1.03f));
	}
}

void UNeonEngineSound::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	UNeonAudio* Audio = UNeonAudio::Get(this);
	if (!Audio || Audio->IsSilent())
	{
		return;
	}
	const FNeonEngineLoops& Kind = GetLoops(Engine);
	if (Loops.IsEmpty())
	{
		for (int32 Index = 0; Index < 4; ++Index)
		{
			Loops.Add(Audio->MakeLoop(*FString::Printf(TEXT("%s%d"), Kind.Name, Index + 1), this));
		}
		Spray = Audio->MakeLoop(TEXT("TireSpray"), this);
		Squeal = Audio->MakeLoop(TEXT("TireSqueal"), this);
		Rpm = TargetRpm;
	}
	const bool bWanted = bRunning && bAudible;
	Level = FMath::FInterpTo(Level, bWanted ? 1.0f : 0.0f, DeltaTime, 5.0f);
	Rpm = FMath::FInterpTo(Rpm, TargetRpm, DeltaTime, 14.0f);
	Load = FMath::FInterpTo(Load, TargetThrottle, DeltaTime, 12.0f);
	Slide = FMath::FInterpTo(Slide, TargetSlip, DeltaTime, 10.0f);
	GearDip = FMath::Max(GearDip - DeltaTime * 5, 0.0f);

	const float Shift = Doppler.Update(GetComponentLocation(), Audio->GetListener(), DeltaTime);
	const float RpmShare = FMath::Clamp((Rpm - Kind.Rpm[0]) / (Kind.RedLine - Kind.Rpm[0]), 0.0f, 1.0f);
	const float Inside = Audio->IsInsideCar() ? (bPlayerCar ? 0.35f : 0.15f) : 1.0f;
	const float Volume = Kind.Volume * Level * FMath::Lerp(0.5f, 1.0f, Load) * FMath::Lerp(0.7f, 1.0f, RpmShare) * (1 - 0.7f * GearDip) * (bPlayerCar ? 1.0f : 0.75f);
	// Under load the intake opens up, and the sound gets brighter.
	const float Cutoff = FMath::Lerp(1500.0f, 16000.0f, FMath::Clamp(Load * 0.75f + RpmShare * 0.4f, 0.0f, 1.0f)) * Inside;

	// Between two loops only the middle part fades, so that one of them usually plays alone.
	int32 Low = 0;
	while (Low < 2 && Rpm > Kind.Rpm[Low + 1])
	{
		++Low;
	}
	const float Between = FMath::Loge(Rpm / Kind.Rpm[Low]) / FMath::Loge(Kind.Rpm[Low + 1] / Kind.Rpm[Low]);
	const float Fade = FMath::SmoothStep(0.2f, 0.8f, Between) * HALF_PI;
	// No engine idles perfectly even.
	const float Wobble = 1 + 0.012f * (1 - RpmShare) * FMath::PerlinNoise1D(GetWorld()->GetTimeSeconds() * 2.3f + GetUniqueID() % 97);
	for (int32 Index = 0; Index < 4; ++Index)
	{
		const float Weight = Index == Low ? FMath::Cos(Fade) : Index == Low + 1 ? FMath::Sin(Fade) : 0;
		UNeonAudio::DriveLoop(Loops[Index], Volume * Weight, FMath::Clamp(Rpm / Kind.Rpm[Index] * Wobble * Shift, 0.4f, 2.2f), Cutoff);
	}
	const float Fast = FMath::Clamp((Speed - 6) / 100, 0.0f, 1.0f);
	UNeonAudio::DriveLoop(Spray, Level * FMath::Pow(Fast, 0.8f) * (bPlayerCar ? 0.8f : 1.0f), (0.85f + 0.35f * Fast) * Shift, FMath::Lerp(5000.0f, 16000.0f, Fast) * Inside);
	const float Slipping = FMath::Clamp((Slide - 0.15f) / 0.6f, 0.0f, 1.0f) * FMath::Clamp(Speed / 15, 0.0f, 1.0f);
	UNeonAudio::DriveLoop(Squeal, Level * Slipping, (0.92f + 0.14f * Slipping) * Shift, 16000 * Inside);

	PopWait -= DeltaTime;
	if (PopsLeft > 0 && PopWait <= 0)
	{
		--PopsLeft;
		PopWait = FMath::FRandRange(0.06f, 0.22f);
		Audio->PlayOn(TEXT("Pop"), this, FMath::FRandRange(0.4f, 1.0f));
	}
	if (!bWanted && Level < 0.004f)
	{
		SetComponentTickEnabled(false);
	}
}

// ---- Siren ----

UNeonSiren::UNeonSiren()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false;
}

void UNeonSiren::SetOn(bool bNewOn)
{
	bOn = bNewOn;
	if (bOn)
	{
		SetComponentTickEnabled(true);
	}
}

void UNeonSiren::EndPlay(const EEndPlayReason::Type Reason)
{
	UNeonAudio::DriveLoop(Loop, 0, 1);
	Super::EndPlay(Reason);
}

void UNeonSiren::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	UNeonAudio* Audio = UNeonAudio::Get(this);
	if (!Audio || Audio->IsSilent())
	{
		return;
	}
	if (!Loop)
	{
		Loop = Audio->MakeLoop(TEXT("Siren"), this);
		// Two police cars never have exactly the same siren.
		Detune = FMath::FRandRange(0.985f, 1.015f);
	}
	Level = FMath::FInterpConstantTo(Level, bOn ? 1.0f : 0.0f, DeltaTime, 5.0f);
	UNeonAudio::DriveLoop(Loop, Level, Detune * Doppler.Update(GetComponentLocation(), Audio->GetListener(), DeltaTime), Audio->IsInsideCar() ? 2500 : 20000);
	if (!bOn && Level <= 0)
	{
		SetComponentTickEnabled(false);
	}
}

// ---- Places ----

ANeonSoundSpot::ANeonSoundSpot()
{
	Place = CreateDefaultSubobject<USceneComponent>(TEXT("Place"));
	RootComponent = Place;
}

void ANeonSoundSpot::BeginPlay()
{
	Super::BeginPlay();
	if (UNeonAudio* Audio = UNeonAudio::Get(this); Audio && !Audio->IsSilent())
	{
		Audio->AddSpot(this);
	}
}

void ANeonSoundSpot::EndPlay(const EEndPlayReason::Type Reason)
{
	SetOn(false);
	if (UNeonAudio* Audio = UNeonAudio::Get(this))
	{
		Audio->RemoveSpot(this);
	}
	Super::EndPlay(Reason);
}

void ANeonSoundSpot::SetOn(bool bNewOn)
{
	if (bOn == bNewOn)
	{
		return;
	}
	bOn = bNewOn;
	GetWorldTimerManager().ClearTimer(Timer);
	if (bOn)
	{
		// Not everything at once: after a blackout the street wakes up piece by piece.
		GetWorldTimerManager().SetTimer(Timer, this, &ANeonSoundSpot::PlayOnce, FMath::FRandRange(0.3f, 2.0f) + Pause * FMath::FRand());
	}
	else if (Playing.IsValid())
	{
		Playing->FadeOut(0.25f, 0);
	}
}

void ANeonSoundSpot::PlayOnce()
{
	UNeonAudio* Audio = UNeonAudio::Get(this);
	if (!Audio)
	{
		return;
	}
	Playing = Audio->Play(Sound, GetActorLocation(), Volume, Pitch);
	if (Pause > 0)
	{
		GetWorldTimerManager().SetTimer(Timer, this, &ANeonSoundSpot::PlayOnce, Pause * FMath::FRandRange(0.7f, 1.4f) + (Playing.IsValid() ? Playing->Sound->GetDuration() : 0));
	}
}
