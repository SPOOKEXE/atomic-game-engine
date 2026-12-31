#pragma once

// The frames a page may ask for: the newest ones whole, the slowest ones whole, and everything
// of the last ten minutes added up by call path.
//
// A frame is kept as rows of 24 bytes with the names set apart, because a program can make a
// quarter of a million spans a second. Both the newest frames and the paths have a bound, so
// the memory it takes has one too.

#include <engine/core/FrameGraph.hpp>

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::dashboard {
	// A name in the frame graph, and the system it works for.
	struct Site {
		std::string Name;
		core::ProfileCategory Category = core::ProfileCategory::Engine;
	};

	// Whose time a path is.
	enum class Lane : uint8_t { Frame, Gpu, Count };

	struct RecordedSpan {
		static constexpr uint32_t NO_PARENT = UINT32_MAX;
		// It was measured elsewhere, so it may lie beside its parent's other children.
		static constexpr uint32_t REPORTED = 1;
		// It ran beside its parent and is no part of it.
		static constexpr uint32_t CONCURRENT = 2;

		uint32_t Site = 0;
		uint32_t Parent = NO_PARENT;
		float Start = 0.0f;
		float Milliseconds = 0.0f;
		float Self = 0.0f;
		uint32_t Flags = 0;
	};

	// One frame of the graphics card.
	struct RecordedGpuFrame {
		uint64_t Id = 0;
		// How long the card was busy. Passes that ran at once count once.
		float Milliseconds = 0.0f;
		std::vector<RecordedSpan> Spans;
	};

	struct RecordedFrame {
		uint64_t Id = 0;
		// When it ended, on `Clock`.
		double Seconds = 0.0;
		float Milliseconds = 0.0f;
		float Idle = 0.0f;
		// Of `Idle`, how long the thread stood ready and had no core.
		float CoreWait = 0.0f;
		float Unmarked = 0.0f;
		uint32_t Dropped = 0;
		std::vector<RecordedSpan> Spans;
		// The newest one the card had finished by then, which is a few frames old. Several
		// frames share one when the renderer times only some.
		std::shared_ptr<const RecordedGpuFrame> Gpu;
		// Whether this is the first frame with that one.
		bool GpuIsNew = false;
	};

	// The figures of one frame, for a graph over many.
	struct FrameFigures {
		uint64_t Id = 0;
		float Milliseconds = 0.0f;
		float Idle = 0.0f;
		float CoreWait = 0.0f;
		// Negative when the card had finished none since the frame before.
		float Gpu = -1.0f;
	};

	// Frames added up by path.
	struct MergedNode {
		uint32_t Parent = RecordedSpan::NO_PARENT;
		uint32_t Site = 0;
		Lane Whose = Lane::Frame;
		double Total = 0.0;
		double Self = 0.0;
		double Longest = 0.0;
		uint64_t Calls = 0;
	};
	struct MergedTree {
		// Parents before children.
		std::vector<MergedNode> Nodes;
		double Seconds = 0.0;
		uint64_t Frames = 0;
		uint64_t GpuFrames = 0;
		double FrameMilliseconds = 0.0;
	};

	// What happened since the call before.
	struct FrameInterval {
		uint64_t Frames = 0;
		uint64_t GpuFrames = 0;
		float Median = 0.0f;
		float NinetyFifth = 0.0f;
		float Longest = 0.0f;
		// Means of a frame.
		//@{
		float Busy = 0.0f;
		float Idle = 0.0f;
		float CoreWait = 0.0f;
		float Unmarked = 0.0f;
		float Gpu = 0.0f;
		//@}
	};

	// Thread-safe. The writers are the threads that finish frames, the reader is the page's.
	class Recorder {
	  public:
		// Spans kept in whole frames, about 60 MiB of them.
		static constexpr size_t MAXIMUM_SPANS = 2'500'000;
		static constexpr size_t MAXIMUM_FRAMES = 36'000;
		static constexpr size_t MAXIMUM_WORST = 40;
		static constexpr size_t MAXIMUM_SITES = 16'384;
		static constexpr size_t MAXIMUM_PATHS = 16'384;
		static constexpr double BUCKET_SECONDS = 5.0;
		static constexpr double KEPT_SECONDS = 600.0;
		// What a name or a path is called once there is no room for more.
		static constexpr std::string_view OVERFLOW_NAME = "(names over the table)";

		Recorder();

		// A pass that drew nothing becomes part of the next frame that did.
		void Add(const core::AnalysedFrame &frame);
		void AddGpu(std::span<const core::FrameSpan> ranges);

		std::vector<FrameFigures> Newest(size_t count) const;
		// Null when it is no longer kept.
		std::shared_ptr<const RecordedFrame> Find(uint64_t id) const;
		// Slowest first.
		std::vector<std::shared_ptr<const RecordedFrame>> Worst() const;
		MergedTree Merge(double seconds, double now) const;
		// Sites by number. It only ever grows, so an index stays good.
		std::vector<Site> Sites() const;
		FrameInterval TakeInterval();
		void Clear();

	  private:
		struct Hash {
			using is_transparent = void;
			size_t operator()(std::string_view text) const {
				return std::hash<std::string_view>{}(text);
			}
		};
		struct Path {
			uint32_t Parent = RecordedSpan::NO_PARENT;
			uint32_t Site = 0;
			Lane Whose = Lane::Frame;
		};
		struct Cost {
			float Total = 0.0f;
			float Self = 0.0f;
			float Longest = 0.0f;
			uint32_t Calls = 0;
		};
		struct Bucket {
			double Start = 0.0;
			double End = 0.0;
			uint64_t Frames = 0;
			uint64_t GpuFrames = 0;
			double Milliseconds = 0.0;
			std::vector<Cost> Costs;
		};

		uint32_t SiteOf(std::string_view name, core::ProfileCategory category);
		uint32_t PathOf(uint32_t parent, uint32_t site, Lane whose);
		Bucket &BucketAt(double seconds);
		void AddCosts(Bucket &bucket, std::span<const RecordedSpan> spans, Lane whose);
		void Finish();

		mutable std::mutex Guard;
		std::vector<Site> Names;
		std::array<
			std::unordered_map<std::string, uint32_t, Hash, std::equal_to<>>,
			static_cast<size_t>(core::ProfileCategory::Count)>
			NamesByCategory;
		std::vector<Path> Paths;
		std::unordered_map<uint64_t, uint32_t> PathsByStep;
		std::vector<uint32_t> PathOfSpan;

		// The frame being put together, and what the card finished in the meantime.
		std::unique_ptr<RecordedFrame> Building;
		std::shared_ptr<const RecordedGpuFrame> LastGpu;
		bool GpuPending = false;

		std::deque<std::shared_ptr<const RecordedFrame>> Frames;
		size_t SpansKept = 0;
		std::vector<std::shared_ptr<const RecordedFrame>> Slowest;
		std::deque<Bucket> Buckets;
		uint64_t NextFrame = 1;
		uint64_t NextGpuFrame = 1;
		double LastSeconds = 0.0;

		std::vector<float> IntervalFrames;
		FrameInterval Interval;
	};
}
