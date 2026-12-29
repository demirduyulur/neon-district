#include "NeonCamera.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "NeonCharacter.h"
#include "NeonPlayerSettings.h"
#include "NeonUserSettings.h"
#include "NeonVehicle.h"

static const UNeonPlayerSettings& GetTuning()
{
	return *GetDefault<UNeonPlayerSettings>();
}

/** Moves half of the way every HalfLife seconds, equally at every frame rate. */
template <typename T>
static T Ease(const T& Now, const T& Goal, float DeltaTime, float HalfLife)
{
	return Goal + (Now - Goal) * FMath::Pow(0.5f, DeltaTime / HalfLife);
}

static double EaseAngle(double Now, double Goal, float DeltaTime, float HalfLife)
{
	return FRotator::NormalizeAxis(Now + FRotator::NormalizeAxis(Goal - Now) * (1 - FMath::Pow(0.5f, DeltaTime / HalfLife)));
}

ANeonCameraManager::ANeonCameraManager()
{
	ViewPitchMin = -68;
	ViewPitchMax = 62;
	bUseClientSideCameraUpdates = false;
}

void ANeonCameraManager::Cut()
{
	bCut = true;
	BlendLeft = 0;
}

void ANeonCameraManager::AddShake(float Strength)
{
	Shake = FMath::Clamp(FMath::Max(Shake, Strength) + Strength * 0.2f, 0.0f, 1.0f);
}

void ANeonCameraManager::Dip(float Strength)
{
	DipSpeed -= FMath::Clamp(Strength, 0.0f, 1.0f) * 130;
}

void ANeonCameraManager::Look(const FVector2D& Degrees, bool bFromStick)
{
	if (Degrees.IsNearlyZero())
	{
		return;
	}
	if (bWasInCar)
	{
		FreeLook.Yaw = FMath::Clamp(FRotator::NormalizeAxis(FreeLook.Yaw + Degrees.X), -178.0, 178.0);
		FreeLook.Pitch = FMath::Clamp(FreeLook.Pitch + Degrees.Y, -32.0, 38.0);
		LookedAt = Clock;
	}
	else if (PCOwner)
	{
		FRotator Turn = PCOwner->GetControlRotation();
		Turn.Yaw += Degrees.X;
		Turn.Pitch = FMath::Clamp(FRotator::NormalizeAxis(Turn.Pitch) + Degrees.Y, static_cast<double>(ViewPitchMin), static_cast<double>(ViewPitchMax));
		Turn.Roll = 0;
		PCOwner->SetControlRotation(Turn);
	}
}

void ANeonCameraManager::NextView()
{
	if (bWasInCar)
	{
		CarView = static_cast<ENeonCarView>((static_cast<uint8>(CarView) + 1) % static_cast<uint8>(ENeonCarView::Count));
	}
	else
	{
		bNear = !bNear;
	}
}

void ANeonCameraManager::ToggleBumper()
{
	if (CarView == ENeonCarView::Bumper)
	{
		CarView = LastView;
	}
	else
	{
		LastView = CarView;
		CarView = ENeonCarView::Bumper;
	}
}

void ANeonCameraManager::SetFlight(bool bOn)
{
	bFlight = bOn;
	FlightTime = 0;
	Cut();
}

/** Lamp posts, signs on poles and wires: they may pass in front of the camera. */
static bool IsThin(const FHitResult& Hit)
{
	const UStaticMeshComponent* Part = Cast<UStaticMeshComponent>(Hit.GetComponent());
	const UStaticMesh* Mesh = Part ? Part->GetStaticMesh() : nullptr;
	if (!Mesh)
	{
		return false;
	}
	FVector Scale = Part->GetComponentScale();
	if (const UInstancedStaticMeshComponent* Many = Cast<UInstancedStaticMeshComponent>(Part))
	{
		FTransform At;
		if (Many->GetInstanceTransform(Hit.Item, At))
		{
			Scale *= At.GetScale3D();
		}
	}
	const FVector Size = Mesh->GetBoundingBox().GetSize() * Scale.GetAbs();
	return FMath::Min(Size.X, Size.Y) < 45 && FMath::Max(Size.X, Size.Y) < 260;
}

