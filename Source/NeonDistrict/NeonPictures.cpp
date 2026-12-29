#include "NeonPictures.h"

#include "Camera/CameraComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

#if WITH_EDITOR
#include "AssetCompilingManager.h"
#endif

#include <cstdio>

static FString GetListPath()
{
	FString Path;
	FParse::Value(FCommandLine::Get(), TEXT("NeonViews="), Path);
	return Path;
}

ANeonPictures::ANeonPictures()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	RootComponent = Camera;
}

bool ANeonPictures::IsWanted()
{
	return !GetListPath().IsEmpty();
}

void ANeonPictures::BeginPlay()
{
	Super::BeginPlay();

	Folder = FPaths::ProjectSavedDir() / TEXT("Views");
	FParse::Value(FCommandLine::Get(), TEXT("NeonViewsOut="), Folder);
	FParse::Value(FCommandLine::Get(), TEXT("NeonViewsFrames="), FramesToWait);

	TArray<FString> Lines;
	FFileHelper::LoadFileToStringArray(Lines, *GetListPath());
	for (const FString& Line : Lines)
	{
		TArray<FString> Words;
		Line.ParseIntoArrayWS(Words);
		if (Words.Num() >= 6)
		{
			FView& View = Views.AddDefaulted_GetRef();
			View.Name = Words[0];
			View.Location = FVector(FCString::Atod(*Words[1]), FCString::Atod(*Words[2]), FCString::Atod(*Words[3]));
			View.Rotation = FRotator(FCString::Atod(*Words[4]), FCString::Atod(*Words[5]), 0);
			View.FieldOfView = Words.IsValidIndex(6) ? FCString::Atof(*Words[6]) : 80;
		}
	}
	ShowView();
}

void ANeonPictures::ShowView()
{
	FramesShown = 0;
	if (Views.IsValidIndex(Index))
	{
		const FView& View = Views[Index];
		SetActorLocationAndRotation(View.Location, View.Rotation);
		Camera->SetFieldOfView(View.FieldOfView);
		Camera->SetConstraintAspectRatio(false);
	}
}

void ANeonPictures::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	APlayerController* Player = GetWorld()->GetFirstPlayerController();
	if (Player && Player->GetViewTarget() != this)
	{
		Player->SetViewTarget(this);
	}
#if WITH_EDITOR
	// Unpackaged games still build shaders and meshes while they run.
	if (FAssetCompilingManager::Get().GetNumRemainingAssets() > 0)
	{
		FAssetCompilingManager::Get().FinishAllCompilation();
		FramesShown = 0;
		return;
	}
#endif
	++FramesShown;
	// The first picture waits longer: light has to spread and textures have to load.
	const int32 Wait = bReady ? FramesToWait : FramesToWait * 3;
	if (!Views.IsValidIndex(Index))
	{
		if (FramesShown == 10)
		{
			RunCommands();
		}
		if (FramesShown > 30)
		{
			Done();
		}
	}
	else if (FramesShown == Wait)
	{
		FScreenshotRequest::RequestScreenshot(Folder / Views[Index].Name + TEXT(".png"), false, false);
	}
	else if (FramesShown == Wait + 4)
	{
		bReady = true;
		++Index;
		FramesShown = 0;
		ShowView();
	}
}

void ANeonPictures::RunCommands()
{
#if !UE_BUILD_SHIPPING
	// -NeonViewsExec="memreport;stat gpu" runs console commands after the last picture. Their output is in the log.
	FString Text;
	FParse::Value(FCommandLine::Get(), TEXT("NeonViewsExec="), Text, false);
	TArray<FString> Commands;
	Text.ParseIntoArray(Commands, TEXT(";"));
	for (const FString& Command : Commands)
	{
		GEngine->Exec(GetWorld(), *Command, *GLog);
	}
#endif
}

void ANeonPictures::Done()
{
	std::printf("\nNEON_VIEWS taken=%d folder=%s\n", Views.Num(), TCHAR_TO_UTF8(*Folder));
	std::fflush(stdout);
	UKismetSystemLibrary::QuitGame(this, GetWorld()->GetFirstPlayerController(), EQuitPreference::Quit, false);
}
