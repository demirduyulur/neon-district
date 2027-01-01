#include "NeonLoading.h"

#include "ContentStreaming.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Fonts/CompositeFont.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "PipelineStateCache.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

// Light needs a moment to spread, and textures to arrive.
static constexpr double ShortestSeconds = 3;
// Something would be wrong then, and waiting longer wouldn't help.
static constexpr double LongestSeconds = 120;
static constexpr float FadeSeconds = 0.8f;

UNeonLoading* UNeonLoading::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UNeonLoading>() : nullptr;
}

TStatId UNeonLoading::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UNeonLoading, STATGROUP_Tickables);
}

bool UNeonLoading::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return Super::ShouldCreateSubsystem(Outer) && World && World->IsGameWorld();
}

static FSlateFontInfo GetFont(float Size)
{
	const FString Path = FPaths::ProjectContentDir() / TEXT("Fonts/Rajdhani-SemiBold.ttf");
	static const TSharedPtr<const FCompositeFont> Font = FPaths::FileExists(Path)
		? MakeShared<FStandaloneCompositeFont>(TEXT("Rajdhani"), Path, EFontHinting::Default, EFontLoadingPolicy::LazyLoad) : TSharedPtr<FStandaloneCompositeFont>();
	return Font ? FSlateFontInfo(Font, Size) : FCoreStyle::GetDefaultFontStyle("Regular", Size);
}

void UNeonLoading::OnWorldBeginPlay(UWorld& World)
{
	Super::OnWorldBeginPlay(World);

	// Pictures wait by themselves, and maps of the tools need no cover.
	FString Views;
	UGameViewportClient* Viewport = World.GetGameViewport();
	if (!Viewport || !FApp::CanEverRender() || !World.GetMapName().Contains(TEXT("District")) || FParse::Value(FCommandLine::Get(), TEXT("NeonViews="), Views))
	{
		return;
	}
	bDone = false;
	Cover = 1;
	Started = LastTick = FPlatformTime::Seconds();

	static const FSlateColorBrush White(FLinearColor::White);
	const TWeakObjectPtr<UNeonLoading> Self(this);
	const auto Fade = [Self](FLinearColor Color)
	{
		return TAttribute<FSlateColor>::CreateLambda([Self, Color]() { return FSlateColor(Color.CopyWithNewOpacity(Color.A * (Self.IsValid() ? Self->Cover : 0))); });
	};
	Widget = SNew(SOverlay)
		.Visibility(EVisibility::HitTestInvisible)
		+ SOverlay::Slot()
		[
			SNew(SImage).Image(&White).ColorAndOpacity(Fade(FLinearColor(0.002f, 0.003f, 0.007f)))
		]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Bottom).Padding(96, 0, 0, 118)
		[
			SNew(STextBlock).Font(GetFont(20)).ColorAndOpacity(Fade(FLinearColor(0.75f, 0.8f, 0.9f)))
			.Text(TAttribute<FText>::CreateLambda([Self]()
			{
				const int32 Percent = Self.IsValid() ? FMath::RoundToInt(Self->Share * 100) : 100;
				return FText::FromString(Self.IsValid() && Self->MostRequests > 300 ? FString::Printf(TEXT("Preparing the city for this computer  %d%%"), Percent) : FString(TEXT("Amagiri, 23:40. Still raining.")));
			}))
		]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Bottom).Padding(96, 0, 0, 96)
		[
			SNew(SBox).HeightOverride(2).WidthOverride(TAttribute<FOptionalSize>::CreateLambda([Self]() { return FOptionalSize(Self.IsValid() ? 420 * Self->Share : 420); }))
			[
				SNew(SImage).Image(&White).ColorAndOpacity(Fade(FLinearColor(1, 0.05f, 0.22f)))
			]
		];
	// Above everything else, also the title menu
	Viewport->AddViewportWidgetContent(Widget.ToSharedRef(), 1000);
}

void UNeonLoading::Deinitialize()
{
	Finish();
	Super::Deinitialize();
}

void UNeonLoading::Finish()
{
	if (Widget)
	{
		if (UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr)
		{
			Viewport->RemoveViewportWidgetContent(Widget.ToSharedRef());
		}
		Widget.Reset();
	}
}

void UNeonLoading::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!Widget)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	// The first frames take long. The fade should still be smooth.
	const float Step = static_cast<float>(FMath::Min(Now - LastTick, 0.05));
	LastTick = Now;

	if (bDone)
	{
		Cover -= Step / FadeSeconds;
		if (Cover <= 0)
		{
			Cover = 0;
			Finish();
		}
		return;
	}

	const uint32 Requests = PipelineStateCache::NumActivePrecacheRequests();
	MostRequests = FMath::Max(MostRequests, Requests);
	if (Requests > 0 || QuietSince == 0)
	{
		QuietSince = Now;
	}
	const float ByTime = static_cast<float>(FMath::Min((Now - Started) / ShortestSeconds, 1.0));
	const float ByShaders = MostRequests > 0 ? 1 - static_cast<float>(Requests) / MostRequests : 1;
	// The bar never moves backwards, also when new requests arrive.
	Share = FMath::Max(Share, FMath::FInterpTo(Share, FMath::Min(ByTime, ByShaders), Step, 6));

	const bool bTextures = Now - Started > ShortestSeconds * 3 || IStreamingManager::Get().GetNumWantingResources() == 0;
	if ((Now - Started >= ShortestSeconds && Now - QuietSince > 0.5 && bTextures) || Now - Started > LongestSeconds)
	{
		Share = 1;
		bDone = true;
		OnDone.Broadcast();
	}
}
