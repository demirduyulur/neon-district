#include "NeonMinimap.h"

#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Modules/ModuleManager.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonHudModel.h"
#include "NeonStyle.h"
#include "NeonVehicle.h"
#include "Styling/SlateBrush.h"
#include "TextureResource.h"

FVector2f FNeonMapView::ToScreen(const FVector2D& Place) const
{
	const FVector2D Way = (Place - At).GetRotated(-Yaw) * Scale;
	return Middle + FVector2f(static_cast<float>(Way.Y), static_cast<float>(-Way.X));
}

FVector2D FNeonMapView::ToCity(const FVector2f& Point) const
{
	const FVector2f Way = (Point - Middle) / Scale;
	return At + FVector2D(-Way.Y, Way.X).GetRotated(Yaw);
}

FNeonMap::~FNeonMap()
{
	Reset();
}

void FNeonMap::Reset()
{
	if (bLoading)
	{
		Loading.Wait();
		bLoading = false;
	}
	if (bPlanning)
	{
		Planning.Wait(); // It reads the city, which may go away next.
		bPlanning = false;
	}
	Route.Reset();
	NextPlan = 0;
}

// ---- The picture ----

void FNeonMap::Load(const UWorld* World)
{
	const UNeonCity* City = UNeonCity::Get(World);
	if (bLoading)
	{
		FinishLoading();
	}
	else if (!bTried && City && City->IsReady())
	{
		bTried = true;
		bLoading = true;
		Area = City->GetMapArea();
		// The reader for PNG files has to be loaded on this thread.
		FModuleManager::Get().LoadModule(TEXT("ImageWrapper"));
		Loading = UE::Tasks::Launch(UE_SOURCE_LOCATION, [Path = UNeonCity::GetFolder() / TEXT("minimap.png")]
		{
			TSharedPtr<TArray<FPicture>> Sizes = MakeShared<TArray<FPicture>>();
			FImage Image;
			if (FImageUtils::LoadImage(*Path, Image) && Image.Format == ERawImageFormat::BGRA8)
			{
				Sizes->Add({FIntPoint(Image.SizeX, Image.SizeY), MoveTemp(Image.RawData)});
				// Smaller copies, so that streets don't flicker when the map shows a large part of the city
				while (Sizes->Last().Size.GetMin() > 64)
				{
					const FPicture& Large = Sizes->Last();
					FPicture Small{Large.Size / 2, {}};
					Small.Pixels.SetNumUninitialized(static_cast<int64>(Small.Size.X) * Small.Size.Y * 4);
					for (int64 Y = 0; Y < Small.Size.Y; ++Y)
					{
						for (int64 X = 0; X < Small.Size.X; ++X)
						{
							const uint8* From = &Large.Pixels[(Y * 2 * Large.Size.X + X * 2) * 4];
							uint8* To = &Small.Pixels[(Y * Small.Size.X + X) * 4];
							const int64 Below = Large.Size.X * 4;
							for (int32 Part = 0; Part < 4; ++Part)
							{
								To[Part] = static_cast<uint8>((From[Part] + From[Part + 4] + From[Part + Below] + From[Part + Below + 4] + 2) / 4);
							}
						}
					}
					Sizes->Add(MoveTemp(Small));
				}
			}
			return Sizes;
		});
	}
}

void FNeonMap::FinishLoading()
{
	if (!Loading.IsCompleted())
	{
		return;
	}
	bLoading = false;
	const TSharedPtr<TArray<FPicture>> Sizes = Loading.GetResult();
	if (!Sizes || Sizes->IsEmpty())
	{
		return;
	}
	UTexture2D* Made = UTexture2D::CreateTransient((*Sizes)[0].Size.X, (*Sizes)[0].Size.Y, PF_B8G8R8A8, NAME_None, (*Sizes)[0].Pixels);
	if (!Made)
	{
		return;
	}
	for (int32 Index = 1; Index < Sizes->Num(); ++Index)
	{
		const FPicture& Picture = (*Sizes)[Index];
		FTexture2DMipMap* Mip = new FTexture2DMipMap(Picture.Size.X, Picture.Size.Y, 1);
		Made->GetPlatformData()->Mips.Add(Mip);
		Mip->BulkData.Lock(LOCK_READ_WRITE);
		FMemory::Memcpy(Mip->BulkData.Realloc(Picture.Pixels.Num()), Picture.Pixels.GetData(), Picture.Pixels.Num());
		Mip->BulkData.Unlock();
	}
	Made->SRGB = true;
	Made->NeverStream = true;
	Made->Filter = TF_Trilinear;
	Made->AddressX = TA_Clamp;
	Made->AddressY = TA_Clamp;
	Made->LODGroup = TEXTUREGROUP_UI;
	Made->UpdateResource();
	Texture.Reset(Made);
	Brush = MakeShared<FSlateBrush>();
	Brush->SetResourceObject(Made);
	Brush->ImageSize = FVector2f(Made->GetSizeX(), Made->GetSizeY());
}

