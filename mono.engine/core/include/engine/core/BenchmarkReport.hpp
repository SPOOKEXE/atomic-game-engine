#pragma once

// What one benchmark run did, as a JSON file that `just bench` reads.
//
// It adds no instrument of its own. The frame graph, the heap profiler, the GPU
// traffic table and the metric counters keep running totals, so a run reads them
// once where the measured minute begins and once where it ends, and this writes
// the difference. Only times are collected a frame at a time.
// @tier L0 · shared

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/GpuTraffic.hpp>
#include <engine/core/HeapProfile.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::core {
	// One more number a program adds to its report.
	struct BenchmarkMetric {
		// Stable JSON key: lowercase letters, digits and underscores only.
		std::string_view Name;
		// Finite nonnegative measurement.
		double Value = 0.0;
	};

	// The running totals of every instrument at one moment.
	//
	// @since v0.28
	struct BenchmarkState {
		// One heap tag, by its path from the root.
		struct HeapTag {
			std::string Path;
			int64_t LiveBytes = 0;
			uint64_t TotalBytes = 0;
			uint64_t TotalBlocks = 0;
		};
		// One metric counter, by name.
		struct Total {
			std::string Name;
			double Value = 0.0;
		};

		HeapTotals Heap;
		std::vector<HeapTag> Tags;
		// Tags whose live bytes climbed, when the heap was sampled.
		std::vector<HeapGrowth> Growth;
		std::vector<Total> Counters;
		GpuTrafficSample Traffic;
		// What the update profiler holds, when it is on. A run reports the one it began
		// with, see `BenchmarkSchedule::CountsUpdates`.
		DeltaSample Updates;

		// Reads the process as it is now. The heap totals are read on the side of
		// the measured time, so what this allocates is not in the result.
		//
		// @param beginning Whether the measured time follows this read.
		// @param growthSeconds How far back the growth fit looks. Zero leaves it out.
		static BenchmarkState Read(bool beginning, double growthSeconds = 0.0);
	};

	// What the program knows about its run and the instruments do not.
	//
	// @since v0.28
	struct BenchmarkRun {
		// `client` or `server`.
		std::string_view Program;
		// Seconds left out before the measured time began.
		double WarmupSeconds = 0.0;
		double DurationSeconds = 0.0;
		// A run shorter than this is refused.
		double RequiredSeconds = 0.0;
		// Number of the first drawn frame that was measured, as `--frame-timings`
		// numbers them.
		int64_t FirstFrame = 0;
		// Work over the whole run, written as it is.
		std::span<const BenchmarkMetric> Totals = {};
		// Levels at the end of the run, such as live bytes.
		std::span<const BenchmarkMetric> Levels = {};
	};

	// When a run is measured: once the other program is there, if it waits for
	// one, and a fixed warm-up after that. The warm-up is fixed so that two builds
	// measure the same stretch of a scene, however long each took to load.
	//
	// @since v0.28
	class BenchmarkSchedule {
	  public:
		enum class Phase : uint8_t {
			Waiting,
			Warming,
			Measuring,
			// The peer never came or left again.
			Failed,
		};

		// Seconds a run waits for the other program.
		static constexpr double LONGEST_WAIT_SECONDS = 60.0;

		explicit BenchmarkSchedule(double warmupSeconds) : Warmup(warmupSeconds) {}

		// Moves on to `now`. Call it once a turn.
		//
		// @param now Seconds on any clock that does not go back, from zero at the
		//            start of the run.
		// @param ready Whether the other program is there. True without one.
		Phase Advance(double now, bool ready);
		// Whether the update profiler should run now: in the second half of the warm-up.
		// It costs about a microsecond for each system that runs, which would show in the
		// times of the measured part and in no older build.
		bool CountsUpdates() const {
			return State == Phase::Warming && Now - ReadyAt >= Warmup / 2.0;
		}
		// Seconds measured up to the last `Advance`, zero before measuring.
		double Measured() const {
			return Now - MeasuredFrom;
		}

	  private:
		double Warmup;
		double Now = 0.0;
		double ReadyAt = 0.0;
		double MeasuredFrom = 0.0;
		Phase State = Phase::Waiting;
	};

	// Collects the times of a run and writes the report.
	class BenchmarkReport {
	  public:
		// Room for a minute at 240 frames a second. A longer run grows it.
		static constexpr size_t EXPECTED_FRAMES = 60 * 240;
		// Labels, heap tags and update places listed one by one, largest first.
		static constexpr size_t LISTED = 16;

		// Makes the room for the times, so that keeping them does not show as the
		// program's own allocation. Do it before `BenchmarkState::Read`.
		BenchmarkReport();
		// Forgets what was added and starts from these totals.
		void Begin(BenchmarkState initial);

		// Adds one published turn of the program's loop to the open frame. A
		// client turns its loop many times for one drawn frame.
		void AddTurn(
			std::span<const FrameSpan> spans, double milliseconds, size_t dropped, size_t offThreadDropped = 0
		);
		// Closes the open frame: a client calls it for a drawn frame, a server
		// for a tick. Per-frame figures are divided by these and not by turns.
		void EndFrame();

		// Closed frames.
		uint64_t FrameCount() const;

		// Writes schema 2, or nothing when the run is incomplete, a number is not
		// finite or the allocator hooks are not compiled in.
		bool Write(
			const std::filesystem::path &path,
			const BenchmarkRun &run,
			const BenchmarkState &final,
			bool heapCompiled
		) const;

	  private:
		// Self time by category, and last the wall time of the whole frame.
		static constexpr size_t SERIES = static_cast<size_t>(ProfileCategory::Count) + 1;

		BenchmarkState Initial;
		uint64_t Turns = 0;
		uint64_t Dropped = 0;
		uint64_t OffThreadDropped = 0;
		std::array<double, SERIES> Open{};
		bool OpenHasTurns = false;
		std::vector<std::array<float, SERIES>> Frames;
		bool Valid = true;
	};
}
