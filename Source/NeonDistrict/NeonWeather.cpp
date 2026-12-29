#include "NeonWeather.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/LocalLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/HitResult.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "Misc/Parse.h"

// The materials use the same numbers, see open() in Tools/unreal/neon.hlsl.
static constexpr int32 Cells = 40;
static constexpr double CellSize = 50;
// Looking up from every place at once would cost several milliseconds.
static constexpr int32 LooksPerFrame = 48;
static constexpr float NoGround = -10000;

static const FName KeepPower(TEXT("KeepPower"));
static const FName SkyTag(TEXT("NeonSky"));
static const FName FlashTag(TEXT("NeonFlash"));

static int32 Wrap(int32 Value)
{
	return ((Value % Cells) + Cells) % Cells;
}

static UStaticMeshComponent* MakeCards(AActor* Owner, const TCHAR* Name)
{
	UStaticMeshComponent* Cards = Owner->CreateDefaultSubobject<UStaticMeshComponent>(Name);
	Cards->SetCollisionProfileName(UCollisionProfile::NoCollision_ProfileName);
	Cards->SetGenerateOverlapEvents(false);
	Cards->SetCanEverAffectNavigation(false);
	Cards->SetCastShadow(false);
	Cards->SetReceivesDecals(false);
	Cards->bVisibleInRayTracing = false;
	Cards->bAffectDynamicIndirectLighting = false;
	Cards->bAffectDistanceFieldLighting = false;
	return Cards;
}

ANeonWeather::ANeonWeather()
{
	PrimaryActorTick.bCanEverTick = true;
	// After the camera has moved
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;

	Streaks = MakeCards(this, TEXT("Streaks"));
	RootComponent = Streaks;
	Splashes = MakeCards(this, TEXT("Splashes"));
	Splashes->SetupAttachment(Streaks);
}

ANeonWeather* ANeonWeather::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	const UNeonWeatherStarter* Starter = World ? World->GetSubsystem<UNeonWeatherStarter>() : nullptr;
	return Starter ? Starter->Weather : nullptr;
}

void ANeonWeather::BeginPlay()
{
	Super::BeginPlay();

	// Loaded here and not in the constructor: the editor can't rebuild assets that a C++ class holds from the start.
	Switches = LoadObject<UMaterialParameterCollection>(nullptr, TEXT("/Game/Materials/MPC_Neon.MPC_Neon"));
	Streaks->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Game/FX/SM_Rain.SM_Rain")));
	Splashes->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Game/FX/SM_Splash.SM_Splash")));

	Dice.GenerateNewSeed();
	NextStrike = Dice.FRandRange(40, 120);

	Roofs.Init(FVector4f(NoGround, 0, 0, 0), Cells * Cells);
	RoofPlaces.Init(FIntPoint(MAX_int32, MAX_int32), Cells * Cells);
	for (int32 Y = 0; Y < Cells; ++Y)
	{
		for (int32 X = 0; X < Cells; ++X)
		{
			Order.Add(FIntPoint(X - Cells / 2, Y - Cells / 2));
		}
	}
	Order.Sort([](const FIntPoint& A, const FIntPoint& B) { return A.SizeSquared() < B.SizeSquared(); });

	RoofPicture = UTexture2D::CreateTransient(Cells, Cells, PF_A32B32G32R32F, TEXT("NeonRoofs"), MakeArrayView(reinterpret_cast<const uint8*>(Roofs.GetData()), Roofs.Num() * sizeof(FVector4f)));
	RoofPicture->SRGB = false;
	RoofPicture->Filter = TF_Nearest;
	RoofPicture->UpdateResource();
	for (UStaticMeshComponent* Cards : {Streaks.Get(), Splashes.Get()})
	{
		// The material for rain far away has no use for the picture and ignores it.
		for (int32 Slot = 0; Slot < Cards->GetNumMaterials(); ++Slot)
		{
			Cards->CreateDynamicMaterialInstance(Slot)->SetTextureParameterValue(TEXT("Roofs"), RoofPicture);
		}
	}

	for (TActorIterator<AActor> Actor(GetWorld()); Actor; ++Actor)
	{
		if (Actor->ActorHasTag(SkyTag))
		{
			if (UStaticMeshComponent* Dome = Actor->FindComponentByClass<UStaticMeshComponent>())
			{
				Sky = Dome->CreateDynamicMaterialInstance(0);
			}
		}
		else if (Actor->ActorHasTag(FlashTag))
		{
			Flash = Actor->FindComponentByClass<UDirectionalLightComponent>();
		}
		else if (UExponentialHeightFogComponent* Found = Actor->FindComponentByClass<UExponentialHeightFogComponent>())
		{
			Fog = Found;
		}
	}
	Share(TEXT("Power"), Power);
	Share(TEXT("Rain"), Rain);
	Share(TEXT("Wet"), Wet);
	Share(TEXT("Broadcast"), Broadcast);
}

