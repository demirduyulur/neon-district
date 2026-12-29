#include "CoreMinimal.h"

// Measures how the player moves, with real key events in a course of boxes that it builds high above the map:
// -NeonPlayerTest=speed,turn,steps,hop,camera,fall,mouse,car   Fixed frame rates: -benchmark -fps=30
// In the real city: city (with -NeonStart), flow (from the start screen through everything). Pictures: look, title.
#if !UE_BUILD_SHIPPING

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "InputCoreTypes.h"
#include "InputKeyEventArgs.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "NeonCamera.h"
#include "NeonCharacter.h"
#include "NeonCity.h"
#include "NeonDriver.h"
#include "NeonGame.h"
#include "NeonGameMode.h"
#include "NeonHudModel.h"
#include "NeonInterface.h"
#include "NeonLoading.h"
#include "NeonMissions.h"
#include "NeonPlayerSettings.h"
#include "NeonPolice.h"
#include "NeonVehicle.h"
#include "Tickable.h"
#include "UnrealClient.h"

#include <coroutine>

namespace NeonPlayerTest
{
/** A script that takes many frames. co_await waits for the next frame or for another script. */
class FScript
{
public:
	struct promise_type
	{
		std::coroutine_handle<> Caller;
		struct FEnd
		{
			bool await_ready() const noexcept { return false; }
			std::coroutine_handle<> await_suspend(std::coroutine_handle<promise_type> Ended) const noexcept
			{
				return Ended.promise().Caller ? Ended.promise().Caller : std::coroutine_handle<>(std::noop_coroutine());
			}
			void await_resume() const noexcept {}
		};
		FScript get_return_object() { return FScript(std::coroutine_handle<promise_type>::from_promise(*this)); }
		std::suspend_always initial_suspend() const noexcept { return {}; }
		FEnd final_suspend() const noexcept { return {}; }
		void return_void() {}
		void unhandled_exception() const {}
	};

	FScript() = default;
	explicit FScript(std::coroutine_handle<promise_type> InHandle) : Handle(InHandle) {}
	FScript(FScript&& Other) : Handle(Other.Handle) { Other.Handle = nullptr; }
	FScript& operator=(FScript&& Other) { Swap(Handle, Other.Handle); return *this; }
	~FScript() { if (Handle) { Handle.destroy(); } }

	bool IsDone() const { return !Handle || Handle.done(); }
	std::coroutine_handle<> GetHandle() const { return Handle; }
	bool await_ready() const { return !Handle; }
	std::coroutine_handle<> await_suspend(std::coroutine_handle<> Caller) { Handle.promise().Caller = Caller; return Handle; }
	void await_resume() const {}

private:
	std::coroutine_handle<promise_type> Handle;
};

class FTest : public FTickableGameObject
{
public:
	explicit FTest(const FString& Names) { Names.ParseIntoArray(Parts, TEXT(",")); }

	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(NeonPlayerTest, STATGROUP_Tickables); }
	virtual bool IsTickableWhenPaused() const override { return true; }

	virtual void Tick(float DeltaTime) override
	{
		World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
		Controller = World ? World->GetFirstPlayerController() : nullptr;
		Player = ANeonCharacter::Get(World);
		if (!Player || World->GetTimeSeconds() < 1)
		{
			return;
		}
		Dt = DeltaTime;
		Now += DeltaTime;
		Watch();
		if (!bStarted)
		{
			bStarted = true;
			Script = RunAll();
			Waiting = Script.GetHandle();
		}
		if (Waiting)
		{
			const std::coroutine_handle<> Next = Waiting;
			Waiting = nullptr;
			Next.resume();
		}
		if (Script.IsDone() && !bEnded)
		{
			bEnded = true;
			UE_LOG(LogTemp, Display, TEXT("NEON_PLAYER_RESULT passed=%d failed=%d"), Passed, Failed);
			FPlatformMisc::RequestExit(false);
		}
	}

private:
	struct FNextFrame
	{
		FTest& Test;
		bool await_ready() const { return false; }
		void await_suspend(std::coroutine_handle<> Caller) const { Test.Waiting = Caller; }
		void await_resume() const {}
	};
	FNextFrame NextFrame() { return FNextFrame{*this}; }

	void Print(const FString& Text) const { UE_LOG(LogTemp, Display, TEXT("NEON_PLAYER %s"), *Text); }
	void Check(bool bGood, const FString& Text)
	{
		bGood ? ++Passed : ++Failed;
		UE_LOG(LogTemp, Display, TEXT("NEON_PLAYER %s %s"), bGood ? TEXT("ok  ") : TEXT("FAIL"), *Text);
	}

	void Send(const FKey& Key, bool bDown)
	{
		Controller->InputKey(FInputKeyEventArgs(GEngine->GameViewport->Viewport, IPlatformInputDeviceMapper::Get().GetDefaultInputDevice(), Key, bDown ? IE_Pressed : IE_Released, bDown ? 1.0f : 0.0f, false, FPlatformTime::Cycles64()));
	}
	void SendAxis(const FKey& Key, float Amount)
	{
		Controller->InputKey(FInputKeyEventArgs(GEngine->GameViewport->Viewport, IPlatformInputDeviceMapper::Get().GetDefaultInputDevice(), Key, Amount, Dt, 1, FPlatformTime::Cycles64()));
	}
	void Press(const FKey& Key) { if (!Down.Contains(Key)) { Down.Add(Key); Send(Key, true); } }
	void Release(const FKey& Key) { if (Down.Remove(Key) > 0) { Send(Key, false); } }
	void ReleaseAll() { for (const FKey& Key : Down.Array()) { Release(Key); } }

	FScript Wait(double Seconds)
	{
		for (const double End = Now + Seconds - 0.0001; Now < End;)
		{
			co_await NextFrame();
		}
	}
	FScript Tap(FKey Key)
	{
		Press(Key);
		co_await Wait(0.06);
		Release(Key);
	}

	// The course

	AStaticMeshActor* Box(const FVector& Middle, const FVector& Size, const FRotator& Turn = FRotator::ZeroRotator)
	{
		static UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		AStaticMeshActor* Actor = World->SpawnActor<AStaticMeshActor>(Base + Middle, Turn);
		Actor->SetMobility(EComponentMobility::Movable);
		Actor->GetStaticMeshComponent()->SetStaticMesh(Cube);
		Actor->SetActorScale3D(Size / 100);
		Boxes.Add(Actor);
		return Actor;
	}
	/** A box that stands on the ground */
	AStaticMeshActor* Block(double X, double Y, double LengthX, double LengthY, double Height, double Yaw = 0, double Bottom = 0)
	{
		return Box(FVector(X, Y, Bottom + Height / 2), FVector(LengthX, LengthY, Height), FRotator(0, Yaw, 0));
	}
	void Clear()
	{
		for (const TWeakObjectPtr<AActor>& Old : Boxes)
		{
			if (Old.IsValid())
			{
				Old->Destroy();
			}
		}
		Boxes.Reset();
		Box(FVector(0, 0, -50), FVector(60000, 60000, 100));
	}
	FScript Stand(double X, double Y, double Yaw)
	{
		ReleaseAll();
		Player->StandUp();
		Player->SetSneaking(false);
		Player->MoveTo(FTransform(FRotator(0, Yaw, 0), Base + FVector(X, Y, 0)));
		co_await Wait(0.5);
		Reset();
	}

