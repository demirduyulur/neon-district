// Measures the crowd without a picture: -NeonCrowdTest="crossing,shops,station,avenue,alley,danger,scripted" [-NeonCrowdSeconds=90] [-NeonCrowdTracks=FILE]
// Prints lines that start with NEON_CROWD, and writes everybody's way into a table. Not part of the shipped game.

#include "NeonCrowd.h"

#if !UE_BUILD_SHIPPING

#include "Camera/PlayerCameraManager.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/OverlapResult.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/CommandLine.h"
#include "Misc/DelayedAutoRegister.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonLoading.h"
#include "Tickable.h"

/** Goes to some places with the player and counts what the people do wrong there. */
class FNeonCrowdTest : public FTickableGameObject
{
public:
	explicit FNeonCrowdTest(const FString& List)
	{
		List.ParseIntoArray(Places, TEXT(","));
		FParse::Value(FCommandLine::Get(), TEXT("NeonCrowdSeconds="), SecondsEach);
		FParse::Value(FCommandLine::Get(), TEXT("NeonCrowdTracks="), TracksFile);
	}

	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(FNeonCrowdTest, STATGROUP_Tickables); }

	virtual void Tick(float DeltaTime) override
	{
		UWorld* World = nullptr;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			World = Context.WorldType == EWorldType::Game && Context.World() ? Context.World() : World;
		}
		UNeonCrowd* Crowd = World && World->HasBegunPlay() ? World->GetSubsystem<UNeonCrowd>() : nullptr;
		const UNeonLoading* Loading = World ? UNeonLoading::Get(World) : nullptr;
		ANeonCharacter* Hero = World ? ANeonCharacter::Get(World) : nullptr;
		if (!Crowd || !Hero || (Loading && !Loading->IsDone()) || bOver)
		{
			return;
		}
		if (Place < 0 || Seconds > SecondsEach)
		{
			if (Place >= 0)
			{
				Report(*Crowd);
			}
			++Place;
			if (!Places.IsValidIndex(Place))
			{
				bOver = true;
				UKismetSystemLibrary::QuitGame(World, World->GetFirstPlayerController(), EQuitPreference::Quit, false);
				return;
			}
			Go(*World, *Hero);
			return;
		}
		Seconds += DeltaTime;
		Watch(*Crowd, DeltaTime);
		if (Places[Place] == TEXT("danger"))
		{
			PlayDanger(*Crowd);
		}
		else if (Places[Place] == TEXT("scripted"))
		{
			PlayScripted(*Crowd);
		}
		if (Seconds > NextLine)
		{
			NextLine += 15;
			const double Clock = FPlatformTime::Seconds();
			UE_LOG(LogTemp, Display, TEXT("NEON_CROWD %s t=%.0f people %d ms %.2f, %.0f ms per frame of the game"), *Places[Place], Seconds, Crowd->People.Num(), Sum / FMath::Max(Frames, 1), (Clock - LineClock) * 1000 / FMath::Max<uint64>(GFrameCounter - LineFrame, 1));
			LineClock = Clock;
			LineFrame = GFrameCounter;
		}
	}