float ANeonCameraManager::FindRoom(const FVector& From, const FVector& To, const AActor* Ignore) const
{
	FCollisionQueryParams Query(SCENE_QUERY_STAT(NeonCamera), false, Ignore);
	Query.AddIgnoredActor(ViewTarget.Target);
	const FCollisionShape Ball = FCollisionShape::MakeSphere(GetTuning().CameraSize);
	for (int32 Try = 0; Try < 4; ++Try)
	{
		FHitResult Hit;
		if (!GetWorld()->SweepSingleByObjectType(Hit, From, To, FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldStatic), Ball, Query))
		{
			return 1;
		}
		if (!IsThin(Hit))
		{
			return Hit.bStartPenetrating ? 0 : Hit.Time;
		}
		Query.AddIgnoredComponent(Hit.GetComponent());
	}
	return 1;
}

bool ANeonCameraManager::IsInsideWall(const FVector& At, const AActor* Ignore) const
{
	FCollisionQueryParams Query(SCENE_QUERY_STAT(NeonCameraInside), false, Ignore);
	Query.AddIgnoredActor(ViewTarget.Target);
	return GetWorld()->OverlapAnyTestByObjectType(At, FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionShape::MakeSphere(GetTuning().CameraSize * 0.8f), Query);
}

void ANeonCameraManager::UpdateViewTarget(FTViewTarget& OutVT, float DeltaTime)
{
	ANeonCharacter* Player = Cast<ANeonCharacter>(OutVT.Target);
	if (!Player)
	{
		// A scene or the benchmark
		Super::UpdateViewTarget(OutVT, DeltaTime);
		bCut = true;
		return;
	}
	Clock += DeltaTime;

	FView View;
	if (bFlight)
	{
		UpdateFlight(DeltaTime, View);
	}
	else
	{
		const ANeonVehicle* Car = Player->GetVehicle();
		if ((Car != nullptr) != bWasInCar)
		{
			bWasInCar = Car != nullptr;
			FreeLook = FRotator::ZeroRotator;
			if (Car)
			{
				CarYaw = Shown.Turn.Yaw;
				CarPitch = 0;
				CarHeight = Car->GetActorLocation().Z;
				CarRoom = 1;
				LastSpeed = Car->GetSpeed();
				bCut |= FVector::DistSquared(Shown.Place, Car->GetActorLocation()) > FMath::Square(1500.0);
			}
			else if (PCOwner && !bCut)
			{
				// Keeps looking in the same direction.
				PCOwner->SetControlRotation(FRotator(FMath::Clamp(FRotator::NormalizeAxis(Shown.Turn.Pitch), -25.0, 15.0), Shown.Turn.Yaw, 0));
				Middle = Player->GetFeet() + FVector(0, 0, GetTuning().CameraHeight);
				Room = 1;
			}
			if (!bCut)
			{
				BlendFrom = Shown;
				BlendSeconds = Car ? 0.75f : 0.6f;
				BlendLeft = BlendSeconds;
			}
		}
		if (Car)
		{
			UpdateCarView(*Player, *Car, DeltaTime, View);
		}
		else
		{
			UpdateWalkView(*Player, DeltaTime, View);
		}
		if (BlendLeft > 0)
		{
			BlendLeft = FMath::Max(0.0f, BlendLeft - DeltaTime);
			const float Share = FMath::SmoothStep(0.0f, 1.0f, 1 - BlendLeft / BlendSeconds);
			View.Place = FMath::Lerp(BlendFrom.Place, View.Place, static_cast<double>(Share));
			View.Turn = FQuat::Slerp(BlendFrom.Turn.Quaternion(), View.Turn.Quaternion(), Share).Rotator();
			View.Angle = FMath::Lerp(BlendFrom.Angle, View.Angle, Share);
		}
		Shown = View;
		// The body would fill the picture from inside.
		const double Away = FVector::Dist2D(View.Place, Player->GetActorLocation());
		Player->SetBodyHidden(!Car && FMath::Abs(View.Place.Z - Player->GetActorLocation().Z) < 110 && Away < (Closeness > 0 ? 62 : 52));
		Closeness = Away < 52 ? 1 : Away > 62 ? 0 : Closeness;
		AddLife(*Player, DeltaTime, View);
	}

	FMinimalViewInfo& Info = OutVT.POV;
	Info.Location = View.Place;
	Info.Rotation = View.Turn;
	Info.FOV = Info.DesiredFOV = View.Angle;
	Info.AspectRatio = 16.0f / 9;
	Info.bConstrainAspectRatio = false;
	Info.ProjectionMode = ECameraProjectionMode::Perspective;
	Info.PostProcessBlendWeight = 0;
	Info.PerspectiveNearClipPlane = -1;
	if (bCut)
	{
		SetGameCameraCutThisFrame();
		bCut = false;
	}
	ApplyCameraModifiers(DeltaTime, Info);
	SetActorLocationAndRotation(Info.Location, Info.Rotation, false);
	UpdateCameraLensEffects(OutVT);
}