	// What the watcher measures in every frame
	void Reset()
	{
		MaxBodyStep = MaxCapsuleStep = MaxCameraStep = MaxCameraJerk = MaxReachStep = 0;
		MinReach = 100000;
		InsideFrames = 0;
		HiddenFrames = 0;
		bHasLast = false;
	}
	void Watch()
	{
		Feet = Player->GetFeet() - Base;
		Speed = Player->GetVelocity().Size2D();
		const double Body = Player->GetMesh()->GetComponentLocation().Z - Base.Z;
		const FVector Camera = Controller->PlayerCameraManager->GetCameraLocation();
		const double Reach = FVector::Dist(Camera, Player->GetActorLocation() + FVector(0, 0, 60));
		if (bHasLast)
		{
			MaxBodyStep = FMath::Max(MaxBodyStep, FMath::Abs(Body - LastBody));
			MaxCapsuleStep = FMath::Max(MaxCapsuleStep, FMath::Abs(Feet.Z - LastFeet.Z));
			const double Step = Camera.Z - LastCamera.Z;
			MaxCameraStep = FMath::Max(MaxCameraStep, FMath::Abs(Step));
			MaxCameraJerk = FMath::Max(MaxCameraJerk, FMath::Abs(Step - LastCameraStep));
			LastCameraStep = Step;
			MaxReachStep = FMath::Max(MaxReachStep, FMath::Abs(Reach - LastReach));
		}
		MinReach = FMath::Min(MinReach, Reach);
		const FCollisionQueryParams Query(SCENE_QUERY_STAT(NeonTest), false, Player);
		if (World->OverlapAnyTestByObjectType(Camera, FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionShape::MakeSphere(6), Query))
		{
			++InsideFrames;
		}
		HiddenFrames += Player->GetMesh()->bHiddenInGame ? 1 : 0;
		LastBody = Body;
		LastFeet = Feet;
		LastCamera = Camera;
		LastReach = Reach;
		bHasLast = true;
	}

	FScript RunAll()
	{
		Base = FVector(0, 0, 60000);
		Clear();
		for (const FString& Part : Parts)
		{
			Print(TEXT("---- ") + Part + FString::Printf(TEXT(" at %.0f fps"), 1 / FMath::Max(Dt, 0.001f)));
			Clear();
			if (Part == TEXT("speed")) { co_await Speeds(); }
			else if (Part == TEXT("turn")) { co_await Turns(); }
			else if (Part == TEXT("steps")) { co_await Steps(); }
			else if (Part == TEXT("hop")) { co_await Hops(); }
			else if (Part == TEXT("camera")) { co_await Cameras(); }
			else if (Part == TEXT("fall")) { co_await Falls(); }
			else if (Part == TEXT("mouse")) { co_await Mouse(); }
			else if (Part == TEXT("car")) { co_await Cars(); }
			else if (Part == TEXT("look")) { co_await Looks(); }
			else if (Part == TEXT("jump")) { co_await Jumps(); }
			else if (Part == TEXT("title")) { co_await Title(); }
			else if (Part == TEXT("city")) { co_await City(); }
			else if (Part == TEXT("flow")) { co_await Flow(); }
			ReleaseAll();
		}
	}

	FScript Speeds()
	{
		const auto Measure = [this](const TCHAR* Name, double Wanted) -> FScript
		{
			const double Start = Now;
			double Reached = -1;
			while (Now - Start < 2.5)
			{
				co_await NextFrame();
				if (Reached < 0 && FMath::Abs(Speed - Wanted) < Wanted * 0.1) { Reached = Now - Start; }
			}
			Check(FMath::Abs(Speed - Wanted) < 6, FString::Printf(TEXT("%s: %.0f cm/s, wanted %.0f, 90%% after %.2f s"), Name, Speed, Wanted, Reached));
		};
		co_await Stand(-20000, 0, 0);
		Press(EKeys::W);
		co_await Measure(TEXT("jog"), 380);
		Press(EKeys::LeftShift);
		co_await Measure(TEXT("sprint"), 620);
		const FVector Before = Feet;
		double Start = Now;
		ReleaseAll();
		while (Speed > 2 && Now - Start < 3) { co_await NextFrame(); }
		Check(Now - Start < 0.9, FString::Printf(TEXT("stop from a sprint: %.2f s, %.0f cm"), Now - Start, FVector::Dist2D(Before, Feet)));
		co_await Stand(-20000, 0, 0);
		Press(EKeys::LeftAlt); Press(EKeys::W);
		co_await Measure(TEXT("stroll"), 160);
		ReleaseAll();
		co_await Stand(-20000, 0, 0);
		co_await Tap(EKeys::C);
		Press(EKeys::W);
		co_await Measure(TEXT("sneak"), 120);
		Check(Player->IsSneaking(), FString::Printf(TEXT("C sneaks, noise reach %.0f"), Player->GetNoiseReach()));
		co_await Tap(EKeys::C);
		co_await Wait(0.5);
		Check(!Player->IsSneaking(), FString::Printf(TEXT("C again walks normally, noise reach %.0f"), Player->GetNoiseReach()));
	}

	FScript Turns()
	{
		// From running north to running east
		for (const bool bSprint : {false, true})
		{
			co_await Stand(-20000, 0, 0);
			Press(EKeys::W);
			if (bSprint) { Press(EKeys::LeftShift); }
			co_await Wait(2);
			const FVector From = Feet;
			double Start = Now;
			Release(EKeys::W); Press(EKeys::D);
			double Slowest = Speed;
			while (Now - Start < 3 && !(Player->GetVelocity().GetSafeNormal2D().Y > 0.985)) { Slowest = FMath::Min(Slowest, Speed); co_await NextFrame(); }
			const double VelocityTurned = Now - Start;
			while (Now - Start < 3 && FMath::Abs(FRotator::NormalizeAxis(Player->GetActorRotation().Yaw - 90)) > 5) { co_await NextFrame(); }
			Check(VelocityTurned < 0.9, FString::Printf(TEXT("%s, 90 degrees: movement %.2f s, body %.2f s, runs on for %.0f cm, slowest %.0f"), bSprint ? TEXT("sprint") : TEXT("jog"), VelocityTurned, Now - Start, Feet.X - From.X, Slowest));
			// Straight back
			co_await Wait(1);
			const double Out = Feet.Y;
			double Furthest = Feet.Y;
			Start = Now;
			Release(EKeys::D); Press(EKeys::A);
			while (Now - Start < 3 && Player->GetVelocity().Y > -340) { Furthest = FMath::Max(Furthest, Feet.Y); co_await NextFrame(); }
			Check(Now - Start < 1.6, FString::Printf(TEXT("%s, 180 degrees: %.2f s, slides %.0f cm"), bSprint ? TEXT("sprint") : TEXT("jog"), Now - Start, Furthest - Out));
		}
	}

