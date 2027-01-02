#pragma once

// What processing content cost: one sample for each piece of work done on an
// asset, kept for the last few minutes.
//
// The cook, an import, the origin and the GPU image graph record here. Studio's
// Content Processing panel, the origin's dashboard and `/work` read it. Always
// on, bounded in memory, and one lock for each piece, so a piece is a file or a
// stage of one and never a row or a pixel.
//
// @tier L8 · shared

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::assets {

	// What was being done to an asset. The text of `Describe` is what crosses a
	// wire, never the number.
	//
	// @since v0.28
	enum class WorkStage : uint8_t {
		// A name this build does not know, from a newer origin.
		Unknown,
		// Read and hashed to see whether an older cook still answers.
		Check,
		// A cook's own work outside the stages below.
		Cook,
		Decode,
		// Capping a picture's size and building its mip chain.
		Mips,
		// Block compression on the processor.
		Encode,
		// Welding, ordering and packing a mesh.
		Mesh,
		// Generating a mesh's coarser levels.
		Levels,
		// Evaluating an image graph on the processor.
		Graph,
		// Evaluating an image graph on the GPU.
		GpuGraph,
		// Writing a cooked file and its cache entry.
		Store,
		// Copying a chosen file into the project.
		Copy,
		// Reading content back for the running program or for an answer.
		Load,
		// Cutting a file into chunks and addressing them.
		Hash,
		// Training the origin's compression dictionary.
		Train,
		// Compressing a delivery group.
		Compress,
		// Answering a request with a group.
		Serve,
	};

	// How many there are, for a loop over all of them.
	inline constexpr size_t WORK_STAGE_COUNT = 17;

	// A stage's stable text.
	const char *Describe(WorkStage stage);

	// The stage a text names, or `Unknown`.
	WorkStage WorkStageOf(std::string_view text);

	// One finished piece of work. Times are the recording process's
	// `core::Clock::Nanoseconds`.
	//
	// @since v0.28
	struct WorkSample {
		// Rises by at least one for each thing the log takes. The log sets it.
		uint64_t Sequence = 0;
		std::string Asset;
		WorkStage Stage = WorkStage::Unknown;
		uint64_t StartNanoseconds = 0;
		uint64_t EndNanoseconds = 0;
		// Processor time of the threads that did it, without what a piece inside
		// it reported for itself.
		uint64_t CpuNanoseconds = 0;
		// Time between two GPU timestamps, or zero when no GPU pass did it.
		uint64_t GpuNanoseconds = 0;
		uint64_t BytesIn = 0;
		uint64_t BytesOut = 0;
	};

	// How much memory the whole process had resident at one moment. No allocator
	// says what one asset held, so nothing here is by asset.
	//
	// @since v0.28
	struct WorkMemory {
		uint64_t Sequence = 0;
		uint64_t AtNanoseconds = 0;
		uint64_t Bytes = 0;
	};

	// A piece that has started and not finished. What it costs is not known yet.
	//
	// @since v0.28
	struct OpenWork {
		std::string Asset;
		WorkStage Stage = WorkStage::Unknown;
		uint64_t StartNanoseconds = 0;
	};

	// What a reader has not seen yet, and what is true now.
	//
	// @since v0.28
	struct WorkPage {
		// Differs between two logs, so a reader notices a restarted process.
		uint64_t Run = 0;
		uint64_t NowNanoseconds = 0;
		// Samples that ended at or before this were dropped before this reader saw
		// them, or never taken. Zero when it has missed nothing since its last read.
		uint64_t CompleteFrom = 0;
		// Where the next read continues.
		uint64_t Next = 0;
		// Whether more was waiting than this page holds.
		bool More = false;
		std::vector<WorkSample> Samples;
		std::vector<WorkMemory> Memory;
		std::vector<OpenWork> Open;
	};

	// The bounded record.
	//
	// @threadsafe
	// @since v0.28
	class WorkLog {
	  public:
		static constexpr size_t SAMPLES = 16384;
		static constexpr size_t READINGS = 2400;
		static constexpr size_t OPEN = 64;
		// A longer name is cut, because a published name is a stranger's text.
		static constexpr size_t NAME_BYTES = 160;
		// The least time between two memory readings.
		static constexpr uint64_t READING_NANOSECONDS = 250'000'000;

		// @param capacity How many samples are kept before the oldest goes.
		explicit WorkLog(size_t capacity = SAMPLES);
		WorkLog(const WorkLog &) = delete;
		WorkLog &operator=(const WorkLog &) = delete;

		// The one every recorder in this process uses.
		static WorkLog &Process();

		// Takes a finished piece, and a memory reading if one is due.
		void Record(WorkSample sample);

		// Takes a memory reading if one is due. A reader calls it, so the memory
		// line goes on while nothing is processed.
		void ReadMemory();

		// Copies what came after a cursor, oldest first.
		//
		// @param after   `WorkPage::Next` of the read before, or zero.
		// @param maximum The most samples and readings together.
		WorkPage Read(uint64_t after, size_t maximum = SIZE_MAX) const;

		// Copies what ended in the last stretch of time, for a reader that keeps
		// nothing itself.
		WorkPage ReadLast(uint64_t nanoseconds) const;

	  private:
		friend class WorkScope;
		static constexpr size_t NOWHERE = SIZE_MAX;

		// Names a piece as running. `NOWHERE` when the table is full.
		size_t Open(std::string_view asset, WorkStage stage, uint64_t start);
		void Close(size_t slot);
		void Remember(uint64_t now);
		// The page without its samples and readings. The caller holds the lock.
		WorkPage Header() const;

		struct Slot : OpenWork {
			bool Taken = false;
		};

		mutable std::mutex Guard;
		const size_t Capacity;
		uint64_t Run = 0;
		uint64_t Last = 0;
		uint64_t CompleteFrom = 0;
		// The newest sample that was written over.
		uint64_t LastDropped = 0;
		uint64_t NextReading = 0;
		// Rings: once full, the oldest is at the head and is written over.
		std::vector<WorkSample> Samples;
		size_t SampleHead = 0;
		std::vector<WorkMemory> Readings;
		size_t ReadingHead = 0;
		std::vector<Slot> Running;
	};

	// Records the piece of work done while it lives. Scopes nest on one thread,
	// and an inner one's processor time is not counted again by the outer one.
	//
	// Made and destroyed on one thread, so never held across `co_await`.
	//
	// @since v0.28
	class WorkScope {
	  public:
		WorkScope(std::string_view asset, WorkStage stage, WorkLog &log = WorkLog::Process());
		~WorkScope();
		WorkScope(const WorkScope &) = delete;
		WorkScope &operator=(const WorkScope &) = delete;

		// Bytes read and written. Only the outermost piece counts them, so that an
		// asset's stages add up to what went in and came out once.
		//@{
		void In(uint64_t bytes) {
			Sample.BytesIn += bytes;
		}
		void Out(uint64_t bytes) {
			Sample.BytesOut += bytes;
		}
		//@}

		// Says that the work turned out to be something else, as a check that
		// found nothing to reuse becomes a cook.
		void Become(WorkStage stage);

		// Records nothing, as for a request that was refused.
		void Drop() {
			Dropped = true;
		}

	  private:
		WorkLog &Log;
		WorkScope *const Parent;
		WorkSample Sample;
		size_t Slot;
		uint64_t CpuStart = 0;
		uint64_t InsideNanoseconds = 0;
		bool Dropped = false;
	};

	// A stretch of the recording clock, without its end.
	//
	// @since v0.28
	struct WorkSpan {
		uint64_t From = 0;
		uint64_t To = 0;
	};

	// How much of a piece falls into a span, from 0 to 1. A piece's cost is taken
	// as spread evenly between its start and its end.
	double ShareWithin(const WorkSample &sample, WorkSpan span);

	// What a span cost, for one asset at one stage.
	//
	// @since v0.28
	struct WorkStageCost {
		WorkStage Stage = WorkStage::Unknown;
		uint32_t Pieces = 0;
		// Inside the span.
		double CpuNanoseconds = 0;
		double GpuNanoseconds = 0;
		// Of every piece that touches the span, from its start to its end.
		double WholeCpuNanoseconds = 0;
		double WholeGpuNanoseconds = 0;
		uint64_t BytesIn = 0;
		uint64_t BytesOut = 0;

		void Add(const WorkStageCost &other);
	};

	// What a span cost, for one asset.
	//
	// @since v0.28
	struct WorkAssetCost {
		std::string Asset;
		WorkStageCost Total;
		std::vector<WorkStageCost> Stages;
	};

	// What a span cost. Assets and stages are sorted by what they cost inside it,
	// the dearest first.
	//
	// @since v0.28
	struct WorkBreakdown {
		WorkStageCost Total;
		std::vector<WorkAssetCost> Assets;
	};

	// Adds up what a span cost for each asset.
	WorkBreakdown BreakDown(std::span<const WorkSample> samples, WorkSpan span);
}