void ANeonCameraManager::UpdateWalkView(const ANeonCharacter& Player, float DeltaTime, FView& Out)
{
	const UNeonPlayerSettings& Tuning = GetTuning();
	const FRotator Control = Player.GetControlRotation();
	SprintShare = Ease(SprintShare, Player.IsSprinting() ? 1.0f : 0.0f, DeltaTime, 0.22f);
	SneakShare = Ease(SneakShare, Player.IsSneaking() ? 1.0f : 0.0f, DeltaTime, 0.1f);
	Shoulder = Ease(Shoulder, bLeftShoulder ? -1.0f : 1.0f, DeltaTime, 0.09f);
	BackYaw = Ease(BackYaw, bLookBack ? 180.0f : 0.0f, DeltaTime, 0.035f);

	// The point next to the head that the camera turns around. It follows the body with a little lag.
	const FVector Feet = Player.GetFeet() + FVector(0, 0, Player.GetStepOffset());
	DownShare = Ease(DownShare, Player.IsDown() ? 1.0f : 0.0f, DeltaTime, 0.35f);
	const FVector Goal = Feet + FVector(0, 0, FMath::Lerp(Tuning.CameraHeight - SneakShare * 34, 35.0f, DownShare));
	if (bCut)
	{
		Middle = Goal;
		SprintShare = SneakShare = AirShare = DownShare = 0;
		Room = SideRoom = 1;
	}
	else
	{
		// In the air it follows up and down only softly, so that a hop doesn't throw the picture around.
		AirShare = Ease(AirShare, Player.IsInAir() ? 1.0f : 0.0f, DeltaTime, Player.IsInAir() ? 0.02f : 0.14f);
		const FVector Flat = Ease(Middle, Goal, DeltaTime, 0.042f);
		Middle = FVector(Flat.X, Flat.Y, Ease(Middle.Z, Goal.Z, DeltaTime, FMath::Lerp(0.05f, 0.2f, AirShare)));
		Middle = Goal + (Middle - Goal).GetClampedToMaxSize(90);
	}

	// Somebody who lies there is seen from above.
	const FRotator Turn(FMath::Lerp(FRotator::NormalizeAxis(Control.Pitch), -42.0, static_cast<double>(DownShare)), Control.Yaw + BackYaw, 0);
	const FVector Right = FRotationMatrix(FRotator(0, Turn.Yaw, 0)).GetUnitAxis(EAxis::Y);
	const FVector Side = Right * (Shoulder * Tuning.CameraShoulder * FMath::Lerp(1.0f, 0.85f, SneakShare) * (1 - DownShare));
	const float SideFree = FindRoom(Middle, Middle + Side, nullptr);
	SideRoom = bCut ? SideFree : FMath::Min(SideFree, Ease(SideRoom, SideFree, DeltaTime, SideFree < SideRoom ? 0.03f : 0.2f));
	const FVector Pivot = Middle + Side * SideRoom;

	const float Distance = Tuning.CameraDistance * (bNear ? 0.7f : 1.0f) + SprintShare * 30 - SneakShare * 60;
	const FVector Full = Pivot - Turn.Vector() * Distance + FVector(0, 0, 10);
	const float Free = FindRoom(Pivot, Full, nullptr);

	// Feelers to both sides notice a wall before the camera gets there, so that it comes closer gradually.
	float Wish = Free;
	struct FFeeler
	{
		float Yaw;
		float Weight;
	};
	for (const FFeeler& Feeler : {FFeeler{-13, 0.75f}, FFeeler{13, 0.75f}, FFeeler{-29, 0.45f}, FFeeler{29, 0.45f}})
	{
		const float There = FindRoom(Pivot, Pivot + (Full - Pivot).RotateAngleAxis(Feeler.Yaw, FVector::UpVector), nullptr);
		Wish = FMath::Min(Wish, FMath::Lerp(1.0f, There, Feeler.Weight));
	}
	// Comes closer with a soft start, waits a moment and goes back slowly. Behind a wall it has to be quick.
	const bool bCloser = Wish < Room;
	RoomWait = bCloser ? 0.25f : RoomWait - DeltaTime;
	if (bCut)
	{
		Room = Wish;
		RoomSpeed = 0;
	}
	else if (bCloser || RoomWait <= 0)
	{
		FMath::CriticallyDampedSmoothing(Room, RoomSpeed, Wish, 0.0f, DeltaTime, !bCloser ? 0.6f : Free < Room ? 0.1f : 0.24f);
	}
	else
	{
		const float Here = Room;
		FMath::CriticallyDampedSmoothing(Room, RoomSpeed, Here, 0.0f, DeltaTime, 0.1f);
	}
	Room = FMath::Clamp(Room, 0.0f, 1.0f);
	if (Room > Free && IsInsideWall(FMath::Lerp(Pivot, Full, static_cast<double>(Room)), nullptr))
	{
		Room = Free;
	}

	Out.Place = FMath::Lerp(Pivot, Full, static_cast<double>(Room));
	// Close to the player it looks over the shoulder instead of into the neck.
	Out.Place.Z += FMath::Square(1 - Room) * 12;
	Out.Turn = Turn;
	Out.Angle = Tuning.FieldOfView + SprintShare * Tuning.SprintFieldOfView + (1 - Room) * 6;
}

