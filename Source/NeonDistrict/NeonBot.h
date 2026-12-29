#pragma once

#include "CoreMinimal.h"

// The bot tests the game and stays out of the build that people play. It is a plain class and not an actor, because
// Unreal's header tool doesn't allow UCLASS inside this block.
#if !UE_BUILD_SHIPPING

#include "InputCoreTypes.h"
#include "Tickable.h"

#include <coroutine>

class ANeonCharacter;
class ANeonPedestrian;
class ANeonVehicle;
class APlayerController;
class FNeonBot;
class UNeonCity;
class UNeonHudModel;
class UNeonInterface;
class UNeonMissions;
class UNeonPolice;
struct FNeonMarker;
enum class ENeonMenu : uint8;

/**
 * A script that takes many frames. Inside one, "co_await NextFrame()" waits for the next frame, and "co_await Other()"
 * runs another script and returns whether it reached its goal.
 */
class FNeonScript
{
public:
	struct promise_type;
	using FHandle = std::coroutine_handle<promise_type>;

	struct promise_type
	{
		std::coroutine_handle<> Caller;
		bool bResult = false;

		struct FEnd
		{
			bool await_ready() const noexcept { return false; }
			std::coroutine_handle<> await_suspend(FHandle Ended) const noexcept
			{
				const std::coroutine_handle<> Next = Ended.promise().Caller;
				return Next ? Next : std::noop_coroutine();
			}
			void await_resume() const noexcept {}
		};

		FNeonScript get_return_object() { return FNeonScript(FHandle::from_promise(*this)); }
		std::suspend_always initial_suspend() const noexcept { return {}; }
		FEnd final_suspend() const noexcept { return {}; }
		void return_value(bool bValue) { bResult = bValue; }
		void unhandled_exception() const {}
	};

	FNeonScript() = default;
	explicit FNeonScript(FHandle InHandle) : Handle(InHandle) {}
	FNeonScript(FNeonScript&& Other) : Handle(Other.Handle) { Other.Handle = nullptr; }
	FNeonScript& operator=(FNeonScript&& Other)
	{
		Swap(Handle, Other.Handle);
		return *this;
	}
	~FNeonScript()
	{
		if (Handle)
		{
			Handle.destroy(); // Also ends the scripts it waits for, because they live inside it.
		}
	}
	FNeonScript(const FNeonScript&) = delete;
	FNeonScript& operator=(const FNeonScript&) = delete;

	bool IsDone() const { return !Handle || Handle.done(); }
	bool GetResult() const { return Handle && Handle.promise().bResult; }
	FHandle GetHandle() const { return Handle; }

	bool await_ready() const { return !Handle; }
	std::coroutine_handle<> await_suspend(std::coroutine_handle<> Caller)
	{
		Handle.promise().Caller = Caller;
		return Handle;
	}
	bool await_resume() const { return GetResult(); }

private:
	FHandle Handle;
};

/**
 * Plays the game by itself, with the same keys and mouse moves as a person: it sees where things are, but it never
 * changes the game directly. Tests/play.sh starts it.
 *
 * -NeonBot=walk,drive,cars,chaos,menus,benchmark,Umbrella,Blackout,TailLights   the tours, one after the other
 * -NeonBotOut=/folder   where pictures go (only with -RenderOffscreen)
 * -NeonBotMinutes=5     length of the tours walk and chaos
 * -NeonBotSeed=7        other places, cars and random keys
 * -NeonBotScenes        watches every scene to its end instead of skipping it
 * A mission can start at a checkpoint: -NeonBot=Blackout@3
 */
class FNeonBot : public FTickableGameObject
{
public:
	FNeonBot(const FString& TourList);

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableWhenPaused() const override { return true; }

private:
	struct FNextFrame
	{
		FNeonBot& Bot;
		bool await_ready() const { return false; }
		void await_suspend(std::coroutine_handle<> Caller) const { Bot.Waiting = Caller; }
		void await_resume() const {}
	};
	FNextFrame NextFrame() { return FNextFrame{*this}; }

	// Output
	void Print(const FString& Text) const;
	/** Something that a player would complain about. The tour fails. */
	void Fail(const FString& Reason);
	/** Something odd that doesn't stop the tour */
	void Warn(const FString& Text);
	/** Can't get somewhere. In a mission this is only odd, because only the end of the mission counts. */
	void GiveUp(const FString& Reason);
	void TakePicture(const FString& Name);
	FString Describe() const;
	void EndTour();
	void EndAll();