	FScript Steps()
	{
		// Curbs up and down, a stair and ramps, one after the other
		for (int32 Index = 0; Index < 8; ++Index) { Block(-19000 + Index * 600, 0, 300, 2000, 15); }
		for (int32 Index = 0; Index < 14; ++Index) { Block(-13500 + Index * 30 + 600, 0, 1200, 2000, 16 * (Index + 1)); }
		struct FRun { const TCHAR* Name; double X; double Yaw; double Seconds; FKey Extra; };
		for (const FRun& Run : {FRun{TEXT("curbs, stroll"), -19400, 0, 12, EKeys::LeftAlt}, FRun{TEXT("curbs, jog"), -19400, 0, 9, EKeys::Invalid}, FRun{TEXT("curbs, sprint"), -19400, 0, 6.5, EKeys::LeftShift},
			FRun{TEXT("stair up, jog"), -13800, 0, 2.6, EKeys::Invalid}, FRun{TEXT("stair up, sprint"), -13800, 0, 1.8, EKeys::LeftShift}, FRun{TEXT("stair down, jog"), -12500, 180, 3.0, EKeys::Invalid}, FRun{TEXT("stair down, sprint"), -12500, 180, 2.0, EKeys::LeftShift}})
		{
			co_await Stand(Run.X, 0, Run.Yaw);
			Press(EKeys::W);
			if (Run.Extra.IsValid()) { Press(Run.Extra); }
			co_await Wait(0.8);
			Reset();
			const FVector From = Feet;
			const double Start = Now;
			int32 Air = 0;
			int32 Frames = 0;
			while (Now - Start < Run.Seconds) { co_await NextFrame(); ++Frames; Air += Player->GetCharacterMovement()->IsFalling() ? 1 : 0; }
			// At this speed the capsule jumps by a whole step in one frame. The body shouldn't.
			Check(MaxBodyStep < MaxCapsuleStep * 0.75 || MaxBodyStep < 4, FString::Printf(TEXT("%s: %.0f cm far, per frame at most capsule %.1f, body %.1f, camera %.1f (change %.1f) cm, in the air %.0f%%"),
				Run.Name, FVector::Dist2D(From, Feet), MaxCapsuleStep, MaxBodyStep, MaxCameraStep, MaxCameraJerk, 100.0 * Air / FMath::Max(Frames, 1)));
		}
		Clear();
		for (const double Angle : {10.0, 25.0, 40.0, 55.0})
		{
			const double Side = (Angle < 20 ? 0 : Angle < 30 ? 1 : Angle < 45 ? 2 : 3) * 1500;
			const FVector Along = FRotator(Angle, 0, 0).Vector();
			Box(FVector(-15000, Side, 0) + Along * 1000 - FRotator(Angle, 0, 0).RotateVector(FVector(0, 0, 50)), FVector(2000, 600, 100), FRotator(Angle, 0, 0));
			co_await Stand(-15400, Side, 0);
			Press(EKeys::W);
			co_await Wait(2.6);
			const bool bUp = Feet.Z > 60;
			Check(bUp == (Angle < 46), FString::Printf(TEXT("ramp of %.0f degrees: %.0f cm up, body step %.1f cm"), Angle, Feet.Z, MaxBodyStep));
		}
	}

	FScript Hops()
	{
		struct FCase { const TCHAR* Name; FKey Extra; double Run; double Angle; double Early; };
		int32 Good = 0;
		int32 Tries = 0;
		// Rails of 0.8 m with a curb behind, from many distances and directions
		Block(0, 0, 6, 6000, 80);
		Block(600, 0, 1100, 6000, 14);
		for (const FCase& Case : {FCase{TEXT("standing"), EKeys::LeftAlt, 25, 0, 0}, FCase{TEXT("strolling"), EKeys::LeftAlt, 200, 0, 0}, FCase{TEXT("jogging"), EKeys::Invalid, 500, 0, 0}, FCase{TEXT("sprinting"), EKeys::LeftShift, 900, 0, 0},
			FCase{TEXT("jogging at 35 degrees"), EKeys::Invalid, 500, 35, 0}, FCase{TEXT("jogging at 60 degrees"), EKeys::Invalid, 500, 60, 0}, FCase{TEXT("sprinting at 45 degrees"), EKeys::LeftShift, 900, 45, 0},
			FCase{TEXT("jogging, much too early"), EKeys::Invalid, 500, 0, 190}, FCase{TEXT("sprinting, much too early"), EKeys::LeftShift, 900, 0, 330}, FCase{TEXT("jogging, against the rail for a second"), EKeys::Invalid, 300, 0, -1}, FCase{TEXT("sprinting without the key"), EKeys::LeftShift, 900, 0, -2}, FCase{TEXT("sprinting at 40 degrees without the key"), EKeys::LeftShift, 900, 40, -2}})
		{
			for (const double Offset : {0.0, 25.0, 50.0, 75.0})
			{
				const FVector Way = FRotator(0, Case.Angle, 0).Vector();
				const FVector From = -Way * (Case.Run + 40) / 1;
				co_await Stand(From.X, From.Y, Case.Angle);
				Press(EKeys::W);
				if (Case.Extra.IsValid()) { Press(Case.Extra); }
				const double Start = Now;
				const double Distance = Case.Early == -2 ? 150 : Case.Early < 0 ? -1 : 45 + Case.Early + (Case.Run > 100 ? Offset : 0);
				double Waited = 0;
				while (Now - Start < 6)
				{
					co_await NextFrame();
					if (Case.Early == -1) { Waited += Speed < 60 && Now - Start > 0.8 ? Dt : 0; if (Waited > 1) { break; } }
					else if (-Feet.X <= Distance * FMath::Cos(FMath::DegreesToRadians(Case.Angle)) || (Case.Run < 100 && Now - Start > 0.3)) { break; }
				}
				const double SpeedBefore = Speed;
				Reset();
				if (Case.Early > -2) { Press(EKeys::SpaceBar); }
				const double Pressed = Now;
				double Highest = 0;
				double Lowest = BIG_NUMBER;
				double Over = -1;
				bool bHop = false;
				double SlowestOver = 10000;
				while (Now - Pressed < 1.8)
				{
					co_await NextFrame();
					if (Now - Pressed > 0.08) { Release(EKeys::SpaceBar); }
					bHop |= Player->IsHopping();
					Highest = FMath::Max(Highest, Feet.Z);
					if (FMath::Abs(Feet.X) < 4) { Lowest = FMath::Min(Lowest, Feet.Z); }
					SlowestOver = FMath::Min(SlowestOver, Speed);
					if (Over < 0 && Feet.X > 40 && Player->GetCharacterMovement()->IsMovingOnGround()) { Over = Now - Pressed; }
				}
				++Tries;
				const bool bGood = Over > 0 && bHop;
				Good += bGood;
				if (!bGood || Offset == 0)
				{
					Print(FString::Printf(TEXT("hop %s, key %.0f cm before: %s over after %.2f s, highest %.0f, over the rail at %.0f, speed %.0f before, at least %.0f, %.0f after, camera step %.1f"),
						Case.Name, Distance, bGood ? TEXT("fine,") : bHop ? TEXT("FAILED hop,") : TEXT("FAILED no hop,"), Over, Highest, Lowest == BIG_NUMBER ? -1 : Lowest, SpeedBefore, SlowestOver, Speed, MaxCameraStep));
				}
			}
		}
		Check(Good == Tries, FString::Printf(TEXT("%d of %d hops over the rail"), Good, Tries));

		// A wall behind the rail, a rail that is too high, a low roof above it, and the hood of a car
		struct FPlace { const TCHAR* Name; bool bOver; };
		Clear();
		Block(0, 0, 6, 1000, 80);
		Block(70, 0, 60, 1000, 400);
		Block(0, 2000, 6, 1000, 170);
		Block(0, 4000, 6, 1000, 80);
		Block(0, 4000, 200, 1000, 60, 0, 150);
		Block(250, 6000, 450, 180, 75);
		int32 Side = 0;
		for (const FPlace& Place : {FPlace{TEXT("wall behind the rail"), false}, FPlace{TEXT("1.7 m high"), false}, FPlace{TEXT("roof above the rail"), false}, FPlace{TEXT("onto a hood"), true}})
		{
			co_await Stand(-400, Side, 0);
			Side += 2000;
			Press(EKeys::W);
			co_await Wait(1.6);
			co_await Tap(EKeys::SpaceBar);
			co_await Wait(1.2);
			Check((Feet.X > 20) == Place.bOver, FString::Printf(TEXT("%s: at %.0f, height %.0f, on the ground %d"), Place.Name, Feet.X, Feet.Z, Player->GetCharacterMovement()->IsMovingOnGround()));
		}

		// A normal jump
		co_await Stand(-10000, 0, 0);
		co_await Tap(EKeys::SpaceBar);
		double Highest = 0;
		const double Start = Now;
		while (Now - Start < 1.5) { co_await NextFrame(); Highest = FMath::Max(Highest, Feet.Z); }
		Check(FMath::Abs(Highest - 88) < 8, FString::Printf(TEXT("a jump on the spot is %.0f cm high"), Highest));
	}