void ANeonCameraManager::UpdateCarView(const ANeonCharacter& Player, const ANeonVehicle& Car, float DeltaTime, FView& Out)
{
	const UNeonPlayerSettings& Tuning = GetTuning();
	const FTransform At = Car.GetActorTransform();
	const FNeonVehicleKind& Kind = Car.GetKind();
	const FVector Velocity = Car.GetVelocity();
	const float Speed = Car.GetSpeed();
	const double Forward = Car.GetForwardSpeed();
	const double Heading = At.Rotator().Yaw;
	const bool bUpright = At.GetUnitAxis(EAxis::Z).Z > 0.4;
	if (bCut)
	{
		CarYaw = Heading;
		CarHeight = At.GetLocation().Z;
		FreeLook = FRotator::ZeroRotator;
		Bend = Pull = 0;
		LastSpeed = Speed;
	}

	// Behind the direction of motion, so that a slide shows the side of the car
	double Goal = Heading;
	if (Speed > 8 && Forward > 0)
	{
		const double Slide = FRotator::NormalizeAxis(Velocity.Rotation().Yaw - Heading);
		Goal += FMath::Clamp(Slide, -55.0, 55.0) * FMath::GetMappedRangeValueClamped(FVector2f(8, 35), FVector2f(0, 0.65f), Speed);
	}
	// A longer drive backwards turns the view around.
	if (Forward < -11)
	{
		ReverseSince = ReverseSince < 0 ? Clock : ReverseSince;
		Goal += Clock - ReverseSince > 1.6 ? 180 : 0;
	}
	else if (Forward > -3)
	{
		ReverseSince = -1;
	}
	if (bUpright)
	{
		CarYaw = EaseAngle(CarYaw, Goal, DeltaTime, Tuning.DrivingLag * FMath::GetMappedRangeValueClamped(FVector2f(0, 40), FVector2f(2.2f, 1), Speed));
	}
	const double Slope = bUpright && Car.IsOnGround() ? FMath::Clamp(At.Rotator().Pitch * (FMath::Abs(FRotator::NormalizeAxis(CarYaw - Heading)) > 90 ? -1 : 1), -14.0, 14.0) * 0.75 : 0;
	CarPitch = Ease(CarPitch, Slope, DeltaTime, 0.22f);
	// The springs of the car don't shake the camera.
	CarHeight = At.GetLocation().Z + FMath::Clamp(Ease(CarHeight, At.GetLocation().Z, DeltaTime, 0.06f) - At.GetLocation().Z, -60.0, 60.0);

	// The view comes back after looking around.
	if (Clock - LookedAt > Tuning.LookReturnSeconds && Speed > 6)
	{
		FreeLook.Yaw = Ease(FreeLook.Yaw, 0.0, DeltaTime, 0.2f);
		FreeLook.Pitch = Ease(FreeLook.Pitch, 0.0, DeltaTime, 0.2f);
	}

	// Looks into the curve, and falls back a little when the car speeds up.
	const float Turning = static_cast<float>(FMath::RadiansToDegrees(Car.GetBody()->GetPhysicsAngularVelocityInRadians().Z));
	Bend = Ease(Bend, FMath::Clamp(Turning * 0.24f, -13.0f, 13.0f) * (Forward > 0 ? 1 : 0), DeltaTime, 0.2f);
	const float Change = DeltaTime > 0 ? (Speed - LastSpeed) / DeltaTime : 0;
	LastSpeed = Speed;
	Pull = Ease(Pull, FMath::Clamp(Change * 1.1f, -45.0f, 45.0f), DeltaTime, 0.28f);
	const float Fast = FMath::Clamp(Speed / 180, 0.0f, 1.2f);
	const float Angle = Tuning.DrivingFieldOfView + FMath::Pow(Fast, 1.15f) * Tuning.FastFieldOfView;

	const double Around = FreeLook.Yaw + (bLookBack ? 180 : 0);
	if (CarView == ENeonCarView::Bumper && bUpright)
	{
		const FBox& Outside = Kind.Outside;
		const FVector Eye(bLookBack ? Outside.Min.X - 12 : Outside.Max.X + 6, 0, FMath::Clamp(Outside.Max.Z * 0.62, 62.0, 130.0));
		Out.Place = At.TransformPosition(Eye);
		const FRotator Body = At.Rotator();
		Out.Turn = FRotator(Body.Pitch * 0.8 + FreeLook.Pitch, Heading + Around + Bend * 0.3f, Body.Roll * 0.5 * (bLookBack ? -1 : 1));
		Out.Angle = Angle + 6;
		CarRoom = 1;
	}
	else
	{
		const bool bFar = CarView == ENeonCarView::Far;
		const float Distance = Kind.CameraDistance * (bFar ? 1.4f : 1.0f) + Fast * 60 + Pull;
		const double Look = Kind.Outside.Max.Z * 0.75;
		const double Down = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp((Kind.CameraHeight + (bFar ? 75 : 0) - Look) / Distance, 0.0, 0.6)));
		const FRotator Orbit(FMath::Clamp(CarPitch - Down + FreeLook.Pitch, -50.0, 28.0), CarYaw + Around, 0);
		const FVector Pivot(At.GetLocation().X, At.GetLocation().Y, CarHeight + Look);
		const FVector Full = Pivot - Orbit.Vector() * Distance;
		const float Free = FindRoom(Pivot + FVector(0, 0, 40), Full, &Car);
		CarRoom = bCut ? Free : Ease(CarRoom, Free, DeltaTime, Free < CarRoom ? 0.04f : 0.35f);
		if (CarRoom > Free && IsInsideWall(FMath::Lerp(Pivot, Full, static_cast<double>(CarRoom)), &Car))
		{
			CarRoom = Free;
		}
		Out.Place = FMath::Lerp(Pivot + FVector(0, 0, (1 - CarRoom) * 60), Full, static_cast<double>(CarRoom));
		// The car stays in the lower part of the picture, the street ahead gets the rest.
		Out.Turn = FRotator(Orbit.Pitch + 3.5, Orbit.Yaw + (bLookBack ? 0 : Bend), 0);
		Out.Angle = Angle;
	}
	if (PCOwner)
	{
		// Others ask the controller where the player looks.
		PCOwner->SetControlRotation(FRotator(Out.Turn.Pitch, Out.Turn.Yaw, 0));
	}
}

