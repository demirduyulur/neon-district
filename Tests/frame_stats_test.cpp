// Checks the frame-time maths without the engine. Run with: bash Tests/run.sh
#include "../Source/NeonDistrict/NeonFrameStats.h"

#include <cmath>
#include <cstdio>
#include <vector>

static int Failures = 0;

static void Expect(const char* What, double Got, double Want)
{
	// Written this way round so that a NaN fails too.
	if (!(std::fabs(Got - Want) <= 0.001))
	{
		std::printf("FAIL  %s: got %.3f, want %.3f\n", What, Got, Want);
		++Failures;
	}
}

static FNeonFrameStats StatsOf(std::vector<float> FrameMs)
{
	return GetNeonFrameStats(FrameMs.data(), static_cast<int>(FrameMs.size()));
}

static std::vector<float> FramesOf(int Count, float Ms, std::vector<float> Extra)
{
	std::vector<float> Frames(Count, Ms);
	Frames.insert(Frames.begin() + Count / 2, Extra.begin(), Extra.end());
	return Frames;
}

int main()
{
	// Two frames in 40 ms are 50 fps. Averaging 100 fps and 33 fps would claim 67.
	Expect("average fps is frames divided by time", StatsOf({10, 30}).AverageFps, 50);

	// The slowest 2 of 200 frames took 20 and 30 ms: 25 ms on average, so 40 fps.
	Expect("1% low averages the slowest 1% of frames", StatsOf(FramesOf(198, 10, {30, 20})).LowFps, 40);
	Expect("1% low of a short run is its slowest frame", StatsOf({10, 10, 50}).LowFps, 20);
	// 1% of 250 is 2.5 frames, which counts as 3: (20 + 30 + 40) / 3 = 30 ms.
	Expect("a part of a frame counts as a whole one", StatsOf(FramesOf(247, 10, {40, 20, 30})).LowFps, 1000.0 / 30);

	Expect("worst frame", StatsOf(FramesOf(990, 10, {41, 20, 42, 30, 25, 22, 21, 23, 24, 26})).WorstMs, 42);

	// Most frames at 16.7 ms means the screen sets the pace, however slow the others are.
	Expect("median frame time", StatsOf(FramesOf(60, 16.7f, std::vector<float>(40, 45))).MedianMs, 16.7);
	Expect("median of a fast majority", StatsOf(FramesOf(60, 45, std::vector<float>(70, 5))).MedianMs, 5);

	Expect("no frames: average", StatsOf({}).AverageFps, 0);
	Expect("no frames: 1% low", StatsOf({}).LowFps, 0);
	Expect("no frames: worst", StatsOf({}).WorstMs, 0);
	Expect("no frames: median", StatsOf({}).MedianMs, 0);

	FNeonFrameHistory History;
	History.Add(20);
	History.Add(30);
	Expect("history counts only the frames it has seen", History.GetStats().AverageFps, 40);
	for (int i = 0; i < FNeonFrameHistory::Size; ++i)
	{
		History.Add(10);
	}
	Expect("history forgets old frames", History.GetStats().WorstMs, 10);

	std::printf(Failures ? "%d failed\n" : "frame statistics: all passed\n", Failures);
	return Failures ? 1 : 0;
}
