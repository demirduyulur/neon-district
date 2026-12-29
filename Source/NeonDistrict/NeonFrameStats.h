// Frame-time maths. No engine types in here, so Tests/run.sh can check it without Unreal.
#pragma once

#include <algorithm>

struct FNeonFrameStats
{
	double AverageFps = 0;
	double LowFps = 0; // 1% low: the average of the slowest 1% of frames, as fps
	double WorstMs = 0;
	double MedianMs = 0;
};

// Changes the order of FrameMs.
inline FNeonFrameStats GetNeonFrameStats(float* FrameMs, int Count)
{
	FNeonFrameStats Stats;
	if (Count <= 0)
	{
		return Stats;
	}

	double TotalMs = 0;
	for (int i = 0; i < Count; ++i)
	{
		TotalMs += FrameMs[i];
	}

	const int SlowCount = (Count + 99) / 100;
	float* const Slowest = FrameMs + (Count - SlowCount);
	std::nth_element(FrameMs, Slowest, FrameMs + Count);
	double SlowMs = 0;
	for (int i = 0; i < SlowCount; ++i)
	{
		SlowMs += Slowest[i];
		Stats.WorstMs = std::max(Stats.WorstMs, static_cast<double>(Slowest[i]));
	}

	float* const Middle = FrameMs + (Count - 1) / 2;
	std::nth_element(FrameMs, Middle, FrameMs + Count);
	Stats.MedianMs = *Middle;

	Stats.AverageFps = 1000 * Count / TotalMs;
	Stats.LowFps = 1000 * SlowCount / SlowMs;
	return Stats;
}

// The most recent frames, for the overlay.
class FNeonFrameHistory
{
public:
	static constexpr int Size = 1000;

	void Add(float FrameMs)
	{
		Frames[Next] = FrameMs;
		Next = (Next + 1) % Size;
		Count = std::min(Count + 1, Size);
	}

	FNeonFrameStats GetStats() const
	{
		float Copy[Size];
		std::copy(Frames, Frames + Count, Copy);
		return GetNeonFrameStats(Copy, Count);
	}

private:
	float Frames[Size] = {};
	int Next = 0;
	int Count = 0;
};