	FScript Cameras()
	{
		co_await Stand(-20000, 0, 0);
		co_await Wait(1);
		Check(FMath::Abs(LastReach - 325) < 30, FString::Printf(TEXT("in the open: %.0f cm from the head"), LastReach));

		// A narrow alley, 1.7 m wide: in, turn around on the spot, out
		Block(-15000 + 1000, -85 - 50, 2000, 100, 500);
		Block(-15000 + 1000, 85 + 50, 2000, 100, 500);
		co_await Stand(-15600, 0, 0);
		Press(EKeys::W);
		co_await Wait(3.5);
		Check(InsideFrames == 0, FString::Printf(TEXT("into an alley: nearest %.0f cm, biggest step %.1f cm per frame, %d frames in a wall, body hidden %d frames"), MinReach, MaxReachStep, InsideFrames, HiddenFrames));
		ReleaseAll();
		co_await Wait(0.5);
		Reset();
		for (int32 Frame = 0; Frame < 3 / Dt; ++Frame) { SendAxis(EKeys::MouseX, 8 * 60 * Dt); co_await NextFrame(); }
		Check(InsideFrames == 0, FString::Printf(TEXT("turning in the alley: nearest %.0f cm, biggest step %.1f, %d frames in a wall, hidden %d"), MinReach, MaxReachStep, InsideFrames, HiddenFrames));

		// With the back against a wall
		Clear();
		Block(-10000, 0, 100, 3000, 600);
		co_await Stand(-10000 + 90, 0, 0);
		co_await Wait(0.7);
		Check(InsideFrames == 0, FString::Printf(TEXT("back against a wall: %.0f cm, %d frames in the wall, hidden %d"), LastReach, InsideFrames, HiddenFrames));
		Reset();
		Press(EKeys::W);
		co_await Wait(3);
		Check(MaxReachStep < 14 * 60 * Dt, FString::Printf(TEXT("leaving the wall: biggest step %.1f, now %.0f"), MaxReachStep, LastReach));

		// Along a wall with gaps, and past poles
		Clear();
		for (int32 Index = 0; Index < 12; ++Index) { Block(-10000 + Index * 700, 150, 450, 40, 400); }
		co_await Stand(-10300, 60, 0);
		Press(EKeys::W);
		Reset();
		co_await Wait(6);
		Check(InsideFrames == 0 && MaxReachStep < 14 * 60 * Dt, FString::Printf(TEXT("along a wall with gaps: nearest %.0f, biggest step %.1f, %d frames in a wall"), MinReach, MaxReachStep, InsideFrames));
		Clear();
		for (int32 Index = 0; Index < 20; ++Index) { Block(-10000 + Index * 250, Index % 2 ? 40 : -40, 16, 16, 500); }
		co_await Stand(-10400, 95, 0);
		Press(EKeys::W);
		Reset();
		co_await Wait(6);
		Check(MinReach > 250, FString::Printf(TEXT("past poles: nearest %.0f, biggest step %.1f"), MinReach, MaxReachStep));

		// Everything at once: a yard with random walls, running and looking around like mad
		Clear();
		FRandomStream Random(7);
		for (int32 Index = 0; Index < 60; ++Index) { Block(-3000 + Random.FRandRange(0, 6000), Random.FRandRange(-3000, 3000), Random.FRandRange(60, 700), Random.FRandRange(20, 90), Random.FRandRange(60, 500), Random.FRandRange(0, 180)); }
		co_await Stand(-3300, 0, 0);
		Press(EKeys::W);
		Reset();
		const double Start = Now;
		int32 Frames = 0;
		while (Now - Start < 40)
		{
			SendAxis(EKeys::MouseX, (FMath::PerlinNoise1D(Now * 0.7) * 30) * 60 * Dt);
			SendAxis(EKeys::MouseY, (FMath::PerlinNoise1D(Now * 0.9 + 50) * 12) * 60 * Dt);
			if (Random.FRand() < Dt) { Press(EKeys::SpaceBar); }
			else { Release(EKeys::SpaceBar); }
			++Frames;
			co_await NextFrame();
		}
		Check(InsideFrames < Frames * 0.01, FString::Printf(TEXT("yard with 60 walls: %d of %d frames in a wall, biggest step %.1f, hidden %d"), InsideFrames, Frames, MaxReachStep, HiddenFrames));
	}

	FScript Falls()
	{
		int32 Index = 0;
		double Last = 1;
		for (const double Height : {300.0, 500.0, 800.0, 1200.0, 1500.0})
		{
			Block(Index * 2000, 0, 400, 400, Height);
			Player->StandUp();
			Player->MoveTo(FTransform(FRotator::ZeroRotator, Base + FVector(Index * 2000, 0, Height)));
			co_await Wait(0.4);
			Press(EKeys::W);
			co_await Wait(0.9);
			ReleaseAll();
			co_await Wait(2);
			Check(Player->GetHealth() <= Last && (Height < 400) == (Player->GetHealth() >= 1) && (Height > 1300) == Player->IsDown(),
				FString::Printf(TEXT("fall of %.0f cm: health %.2f, down %d, at %.0f"), Height, Player->GetHealth(), Player->IsDown(), Feet.Z));
			Last = Player->GetHealth();
			++Index;
		}
		Player->StandUp();
		// Off the edge of the world
		co_await Stand(29700, 0, 0);
		Press(EKeys::W);
		co_await Wait(9);
		ReleaseAll();
		co_await Wait(1);
		Check(FMath::Abs(Feet.Z) < 100, FString::Printf(TEXT("off the edge of the world: back at %.0f %.0f %.0f"), Feet.X, Feet.Y, Feet.Z));
	}