void ANeonCameraManager::AddLife(const ANeonCharacter& Player, float DeltaTime, FView& View)
{
	const UNeonPlayerSettings& Tuning = GetTuning();
	const ANeonVehicle* Car = Player.GetVehicle();
	const float Hurry = Car ? 0.15f : Player.GetHurry();

	// Someone holds this camera: calm while standing, livelier while running.
	NoiseTime += DeltaTime * FMath::Lerp(0.42f, 1.9f, Hurry);
	const float Now = static_cast<float>(NoiseTime);
	const UNeonUserSettings* Choices = UNeonUserSettings::Get();
	const float Personal = Choices ? FMath::Clamp(Choices->CameraShake, 0.0f, 1.0f) : 1;
	const float Hand = Tuning.Handheld * Personal * FMath::Lerp(0.22f, 0.75f, Hurry * Hurry);
	const auto Noise = [](float Time) { return FMath::PerlinNoise1D(Time) + 0.4f * FMath::PerlinNoise1D(Time * 2.7f + 31); };
	View.Turn.Pitch += Noise(Now) * Hand;
	View.Turn.Yaw += Noise(Now + 57) * Hand * 0.9f;
	View.Turn.Roll += Noise(Now * 0.8f + 113) * Hand * 0.7f;

	// Speed and hits
	float Rattle = Shake * Shake;
	if (Car && Car->IsOnGround())
	{
		Rattle += FMath::GetMappedRangeValueClamped(FVector2f(95, 210), FVector2f(0, 0.05f), Car->GetSpeed());
	}
	Shake = FMath::Max(0.0f, Shake - DeltaTime * 1.7f);
	Rattle *= Personal;
	if (Rattle > 0.001f)
	{
		const float Quick = static_cast<float>(FMath::Fmod(Clock, 500.0)) * 21;
		View.Turn.Pitch += FMath::PerlinNoise1D(Quick) * Rattle * 3.4f;
		View.Turn.Yaw += FMath::PerlinNoise1D(Quick + 71) * Rattle * 2.6f;
		View.Turn.Roll += FMath::PerlinNoise1D(Quick + 139) * Rattle * 3.0f;
		View.Place.Z += FMath::PerlinNoise1D(Quick + 211) * Rattle * 7;
	}

	// A landing pushes the camera down like bent knees. Small steps keep the spring stable at 20 fps.
	for (float Left = FMath::Min(DeltaTime, 0.1f); Left > 0; Left -= 0.01f)
	{
		const float Slice = FMath::Min(Left, 0.01f);
		DipSpeed += (-DipNow * 190 - DipSpeed * 20) * Slice;
		DipNow += DipSpeed * Slice;
	}
	View.Place.Z += DipNow;
	View.Turn.Pitch += DipNow * 0.12f;
}