	// Senses
	bool FindGame();
	void Watch(float DeltaTime);
	FVector GetPlace() const;
	/** Where the task is, or null. */
	const FNeonMarker* GetGoal() const;
	/** The screen offers something that belongs to a mission, not a car. */
	bool HasUsefulPrompt() const;
	struct FEnemy
	{
		FVector At = FVector::ZeroVector;
		FVector Forward = FVector::ForwardVector;
		FVector Velocity = FVector::ZeroVector;
	};
	/** Everybody with a red marker near the player */
	TArray<FEnemy> GetEnemies(double Radius) const;
	/** No guard is near this place or walks towards it. */
	bool IsUnguarded(const FVector& Place) const;
	/** Between these distances from here, away from enemies. On a street or a sidewalk. */
	bool FindHideout(double Near, double Far, bool bByCar, FVector& Out);
	bool IsMenuOpen() const;
	/** The player can move: no menu, no scene, not getting in or out. */
	bool CanAct() const;
	FString DescribeBlockers(const FVector& Direction) const;
	/** Why doesn't this car drive? */
	FString DescribeCar(const ANeonVehicle& Which) const;

	// Hands
	/** Holds a key down in this frame. Without a call in the next one it goes up again. */
	void Hold(const FKey& Key);
	void LookAt(const FVector& Point);
	void LookAlong(const FVector& Direction, float PitchDegrees = -8);
	void Move(const FVector& Direction, bool bRun);
	void SendInput(float DeltaTime);
	void SendKey(const FKey& Key, bool bDown);
	void SendAxis(const FKey& Key, float Amount, float DeltaTime);

	// Scripts
	FNeonScript RunTours();
	FNeonScript RunTour(FString Name);
	FNeonScript Wait(double Seconds);
	FNeonScript Tap(FKey Key, double Seconds = 0.1);
	FNeonScript StartPlaying();

	struct FWalkOptions
	{
		float Within = 150;
		bool bRun = true;
		bool bSneak = false;
		bool bObeyLights = true;
		double TimeLimit = 420;
		/** The goal moves with it. */
		TWeakObjectPtr<const AActor> Follow;
		/** Ends the walk early. */
		TFunction<bool()> IsEnough;
	};
	struct FWalkStep
	{
		FVector At = FVector::ZeroVector;
		float Reach = 100;
		int32 Signal = INDEX_NONE;
	};
	TArray<FWalkStep> PlanWalk(const FVector& Goal) const;
	FVector FindFreeWay(const FVector& Wanted);
	FNeonScript WalkTo(FVector Goal, FWalkOptions Options);
	FNeonScript WalkTo(FVector Goal, float Within) { FWalkOptions Options; Options.Within = Within; return WalkTo(Goal, MoveTemp(Options)); }

	struct FDriveOptions
	{
		float Within = 700;
		/** 1 is the usual speed of each street. */
		float SpeedShare = 1.25f;
		bool bObeyLights = true;
		bool bStop = true;
		double TimeLimit = 420;
		/** The goal moves with it, and the car stays this far behind. */
		TWeakObjectPtr<const AActor> Follow;
		double KeepDistance = 0;
		TFunction<bool()> IsEnough;
	};
	struct FDrivePoint
	{
		FVector At = FVector::ZeroVector;
		/** cm per second */
		float Speed = 0;
		int32 Lane = INDEX_NONE;
		int32 Signal = INDEX_NONE;
	};
	bool PlanDrive(const FVector& Goal, TArray<FDrivePoint>& Out) const;
	/** Turns the wheel until the car drives this curve, in 1/cm. Right is positive. */
	void Steer(double Curve);
	FNeonScript DriveTo(FVector Goal, FDriveOptions Options);
	FNeonScript GetIn(TWeakObjectPtr<ANeonVehicle> Car);
	FNeonScript GetOut();
	ANeonVehicle* FindFreeCar(const FVector& Near, float Radius) const;

	FNeonScript TourWalk();
	FNeonScript TourDrive();
	FNeonScript TourCars();
	FNeonScript TourChaos();
	FNeonScript TourMenus();
	FNeonScript TourMission(FString Name);