	FScript Mouse()
	{
		co_await Stand(-20000, 0, 0);
		double Before = Controller->GetControlRotation().Yaw;
		SendAxis(EKeys::MouseX, 200);
		co_await Wait(0.3);
		const double Yaw = FRotator::NormalizeAxis(Controller->GetControlRotation().Yaw - Before);
		Before = FRotator::NormalizeAxis(Controller->GetControlRotation().Pitch);
		SendAxis(EKeys::MouseY, 200);
		co_await Wait(0.3);
		const double Pitch = FRotator::NormalizeAxis(Controller->GetControlRotation().Pitch) - Before;
		Check(FMath::Abs(Yaw - 24) < 3 && FMath::Abs(Pitch - 24) < 3, FString::Printf(TEXT("200 steps of the mouse: %.2f degrees right, %.2f up"), Yaw, Pitch));
		Before = Controller->GetControlRotation().Yaw;
		for (int32 Frame = 0; Frame < 1 / Dt; ++Frame) { SendAxis(EKeys::Gamepad_RightX, 1); co_await NextFrame(); }
		SendAxis(EKeys::Gamepad_RightX, 0);
		co_await NextFrame();
		Check(true, FString::Printf(TEXT("right stick for a second: %.0f degrees"), FRotator::ClampAxis(Controller->GetControlRotation().Yaw - Before)));
		Before = Feet.X;
		co_await Stand(-20000, 0, 0);
		for (int32 Frame = 0; Frame < 2 / Dt; ++Frame) { SendAxis(EKeys::Gamepad_LeftY, 0.5); co_await NextFrame(); }
		const double Half = Speed;
		for (int32 Frame = 0; Frame < 2 / Dt; ++Frame) { SendAxis(EKeys::Gamepad_LeftY, 1); co_await NextFrame(); }
		Check(Half > 60 && Half < 200 && Speed > 370, FString::Printf(TEXT("left stick: half %.0f, full %.0f cm/s"), Half, Speed));
		SendAxis(EKeys::Gamepad_LeftY, 0);
	}

	FScript Cars();

	// Pictures: -RenderOffscreen -NeonPlayerOut=/folder

	FScript Picture(FString Name)
	{
		FString Folder;
		FParse::Value(FCommandLine::Get(), TEXT("NeonPlayerOut="), Folder);
		FScreenshotRequest::RequestScreenshot(Folder / Name + TEXT(".png"), false, false);
		co_await NextFrame();
		co_await NextFrame();
	}

	/** A named place of the city, on the ground */
	FTransform GetPlace(FName Name) const
	{
		FTransform Place;
		if (const UNeonCity* City = UNeonCity::Get(World)) { City->FindPlace(Name, Place); }
		return Place;
	}

	FScript Looks()
	{
		Base = FVector::ZeroVector;
		const auto Go = [this](const FVector& At, double Yaw) -> FScript
		{
			ReleaseAll();
			Player->SetSneaking(false);
			Player->MoveTo(FTransform(FRotator(0, Yaw, 0), At));
			co_await Wait(1.2);
		};
		const FTransform Fox = GetPlace(TEXT("FoxStatue"));
		const FVector Start = Fox.GetLocation() + Fox.Rotator().Vector() * 500;
		co_await Go(Start, 20);
		co_await Wait(4);
		co_await Picture(TEXT("01_stand"));
		Press(EKeys::LeftAlt); Press(EKeys::W);
		co_await Wait(1.3);
		co_await Picture(TEXT("02_stroll"));
		Release(EKeys::LeftAlt);
		co_await Wait(0.9);
		co_await Picture(TEXT("03_jog"));
		Press(EKeys::LeftShift);
		co_await Wait(1.1);
		co_await Picture(TEXT("04_sprint"));
		Press(EKeys::D);
		co_await Wait(0.25);
		co_await Picture(TEXT("05_sprint_curve"));
		ReleaseAll();
		co_await Wait(0.7);
		Press(EKeys::C); co_await Wait(0.1); Release(EKeys::C);
		Press(EKeys::W);
		co_await Wait(1);
		co_await Picture(TEXT("06_sneak"));
		ReleaseAll();

		// The body from the side: sneaking, a jump, over a rail of 0.8 m
		const FVector Rail = Player->GetFeet() + FVector(300, 0, 0);
		ACameraActor* Side = World->SpawnActor<ACameraActor>(Rail + FVector(-40, 420, 115), FRotator(-4, -90, 0));
		Side->GetCameraComponent()->SetConstraintAspectRatio(false);
		Side->GetCameraComponent()->SetFieldOfView(62);
		AStaticMeshActor* Bar = Box(FVector(Rail.X, Rail.Y, Rail.Z + 40), FVector(6, 600, 80));
		USpotLightComponent* Lamp = NewObject<USpotLightComponent>(Side);
		Lamp->SetIntensityUnits(ELightUnits::Candelas);
		Lamp->SetIntensity(90);
		Lamp->SetOuterConeAngle(50);
		Lamp->SetAttenuationRadius(2000);
		Lamp->SetupAttachment(Side->GetRootComponent());
		Lamp->RegisterComponent();
		Controller->SetViewTarget(Side);
		co_await Go(Rail - FVector(330, 0, 0), 0);
		Player->SetSneaking(true);
		Press(EKeys::W);
		co_await Wait(1.5);
		co_await Picture(TEXT("07_side_sneak"));
		ReleaseAll();
		co_await Wait(0.7);
		co_await Picture(TEXT("07_side_sneak_still"));
		for (const bool bSprint : {false, true})
		{
			co_await Go(Rail - FVector(bSprint ? 700 : 420, 0, 0), 0);
			Press(EKeys::W);
			if (bSprint) { Press(EKeys::LeftShift); }
			for (double Until = Now + 5; Now < Until && Player->GetFeet().X < Rail.X - (bSprint ? 190 : 120);) { co_await NextFrame(); }
			Press(EKeys::SpaceBar);
			for (int32 Shot = 0; Shot < 9; ++Shot)
			{
				co_await NextFrame();
				co_await Picture(FString::Printf(TEXT("07_side_%s_%d"), bSprint ? TEXT("sprint") : TEXT("jog"), Shot));
			}
			ReleaseAll();
		}
		Bar->Destroy();
		co_await Go(Rail - FVector(150, 0, 0), 0);
		Press(EKeys::W);
		co_await Wait(0.2);
		Press(EKeys::SpaceBar);
		for (int32 Shot = 0; Shot < 8; ++Shot)
		{
			for (int32 Frame = 0; Frame < 2; ++Frame) { co_await NextFrame(); }
			co_await Picture(FString::Printf(TEXT("07_side_jump_%d"), Shot));
		}
		ReleaseAll();
		Controller->SetViewTarget(Player);
		Side->Destroy();
		co_await Wait(0.5);
		Player->LieDown();
		co_await Wait(1.5);
		co_await Picture(TEXT("08_down"));
		Player->StandUp();
		for (const TCHAR* Name : {TEXT("BackAlley1"), TEXT("BackAlley2"), TEXT("UnderTheRailway"), TEXT("PoliceBox"), TEXT("Garage")})
		{
			const FTransform At = GetPlace(Name);
			co_await Go(At.GetLocation(), At.Rotator().Yaw);
			co_await Wait(1);
			co_await Picture(FString(TEXT("09_")) + Name);
		}
	}