void ANeonWeather::Share(FName Name, float Value) const
{
	if (Switches)
	{
		if (UMaterialParameterCollectionInstance* Numbers = GetWorld()->GetParameterCollectionInstance(Switches))
		{
			Numbers->SetScalarParameterValue(Name, Value);
		}
	}
}

void ANeonWeather::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (const APlayerController* Player = GetWorld()->GetFirstPlayerController())
	{
		FVector Camera;
		FRotator Direction;
		Player->GetPlayerViewPoint(Camera, Direction);
		SetActorLocation(Camera);
		if (Rain > 0)
		{
			LookAtRoofs(Camera);
		}
	}

	if (Rain != RainTarget)
	{
		Rain = FMath::FInterpConstantTo(Rain, RainTarget, DeltaSeconds, 0.12f);
		Share(TEXT("Rain"), Rain);
		Streaks->SetVisibility(Rain > 0.01f);
		Splashes->SetVisibility(Rain > 0.01f);
	}
	const float WetTarget = Rain > 0.05f ? 1.0f : 0.25f;
	if (Wet != WetTarget)
	{
		// Rain soaks the ground within half a minute, drying takes four.
		Wet = FMath::FInterpConstantTo(Wet, WetTarget, DeltaSeconds, Wet < WetTarget ? 0.03f : 0.003f);
		Share(TEXT("Wet"), Wet);
	}
	if (Broadcast != BroadcastTarget)
	{
		Broadcast = FMath::FInterpConstantTo(Broadcast, BroadcastTarget, DeltaSeconds, 1.5f);
		Share(TEXT("Broadcast"), Broadcast);
	}
	UpdatePower(DeltaSeconds);
	UpdateLightning(DeltaSeconds);
}

// ---- Where the rain ends ----

void ANeonWeather::LookAtRoofs(const FVector& Camera)
{
	const FIntPoint Middle(FMath::FloorToInt32(Camera.X / CellSize), FMath::FloorToInt32(Camera.Y / CellSize));
	const FCollisionObjectQueryParams City(ECC_WorldStatic);
	int32 Looks = 0;
	int32 Covered = 0;
	int32 Near = 0;
	for (const FIntPoint& Offset : Order)
	{
		const FIntPoint Place = Middle + Offset;
		const int32 Pixel = Wrap(Place.Y) * Cells + Wrap(Place.X);
		if (RoofPlaces[Pixel] != Place && Looks < LooksPerFrame)
		{
			++Looks;
			RoofPlaces[Pixel] = Place;
			const FVector Ground((Place.X + 0.5) * CellSize, (Place.Y + 0.5) * CellSize, Camera.Z);
			FHitResult Hit;
			if (GetWorld()->LineTraceSingleByObjectType(Hit, Ground + FVector(0, 0, 30000), Ground - FVector(0, 0, 5000), City))
			{
				const double Up = FMath::Max(Hit.ImpactNormal.Z, 0.3);
				Roofs[Pixel] = FVector4f(Hit.ImpactPoint.Z / 100, -Hit.ImpactNormal.X / Up, -Hit.ImpactNormal.Y / Up, 0);
			}
			else
			{
				Roofs[Pixel] = FVector4f(NoGround, 0, 0, 0);
			}
		}
		if (Offset.SizeSquared() < 12)
		{
			++Near;
			Covered += Roofs[Pixel].X * 100 > Camera.Z;
		}
	}
	Shelter = static_cast<float>(Covered) / Near;

	// The mist lies on the street, wherever the street is. Half a meter off isn't visible, so the fog only moves now and then.
	const float Street = Roofs[Wrap(Middle.Y) * Cells + Wrap(Middle.X)].X * 100;
	if (Fog.IsValid() && Street < Camera.Z && Street > Camera.Z - 1500 && FMath::Abs(Street - MistHeight) > 50)
	{
		MistHeight = Street;
		Fog->SetSecondFogHeightOffset(MistHeight - Fog->GetComponentLocation().Z);
	}

	if (Looks > 0)
	{
		// The renderer reads both later, on its own thread.
		uint8* Copy = static_cast<uint8*>(FMemory::Malloc(Roofs.Num() * sizeof(FVector4f)));
		FMemory::Memcpy(Copy, Roofs.GetData(), Roofs.Num() * sizeof(FVector4f));
		const FUpdateTextureRegion2D* Region = new FUpdateTextureRegion2D(0, 0, 0, 0, Cells, Cells);
		RoofPicture->UpdateTextureRegions(0, 1, Region, Cells * sizeof(FVector4f), sizeof(FVector4f), Copy, [](uint8* Data, const FUpdateTextureRegion2D* Regions) {
			FMemory::Free(Data);
			delete Regions;
		});
	}
}

