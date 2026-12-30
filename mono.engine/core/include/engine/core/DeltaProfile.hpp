#pragma once

// Counts the updates of each frame, by the place that made them.
//
// `FrameGraph` says how long work took. This says that it ran at all, how much it
// looked at and how much of that was new. It exists to find what is done again in
// every frame although nothing changed, a scan of thousands of rows for the three
// that moved, and a job done once per world where one batch would do.
//
// A place marks itself where the work starts, after every test that could have
// skipped it:
//
//     if (!terrain.Moved()) return;
//     ENGINE_DELTA_ROWS("render.terrain.chunks", chunks.size(), rebuilt);
//
// **The name is a path with dots**, module first. Readers add places up along it,
// so `render` holds `render.terrain`, which holds `render.terrain.chunks`. It names a
// place in the code and never an instance: the table is bounded and keeps its rows.
//
// **Off, a mark costs one relaxed load** and its arguments are not evaluated. On, it
// adds to counters without a lock, so workers may mark too. Pass numbers the code has
// already. Where the count itself costs time, ask `DeltaProfile::IsEnabled` first.
//
// Read to report, never to decide: the rule of `Metrics` holds here too.
//
// @tier L0 · shared
// @since v0.28

#include <engine/core/FrameWindow.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace engine::core {
	// What one place did, in one frame or over many.
	struct DeltaCount {
		// Times the place ran.
		uint64_t Hits = 0;
		// Rows it looked at: entities, chunks, bytes, whatever it works on.
		uint64_t Visited = 0;
		// Rows that turned out new. The rest was looked at for nothing.
		uint64_t Changed = 0;

		DeltaCount &operator+=(const DeltaCount &other) {
			Hits += other.Hits;
			Visited += other.Visited;
			Changed += other.Changed;
			return *this;
		}
		bool operator==(const DeltaCount &) const = default;
	};

	// Why a place is worth a look.
	enum class DeltaVerdict : uint8_t {
		None,
		// Keeps running and hardly ever finds anything new.
		Unchanged,
		// Looks at many rows for the few that changed.
		Scan,
		// Runs many times a frame, over a few rows each time.
		Split,
		// Keeps running and does not say how much was new.
		Always,
		Count,
	};

	// The stable name of a verdict, such as `unchanged`, and `?` for `Count`.
	std::string_view GetDeltaVerdictName(DeltaVerdict verdict);
	// One sentence on what it means and what to do about it. Empty for `None`.
	std::string_view DescribeDeltaVerdict(DeltaVerdict verdict);

	// One place and its figures.
	struct DeltaSource {
		// Points into storage that lives for the process.
		std::string_view Name;
		// The frame, or the statistic of the last ten, that was asked for.
		DeltaCount Shown;
		// Sums over `DeltaSample::ClosedFrames`.
		DeltaCount Total;
		// Closed frames in a row, ending with the newest, in which it ran.
		uint32_t Streak = 0;
		// The most closed frames in a row in which it did not run, those before its first
		// and after its last included. A tick of a world leaves some between its own.
		uint32_t LongestGap = 0;
		// Closed frames in which it ran.
		uint64_t ActiveFrames = 0;
		// Closed frames in which something was new to it.
		uint64_t ChangedFrames = 0;
		// Whether it says how many rows it looked at.
		bool HasRows = false;
	};

	// Judges a place by its figures since the last reset. Only one that keeps running is
	// suspect: what runs now and then answers a change, whatever it looks at.
	//
	// @param closedFrames The frames they cover. Too few of them give `None`.
	DeltaVerdict JudgeDelta(const DeltaSource &source, uint64_t closedFrames);

	// A copy of the profiler's state, for a panel or a report.
	struct DeltaSample {
		// Every place that ran since the last reset, by name.
		std::vector<DeltaSource> Sources;
		// Everything together in each kept frame, oldest first.
		std::vector<DeltaCount> Frames;
		// Frames closed since the last reset.
		uint64_t ClosedFrames = 0;
	};

	// Which figures `DeltaSource::Shown` holds.
	struct DeltaView {
		// `Raw` is one frame. The rest are picked from the last ten, each on its own.
		FrameStatistic Statistic = FrameStatistic::Raw;
		// With `Raw`, how many frames before the newest. A frame no longer kept reads zero.
		size_t FramesBack = 0;
	};

	// Process-wide update counters. Every member is thread-safe.
	class DeltaProfile {
	  public:
		static constexpr size_t MAXIMUM_SOURCES = 1024;
		static constexpr size_t NAME_BYTES = 96;
		// Frames kept one by one.
		static constexpr size_t HISTORY = 240;
		// Where the names past the table end up.
		static constexpr std::string_view OVERFLOW_NAME = "(names over the table)";

		// Turns counting on or off. Turning it on starts from nothing.
		static void SetEnabled(bool enabled);
		static bool IsEnabled() {
			return Enabled.load(std::memory_order_relaxed);
		}

		// Marks one update under a name known only at run time, joined as
		// `group.name`. It looks the name up under a lock, so a fixed name uses the
		// macros. Ignored while off.
		static void Record(std::string_view group, std::string_view name);
		static void Record(std::string_view group, std::string_view name, uint64_t visited, uint64_t changed);

		// Closes the open frame. The program calls it once for each frame it drew, or
		// for each tick of a server. Ignored while off.
		static void EndFrame();

		// Copies the state into `into` and reuses its storage.
		static void Read(DeltaSample &into, const DeltaView &view = {});

		// Forgets every count. Names stay.
		static void Reset();

		// One marked place in the code, which remembers its row. Made by the macros.
		class Site {
		  public:
			// @param name A literal.
			explicit constexpr Site(std::string_view name) : Name(name) {}
			Site(const Site &) = delete;
			Site &operator=(const Site &) = delete;

			void Hit();
			void Hit(uint64_t visited, uint64_t changed);

		  private:
			uint32_t Resolve();

			std::string_view Name;
			// One more than the row, and zero before the first hit.
			std::atomic<uint32_t> Row{0};
		};

	  private:
		static inline constinit std::atomic<bool> Enabled{false};
	};

	// One line of the tree that dots in the names make.
	struct DeltaNode {
		// The whole path, and the part after its last dot.
		std::string Path;
		std::string Label;
		uint32_t Depth = 0;
		// Index of the node above, or `NO_PARENT`. Parents come first.
		uint32_t Parent = 0;
		// Whether a place has exactly this path, and its verdict then.
		bool IsSource = false;
		DeltaVerdict Verdict = DeltaVerdict::None;
		// The place's own figures.
		DeltaCount Own;
		// Those and everything below.
		DeltaCount Shown;
		DeltaCount Total;
		// Places below, or this one, with a verdict.
		uint32_t Suspects = 0;
		// The largest share of frames that this place or one below ran in, 0 to 1.
		float ActiveShare = 0.0f;

		static constexpr uint32_t NO_PARENT = UINT32_MAX;
	};

	// Arranges a sample as a tree, siblings by name.
	std::vector<DeltaNode> BuildDeltaTree(const DeltaSample &sample);

	// One place with what the profiler makes of it.
	struct DeltaRank {
		// Points into the sample that was ranked.
		const DeltaSource *Source = nullptr;
		DeltaVerdict Verdict = DeltaVerdict::None;
	};

	// Every place of a sample in the order to read them: the suspects first, by how much
	// they did for nothing in a frame, and then the rest by how much they did.
	std::vector<DeltaRank> RankDeltas(const DeltaSample &sample);

	// The sample as JSON, its places in the order of `RankDeltas`. A place that does not
	// count rows has null for `visited` and `changed`.
	//
	// @param unit What one frame is: `frame`, or `tick` for a server.
	std::string FormatDeltaJson(const DeltaSample &sample, std::string_view unit = "frame");

	// The sample as Markdown: the suspects, worst first, and then the whole tree
	// with its figures per frame.
	//
	// @param unit What one frame is: `frame`, or `tick` for a server.
	std::string FormatDeltaReport(const DeltaSample &sample, std::string_view unit = "frame");
}

// Marks that the update below ran. Use it where there are no rows to count.
//
// @param name A literal path with dots, such as `"scene.sunlight.bake"`.
#define ENGINE_DELTA(name)                                                                                   \
	do {                                                                                                     \
		if (::engine::core::DeltaProfile::IsEnabled()) {                                                     \
			static constinit ::engine::core::DeltaProfile::Site engineDeltaSite{name};                       \
			engineDeltaSite.Hit();                                                                           \
		}                                                                                                    \
	} while (false)

// Marks an update and how much of what it looked at was new. The two counts are not
// evaluated while the profiler is off.
//
// @param name    A literal path with dots.
// @param visited Rows it looked at.
// @param changed Rows of those that were new.
#define ENGINE_DELTA_ROWS(name, visited, changed)                                                            \
	do {                                                                                                     \
		if (::engine::core::DeltaProfile::IsEnabled()) {                                                     \
			static constinit ::engine::core::DeltaProfile::Site engineDeltaSite{name};                       \
			engineDeltaSite.Hit(static_cast<uint64_t>(visited), static_cast<uint64_t>(changed));             \
		}                                                                                                    \
	} while (false)