	/** The jump from the side: standing, jogging and sprinting, without other people in the picture */
	FScript Jumps()
	{
		const FTransform Fox = GetPlace(TEXT("FoxStatue"));
		const FVector From = Fox.GetLocation() + Fox.Rotator().Vector() * 500;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (It->GetClass()->GetName().Contains(TEXT("Crowd"))) { It->SetActorHiddenInGame(true); }
		}
		ACameraActor* Side = World->SpawnActor<ACameraActor>(From, FRotator(-2, -90, 0));
		Side->GetCameraComponent()->SetFieldOfView(60);
		USpotLightComponent* Lamp = NewObject<USpotLightComponent>(Side);
		Lamp->SetIntensityUnits(ELightUnits::Candelas);
		Lamp->SetIntensity(60);
		Lamp->SetOuterConeAngle(50);
		Lamp->SetAttenuationRadius(2000);
		Lamp->SetupAttachment(Side->GetRootComponent());
		Lamp->RegisterComponent();
		Controller->SetViewTarget(Side);
		for (int32 Pace = 0; Pace < 3; ++Pace)
		{
			ReleaseAll();
			Player->MoveTo(FTransform(FRotator::ZeroRotator, From));
			co_await Wait(1);
			if (Pace > 0) { Press(EKeys::W); }
			if (Pace > 1) { Press(EKeys::LeftShift); }
			co_await Wait(Pace > 0 ? 1.2 : 0.2);
			const double Level = Player->GetFeet().Z;
			Press(EKeys::SpaceBar);
			for (int32 Shot = 0; Shot < 8; ++Shot)
			{
				for (int32 Frame = 0; Frame < 6; ++Frame)
				{
					Side->SetActorLocation(FVector(Player->GetFeet().X, Player->GetFeet().Y + 430, Level + 130));
					co_await NextFrame();
				}
				co_await Picture(FString::Printf(TEXT("jump_%d_%d"), Pace, Shot));
			}
			Release(EKeys::SpaceBar);
		}
		ReleaseAll();
		Controller->SetViewTarget(Player);
		Side->Destroy();
	}

	/** Runs along sidewalks everywhere in the city and notes where the player gets stuck or the camera jumps. */
	FScript City()
	{
		Base = FVector::ZeroVector;
		const UNeonCity* Plan = UNeonCity::Get(World);
		if (!Plan || !Plan->IsReady()) { co_return; }
		int32 Routes = 16;
		FParse::Value(FCommandLine::Get(), TEXT("NeonRoutes="), Routes);
		FRandomStream Dice(11);
		const TArray<FNeonWalkNode>& Nodes = Plan->GetWalkNodes();
		double Meters = 0, Seconds = 0, Blocked = 0, BadStep = 0, Close = 0;
		int32 Stuck = 0, Frames = 0, Inside = 0, Pops = 0, Hops = 0, Falls = 0, Hidden = 0;
		bool bHopped = false;
		for (int32 Index = 0; Index < Routes; ++Index)
		{
			TArray<int32> Way;
			for (int32 Try = 0; Try < 50 && Way.Num() < 9; ++Try) { Way = Plan->FindWalkRoute(Dice.RandHelper(Nodes.Num()), Dice.RandHelper(Nodes.Num())); }
			ReleaseAll();
			Player->StandUp();
			Player->MoveTo(FTransform((Nodes[Way[1]].At - Nodes[Way[0]].At).GetSafeNormal2D().Rotation(), Nodes[Way[0]].At));
			co_await Wait(0.4);
			Press(EKeys::W);
			if (Index % 2 == 1) { Press(EKeys::LeftShift); }
			for (int32 Step = 1; Step < FMath::Min(Way.Num(), 22); ++Step)
			{
				const FVector Goal = Nodes[Way[Step]].At;
				const double Limit = Now + FVector::Dist2D(Goal, Player->GetFeet()) / (Index % 2 ? 480 : 300) + 3;
				double Slow = 0;
				while (FVector::Dist2D(Goal, Player->GetFeet()) > 90 && Now < Limit)
				{
					// Like somebody with a mouse, who turns quickly but not at once
					const double Turn = FRotator::NormalizeAxis((Goal - Player->GetFeet()).Rotation().Yaw - Controller->GetControlRotation().Yaw);
					Controller->SetControlRotation(FRotator(-8, Controller->GetControlRotation().Yaw + FMath::Clamp(Turn, -320 * Dt, 320 * Dt), 0));
					const FVector From = Player->GetFeet();
					const FVector View = Controller->PlayerCameraManager->GetCameraLocation();
					Reset();
					co_await NextFrame();
					++Frames;
					Seconds += Dt;
					Meters += FVector::Dist2D(From, Player->GetFeet()) / 100;
					Slow = Speed < 60 ? Slow + Dt : 0;
					Blocked += Speed < 60 ? Dt : 0;
					Inside += InsideFrames;
					Hidden += HiddenFrames;
					Close += LastReach < 130 ? Dt : 0;
					const double Moved = FVector::Dist(View, Controller->PlayerCameraManager->GetCameraLocation()) - FVector::Dist(From, Player->GetFeet());
					BadStep = FMath::Max(BadStep, Moved);
					Pops += Moved > 30 ? 1 : 0;
					Hops += Player->IsHopping() && !bHopped ? 1 : 0;
					bHopped = Player->IsHopping();
				}
				if (FVector::Dist2D(Goal, Player->GetFeet()) > 90)
				{
					++Stuck;
					FHitResult Hit;
					FCollisionQueryParams Query(SCENE_QUERY_STAT(NeonTest), false, Player);
					World->SweepSingleByChannel(Hit, Player->GetActorLocation(), Player->GetActorLocation() + (Goal - Player->GetFeet()).GetSafeNormal2D() * 150, FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(32, 60), Query);
					const UStaticMeshComponent* Part = Cast<UStaticMeshComponent>(Hit.GetComponent());
					Print(FString::Printf(TEXT("stuck at %s, %.0f cm before node %d at %s, still for %.1f s, in the way: %s %s"), *Player->GetFeet().ToCompactString(), FVector::Dist2D(Goal, Player->GetFeet()), Way[Step], *Goal.ToCompactString(), Slow,
						*GetNameSafe(Hit.GetActor()), Part && Part->GetStaticMesh() ? *Part->GetStaticMesh()->GetName() : TEXT("")));
					Player->MoveTo(FTransform(Player->GetActorRotation(), Goal));
					co_await NextFrame();
					Reset();
				}
				if (Player->IsDown()) { ++Falls; Player->StandUp(); }
			}
		}
		ReleaseAll();
		Check(Stuck <= Routes / 4, FString::Printf(TEXT("city: %.0f m in %.0f s, stuck %d times, below 0.6 m/s for %.1f s, hops %d, down %d"), Meters, Seconds, Stuck, Blocked, Hops, Falls));
		Check(Inside < Frames / 200 && Pops < Frames / 500, FString::Printf(TEXT("camera in the city: %d frames, %d inside something, %d jumps over 30 cm, largest %.0f cm, nearer than 1.3 m for %.1f s, body hidden in %d frames"), Frames, Inside, Pops, BadStep, Close, Hidden));
	}

	double Away(FName Name) const { return FVector::Dist2D(GetPlace(Name).GetLocation(), Player->GetActorLocation()); }
	FString Where() const { return FString::Printf(TEXT("%s, health %.2f, frozen %d, down %d, camera %.0f cm away"), *Player->GetFeet().ToCompactString(), Player->GetHealth(), Player->IsFrozen(), Player->IsDown(), LastReach); }
	/** Can the player walk away from here? */
	FScript Walk(FString Name)
	{
		co_await Wait(0.3);
		double Best = 0;
		for (const FKey& Key : {EKeys::W, EKeys::A, EKeys::S, EKeys::D})
		{
			const FVector From = Player->GetFeet();
			Press(Key);
			co_await Wait(0.9);
			Release(Key);
			Best = FMath::Max(Best, FVector::Dist2D(From, Player->GetFeet()));
			if (Best > 150) { break; }
		}
		Check(Best > 150 && LastReach < 600, Name + FString::Printf(TEXT(": walks %.0f cm. "), Best) + Where());
	}

	/** The whole way through the game, from the start screen on. Start without -NeonStart. */
	FScript Flow()
	{
		Base = FVector::ZeroVector;
		ANeonGameMode* Mode = World->GetAuthGameMode<ANeonGameMode>();
		UNeonInterface* Menus = UNeonInterface::Get(World);
		UNeonMissions* Missions = UNeonMissions::Get(World);
		UNeonGame* Game = UNeonGame::Get(World);
		UNeonPolice* Police = UNeonPolice::Get(World);
		// The save file of other tests comes back at the end.
		const FString File = FPaths::ProjectSavedDir() / TEXT("SaveGames/Amagiri.sav");
		TArray<uint8> Kept;
		FFileHelper::LoadFileToArray(Kept, *File, FILEREAD_Silent);
		for (const double End = Now + 60; Now < End && !UNeonLoading::Get(World)->IsDone();) { co_await NextFrame(); }
		co_await Wait(1);

		Check(Mode->IsAtTitle() && Menus->GetMenu() == ENeonMenu::Title && !World->IsPaused(), TEXT("start screen. ") + Where());
		const FVector Start = Player->GetFeet();
		Press(EKeys::W); Press(EKeys::E);
		co_await Wait(1);
		ReleaseAll();
		Check(FVector::Dist2D(Start, Player->GetFeet()) < 5 && LastReach > 700, TEXT("keys do nothing behind the start screen. ") + Where());

		Menus->NewGame();
		co_await Wait(2.2);
		Check(!Mode->IsAtTitle() && !Menus->IsOpen() && Away(TEXT("FoxStatue")) < 600 && LastReach < 500, TEXT("new game at the fox. ") + Where());
		co_await Walk(TEXT("new game"));

		int32 Cars = 0;
		for (ANeonVehicle* Car : TActorRange<ANeonVehicle>(World))
		{
			if (FVector::Dist2D(Car->GetActorLocation(), Player->GetActorLocation()) < 15000 && !Car->IsHidden() && !Car->FindComponentByClass<UNeonDriver>())
			{
				++Cars;
				Print(FString::Printf(TEXT("parked %s, %.0f m away, up %.2f, %s"), *Car->GetKind().Name.ToString(), FVector::Dist2D(Car->GetActorLocation(), Player->GetActorLocation()) / 100, Car->GetActorUpVector().Z, *Car->GetActorLocation().ToCompactString()));
			}
		}
		Check(Cars >= 2, FString::Printf(TEXT("%d cars wait near the player"), Cars));

		co_await Tap(EKeys::Escape);
		co_await Wait(0.2);
		const FVector Paused = Player->GetFeet();
		Press(EKeys::W); co_await Wait(0.5); ReleaseAll();
		Check(World->IsPaused() && Menus->GetMenu() == ENeonMenu::Pause && FVector::Dist2D(Paused, Player->GetFeet()) < 5, TEXT("Esc pauses. ") + Where());
		Menus->Back();
		co_await Wait(0.2);
		Check(!World->IsPaused() && !Menus->IsOpen(), TEXT("and goes on"));
		co_await Tap(EKeys::M);
		co_await Wait(0.2);
		Check(Menus->GetMenu() == ENeonMenu::Map, TEXT("M opens the map"));
		Menus->CloseAll();
		co_await Walk(TEXT("after the map"));

		// Save, leave, continue
		Game->AddMoney(9000);
		const int32 Money = Game->GetProgress().Money;
		Player->MoveTo(GetPlace(TEXT("PoliceBox")));
		co_await Wait(1);
		const FVector Saved = Player->GetFeet();
		Menus->LeaveToTitle();
		co_await Wait(1.5);
		Check(Mode->IsAtTitle() && Menus->GetMenu() == ENeonMenu::Title && LastReach > 700 && !World->IsPaused(), TEXT("back to the start screen. ") + Where());
		Menus->Continue();
		co_await Wait(2);
		Check(FVector::Dist2D(Saved, Player->GetFeet()) < 250 && Game->GetProgress().Money == Money, FString::Printf(TEXT("continue: %.0f cm from the saved place, %d of %d yen. "), FVector::Dist2D(Saved, Player->GetFeet()), Game->GetProgress().Money, Money) + Where());
		co_await Walk(TEXT("continue"));

		// Down, busted, both together
		Player->Hurt(2, Player->GetActorLocation() + FVector(100, 0, 0));
		co_await Wait(1.5);
		Check(Player->IsDown(), TEXT("down. ") + Where());
		co_await Wait(4.5);
		Check(!Player->IsDown() && !Player->IsFrozen() && Player->GetHealth() > 0.99f && Away(TEXT("PoliceBox")) < 700 && Game->GetProgress().Money < Money, FString::Printf(TEXT("woke up at the police box with %d yen. "), Game->GetProgress().Money) + Where());
		co_await Walk(TEXT("after being down"));
		Player->MoveTo(GetPlace(TEXT("FoxStatue")));
		Police->OnBusted.Broadcast();
		co_await Wait(0.5);
		Player->Hurt(2, Player->GetActorLocation());
		Police->OnBusted.Broadcast();
		co_await Wait(5.5);
		Check(!Player->IsDown() && !Player->IsFrozen() && Away(TEXT("PoliceBox")) < 700, TEXT("busted and down at once. ") + Where());
		co_await Walk(TEXT("after being busted"));

		// Out of the world
		Player->SetActorLocation(Player->GetActorLocation() - FVector(0, 0, 9000), false, nullptr, ETeleportType::TeleportPhysics);
		co_await Wait(2);
		Check(Player->GetFeet().Z > -1500, TEXT("fell out of the world. ") + Where());
		co_await Walk(TEXT("after falling out"));
		Player->SetActorLocation(FVector(200000, 200000, 5000), false, nullptr, ETeleportType::TeleportPhysics);
		co_await Wait(9);
		Check(FMath::Abs(Player->GetFeet().X) < 100000 && Player->GetFeet().Z > -1500, TEXT("beyond the edge of the map. ") + Where());
		co_await Walk(TEXT("after leaving the map"));

		// A mission: fail and restart it twice, give up, leave to the start screen from the middle of one
		for (const FNeonMissionInfo& Info : Missions->GetMissions())
		{
			Mode->StartMission(Info.Id);
			co_await Wait(6);
			for (int32 Try = 0; Try < 2; ++Try)
			{
				Player->Hurt(2, Player->GetActorLocation());
				co_await Wait(5);
				Check(Menus->GetMenu() == ENeonMenu::Failed, FString::Printf(TEXT("%s fails, menu %d, paused %d. "), *Info.Title, static_cast<int32>(Menus->GetMenu()), World->IsPaused()) + Where());
				Menus->RestartCheckpoint();
				co_await Wait(2);
				Check(Missions->IsRunning() && !Missions->HasFailed() && !Player->IsDown() && !World->IsPaused(), FString::Printf(TEXT("%s again, scene %d. "), *Info.Title, Missions->IsInScene()) + Where());
			}
			Player->Hurt(2, Player->GetActorLocation());
			co_await Wait(5);
			Menus->AbortMission();
			co_await Wait(2);
			Check(!Missions->IsRunning() && !Menus->IsOpen() && !Player->IsDown(), Info.Title + TEXT(" given up. ") + Where());
			co_await Walk(Info.Title);
		}
		Mode->StartMission(Missions->GetMissions()[0].Id);
		co_await Wait(1);
		Menus->LeaveToTitle();
		co_await Wait(2);
		Check(Mode->IsAtTitle() && !Missions->IsRunning() && LastReach > 700, TEXT("from the middle of a mission to the start screen. ") + Where());
		Menus->NewGame();
		co_await Wait(2);
		Check(Game->GetProgress().Money == 0 && Away(TEXT("FoxStatue")) < 600, FString::Printf(TEXT("new game again, %d yen. "), Game->GetProgress().Money) + Where());
		co_await Walk(TEXT("new game again"));

		if (Kept.Num() > 0) { FFileHelper::SaveArrayToFile(Kept, *File); }
		else { IFileManager::Get().Delete(*File, false, true, true); }
	}

	FScript Title()
	{
		ANeonCameraManager* Camera = Cast<ANeonCameraManager>(Controller->PlayerCameraManager);
		Camera->SetFlight(true);
		co_await Wait(5);
		for (int32 Shot = 0; Shot < 14; ++Shot)
		{
			co_await Picture(FString::Printf(TEXT("title_%02d"), Shot));
			co_await Wait(GetDefault<UNeonPlayerSettings>()->FlightSeconds / 2);
		}
		Camera->SetFlight(false);
	}

	UWorld* World = nullptr;
	APlayerController* Controller = nullptr;
	ANeonCharacter* Player = nullptr;
	TArray<FString> Parts;
	FScript Script;
	std::coroutine_handle<> Waiting;
	bool bStarted = false;
	bool bEnded = false;
	float Dt = 1 / 60.0f;
	double Now = 0;
	int32 Passed = 0;
	int32 Failed = 0;
	TSet<FKey> Down;
	FVector Base = FVector::ZeroVector;
	TArray<TWeakObjectPtr<AActor>> Boxes;

	FVector Feet = FVector::ZeroVector;
	double Speed = 0;
	double MaxBodyStep = 0, MaxCapsuleStep = 0, MaxCameraStep = 0, MaxCameraJerk = 0, MaxReachStep = 0, MinReach = 0;
	int32 InsideFrames = 0;
	int32 HiddenFrames = 0;
	bool bHasLast = false;
	double LastBody = 0, LastCameraStep = 0, LastReach = 0;
	FVector LastFeet = FVector::ZeroVector;
	FVector LastCamera = FVector::ZeroVector;
};