// ---- Power ----

void ANeonWeather::SetPower(float Target, float Seconds)
{
	PowerFrom = Power;
	PowerTarget = FMath::Clamp(Target, 0.0f, 1.0f);
	PowerSeconds = FMath::Max(Seconds, 0.0f);
	PowerTime = 0;
	FindLamps();
}

void ANeonWeather::UpdatePower(float DeltaSeconds)
{
	if (PowerFrom == PowerTarget)
	{
		return;
	}
	PowerTime += DeltaSeconds;
	const float Done = PowerSeconds > 0 ? FMath::Min(PowerTime / PowerSeconds, 1.0f) : 1.0f;
	// The grid fights: the light drops out and comes back a few times, more often in the middle of the change.
	const float Noise = FMath::PerlinNoise1D(PowerTime * 9) + 0.6f * FMath::PerlinNoise1D(PowerTime * 23 + 50);
	const float Fight = 4 * Done * (1 - Done);
	Power = FMath::Clamp(FMath::Lerp(PowerFrom, PowerTarget, FMath::SmoothStep(0.0f, 1.0f, Done)) + Noise * Fight * 0.9f, 0.0f, 1.0f);
	if (Done >= 1)
	{
		Power = PowerTarget;
		PowerFrom = PowerTarget;
	}
	Share(TEXT("Power"), Power);
	DimLamps(Power);
}

void ANeonWeather::FindLamps()
{
	// Lamps can come and go between two blackouts, so this list is made again every time. Known lamps keep their own brightness.
	TMap<ULightComponent*, float> Known;
	for (const FLamp& Lamp : Lamps)
	{
		if (Lamp.Light.IsValid())
		{
			Known.Add(Lamp.Light.Get(), Lamp.Intensity);
		}
	}
	Lamps.Reset();
	for (TActorIterator<AActor> Actor(GetWorld()); Actor; ++Actor)
	{
		if (Actor->ActorHasTag(KeepPower))
		{
			continue;
		}
		TInlineComponentArray<ULocalLightComponent*> Lights(*Actor);
		for (ULocalLightComponent* Light : Lights)
		{
			const float* Before = LampShare < 1 ? Known.Find(Light) : nullptr;
			Lamps.Add({Light, Before ? *Before : Light->Intensity});
		}
	}
}

void ANeonWeather::DimLamps(float InShare)
{
	LampShare = InShare;
	for (const FLamp& Lamp : Lamps)
	{
		if (ULightComponent* Light = Lamp.Light.Get())
		{
			Light->SetIntensity(Lamp.Intensity * LampShare);
		}
	}
}