void ANeonCameraManager::UpdateFlight(float DeltaTime, FView& Out)
{
	const UNeonPlayerSettings& Tuning = GetTuning();
	const int32 Count = FMath::Min(Tuning.FlightPoints.Num(), Tuning.FlightLooks.Num());
	if (Count < 2)
	{
		Out.Place = FVector(-3500, -1200, 1500);
		Out.Turn = FRotator(-10, 10, 0);
		return;
	}
	// A closed curve through the points, with the same time from each one to the next
	FlightTime += DeltaTime;
	const double Along = FlightTime / FMath::Max(Tuning.FlightSeconds, 1.0f);
	const int32 Piece = FMath::FloorToInt32(Along);
	const double Share = Along - Piece;
	const auto Curve = [Count, Piece, Share](const TArray<FVector>& Points)
	{
		const auto Point = [&](int32 Offset) { return Points[(Piece + Offset + Count) % Count]; };
		const FVector A = Point(-1), B = Point(0), C = Point(1), D = Point(2);
		return FMath::CubicInterp(B, (C - A) * 0.5, C, (D - B) * 0.5, Share);
	};
	Out.Place = Curve(Tuning.FlightPoints);
	const double Drift = FlightTime * 0.12;
	Out.Place.Z += FMath::Sin(Drift * 2.1) * 25;
	Out.Turn = (Curve(Tuning.FlightLooks) - Out.Place).Rotation();
	Out.Turn.Roll = FMath::PerlinNoise1D(static_cast<float>(Drift)) * 1.2;
	Out.Angle = 74;
}