private:
	/** True once, when this second is reached. */
	bool IsTime(float Second)
	{
		if (Seconds >= Second && LastEvent < Second)
		{
			LastEvent = Second;
			return true;
		}
		return false;
	}

	/** What is in the way here? */
	static FString Name(const UNeonCrowd& Crowd, const ANeonPedestrian& Person, float Radius)
	{
		FString Text;
		TArray<FOverlapResult> Things;
		Person.GetWorld()->OverlapMultiByObjectType(Things, Person.Place + FVector(0, 0, 90), FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionShape::MakeCapsule(Radius, 62));
		for (const FOverlapResult& Thing : Things)
		{
			const UStaticMeshComponent* Part = Cast<UStaticMeshComponent>(Thing.GetComponent());
			Text += FString::Printf(TEXT(" %s"), Part && Part->GetStaticMesh() ? *Part->GetStaticMesh()->GetName() : *GetNameSafe(Thing.GetComponent()));
		}
		double Other = BIG_NUMBER;
		for (const ANeonPedestrian* Somebody : Crowd.People)
		{
			Other = Somebody != &Person ? FMath::Min(Other, FVector::Dist2D(Somebody->Place, Person.Place)) : Other;
		}
		double Car = BIG_NUMBER;
		for (const UNeonCrowd::FCar& Auto : Crowd.Cars)
		{
			Car = FMath::Min(Car, FVector2D::Distance(Auto.Middle, FVector2D(Person.Place)));
		}
		return FString::Printf(TEXT("[walls:%s, person %.0f, car %.0f]"), *Text, Other, Car > 99999 ? -1 : Car);
	}

	void PrintNumbers(const UNeonCrowd& Crowd, const TCHAR* Title) const
	{
		int32 Counts[10] = {};
		int32 Limp = 0;
		for (const ANeonPedestrian* Person : Crowd.People)
		{
			++Counts[static_cast<int32>(Person->Doing)];
			Limp += Person->bLimp ? 1 : 0;
		}
		UE_LOG(LogTemp, Display, TEXT("NEON_CROWD t=%.0f %s: walking %d waiting %d fleeing %d dodging %d down %d limp %d getting up %d ms %.2f"), Seconds, Title, Counts[1], Counts[2], Counts[6], Counts[7], Counts[8], Limp, Counts[9], Crowd.Milliseconds);
	}

	/** Panic at 10 s, five hits at 45 s */
	void PlayDanger(UNeonCrowd& Crowd)
	{
		if (IsTime(10))
		{
			PrintNumbers(Crowd, TEXT("before the scare"));
			Crowd.Scare(Crowd.Player, 2500);
		}
		if (IsTime(11.5f)) PrintNumbers(Crowd, TEXT("1.5 s after"));
		if (IsTime(16)) PrintNumbers(Crowd, TEXT("6 s after"));
		if (IsTime(24)) PrintNumbers(Crowd, TEXT("14 s after"));
		if (IsTime(32)) PrintNumbers(Crowd, TEXT("22 s after"));
		if (IsTime(45))
		{
			TArray<ANeonPedestrian*> Near = Crowd.People;
			Near.Sort([&Crowd](const ANeonPedestrian& A, const ANeonPedestrian& B) { return FVector::DistSquared(A.Place, Crowd.Player) < FVector::DistSquared(B.Place, Crowd.Player); });
			for (int32 Index = 0; Index < FMath::Min(5, Near.Num()); ++Index)
			{
				Victims.Add(Near[Index]);
				Starts.Add(Near[Index]->Place);
				Near[Index]->Knock(FVector(500 + Index * 80, 150, 260));
			}
			PrintNumbers(Crowd, TEXT("five hits"));
		}
		for (const float Second : {45.5f, 47.0f, 52.0f, 62.0f, 68.0f})
		{
			if (IsTime(Second))
			{
				PrintNumbers(Crowd, TEXT("after the hits"));
				for (int32 Index = 0; Index < Victims.Num(); ++Index)
				{
					const ANeonPedestrian& Person = *Victims[Index];
					const FVector Hips = Person.Body->GetBoneLocation(TEXT("Pelvis"));
					const FVector Head = Person.Body->GetBoneLocation(TEXT("Head"));
					UE_LOG(LogTemp, Display, TEXT("NEON_CROWD   doing %d limp %d flew %.0f cm, hips %.0f and head %.0f over the ground, moving %.0f"), static_cast<int32>(Person.Doing), Person.bLimp, FVector::Dist2D(Person.Place, Starts[Index]), Hips.Z - Person.Ground, Head.Z - Person.Ground,
						Person.Moving.Size());
				}
			}
		}
	}

	/** One walks over the crossing, one follows, one chases, one looks. */
	void PlayScripted(UNeonCrowd& Crowd)
	{
		if (IsTime(2))
		{
			const auto Spawn = [&Crowd](const FVector& At)
			{
				FVector Spot = At;
				float Height = 0;
				Spot.Z = Crowd.FindGround(FVector(At.X, At.Y, Crowd.City->GetWalkNodes()[Crowd.City->FindWalkNode(At)].At.Z), Height, 200) ? Height : 0;
				return Crowd.SpawnPerson(NAME_None, FTransform(FRotator(0, 90, 0), Spot));
			};
			Troupe.Reset();
			Troupe.Add(Spawn(FVector(-1700, 2500, 0)));
			Troupe.Add(Spawn(FVector(-1850, 2700, 0)));
			Troupe.Add(Spawn(FVector(-1900, 3000, 0)));
			Troupe[0]->WalkTo(FVector(2550, -2350, 0), 150);
			Troupe[1]->Follow(Troupe[0], 200);
			Troupe[2]->Chase(Troupe[0], 460);
			Troupe[2]->SetFlashlight(true);
		}
		if (Troupe.Num() == 3 && Seconds < SecondsEach)
		{
			if (!bArrived && Troupe[0]->HasArrived())
			{
				bArrived = true;
				UE_LOG(LogTemp, Display, TEXT("NEON_CROWD the walker arrived after %.0f s, %.0f cm from the goal"), Seconds - 2, FVector::Dist2D(Troupe[0]->Place, FVector(2550, -2350, 0)));
			}
			if (Seconds > 10 && Seconds > NextCast)
			{
				NextCast = Seconds + 10;
				UE_LOG(LogTemp, Display, TEXT("NEON_CROWD t=%.0f walker at %s doing %d speed %.0f, follower %.0f cm behind doing %d, chaser %.0f cm behind, sees him %d, he sees the chaser %d"), Seconds, *Troupe[0]->Place.ToCompactString(), static_cast<int32>(Troupe[0]->Doing), Troupe[0]->Moving.Size(),
					FVector::Dist2D(Troupe[1]->Place, Troupe[0]->Place), static_cast<int32>(Troupe[1]->Doing), FVector::Dist2D(Troupe[2]->Place, Troupe[0]->Place), Troupe[2]->CanSee(Troupe[0], 1500, 35), Troupe[0]->CanSee(Troupe[2], 1500, 35));
			}
		}
		if (IsTime(SecondsEach - 1))
		{
			for (ANeonPedestrian* Person : Troupe)
			{
				Person->Destroy();
			}
			Troupe.Reset();
		}
	}

	void Go(UWorld& World, ANeonCharacter& Hero)
	{
		static const TMap<FString, FVector> Known = {
			{TEXT("crossing"), FVector(700, 900, 0)}, {TEXT("curb"), FVector(-1500, 2200, 0)}, {TEXT("danger"), FVector(-1700, 2500, 0)}, {TEXT("scripted"), FVector(-1500, 2300, 0)}, {TEXT("shops"), FVector(4200, -3900, 0)}, {TEXT("station"), FVector(-2512, 2097, 0)}, {TEXT("fox"), FVector(-3300, 700, 0)},
			{TEXT("avenue"), FVector(-8100, 16050, 0)}, {TEXT("alley"), FVector(4019, -7262, 0)}, {TEXT("back"), FVector(16439, -6761, 0)}, {TEXT("front"), FVector(-1550, 12100, 0)}, {TEXT("north"), FVector(12000, 2500, 0)}};
		FVector At = FVector::ZeroVector;
		if (const FVector* Spot = Known.Find(Places[Place]))
		{
			At = *Spot;
		}
		FHitResult Hit;
		if (World.LineTraceSingleByObjectType(Hit, At + FVector(0, 0, 4000), At - FVector(0, 0, 4000), FCollisionObjectQueryParams(ECC_WorldStatic)))
		{
			At.Z = Hit.ImpactPoint.Z;
			// Not on a roof: the ground of the nearest corner counts.
			if (const UNeonCity* City = UNeonCity::Get(&World))
			{
				const int32 Node = City->FindWalkNode(FVector(At.X, At.Y, 0), 5000);
				At.Z = Node != INDEX_NONE ? City->GetWalkNodes()[Node].At.Z + 20 : At.Z;
			}
		}
		Hero.TeleportTo(At + FVector(0, 0, 100), FRotator(0, 200, 0), false, true);
		LastEvent = 0;
		if (const UNeonCity* City = UNeonCity::Get(&World))
		{
			double Nearest = BIG_NUMBER;
			for (const FNeonCrosswalk& Crosswalk : City->GetCrosswalks())
			{
				const double Distance = FVector::DistSquared2D(Crosswalk.Corners[0], At);
				if (Crosswalk.Group != INDEX_NONE && Distance < Nearest)
				{
					Nearest = Distance;
					MainGroup = Crosswalk.Group;
				}
			}
		}
		StuckLines = WallLines = OffLines = LateLines = 0;
		Victims.Reset();
		Starts.Reset();
		bArrived = false;
		Seconds = 0;
		NextLine = 2;
		LineClock = FPlatformTime::Seconds();
		LineFrame = GFrameCounter;
		Frames = 0;
		Sum = Worst = 0;
		SumActive = 0;
		RoadChecks = OnRed = Off = Stuck = Overlaps = Popped = Gone = InWalls = Flying = 0;
		WorstOverlap = 1000;
		Tracks.Reset();
		NextCheck = 1;
		FMemory::Memzero(Doing);
	}

	void Watch(UNeonCrowd& Crowd, float DeltaTime)
	{
		// The first second fills the street.
		if (Seconds > 1)
		{
			++Frames;
			Sum += Crowd.Milliseconds;
			Worst = FMath::Max(Worst, Crowd.Milliseconds);
			if (Crowd.Milliseconds > 4)
			{
				++Slow;
			}
		}
		const UNeonCity* City = Crowd.City.Get();
		const auto IsSeen = [&Crowd](const FVector& At)
		{
			return Crowd.IsInView(At, -4) && FVector::DistSquared2D(At, Crowd.Eye) < FMath::Square(UNeonCrowdSettings::StaticClass()->GetDefaultObject<UNeonCrowdSettings>()->PopDistance - 100) && !Crowd.IsHidden(At);
		};
		for (const ANeonPedestrian* Person : Crowd.Crowd)
		{
			FTrack& Track = Tracks.FindOrAdd(Person);
			if (Person->bActive != Track.bActive && Seconds > 1)
			{
				if (Person->bActive && IsSeen(Person->Place))
				{
					++Popped;
				}
				if (!Person->bActive && IsSeen(Track.At))
				{
					++Gone;
				}
			}
			Track.bActive = Person->bActive;
			Track.At = Person->Place;
		}
		if (Seconds < NextCheck || !City)
		{
			return;
		}
		NextCheck = Seconds + 0.5f;
		if (!TracksFile.IsEmpty())
		{
			FString Lines;
			for (const ANeonPedestrian* Person : Crowd.People)
			{
				Lines += FString::Printf(TEXT("%s,%.1f,%d,%.0f,%.0f,%.0f,%.0f,%d,%d,%.0f,%d,%d\n"), *Places[Place], Seconds, Person->GetUniqueID(), Person->Place.X, Person->Place.Y, Person->Place.Z, Person->Yaw, static_cast<int32>(Person->Doing), static_cast<int32>(Person->Pose), Person->Moving.Size(), Person->bHasUmbrella,
					static_cast<int32>(City->GetLight(MainGroup)));
			}
			FFileHelper::SaveStringToFile(Lines, *TracksFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), bWritten ? FILEWRITE_Append : FILEWRITE_None);
			bWritten = true;
		}
		int32 Active = 0;
		for (int32 Index = 0; Index < Crowd.People.Num(); ++Index)
		{
			ANeonPedestrian& Person = *Crowd.People[Index];
			++Active;
			++Doing[static_cast<int32>(Person.Doing)];
			FTrack& Track = Tracks.FindOrAdd(&Person);
			const FVector2D At(Person.Place);

			// On a crosswalk with a red light for longer than anybody needs to finish
			for (const FNeonCrosswalk& Crosswalk : City->GetCrosswalks())
			{
				if (Crosswalk.Group != INDEX_NONE && FVector::DistSquared2D(Crosswalk.Corners[0], Person.Place) < FMath::Square(6000))
				{
					int32 Sides = 0;
					double Deep = BIG_NUMBER;
					for (int32 Corner = 0; Corner < 4; ++Corner)
					{
						const FVector2D From(Crosswalk.Corners[Corner]);
						const FVector2D To(Crosswalk.Corners[(Corner + 1) % 4]);
						const double Out = FVector2D::CrossProduct((To - From).GetSafeNormal(), At - From);
						Sides += Out > 0 ? 1 : -1;
						Deep = FMath::Min(Deep, FMath::Abs(Out));
					}
					if (FMath::Abs(Sides) == 4 && Deep > 100)
					{
						++RoadChecks;
						if (City->GetLight(Crosswalk.Group) == ENeonLight::Red)
						{
							++OnRed;
							if (Seconds > 3 && LateLines < 12)
							{
								++LateLines;
								UE_LOG(LogTemp, Display, TEXT("NEON_CROWD red at %s doing %d speed %.0f next %d of %d deep %.0f"), *Person.Place.ToCompactString(), static_cast<int32>(Person.Doing), Person.Moving.Size(), Person.Next, Person.Way.Num(), Deep);
							}
						}
						break;
					}
				}
			}

			// Away from all sidewalks and crosswalks
			double Nearest = BIG_NUMBER;
			for (int32 Edge = 0; Edge < City->GetWalkEdges().Num(); ++Edge)
			{
				if (FVector::DistSquared2D(Crowd.Middles[Edge], Person.Place) < FMath::Square(5000))
				{
					const FNeonWalkEdge& Walk = City->GetWalkEdges()[Edge];
					const FVector A = City->GetWalkNodes()[Walk.A].At;
					const FVector B = City->GetWalkNodes()[Walk.B].At;
					Nearest = FMath::Min(Nearest, FMath::PointDistToSegment(FVector(At, 0), FVector(A.X, A.Y, 0), FVector(B.X, B.Y, 0)) - Walk.Width / 2 - (Crowd.IsCrosswalk(Edge) ? 250 : 0));
				}
			}
			if (Nearest > 60 && Person.Doing != ENeonDoing::Down)
			{
				++Off;
				if (OffLines < 10)
				{
					++OffLines;
					UE_LOG(LogTemp, Display, TEXT("NEON_CROWD off by %.0f at %s doing %d"), Nearest, *Person.Place.ToCompactString(), static_cast<int32>(Person.Doing));
				}
			}

			// Doesn't get ahead
			if (Person.Doing != ENeonDoing::Walking || FVector::DistSquared2D(Track.From, Person.Place) > FMath::Square(70))
			{
				Track.From = Person.Place;
				Track.Since = Seconds;
				Track.bCounted = false;
			}
			else if (Seconds - Track.Since > 5 && !Track.bCounted)
			{
				Track.bCounted = true;
				++Stuck;
				if (StuckLines < 14)
				{
					++StuckLines;
					const FNeonWayPoint* Next = Person.Way.IsValidIndex(Person.Next) ? &Person.Way[Person.Next] : nullptr;
					UE_LOG(LogTemp, Display, TEXT("NEON_CROWD stuck at %s going to %s room %.0f lane %.2f wish %.0f tries %d %s"), *Person.Place.ToCompactString(), Next ? *Next->At.ToCompactString() : TEXT("nowhere"), Next ? Next->Room : 0, Person.Lane, Person.Wish.Size(), Person.StuckTimes, *Name(Crowd, Person, 30));
				}
			}

			for (int32 Other = Index + 1; Other < Crowd.People.Num(); ++Other)
			{
				const double Distance = FVector::Dist2D(Person.Place, Crowd.People[Other]->Place);
				WorstOverlap = FMath::Min(WorstOverlap, Distance);
				Overlaps += Distance < 30 ? 1 : 0;
			}
			const UWorld* World = Person.GetWorld();
			if (World->OverlapAnyTestByObjectType(Person.Place + FVector(0, 0, 100), FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionShape::MakeCapsule(10, 45)))
			{
				++InWalls;
				if (WallLines < 10)
				{
					++WallLines;
					UE_LOG(LogTemp, Display, TEXT("NEON_CROWD in a wall at %s doing %d %s"), *Person.Place.ToCompactString(), static_cast<int32>(Person.Doing), *Name(Crowd, Person, 10));
				}
			}
			FHitResult Hit;
			if (!World->LineTraceSingleByObjectType(Hit, Person.Place + FVector(0, 0, 100), Person.Place - FVector(0, 0, 200), FCollisionObjectQueryParams(ECC_WorldStatic)) || FMath::Abs(Hit.ImpactPoint.Z - Person.Place.Z) > 14)
			{
				++Flying;
			}
		}
		SumActive += Active;
		++Checks;
	}

	void Report(const UNeonCrowd& Crowd)
	{
		const double Share = FMath::Max(Checks, 1);
		UE_LOG(LogTemp, Display, TEXT("NEON_CROWD %s: people %.0f of %d wanted, ms %.2f average %.2f worst, %d slow frames of %d, on road in red %.2f of %.1f, off %.2f, stuck %d, overlaps %.2f nearest %.0f, popped %d gone %d, in walls %.2f, off ground %.2f"), *Places[Place], SumActive / Share, Crowd.Wanted,
			Sum / FMath::Max(Frames, 1), Worst, Slow, Frames, OnRed / Share, RoadChecks / Share, Off / Share, Stuck, Overlaps / Share, WorstOverlap, Popped, Gone, InWalls / Share, Flying / Share);
		UE_LOG(LogTemp, Display, TEXT("NEON_CROWD %s: standing %.1f walking %.1f waiting %.1f busy %.1f beside %.1f chasing %.1f fleeing %.1f dodging %.1f down %.1f"), *Places[Place], Doing[0] / Share, Doing[1] / Share, Doing[2] / Share, Doing[3] / Share, Doing[4] / Share, Doing[5] / Share,
			Doing[6] / Share, Doing[7] / Share, (Doing[8] + Doing[9]) / Share);
		Checks = Slow = 0;
	}

	struct FTrack
	{
		FVector At = FVector::ZeroVector;
		FVector From = FVector::ZeroVector;
		float Since = 0;
		bool bActive = false;
		bool bCounted = false;
	};

	TArray<FString> Places;
	FString TracksFile;
	bool bWritten = false;
	float LastEvent = 0;
	int32 MainGroup = 0;
	float NextCast = 0;
	bool bArrived = false;
	TArray<ANeonPedestrian*> Victims;
	TArray<FVector> Starts;
	TArray<ANeonPedestrian*> Troupe;
	TMap<const ANeonPedestrian*, FTrack> Tracks;
	float SecondsEach = 90;
	float NextLine = 2;
	double LineClock = 0;
	uint64 LineFrame = 0;
	float Seconds = 0;
	float NextCheck = 0;
	int32 Place = -1;
	bool bOver = false;
	int32 Frames = 0;
	int32 Slow = 0;
	int32 Checks = 0;
	double Sum = 0;
	double Worst = 0;
	double SumActive = 0;
	double WorstOverlap = 1000;
	int32 RoadChecks = 0, OnRed = 0, Off = 0, Stuck = 0, Overlaps = 0, Popped = 0, Gone = 0, InWalls = 0, Flying = 0;
	int32 LateLines = 0, OffLines = 0, StuckLines = 0, WallLines = 0;
	int32 Doing[10] = {};
};

// The first map is loaded by then.
static FDelayedAutoRegisterHelper StartCrowdTest(EDelayedRegisterRunPhase::EndOfEngineInit, []
{
	FString List;
	if (FParse::Value(FCommandLine::Get(), TEXT("NeonCrowdTest="), List, false))
	{
		new FNeonCrowdTest(List); // It ends with the game.
	}
});

#endif
