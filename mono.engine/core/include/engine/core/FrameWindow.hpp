#pragma once

// The last ten frames, and what they cost: as they are, in the middle, near the
// top and at the worst.
//
// One frame says what is happening and not whether it is usual. The client's F5
// panel, Studio's frame graphs and a server's terminal all switch between the
// same four readings, and write the same report of all four, so the arithmetic
// and the file are here once.
//
// Nothing here is thread-safe. The graph keeps a window of its own behind a
// lock, for `FrameGraph::ReadRecent`.
//
// @tier L0 · shared
// @since v0.28

#include <engine/core/FrameGraph.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Metrics.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::core {
	struct DeltaSample;

	// Which of the retained frames' figures a reading shows.
	enum class FrameStatistic : uint8_t {
		Raw,	   // The newest frame, as it was.
		Median,	   // Half of the frames cost this or less.
		Ninetieth, // Nine of ten frames cost this or less.
		Maximum,   // The worst of them.
		Count,
	};

	// The short name shown in a panel and used as a heading in a report: `raw`,
	// `q50`, `q90` or `max`, and `?` for anything else.
	std::string_view GetFrameStatisticName(FrameStatistic statistic);

	// The statistic `by` places further on, past the end round to the start.
	FrameStatistic StepFrameStatistic(FrameStatistic statistic, int by);

	// Frames a window keeps.
	inline constexpr size_t FRAME_WINDOW_FRAMES = 10;

	// Picks one of up to `FRAME_WINDOW_FRAMES` readings, newest first.
	//
	// By nearest rank and never by interpolation, so the answer is a figure some
	// frame really had. A frame in which the thing did not run counts as zero, so
	// what runs in fewer than half of the frames costs nothing at the median.
	//
	// @return Zero for no readings.
	double PickReading(std::span<const double> newestFirst, FrameStatistic statistic);

	// One frame's figures, or those of a window.
	//
	// **Every figure is picked on its own**, so in anything but `Raw` a parent can
	// read less than its children together: they were at their worst in different
	// frames. A picture of such a tree has to widen the parents itself.
	struct FrameReading {
		FrameReading() = default;
		FrameReading(FrameReading &&) = default;
		FrameReading &operator=(FrameReading &&) = default;
		// The spans view names held here.
		FrameReading(const FrameReading &) = delete;
		FrameReading &operator=(const FrameReading &) = delete;

		// In open order, parents before children. `IdleMilliseconds` and the busy
		// rest of `Milliseconds` are each a reading of their own. A span starts as
		// far into its parent as it did in the newest frame it ran in, but never past
		// the parent's end.
		std::vector<FrameSpan> Spans;
		std::vector<FrameCount> Counts;
		float FrameMilliseconds = 0.0f;
		float BusyMilliseconds = 0.0f;
		float IdleMilliseconds = 0.0f;
		float UnmarkedMilliseconds = 0.0f;
		// Self time per category, waiting workers left out of `Idle`.
		std::array<float, static_cast<size_t>(ProfileCategory::Count)> Categories{};
		// Spans lost in the frames this was read from, and those of them that other
		// threads opened.
		size_t Dropped = 0;
		size_t OffThreadDropped = 0;
		// How many frames that was.
		uint32_t Frames = 0;

	  private:
		friend class FrameWindow;
		std::deque<std::string> Names;
	};

	// Keeps whole frames, tree and all, and reads one statistic out of them.
	class FrameWindow {
	  public:
		// Copies `frame` in, over the oldest once the window is full. One that drew
		// nothing is held back and becomes part of the next that did, where equal
		// spans add up.
		void Add(const AnalysedFrame &frame);

		// Spans are matched between frames by their path: the parent, then name,
		// category, kind, and which of the parent's equal children it is. One that
		// costs nothing by `statistic`, and did not run in the newest frame, is
		// left out.
		FrameReading Read(FrameStatistic statistic) const;

		size_t Frames() const {
			return Held;
		}
		void Clear() {
			Held = 0;
			Building.Clear();
		}

	  private:
		struct Row {
			FrameSpan Span;
			uint32_t NameAt = 0;
			uint32_t NameLength = 0;
		};
		struct CountRow {
			ProfileCategory Category = ProfileCategory::Engine;
			double Value = 0.0;
			uint32_t NameAt = 0;
			uint32_t NameLength = 0;
		};
		// Names are kept as places in `Text`, so a window can be copied.
		struct Frame {
			std::string Text;
			// Where the rows of each pass begin, whose parents are theirs alone.
			std::vector<size_t> Passes;
			std::vector<Row> Rows;
			std::vector<CountRow> Counts;
			float Milliseconds = 0.0f;
			float IdleMilliseconds = 0.0f;
			float UnmarkedMilliseconds = 0.0f;
			std::array<float, static_cast<size_t>(ProfileCategory::Count)> Categories{};
			size_t Dropped = 0;
			size_t OffThreadDropped = 0;

			// Empties it and keeps the buffers.
			void Clear();
		};
		// The frame `back` frames before the newest.
		const Frame &Back(size_t back) const {
			return Ring[(Next + FRAME_WINDOW_FRAMES - 1 - back) % FRAME_WINDOW_FRAMES];
		}

		std::array<Frame, FRAME_WINDOW_FRAMES> Ring;
		// The passes since the last drawn frame.
		Frame Building;
		size_t Next = 0;
		size_t Held = 0;
	};

	// One named figure of a frame that is not a span: a system's time or a counter.
	struct FrameRow {
		std::string Name;
		// Milliseconds when `IsTime`, otherwise a plain count.
		double Value = 0.0;
		// Writes that went into `Value`.
		uint32_t Samples = 1;
		bool IsTime = false;
	};

	// The same window for such rows. A name given twice in one frame is two rows.
	//
	// Filled every frame while a panel is open and read far less often, so a frame is
	// written into the memory of the one that falls out and nothing is allocated for it.
	class FrameRowWindow {
	  public:
		// Starts a frame, which `Put` then fills one row at a time.
		void Begin();
		// @param name Copied.
		void Put(std::string_view name, double value, uint32_t samples = 1, bool isTime = false);

		void Add(const std::vector<FrameRow> &rows);
		// One frame's drained counters.
		void Add(std::span<const Counter> counters);
		// The same for a program that never drains them: what each grew by since
		// the call before. The first call after a `Clear` adds no frame.
		void AddTotals(std::span<const Counter> totals);
		std::vector<FrameRow> Read(FrameStatistic statistic) const;
		void Clear() {
			Held = 0;
			Totals.clear();
			HasTotals = false;
		}

	  private:
		struct Row {
			double Value = 0.0;
			uint32_t Samples = 1;
			bool IsTime = false;
			uint32_t NameAt = 0;
			uint32_t NameLength = 0;
		};
		// Names are kept as places in `Text`, so a window can be copied.
		struct Frame {
			std::string Text;
			std::vector<Row> Rows;

			std::string_view NameOf(const Row &row) const {
				return std::string_view(Text).substr(row.NameAt, row.NameLength);
			}
		};
		// The frame `back` frames before the newest.
		const Frame &Back(size_t back) const {
			return Ring[(Next + FRAME_WINDOW_FRAMES - 1 - back) % FRAME_WINDOW_FRAMES];
		}
		void Put(const Counter &counter);

		std::array<Frame, FRAME_WINDOW_FRAMES> Ring;
		size_t Next = 0;
		size_t Held = 0;
		// What `AddTotals` was last given. A sink keeps the order its counters were first
		// used in, so one is nearly always at the place it was.
		std::vector<Counter> Totals;
		bool HasTotals = false;
	};

	// The renderer's own account of what it holds on the device.
	struct GpuHeapFigures {
		uint64_t LiveBytes = 0;
		uint64_t PeakBytes = 0;
		uint64_t AllocatedBytes = 0;
		uint64_t ReleasedBytes = 0;
		uint64_t BufferAllocations = 0;
		uint64_t TransferBufferAllocations = 0;
		uint64_t TextureAllocations = 0;
		uint64_t BufferBytes = 0;
		uint64_t TransferBufferBytes = 0;
		uint64_t TextureBytes = 0;
	};

	// One heap reading.
	struct HeapFigures {
		HeapTotals Totals;
		GpuHeapFigures Gpu;
		// Rows borrow their names from the profiler, which never frees them.
		std::vector<HeapTreeRow> Rows;
	};

	// The same window for the heap, over the last ten times it was sampled. It is
	// sampled once a second and not once a frame, so this covers ten seconds.
	class HeapWindow {
	  public:
		void Add(HeapFigures figures);
		HeapFigures Read(FrameStatistic statistic) const;
		size_t Samples() const {
			return Held.size();
		}
		void Clear() {
			Held.clear();
		}

	  private:
		// Newest first.
		std::deque<HeapFigures> Held;
	};

	// What goes into a report. A null part is left out of the file.
	struct FrameReport {
		// The program it is about, such as `client`.
		std::string_view Program;
		// What one frame of it is: `frame`, or `tick` for a server.
		std::string_view Unit = "frame";
		const FrameWindow *Frames = nullptr;
		// Device frames, where the program records them.
		const FrameWindow *Gpu = nullptr;
		const FrameRowWindow *Systems = nullptr;
		const FrameRowWindow *Counters = nullptr;
		const HeapWindow *Heap = nullptr;
		// What the update profiler counted since it was switched on. It has one section
		// of its own, because its figures are not those of the ten frames.
		const DeltaSample *Deltas = nullptr;
	};

	// The report as Markdown: one section for each statistic, and in each the
	// totals, every span, the categories, systems, counters and the heap.
	std::string FormatFrameReport(const FrameReport &report);

	// Writes it, making the folder when it is not there.
	//
	// @param failure Why not, when it returns false.
	bool WriteFrameReport(const std::filesystem::path &path, const FrameReport &report, std::string &failure);

	// Writes the update profiler's sample to a file of its own, making the folder when
	// it is not there: as JSON when the path ends in `.json`, otherwise as Markdown.
	//
	// @param program The program it is about, such as `client`.
	// @param unit What one frame of it is: `frame`, or `tick` for a server.
	// @param failure Why not, when it returns false.
	bool WriteDeltaReport(
		const std::filesystem::path &path,
		const DeltaSample &sample,
		std::string_view program,
		std::string_view unit,
		std::string &failure
	);

	// A name for a new report in `directory`, by local time, that no file has yet.
	std::filesystem::path NextFrameReportPath(
		const std::filesystem::path &directory,
		std::string_view program,
		std::chrono::system_clock::time_point now
	);
}
