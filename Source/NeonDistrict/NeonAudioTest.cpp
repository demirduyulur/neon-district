#include "NeonAudio.h"

#if !UE_BUILD_SHIPPING

#include "AudioDevice.h"
#include "AudioMixerBlueprintLibrary.h"
#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

// Computes a scene for the ears and writes it to a file, so that the whole mix can be examined without playing it:
//
//   UnrealEditor NeonDistrict.uproject MAP -game -DeterministicAudio -ExecCmds="Neon.SoundTest STEPS RESULT.wav"
//
// Every line of STEPS is a second, a command and its numbers. Places are in cm, seen from the listener.
// Tools/sound/listen.py writes such files, starts the game and looks at the result.

DEFINE_LOG_CATEGORY_STATIC(LogNeonAudioTest, Log, All);

/** A car or a siren that moves in a straight line */
struct FNeonTestCar
{
	TWeakObjectPtr<AActor> Actor;
	TWeakObjectPtr<UNeonEngineSound> Engine;
	FVector Velocity = FVector::ZeroVector;
	FVector4f From = FVector4f(0, 0, 0, 0); // rpm share, throttle, km/h, slip
	FVector4f To = FVector4f(0, 0, 0, 0);
	float Change = 0;
	float Passed = 0;
	bool bCruises = false;
};

class FNeonAudioTest
{
public:
	FNeonAudioTest(UWorld* InWorld, const FString& Steps, const FString& InResult) : World(InWorld), Result(FPaths::ConvertRelativePathToFull(InResult))
	{
		FFileHelper::LoadFileToStringArray(Lines, *Steps);
		UE_LOG(LogNeonAudioTest, Display, TEXT("NEON sound test: %d steps"), Lines.Num());
		UAudioMixerBlueprintLibrary::StartRecordingOutput(World.Get(), 60);
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(this, &FNeonAudioTest::Tick));
	}