	// Missions
	FNeonScript PlayMission(FName Mission);
	FNeonScript PlayStage(FString Mission);
	/** Goes where the marker is and does what the screen offers there. */
	FNeonScript FollowGoal();
	/** On foot, or by car if it's far. */
	FNeonScript GoTo(FVector Place, float Within);
	FNeonScript UsePrompt();
	FNeonScript PassScene();
	FNeonScript TryAgain();
	/** Red Umbrella: asks women with red umbrellas. */
	FNeonScript FindContact();
	/** Blackout: waits until the guards walk away, then goes to the box. */
	FNeonScript CutPower(FVector Box);
	FNeonScript StayInCircle(FVector Middle, double Radius);
	FNeonScript RunFrom(double Seconds);
	FNeonScript LosePolice();

	// Menus
	FNeonScript PressTimes(FKey Key, int32 Times);
	/** Goes down so many lines, presses Enter and checks which menu is open then. */
	FNeonScript PickLine(int32 Steps, ENeonMenu Expected);
	/** The same for the way back */
	FNeonScript GoBackTo(ENeonMenu Expected, FKey Key = EKeys::Escape);
	/** Presses Enter on a line that asks "Are you sure?", and then on "Yes". */
	FNeonScript PickAndConfirm(int32 Steps, ENeonMenu Expected);
	FNeonScript TrySettings();
	/** Walks a few steps to see whether the player really has control. */
	FNeonScript CheckControl(FString When);
	FNeonScript TourBenchmark();

	// The world, looked up again in every frame
	UWorld* World = nullptr;
	APlayerController* Controller = nullptr;
	ANeonCharacter* Player = nullptr;
	ANeonVehicle* Car = nullptr;
	UNeonCity* City = nullptr;
	UNeonHudModel* Hud = nullptr;
	UNeonInterface* Interface = nullptr;
	UNeonMissions* Missions = nullptr;
	UNeonPolice* Police = nullptr;

	TArray<FString> Tours;
	FString Tour;
	FString Folder;
	double MinutesPerTour = 5;
	FRandomStream Random;
	FNeonScript Script;
	std::coroutine_handle<> Waiting;
	bool bEnding = false;

	/** Ends walking, driving and waiting early: a scene begins, the next stage, the mission failed. */
	TFunction<bool()> Interrupt;
	bool IsInterrupted() const { return Interrupt && Interrupt(); }
	bool bForgiving = false;
	int32 MissionStage = -1;
	double StageSince = 0;
	double IdleSince = 0;
	int32 Scenes = 0;
	bool bWatchScenes = false;

	/** Real seconds since the start, also while the game is paused */
	double Clock = 0;
	double TourStart = 0;
	TArray<FString> Reasons;
	TArray<FString> FailedTours;
	int32 PassedTours = 0;
	int32 Warnings = 0;

	// Keys and view
	TSet<FKey> Wanted;
	TSet<FKey> Down;
	int32 LostKeys = 0;
	FVector2D MouseMove = FVector2D::ZeroVector;
	FRotator LastView = FRotator::ZeroRotator;
	/** Degrees per unit of mouse movement, learned while playing */
	FVector2D MouseDegrees = FVector2D(0.1, 0.1);
	FVector2D MouseSent = FVector2D::ZeroVector;
	float FrameSeconds = 1 / 60.0f;
	/** The side on which the bot walks around things, and until when */
	float AvoidSide = 1;
	double AvoidUntil = 0;

	/** Where the steering wheel should be by now, -1 to 1. The keys only move it slowly. */
	double Wheel = 0;
	int32 WheelKey = 0;
	/** The curve that a fully turned wheel gives, learned while driving */
	double FullCurve = 1 / 450.0;

	// What was on the screen before, to report changes
	FString LastObjective;
	FString LastTitle;
	FString LastPrompt;
	FString LastLine;
	FString LastNotice;
	int32 LastMenu = 0;
	int32 LastWanted = 0;
	bool bWasDriving = false;
	bool bHadFailed = false;
	double NextStatus = 0;
	double FlippedSince = -1;
	double FallingSince = -1;
	int32 Pictures = 0;

	// Frame times without the first seconds
	int32 Frames = 0;
	double FrameTotal = 0;
	double WorstFrame = 0;
	int32 SlowFrames = 0;
	double LastTickAt = 0;
	double StartMemoryGB = 0;
};

#endif
