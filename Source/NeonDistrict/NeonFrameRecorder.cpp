#include "NeonFrameRecorder.h"

#include "DynamicRHI.h"
#include "HAL/PlatformTime.h"
#include "Misc/CoreDelegates.h"

#if PLATFORM_MAC
#include <mach/mach.h>
#else
#include "HAL/PlatformMemory.h"
#endif

// The game's memory as Activity Monitor shows it. On Apple silicon that includes what the GPU uses, on Windows it doesn't.
static float ReadMemoryGB()
{
#if PLATFORM_MAC
	task_vm_info_data_t Info;
	mach_msg_type_number_t Count = TASK_VM_INFO_COUNT;
	if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&Info), &Count) != KERN_SUCCESS)
	{
		return 0;
	}
	return static_cast<float>(Info.phys_footprint / 1073741824.0);
#else
	return static_cast<float>(FPlatformMemory::GetStats().UsedPhysical / 1073741824.0);
#endif
}

void UNeonFrameRecorder::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	FCoreDelegates::OnEndFrame.AddUObject(this, &UNeonFrameRecorder::OnEndFrame);
}

void UNeonFrameRecorder::Deinitialize()
{
	FCoreDelegates::OnEndFrame.RemoveAll(this);
	Super::Deinitialize();
}

TArray<FNeonFrame> UNeonFrameRecorder::StopRecording()
{
	bRecording = false;
	return MoveTemp(Recording);
}

const TCHAR* UNeonFrameRecorder::GetBuildName()
{
#if UE_BUILD_SHIPPING
	return TEXT("Shipping");
#elif UE_BUILD_TEST
	return TEXT("Test");
#else
	return TEXT("Development");
#endif
}

void UNeonFrameRecorder::OnEndFrame()
{
	const double Now = FPlatformTime::Seconds();
	if (LastFrameEnd > 0)
	{
		LastFrame.FrameMs = static_cast<float>((Now - LastFrameEnd) * 1000);
		LastFrame.GpuMs = FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles(0));
		if (Now >= NextMemoryCheck)
		{
			LastFrame.MemoryGB = ReadMemoryGB();
			NextMemoryCheck = Now + 0.25;
		}

		History.Add(LastFrame.FrameMs);
		if (bRecording)
		{
			Recording.Add(LastFrame);
		}
	}
	LastFrameEnd = Now;
}