FVector2f FNeonMap::GetUv(const FVector2D& Place) const
{
	// North is up on the picture and east is right.
	const FVector2D Size = Area.GetSize();
	return FVector2f(static_cast<float>((Place.Y - Area.Min.Y) / Size.Y), static_cast<float>((Area.Max.X - Place.X) / Size.X));
}

void FNeonMap::PaintRound(FNeonPainter& Painter, const FNeonMapView& View, float Radius, float Brightness) const
{
	if (!Brush)
	{
		return;
	}
	// Two rings around the middle: the inner part is even, then it gets darker.
	static constexpr int32 Steps = 64;
	static constexpr float Rings[3] = {0.72f, 0.97f, 1.0f};
	const FLinearColor Shades[3] = {FLinearColor(Brightness, Brightness, Brightness), FLinearColor(Brightness * 0.45f, Brightness * 0.45f, Brightness * 0.5f), FLinearColor(0, 0, 0, 0)};
	TArray<FVector2f, TInlineAllocator<200>> Points = {View.Middle};
	TArray<FVector2f, TInlineAllocator<200>> Uvs = {GetUv(View.At)};
	TArray<FLinearColor, TInlineAllocator<200>> Colors = {Shades[0]};
	TArray<uint32, TInlineAllocator<1000>> Triangles;
	for (int32 Ring = 0; Ring < 3; ++Ring)
	{
		for (int32 Step = 0; Step < Steps; ++Step)
		{
			const float Angle = Step * 2 * UE_PI / Steps;
			Points.Add(View.Middle + FVector2f(FMath::Sin(Angle), -FMath::Cos(Angle)) * (Radius * Rings[Ring]));
			Uvs.Add(GetUv(View.ToCity(Points.Last())));
			Colors.Add(Shades[Ring]);
			const uint32 Here = 1 + Ring * Steps + Step;
			const uint32 Next = 1 + Ring * Steps + (Step + 1) % Steps;
			if (Ring == 0)
			{
				Triangles.Append({0u, Here, Next});
			}
			else
			{
				Triangles.Append({Here - Steps, Here, Next, Here - Steps, Next, Next - Steps});
			}
		}
	}
	Painter.Picture(*Brush, Points, Uvs, Colors, Triangles);
}

void FNeonMap::PaintBox(FNeonPainter& Painter, const FNeonMapView& View, const FVector2f& From, const FVector2f& To, float Brightness) const
{
	if (!Brush)
	{
		return;
	}
	// Only the part that the picture has
	const FVector2f A = View.ToScreen(FVector2D(Area.Max.X, Area.Min.Y));
	const FVector2f B = View.ToScreen(FVector2D(Area.Min.X, Area.Max.Y));
	const FVector2f Min(FMath::Max(From.X, A.X), FMath::Max(From.Y, A.Y));
	const FVector2f Max(FMath::Min(To.X, B.X), FMath::Min(To.Y, B.Y));
	if (Min.X >= Max.X || Min.Y >= Max.Y)
	{
		return;
	}
	const FVector2f Points[4] = {Min, FVector2f(Max.X, Min.Y), Max, FVector2f(Min.X, Max.Y)};
	const FVector2f Uvs[4] = {GetUv(View.ToCity(Points[0])), GetUv(View.ToCity(Points[1])), GetUv(View.ToCity(Points[2])), GetUv(View.ToCity(Points[3]))};
	Painter.Picture(*Brush, Points, Uvs, {FLinearColor(Brightness, Brightness, Brightness)}, {0, 1, 2, 0, 2, 3});
}

// ---- The way to the goal ----

