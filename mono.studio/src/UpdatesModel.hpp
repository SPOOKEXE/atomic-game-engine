#pragma once

// What the Updates panel shows, worked out from `core::DeltaProfile` before
// anything is drawn: which frame, the bars of the chart and the lines of the table.
//
// It is rebuilt when a frame closed or a choice changed, and not when the panel
// merely draws again.
//
// @tier L13 · client

#include <engine/core/DeltaProfile.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <studio/BreakpointView.hpp>
#include <vector>

namespace studio {

	// What the width of a bar stands for.
	enum class UpdatesMeasure : uint8_t {
		Calls,
		// Rows looked at.
		Rows,
		// Rows looked at that were not new.
		Wasted,
		Count,
	};

	// The name shown for it: `calls`, `rows`, `wasted rows`, and `?` for `Count`.
	const char *GetUpdatesMeasureName(UpdatesMeasure measure);

	uint64_t MeasureUpdates(const engine::core::DeltaCount &count, UpdatesMeasure measure);

	// The column the table is ordered by.
	enum class UpdatesOrder : uint8_t { Place, Calls, Rows, New, NewShare, RanIn, Streak, Verdict };

	// What the person chose. A change of any of it rebuilds the model.
	struct UpdatesChoices {
		engine::core::FrameStatistic Statistic = engine::core::FrameStatistic::Raw;
		UpdatesMeasure Measure = UpdatesMeasure::Calls;
		// Part of a path, in any case. Empty keeps everything.
		std::string Filter;
		bool SuspectsOnly = false;
		// The path the chart is filled with. Empty is the whole frame.
		std::string Zoom;
		// By place gives the tree, and by a figure the places alone.
		UpdatesOrder Order = UpdatesOrder::Place;
		bool Ascending = true;

		bool operator==(const UpdatesChoices &) const = default;
	};

	// One line's figures, for the table and the hint of a bar.
	struct UpdatesFigures {
		engine::core::DeltaCount Count;
		// Whether anything in it says how many rows it looked at.
		bool HasRows = false;
		// Share of the frames since the reset in which it ran, 0 to 1. For a node with
		// others below it this and the streak are the largest of them all.
		float RanIn = 0.0f;
		uint32_t Streak = 0;
		engine::core::DeltaVerdict Verdict = engine::core::DeltaVerdict::None;

		// New rows among those looked at, 0 to 1, or -1 where there were none.
		float NewShare() const;
	};

	// Every frame the profiler keeps, copied out of it.
	//
	// The profiler goes on counting while the panel is paused and has overwritten all of
	// its frames after a few seconds. This is what lets a person go through them.
	class HeldUpdates {
	  public:
		// Copies them all. Call it between two frames.
		void Take(size_t frames);

		// Puts the figures of `view` into the sources of `into`, which must be the
		// sample that was read when `Take` ran.
		void Show(engine::core::DeltaSample &into, const engine::core::DeltaView &view) const;

	  private:
		static constexpr size_t STATISTICS = static_cast<size_t>(engine::core::FrameStatistic::Count);

		// `Places` counts for each statistic, and then for each frame, newest first.
		std::vector<engine::core::DeltaCount> Counts;
		size_t Places = 0;
		size_t Frames = 0;
		// Kept for its storage.
		engine::core::DeltaSample Scratch;
	};

	class UpdatesModel {
	  public:
		// The node of a bar that stands for the whole frame.
		static constexpr uint32_t WHOLE_FRAME = engine::core::DeltaNode::NO_PARENT;
		static constexpr uint32_t NO_NODE = engine::core::DeltaNode::NO_PARENT;
		// Holds no frame, which shows the newest.
		static constexpr size_t NEWEST = SIZE_MAX;

		// Write to it freely. `Rebuild` sees what changed.
		UpdatesChoices Choices;

		// Reads the profiler, unless paused, and rebuilds what is out of date. Call it
		// once at the start of a draw.
		//
		// @return Whether anything was rebuilt.
		bool Refresh();

		// Rebuilds what the choices made since then put out of date, from the same frame.
		bool Rebuild();

		// Forgets every count, here and in the profiler, and shows new ones as they come.
		void Reset();

		// --- which frame ---------------------------------------------------------

		// Paused, the figures stay as they are while the profiler goes on.
		bool IsPaused() const {
			return Paused;
		}
		void Pause();

