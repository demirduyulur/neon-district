#pragma once

#include "CoreMinimal.h"
#include "NeonFrameStats.h"
#include "Subsystems/GameInstanceSubsystem.h"

#include "NeonFrameRecorder.generated.h"

struct FNeonFrame
{
	float FrameMs = 0;
	float GpuMs = 0;    // of the newest frame that the GPU has finished, so an earlier one. 0 if the engine doesn't know
	float MemoryGB = 0; // 0 if macOS doesn't say
};

/** Times every frame. It has its own clock because Shipping builds leave out the engine's statistics. */
UCLASS()
class UNeonFrameRecorder : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** Works all the time, for the overlay. */
	const FNeonFrameHistory& GetHistory() const { return History; }
	const FNeonFrame& GetLastFrame() const { return LastFrame; }

	/** Keeps every single frame, for the benchmark. */
	void StartRecording() { bRecording = true; }
	bool IsRecording() const { return bRecording; }
	TArray<FNeonFrame> StopRecording();

	static const TCHAR* GetBuildName();

private:
	void OnEndFrame();

	FNeonFrameHistory History;
	FNeonFrame LastFrame;
	TArray<FNeonFrame> Recording;
	double LastFrameEnd = 0;
	double NextMemoryCheck = 0;
	bool bRecording = false;
};