const FNeonMarker* FNeonMap::FindGoal(const UWorld* World)
{
	const UNeonHudModel* Hud = UNeonHudModel::Get(World);
	if (!Hud)
	{
		return nullptr;
	}
	const FNeonMarker* Waypoint = Hud->FindMarker(TEXT("Waypoint"));
	return Waypoint ? Waypoint : Hud->GetMarkers().FindByPredicate([](const FNeonMarker& Marker) { return Marker.Kind == ENeonMarker::Goal; });
}

void FNeonMap::Update(const UWorld* World, float DeltaSeconds)
{
	const double Now = FPlatformTime::Seconds();
	if (bPlanning && Planning.IsCompleted())
	{
		bPlanning = false;
		Route = MoveTemp(Planning.GetResult().Points);
	}

	const UNeonCity* City = UNeonCity::Get(World);
	const ANeonCharacter* Player = ANeonCharacter::Get(World);
	const FNeonMarker* Goal = FindGoal(World);
	if (!City || !City->IsReady() || !Player || !Goal)
	{
		if (!bPlanning)
		{
			Route.Reset();
			NextPlan = 0;
		}
		return;
	}

	const FVector Place = Player->GetVehicle() ? Player->GetVehicle()->GetActorLocation() : Player->GetActorLocation();
	const FVector2D Here(Place);
	const bool bByCar = Player->IsDriving();

	// Drops the part that lies behind the player. The nearest point can only be a little ahead, because routes may cross themselves.
	double Off = BIG_NUMBER;
	int32 Best = 0;
	double Ahead = 0;
	FVector2D Nearest = Here;
	for (int32 Index = 0; Index + 1 < Route.Num() && Ahead < 12000; ++Index)
	{
		const FVector2D Point = FMath::ClosestPointOnSegment2D(Here, Route[Index], Route[Index + 1]);
		const double Distance = FVector2D::Distance(Here, Point);
		if (Distance < Off)
		{
			Off = Distance;
			Best = Index;
			Nearest = Point;
		}
		Ahead += FVector2D::Distance(Route[Index], Route[Index + 1]);
	}
	if (Route.Num() > 1 && Off < 4000)
	{
		Route.RemoveAt(0, Best, EAllowShrinking::No);
		Route[0] = Nearest;
	}

	const FVector To = Goal->GetPlace();
	const bool bLost = Off > (bByCar ? 2200 : 1400);
	const bool bMoved = FVector::Dist2D(To, PlannedGoal) > 1500 || bByCar != bPlannedByCar;
	if (!bPlanning && Now >= NextPlan && (bLost || bMoved || Route.IsEmpty()))
	{
		NextPlan = Now + 1;
		StartPlan(*City, Place, Player->IsDriving() ? Player->GetVehicle()->GetActorForwardVector() : Player->GetActorForwardVector(), To, bByCar);
	}
}

void FNeonMap::StartPlan(const UNeonCity& City, const FVector& From, const FVector& Direction, const FVector& To, bool bByCar)
{
	PlannedGoal = To;
	bPlannedByCar = bByCar;
	bPlanning = true;
	// The plan of the city never changes while the game runs, so another thread can search it. Reset waits for that thread.
	Planning = UE::Tasks::Launch(UE_SOURCE_LOCATION, [&City, From, Direction, To, bByCar]
	{
		FPlan Plan;
		Plan.Points.Add(FVector2D(From));
		if (bByCar)
		{
			float Start = 0;
			float End = 0;
			const int32 First = City.FindLane(From, Start, &Direction, 6000);
			const int32 Last = City.FindLane(To, End, nullptr, 10000);
			const TArray<int32> Way = City.FindRoute(First, Last);
			const TArray<FNeonLane>& Lanes = City.GetLanes();
			for (int32 Index = 0; Index < Way.Num(); ++Index)
			{
				const FNeonLane& Lane = Lanes[Way[Index]];
				const bool bLast = Index + 1 == Way.Num();
				if (!bLast && (Way[Index + 1] == Lane.Left || Way[Index + 1] == Lane.Right))
				{
					// Changes to the lane beside this one, so the next one starts where this one is.
					Start *= Lanes[Way[Index + 1]].Length / FMath::Max(Lane.Length, 1.0f);
					continue;
				}
				for (int32 Point = 0; Point < Lane.Points.Num(); ++Point)
				{
					if (Lane.Along[Point] > Start && (!bLast || Lane.Along[Point] < End))
					{
						Plan.Points.Add(FVector2D(Lane.Points[Point]));
					}
				}
				if (bLast)
				{
					Plan.Points.Add(FVector2D(City.GetLanePoint(Lane.Id, End)));
				}
				Start = 0;
			}
		}
		else
		{
			const TArray<int32> Way = City.FindWalkRoute(City.FindWalkNode(From), City.FindWalkNode(To, 10000));
			for (const int32 Node : Way)
			{
				Plan.Points.Add(FVector2D(City.GetWalkNodes()[Node].At));
			}
		}
		Plan.Points.Add(FVector2D(To));

		// Points that lie closely together only cost time.
		TArray<FVector2D> Thin;
		for (int32 Index = 0; Index < Plan.Points.Num(); ++Index)
		{
			if (Index == 0 || Index + 1 == Plan.Points.Num() || FVector2D::Distance(Thin.Last(), Plan.Points[Index]) > 250)
			{
				Thin.Add(Plan.Points[Index]);
			}
		}
		Plan.Points = MoveTemp(Thin);
		return Plan;
	});
}