FScript FTest::Cars()
{
	ANeonVehicle* Car = ANeonVehicle::Spawn(World, TEXT("Taxi"), FTransform(FRotator(0, 90, 0), Base + FVector(0, 0, 20)));
	Boxes.Add(Car);
	co_await Stand(-350, 0, 0);
	co_await Wait(1);
	const UNeonHudModel* Hud = UNeonHudModel::Get(World);
	Check(Hud && Hud->Prompt.Contains(TEXT("Drive")), FString::Printf(TEXT("prompt next to a car: '%s'"), Hud ? *Hud->Prompt : TEXT("")));
	double Start = Now;
	co_await Tap(EKeys::E);
	while (!Player->IsDriving() && Now - Start < 6) { co_await NextFrame(); }
	Check(Player->IsDriving(), FString::Printf(TEXT("got in after %.2f s"), Now - Start));
	if (!Player->IsDriving())
	{
		co_return;
	}
	co_await Wait(0.8);
	Start = Now;
	Press(EKeys::W);
	double To50 = -1;
	while (Now - Start < 7) { co_await NextFrame(); if (To50 < 0 && Car->GetSpeed() > 50) { To50 = Now - Start; } }
	Check(Car->GetSpeed() > 40, FString::Printf(TEXT("full gas for 7 s: %.0f km/h, 50 km/h after %.1f s, camera %.0f cm away, %d frames in a wall"), Car->GetSpeed(), To50, LastReach, InsideFrames));
	const double Yaw = Car->GetActorRotation().Yaw;
	Press(EKeys::D);
	co_await Wait(1.2);
	Check(FRotator::NormalizeAxis(Car->GetActorRotation().Yaw - Yaw) > 5, FString::Printf(TEXT("D for 1.2 s: turned %.0f degrees to the right at %.0f km/h"), FRotator::NormalizeAxis(Car->GetActorRotation().Yaw - Yaw), Car->GetSpeed()));
	ReleaseAll();
	Start = Now;
	co_await Tap(EKeys::E);
	while (Player->IsDriving() && Now - Start < 8) { co_await NextFrame(); }
	co_await Wait(1.5);
	Check(!Player->IsDriving() && !Player->IsBusy() && Player->GetHealth() > 0.5, FString::Printf(TEXT("got out while driving after %.2f s, health %.2f, %.0f cm from the car, height %.0f"), Now - Start, Player->GetHealth(), FVector::Dist2D(Player->GetActorLocation(), Car->GetActorLocation()), Feet.Z));

	// A car on its roof: hold E next to it, and inside it
	Car->SetActorTransform(FTransform(FRotator(0, 0, 178), Base + FVector(2000, 0, 170)), false, nullptr, ETeleportType::ResetPhysics);
	co_await Stand(1700, 0, 0);
	co_await Wait(1.2);
	const double Up = Car->GetActorUpVector().Z;
	Start = Now;
	Press(EKeys::E);
	while (Now - Start < 3 && Car->GetActorUpVector().Z < 0.7) { co_await NextFrame(); }
	Release(EKeys::E);
	Check(Car->GetActorUpVector().Z > 0.7, FString::Printf(TEXT("car on its roof (up %.2f): upright after holding E for %.1f s"), Up, Now - Start));

	// Between two walls there is no room for the doors
	Car->Destroy();
	Car = ANeonVehicle::Spawn(World, TEXT("Hako"), FTransform(FRotator::ZeroRotator, Base + FVector(6000, 0, 20)));
	Boxes.Add(Car);
	co_await Wait(1);
	Player->EnterVehicle(Car, true);
	co_await Wait(0.3);
	Block(6000, -130, 900, 40, 300);
	Block(6000, 130, 900, 40, 300);
	co_await Tap(EKeys::E);
	co_await Wait(2);
	Check(!Player->IsDriving() && Feet.Z > -20 && Feet.Z < 260, FString::Printf(TEXT("out between two walls: at %.0f %.0f %.0f, driving %d"), Feet.X - 6000, Feet.Y, Feet.Z, Player->IsDriving()));

	// The car disappears while the player sits in it
	Car->Destroy();
	Car = ANeonVehicle::Spawn(World, TEXT("Taxi"), FTransform(FRotator::ZeroRotator, Base + FVector(9000, 0, 20)));
	co_await Wait(0.5);
	Player->EnterVehicle(Car, true);
	co_await Wait(0.5);
	Car->Destroy();
	co_await Wait(1.5);
	Press(EKeys::W);
	co_await Wait(1);
	Check(!Player->IsDriving() && Speed > 300 && FMath::Abs(Feet.Z) < 30, FString::Printf(TEXT("the car disappeared: walking at %.0f cm/s, height %.0f"), Speed, Feet.Z));
}

/** Starts it with the engine. */
static struct FStarter
{
	FStarter()
	{
		FCoreDelegates::GetOnPostEngineInit().AddLambda([]
		{
			FString Names;
			if (FParse::Value(FCommandLine::Get(), TEXT("NeonPlayerTest="), Names, false))
			{
				static TUniquePtr<FTest> Test = MakeUnique<FTest>(Names);
			}
		});
	}
} Starter;
}

#endif