		// Holds one of `Sample().Frames` and pauses, so it stays that frame. It is shown
		// raw, whatever statistic was chosen.
		void Hold(size_t frame);
		size_t HeldFrame() const {
			return Held;
		}

		// Lets go of the held frame and the pause.
		void GoLive();

		// Shows a statistic of the newest frames, in place of a held one.
		void SetStatistic(engine::core::FrameStatistic statistic);

		// --- what is shown -------------------------------------------------------

		// The reading itself, unfiltered. A report is written from it.
		const engine::core::DeltaSample &Sample() const {
			return Read;
		}
		// The frame or the statistic shown, everything together and unfiltered.
		const engine::core::DeltaCount &ShownTotal() const {
			return Total;
		}
		// Places with a verdict, unfiltered.
		size_t Suspects() const {
			return SuspectCount;
		}

		// The places that passed the filter and everything above them. The figures of a
		// node are those of the places kept.
		const std::vector<engine::core::DeltaNode> &Nodes() const {
			return Tree;
		}
		// Index of a path in `Nodes`, or `NO_NODE`.
		uint32_t Find(std::string_view path) const;
		// The node's top-level name, which gives it its colour.
		std::string_view GroupOf(uint32_t node) const;
		// How many rows of bars the whole tree would take, whatever is zoomed, so the
		// chart does not change its height as the frames go by.
		uint32_t ChartRows() const {
			return Rows;
		}

		// @param own The place alone, without what is below it.
		UpdatesFigures FiguresOf(uint32_t node, bool own) const;

		// The chart: the whole frame, the nodes above the zoomed one, and what is below
		// it from the left. What is left over at the right is a node's own. A bar too
		// narrow to see is left out, with all below it.
		const std::vector<FlameBar> &Bars() const {
			return Layout;
		}

		// --- the table -----------------------------------------------------------

		// Nodes in the order of the table, those in a folded one left out.
		const std::vector<uint32_t> &Lines() const {
			return Order;
		}
		// Whether the lines are a tree.
		bool IsTree() const {
			return Choices.Order == UpdatesOrder::Place;
		}
		// While something is filtered every line is open, or a find would stay hidden.
		bool CanFold() const {
			return IsTree() && Choices.Filter.empty() && !Choices.SuspectsOnly;
		}
		bool IsFolded(uint32_t node) const {
			return Folded.contains(Tree[node].Path);
		}
		bool HasChildren(uint32_t node) const {
			return Facts[node].End > node + 1;
		}
		void SetFolded(uint32_t node, bool folded);

		// Marks a place, by its path, so it stays marked over the frames.
		void Select(std::string_view path);
		const std::string &Selected() const {
			return SelectedPath;
		}
		// Opens every line above a place, so that it is among `Lines`.
		void Reveal(std::string_view path);

		// Sets the zoom to one node up, or to the whole frame.
		void ZoomOut();

		// Whether `path` is `above` or lies below it. Everything lies below an empty path.
		static bool HoldsPath(std::string_view above, std::string_view path);

	  private:
		// What a node knows beside its `DeltaNode`.
		struct NodeFacts {
			uint64_t Value = 0;
			// One past the last node below it.
			uint32_t End = 0;
			uint32_t Group = 0;
			// The largest streak here and below, and whether anything there counts rows.
			//@{
			uint32_t Streak = 0;
			bool HasRows = false;
			//@}
			// The same of its own place alone.
			//@{
			float OwnRanIn = 0.0f;
			uint32_t OwnStreak = 0;
			bool OwnHasRows = false;
			//@}
		};

		void BuildTree();
		void BuildLayout();
		void BuildLines();

		engine::core::DeltaSample Read;
		// The sources that passed the filter.
		engine::core::DeltaSample Kept;
		HeldUpdates History;
		engine::core::DeltaCount Total;
		size_t SuspectCount = 0;
		uint32_t Rows = 1;

		std::vector<engine::core::DeltaNode> Tree;
		std::vector<NodeFacts> Facts;
		std::vector<FlameBar> Layout;
		std::vector<double> Cursors;
		std::vector<uint32_t> Order;
		std::set<std::string, std::less<>> Folded;
		std::string SelectedPath;

		// What the figures above were built from.
		//@{
		UpdatesChoices Built;
		uint64_t BuiltFrames = 0;
		//@}
		bool Unread = true;
		bool Paused = false;
		size_t Held = NEWEST;
		// The figures shown are out of date, or the lines alone.
		//@{
		bool Stale = true;
		bool LinesStale = true;
		//@}
	};
}