/** The part of a line that lies inside a circle around the zero point. False if there is none. */
static bool CutAtCircle(FVector2f& A, FVector2f& B, float Radius)
{
	const FVector2f Way = B - A;
	const float Square = Way.SizeSquared();
	if (Square < UE_SMALL_NUMBER)
	{
		return A.SizeSquared() < Radius * Radius;
	}
	const float Middle = -(A | Way) / Square;
	const float Rest = Radius * Radius - (A + Way * Middle).SizeSquared();
	if (Rest <= 0)
	{
		return false;
	}
	const float Half = FMath::Sqrt(Rest / Square);
	const float From = FMath::Max(Middle - Half, 0.0f);
	const float To = FMath::Min(Middle + Half, 1.0f);
	if (From >= To)
	{
		return false;
	}
	B = A + Way * To;
	A = A + Way * From;
	return true;
}

void FNeonMap::PaintRoute(FNeonPainter& Painter, const FNeonMapView& View, float Radius, float Thickness, double Seconds) const
{
	// Pieces that hang together become one line, so that corners are clean.
	TArray<TArray<FVector2f>> Pieces;
	bool bOpen = false;
	for (int32 Index = 0; Index + 1 < Route.Num(); ++Index)
	{
		FVector2f A = View.ToScreen(Route[Index]) - View.Middle;
		FVector2f B = View.ToScreen(Route[Index + 1]) - View.Middle;
		const FVector2f End = B;
		if (Radius > 0 && !CutAtCircle(A, B, Radius))
		{
			bOpen = false;
			continue;
		}
		if (!bOpen)
		{
			Pieces.AddDefaulted_GetRef().Add(A + View.Middle);
		}
		if (FVector2f::Distance(Pieces.Last().Last(), B + View.Middle) > 0.5f)
		{
			Pieces.Last().Add(B + View.Middle);
		}
		bOpen = FVector2f::Distance(End, B) < 0.01f;
	}
	for (const TArray<FVector2f>& Piece : Pieces)
	{
		Painter.Lines(Piece, Thickness * 3, NeonColor::Fade(NeonColor::Pink, 0.16f));
		Painter.Lines(Piece, Thickness + 2.5f, FLinearColor(0.01f, 0, 0.005f, 0.8f));
		Painter.Lines(Piece, Thickness, NeonColor::Pink);
	}

	// Light runs along the way.
	const double Gap = 64 / View.Scale;
	double Spot = FMath::Fmod(Seconds, 1.4) / 1.4 * Gap;
	double Start = 0;
	for (int32 Index = 0; Index + 1 < Route.Num() && Start < Gap * 14; ++Index)
	{
		const double Length = FVector2D::Distance(Route[Index], Route[Index + 1]);
		for (; Spot < Start + Length; Spot += Gap)
		{
			const FVector2f Point = View.ToScreen(FMath::Lerp(Route[Index], Route[Index + 1], (Spot - Start) / Length));
			if (Radius <= 0 || FVector2f::Distance(Point, View.Middle) < Radius - Thickness)
			{
				Painter.Disc(Point, Thickness * 0.36f, NeonColor::White);
			}
		}
		Start += Length;
	}
}