// ---- Everything else ----

void ANeonWeather::SetBroadcast(bool bOn)
{
	BroadcastTarget = bOn ? 1 : 0;
}

void ANeonWeather::SetRain(float Target)
{
	RainTarget = FMath::Clamp(Target, 0.0f, 1.0f);
}

void ANeonWeather::Strike()
{
	StrikeTime = 0;
	const FRotator Where(Dice.FRandRange(6, 22), Dice.FRandRange(0, 360), 0);
	if (Sky)
	{
		Sky->SetVectorParameterValue(TEXT("FlashFrom"), FLinearColor(Where.Vector()));
	}
	if (Flash.IsValid())
	{
		Flash->SetWorldRotation((-FRotator(38, Where.Yaw, 0).Vector()).Rotation());
	}
	const float Kilometers = Dice.FRandRange(0.7f, 3.0f);
	OnThunder.Broadcast(Kilometers * 1000 / 343, FMath::GetMappedRangeValueClamped(FVector2f(0.7f, 3), FVector2f(1, 0.35f), Kilometers));
}

void ANeonWeather::UpdateLightning(float DeltaSeconds)
{
	NextStrike -= DeltaSeconds;
	if (NextStrike <= 0)
	{
		NextStrike = Dice.FRandRange(40, 120);
		if (Rain > 0.5f)
		{
			Strike();
		}
	}
	if (StrikeTime < 0)
	{
		return;
	}
	StrikeTime += DeltaSeconds;
	// Three strokes in quick succession, the last one fades out.
	const auto Stroke = [this](float Start, float Fade) { return StrikeTime < Start ? 0.0f : FMath::Exp(-(StrikeTime - Start) / Fade); };
	const float Light = 0.7f * Stroke(0, 0.05f) + 0.5f * Stroke(0.13f, 0.04f) + 1.0f * Stroke(0.24f, 0.16f);
	const bool bOver = StrikeTime > 1.3f;
	if (Sky)
	{
		Sky->SetScalarParameterValue(TEXT("Flash"), bOver ? 0.0f : Light);
	}
	if (Flash.IsValid())
	{
		Flash->SetVisibility(!bOver);
		Flash->SetIntensity(bOver ? 0.0f : Light * 0.5f);
	}
	if (bOver)
	{
		StrikeTime = -1;
	}
}

#if !UE_BUILD_SHIPPING
// For pictures and tests: Tools/view.sh with VIEW_OPTIONS='-ExecCmds="Neon.Weather power=0 seconds=1"'
static FAutoConsoleCommandWithWorldAndArgs WeatherCommand(TEXT("Neon.Weather"), TEXT("Sets power=, rain=, broadcast= (0 to 1). seconds= says how long the power takes, strike=1 is lightning now."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Words, UWorld* World) {
		ANeonWeather* Weather = ANeonWeather::Get(World);
		if (!Weather)
		{
			return;
		}
		const FString Line = FString::Join(Words, TEXT(" "));
		float Value = 0;
		float Seconds = 1;
		FParse::Value(*Line, TEXT("seconds="), Seconds);
		if (FParse::Value(*Line, TEXT("power="), Value))
		{
			Weather->SetPower(Value, Seconds);
		}
		if (FParse::Value(*Line, TEXT("rain="), Value))
		{
			Weather->SetRain(Value);
		}
		if (FParse::Value(*Line, TEXT("broadcast="), Value))
		{
			Weather->SetBroadcast(Value > 0.5f);
		}
		if (FParse::Value(*Line, TEXT("strike="), Value) && Value > 0)
		{
			Weather->Strike();
		}
		UE_LOG(LogTemp, Display, TEXT("Neon.Weather %s: power %.2f, rain %.2f, shelter %.2f"), *Line, Weather->GetPower(), Weather->GetRain(), Weather->GetShelter());
	}));
#endif

// ---- One for every world ----

bool UNeonWeatherStarter::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UNeonWeatherStarter::OnWorldBeginPlay(UWorld& World)
{
	Super::OnWorldBeginPlay(World);
	Weather = World.SpawnActor<ANeonWeather>();
}