private:
	bool Tick(float DeltaSeconds)
	{
		UNeonAudio* Audio = UNeonAudio::Get(World.Get());
		if (!Audio || Audio->IsSilent())
		{
			delete this;
			return false;
		}
		// What counts is how much sound the device has computed.
		const FAudioDevice* Device = World->GetAudioDeviceRaw();
		Start = Start < 0 ? Device->GetAudioClock() : Start;
		Time = Device->GetAudioClock() - Start;
		while (Next < Lines.Num())
		{
			TArray<FString> Words;
			Lines[Next].ParseIntoArrayWS(Words);
			if (Words.Num() > 1 && FCString::Atof(*Words[0]) > Time)
			{
				break;
			}
			++Next;
			if (Words.Num() > 1 && !Do(*Audio, Words))
			{
				delete this;
				return false;
			}
		}
		for (FNeonTestCar& Car : Cars)
		{
			Move(Car, DeltaSeconds);
		}
		MostVoices = FMath::Max(MostVoices, Device->GetNumActiveSources());
		return true;
	}

	static void Move(FNeonTestCar& Car, float DeltaSeconds)
	{
		if (!Car.Actor.IsValid())
		{
			return;
		}
		Car.Actor->AddActorWorldOffset(Car.Velocity * DeltaSeconds);
		if (UNeonEngineSound* Engine = Car.Engine.Get())
		{
			Car.Passed += DeltaSeconds;
			const FVector4f Now = Car.From + (Car.To - Car.From) * (Car.Change > 0 ? FMath::Min(Car.Passed / Car.Change, 1.0f) : 1.0f);
			if (Car.bCruises)
			{
				Engine->SetSpeed(Now.Z, Now.Y, Now.W);
			}
			else
			{
				Engine->SetState(Now.X, Now.Y, Now.Z, Now.W);
			}
		}
	}

	/** False when the test is over */
	bool Do(UNeonAudio& Audio, const TArray<FString>& Words)
	{
		const FString& Command = Words[1];
		const auto Number = [&Words](int32 Index, float Default = 0) { return Words.IsValidIndex(Index) ? FCString::Atof(*Words[Index]) : Default; };
		const auto Place = [&Words, &Number, &Audio](int32 Index) { return Audio.GetListener() + FVector(Number(Index), Number(Index + 1), Number(Index + 2)); };
		if (Command == TEXT("ambience"))
		{
			Audio.SetAmbience(Number(2), Number(3), Number(4) > 0, Number(5) > 0);
		}
		else if (Command == TEXT("umbrella"))
		{
			Audio.SetUmbrella(Number(2) > 0);
		}
		else if (Command == TEXT("power"))
		{
			Audio.SetPower(Number(2) > 0);
		}
		else if (Command == TEXT("volume"))
		{
			Audio.SetMasterVolume(Number(2));
			Audio.SetMusicVolume(Number(3));
			Audio.SetEffectsVolume(Number(4));
		}
		else if (Command == TEXT("music"))
		{
			Audio.SetMusic(static_cast<ENeonMusic>(FCString::Atoi(*Words[2])));
			Audio.SetIntensity(Number(3));
		}
		else if (Command == TEXT("play"))
		{
			Audio.Play(*Words[2], {}, Number(3, 1), Number(4, 1));
		}
		else if (Command == TEXT("at"))
		{
			Audio.Play(*Words[2], Place(3), Number(6, 1), Number(7, 1));
		}
		else if (Command == TEXT("spot"))
		{
			const FTransform Where(Place(3));
			ANeonSoundSpot* Spot = World->SpawnActorDeferred<ANeonSoundSpot>(ANeonSoundSpot::StaticClass(), Where);
			Spot->Sound = *Words[2];
			Spot->Pause = Number(6);
			Spot->FinishSpawning(Where);
		}
		else if (Command == TEXT("car") || Command == TEXT("siren"))
		{
			// car KIND PLAYER x y z vx vy vz
			FNeonTestCar& Car = Cars.AddDefaulted_GetRef();
			Car.Actor = World->SpawnActor<AActor>();
			USceneComponent* Part = nullptr;
			if (Command == TEXT("car"))
			{
				Car.Engine = NewObject<UNeonEngineSound>(Car.Actor.Get());
				Car.Engine->Engine = static_cast<ENeonEngine>(FCString::Atoi(*Words[2]));
				Car.Engine->bPlayerCar = Number(3) > 0;
				Part = Car.Engine.Get();
			}
			else
			{
				Part = NewObject<UNeonSiren>(Car.Actor.Get());
			}
			Car.Actor->SetRootComponent(Part);
			Part->RegisterComponent();
			Part->SetWorldLocation(Place(4));
			Car.Velocity = FVector(Number(7), Number(8), Number(9));
			if (Car.Engine.IsValid())
			{
				Car.Engine->SetRunning(true);
			}
			else
			{
				CastChecked<UNeonSiren>(Part)->SetOn(true);
			}
		}
		else if (Command == TEXT("drive") || Command == TEXT("cruise"))
		{
			// drive CAR SECONDS rpm throttle km/h slip: changes to these values within SECONDS
			FNeonTestCar& Car = Cars[FCString::Atoi(*Words[2])];
			Car.From = Car.To;
			Car.To = FVector4f(Number(4), Number(5), Number(6), Number(7));
			Car.Change = Number(3);
			Car.Passed = 0;
			Car.bCruises = Command == TEXT("cruise");
		}
		else if (Command == TEXT("gear") || Command == TEXT("horn") || Command == TEXT("off"))
		{
			FNeonTestCar& Car = Cars[FCString::Atoi(*Words[2])];
			if (Command == TEXT("gear"))
			{
				Car.Engine->PlayGearChange();
			}
			else if (Command == TEXT("horn"))
			{
				Car.Engine->PlayHorn();
			}
			else
			{
				Car.Engine->SetRunning(false);
			}
		}
		else if (Command == TEXT("end"))
		{
			UAudioMixerBlueprintLibrary::StopRecordingOutput(World.Get(), EAudioRecordingExportType::WavFile, FPaths::GetBaseFilename(Result), FPaths::GetPath(Result));
			UE_LOG(LogNeonAudioTest, Display, TEXT("NEON sound test: %.2f s, at most %d voices"), Time, MostVoices);
			// Another thread writes the file.
			FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float) { FPlatformMisc::RequestExit(false); return false; }), 4);
			return false;
		}
		else
		{
			UE_LOG(LogNeonAudioTest, Warning, TEXT("NEON sound test doesn't know %s"), *Command);
		}
		return true;
	}

	TWeakObjectPtr<UWorld> World;
	FString Result;
	TArray<FString> Lines;
	TArray<FNeonTestCar> Cars;
	double Start = -1;
	double Time = 0;
	int32 Next = 0;
	int32 MostVoices = 0;
};

static FAutoConsoleCommandWithWorldAndArgs GSoundTest(TEXT("Neon.SoundTest"), TEXT("STEPS RESULT.wav: writes a scene for the ears to a file. See NeonAudioTest.cpp"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Words, UWorld* World)
	{
		if (Words.Num() == 2 && World)
		{
			new FNeonAudioTest(World, Words[0], Words[1]);
		}
	}));

#endif
