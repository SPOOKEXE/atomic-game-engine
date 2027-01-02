#pragma once

// arch-waiver public-header: forward studio API. Editor integrations retain
// this complete diagnostics contract.

// Data shaping for Studio's frame-graph panel.
//
// The panel itself needs imgui, but averaging a recorded tree and assigning
// stable hierarchy rows do not. Keeping those operations here makes the silent
// failures testable without a window or a graphics device.
//
// @tier L13 · client

#include <engine/core/FrameGraph.hpp>
#include <engine/core/FrameWindow.hpp>
#include <engine/core/HeapProfile.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace studio {
	namespace frame_graph_detail {
		struct FlameGeometry;
	}
	class FrameGraphSampler;

	// How a retained diagnostics window chooses the reading shown by the panel.
	enum class DiagnosticAggregation : uint8_t {
		Latest,
		Average,
		Maximum,
		Minimum,
		// Of the last ten frames, whatever the interval. Every figure is picked on
		// its own (`core::FrameWindow`), so these are not one real frame. The heap
		// panel, which has a window of its own, does not offer them.
		RecentMedian,
		RecentNinetieth,
		RecentMaximum,
	};

	// The statistic of the last ten frames a mode shows, and `Raw` for the rest.
	engine::core::FrameStatistic RecentStatisticOf(DiagnosticAggregation mode);

	// The mode that shows `statistic`, which is `Latest` for `Raw`.
	DiagnosticAggregation ModeShowing(engine::core::FrameStatistic statistic);

	// Reports whether a candidate frame replaces the coherent snapshot selected
	// for a maximum or minimum window. The caller copies every frame field when
	// this returns true, so hierarchy and totals always come from one frame.
	bool ShouldReplaceDiagnosticSnapshot(
		DiagnosticAggregation mode, bool hasSelected, float selectedMilliseconds, float candidateMilliseconds
	);

	// Selects one sampled heap reading from a window. Maximum and minimum return
	// a complete reading selected by process live bytes. Average treats missing
	// tags as zero, so tags created or freed inside the window are represented
	// for the complete number of readings.
	[[nodiscard]] bool SelectHeapHistorySnapshot(
		std::span<const engine::core::HeapHistorySnapshot> snapshots,
		DiagnosticAggregation mode,
		engine::core::HeapHistorySnapshot &selected
	);

	// One frame-graph span retained past the frame that produced it.
	//
	// `core::FrameSpan` borrows its name. Studio snapshots own the text because
	// an interval can retain it for several seconds.
	struct DiagnosticSpan {
		// Owned identity and retained hierarchy coordinates.
		//@{
		std::string Name;
		uint32_t Depth = 0;
		uint32_t Parent = engine::core::FrameGraph::NO_PARENT;
		//@}

		// Start, inclusive, self, and idle durations in milliseconds.
		//@{
		float StartMilliseconds = 0.0f;
		float Milliseconds = 0.0f;
		float SelfMilliseconds = 0.0f;
		float IdleMilliseconds = 0.0f;
		// Of the self time, what went into scopes the graph did not record.
		float DroppedMilliseconds = 0.0f;
		//@}

		// Work category, submitting product, whether producer work reported the
		// span, and how its time meets its parent's and its children's. See
		// `core::FrameSpan` for the last two.
		//@{
		engine::core::ProfileCategory Category = engine::core::ProfileCategory::Engine;
		engine::core::ProfileOwner Owner = engine::core::ProfileOwner::Engine;
		bool Reported = false;
		bool Summary = false;
		bool Concurrent = false;
		//@}

		// How many samples contributed to this structural occurrence. Repeated
		// siblings get separate rows, so this counts only matching samples rather
		// than every appearance of the name in the tree.
		uint32_t Occurrences = 0;
	};

	// Adds one recorded frame to a structural average.
	//
	// Spans are matched by parent, name, category, producer kind and same-name
	// sibling ordinal. That keeps CPU spans distinct from same-named device
	// reports and preserves repeated world and phase trees.
	void AccumulateDiagnosticSpans(
		std::span<const engine::core::FrameSpan> frame, std::vector<DiagnosticSpan> &totals
	);

	// Converts accumulated totals to one average frame.
	//
	// CPU durations divide by all frames so an intermittent span contributes
	// only when it ran. GPU durations divide by timestamp samples because those
	// queries arrive asynchronously. Starts divide by occurrences because an
	// absent span has no meaningful start position.
	void FinishDiagnosticAverage(std::vector<DiagnosticSpan> &spans, uint32_t frames);

	// Copies one owner view while retaining a valid tree. A matching span whose
	// recorded parent belongs to another owner is reparented to its nearest
	// matching ancestor, or becomes a root. `All` copies the complete tree.
	//
	// @since v0.22
	void FilterDiagnosticSpans(
		std::span<const DiagnosticSpan> spans,
		engine::core::ProfileOwner owner,
		std::vector<DiagnosticSpan> &filtered
	);

	// Copies the spans whose category belongs to `domain`, reparented the same
	// way as the owner filter. `All` copies the complete tree.
	//
	// @since v0.26
	void FilterDiagnosticSpans(
		std::span<const DiagnosticSpan> spans,
		engine::core::ProfileDomain domain,
		std::vector<DiagnosticSpan> &filtered
	);

	// Time taken out of a frame by hiding categories, and how much was idle.
	struct HiddenTime {
		float Milliseconds = 0.0f;
		float IdleMilliseconds = 0.0f;
	};

	// Copies the spans whose category is not in `hidden`, one bit per
	// `ProfileCategory`, as if the hidden work had never run.
	//
	// A kept span loses the hidden time that was inside its own and takes the
	// place of its hidden parent, and measured starts close up over what was
	// removed. Reported work overlaps its parent rather than filling it, so
	// hiding that removes its spans and no parent's time.
	//
	// @return What the whole frame loses.
	// @since v0.27
	HiddenTime HideDiagnosticCategories(
		std::span<const DiagnosticSpan> spans, uint32_t hidden, std::vector<DiagnosticSpan> &kept
	);

	// Copies one span and every descendant into a standalone display tree.
	// `sourceIndices` maps each copied span to the source index so a focused
	// graph can navigate back to its parent in the full display tree.
	// CPU starts are shifted so the root starts at zero; a flame graph scaled to
	// the root's duration then fills its width with the focused subtree.
	void FocusDiagnosticSpans(
		std::span<const DiagnosticSpan> spans,
		uint32_t root,
		std::vector<DiagnosticSpan> &focused,
		std::vector<uint32_t> &sourceIndices
	);

	// How the start times of a reading are to be read.
	//
	// @since v0.28
	enum class DiagnosticTimeline : uint8_t {
		// One frame's own: spans lie where they ran.
		Measured,
		// Lengths and starts were picked from different frames, and spans come in
		// the order they ran.
		ByPlace,
		// The same for means, where a span that did not run in every frame may come
		// after a sibling it ran before.
		ByStart,
	};

	// Lays the measured spans of several frames out as one tree: siblings one after
	// another in a fixed order, each as wide as its figure, inside a parent at least
	// as wide as all of them. A span keeps its distance from its parent's start
	// where there is room for it. Self and idle time stay as they were.
	//
	// Call this on a display copy, before `FitReportedDiagnosticTimeline`. Reported
	// and GPU spans are left for that to place, but for the lanes of workers
	// (`core::WorkerLanes.hpp`), which move with the dispatch they belong to.
	//
	// @param frameMilliseconds The least the whole is wide.
	// @return How wide it is.
	// @since v0.28
	float NestDiagnosticTimeline(
		std::vector<DiagnosticSpan> &spans, float frameMilliseconds, DiagnosticTimeline timeline
	);

	// Closes up what stands inside the lanes of workers, after spans were taken out of
	// them: each keeps its distance from its parent's start where there is room for it.
	// The lanes themselves and everything outside them stay.
	//
	// @since v0.28
	void PackWorkerLanes(std::vector<DiagnosticSpan> &spans);

	// The span `Jobs::For` files its helping threads' time under.
	inline constexpr std::string_view HELPER_SPAN = "jobs.helpers";

	// What a bar or row is called on screen: its name, and for the helpers of a
	// parallel loop also the work they ran.
	//
	// @param storage Holds the text when it is not the span's own name.
	// @since v0.28
	std::string_view
	LabelDiagnosticSpan(std::span<const DiagnosticSpan> spans, size_t index, std::string &storage);

	// Fits reported CPU worker work into the measured timeline used for drawing.
	//
	// Reported durations are CPU work totals and may exceed wall time when
	// workers overlap. Direct reported children are scaled into their measured
	// parent's largest uncovered interval, then their descendants are fitted
	// proportionally inside that logical bar. Descendants are finally clipped to
	// their parent, so a projected subtree cannot overlap the next measured
	// sibling. The helpers of a parallel loop are laid under the loop itself, from
	// where the caller began to drain it to where it stopped waiting, because that
	// is when they ran. A worker's lane has its own times and keeps them. GPU spans
	// remain duration-only for a separate device-time scale.
	// Call this on a display copy: the table and tooltip retain producer time.
	void FitReportedDiagnosticTimeline(std::vector<DiagnosticSpan> &spans, float frameMilliseconds);

	// Adds display-only children for time inside a span that none of its direct
	// children covers: `dropped spans` for what went into scopes the graph did not
	// record, which a span with no recorded child gets as well, and `unaccounted`
	// for the rest. Reported worker spans are logical work rather than wall
	// intervals, so they neither cover measured gaps nor receive synthetic gaps.
	// The input tree stays intact and new spans are appended, so recorded parent
	// indices remain valid.
	void AppendUnaccountedDiagnosticSpans(std::vector<DiagnosticSpan> &spans);

	// Assigns display rows that preserve parent order and separate overlapping
	// intervals. GPU rows use their own time lane.
	//
	// Parent rows stay above children. Overlapping intervals move to a sibling
	// row without changing their measured positions or durations, so an average
	// can show overlap without claiming the work ran in parallel. An overlap no
	// larger than the rounding of a float moves nothing. Each worker's lane has rows of
	// its own, below those of the lane before it.
	//
	// @return How many rows the graph needs.
	uint32_t LayoutDiagnosticRows(std::span<const DiagnosticSpan> spans, std::vector<uint32_t> &rows);

	// Human explanation shown for every flame-graph bar. Known hot paths get a
	// specific contract; dynamic names fall back to their category, so no bar
	// has a tooltip that merely repeats its label.
	std::string_view
	DescribeDiagnosticSpan(std::string_view name, engine::core::ProfileCategory category, bool reported);
	// The same for a bar of the GPU's graph, whose rows carry the category their colour
	// comes from and are none of the CPU work it stands for.
	std::string_view DescribeDeviceSpan(std::string_view name);

	// What a graph that stands still shows: whose frames, and how old they are.
	//
	// @param held The world they were taken of.
	// @param shown The world on screen now, named only when it is another.
	std::string DescribeHeldFrames(std::string_view held, std::string_view shown, double seconds);

	// One system's count in a frame, or its mean over a window.
	struct DiagnosticCount {
		std::string Name;
		engine::core::ProfileCategory Category = engine::core::ProfileCategory::Engine;
		double Value = 0.0;
	};

	// Everything the frame-graph panel draws for one published reading, built
	// whole so a thread other than the one drawing can make it.
	//
	// @since v0.27
	struct FrameGraphDisplay {
		// Flat row buckets and retained clipped indices for one flame paint pass.
		struct FlamePass {
			//@{
			// Prefix offsets that group span indices by display row.
			std::vector<uint32_t> RowOffsets;
			// Per-row cursors used while filling the row buckets.
			std::vector<uint32_t> WriteOffsets;
			// Span indices arranged by row for clipped painting.
			std::vector<uint32_t> Indices;
			// Span indices in their original order for this pass.
			std::vector<uint32_t> OriginalIndices;
			// Retained span indices inside the current clipped row range.
			std::vector<uint32_t> Visible;
			// First row included by the last clipping pass.
			uint32_t FirstRow = 0;
			// Exclusive end row included by the last clipping pass.
			uint32_t EndRow = 0;
			// Whether `Visible` matches the stored clipped row range.
			bool Prepared = false;
			//@}
		};
		// Snapshot metadata is rebuilt with layout, rather than rescanned during
		// paint.
		struct FlameCache {
			//@{
			// Geometry belongs to the panel, which carries it from one reading to
			// the next, while input and layout stay live.
			std::array<std::shared_ptr<frame_graph_detail::FlameGeometry>, 2> Geometry;
			// Changed whenever layout or the published snapshot is rebuilt.
			uint64_t Revision = 0;
			// Row buckets for accounting, CPU and GPU flame spans.
			std::array<FlamePass, 3> Passes;
			// Number of rows occupied by non-GPU spans.
			uint32_t CpuRows = 0;
			// Number of rows occupied by GPU spans.
			uint32_t GpuRows = 0;
			// Longest GPU span in the retained snapshot.
			float GpuMaximumMilliseconds = 0;
			// Sample count belonging to the longest retained GPU span.
			uint32_t GpuMaximumSamples = 0;
			// Whether any non-GPU span was moved below its tree depth to avoid
			// overlap.
			bool HasOverlap = false;
			//@}
		};
		// What one category did in the reading, hidden or not.
		struct CategoryTotal {
			float SelfMilliseconds = 0.0f;
			uint32_t Spans = 0;
		};

		// The reading itself, before any filter.
		//@{
		std::vector<DiagnosticSpan> Spans;
		std::vector<DiagnosticCount> Counts;
		float FrameMilliseconds = 0.0f;
		float IdleMilliseconds = 0.0f;
		float UnmarkedMilliseconds = 0.0f;
		size_t Dropped = 0;
		// Of `Dropped`, those other threads opened, which cost the frame no time.
		size_t OffThreadDropped = 0;
		DiagnosticTimeline Timeline = DiagnosticTimeline::Measured;
		// Frames represented by the reading.
		uint32_t PublishedFrames = 0;
		//@}

		// What is shown of it. `HiddenCategories` has one bit per category.
		//@{
		engine::core::ProfileOwner OwnerFilter = engine::core::ProfileOwner::All;
		engine::core::ProfileDomain DomainFilter = engine::core::ProfileDomain::All;
		uint32_t HiddenCategories = 0;
		// Whether what is inside a system is shown. Otherwise its time stays in one bar.
		bool Precise = true;
		//@}

		// Worked out from the ones above by `BuildFrameGraphDisplay`.
		//@{
		std::vector<DiagnosticSpan> FilteredSpans;
		// Display-only copy laid out to be drawn: its starts and lengths are places
		// in the picture, and the figures are those of `Selected()`. Synthetic
		// `unaccounted` and `dropped spans` children come after the copied spans.
		std::vector<DiagnosticSpan> DisplaySpans;
		// How wide the picture is, which is the shown frame time or more.
		float TimelineMilliseconds = 0.0f;
		std::vector<uint32_t> Rows;
		uint32_t DisplayRows = 0;
		FlameCache Flame;
		// Time the hidden categories took out of the frame.
		HiddenTime Hidden;
		std::array<float, static_cast<size_t>(engine::core::ProfileOwner::Count)> OwnerMilliseconds{};
		std::array<float, static_cast<size_t>(engine::core::ProfileDomain::Count)> DomainMilliseconds{};
		std::array<CategoryTotal, static_cast<size_t>(engine::core::ProfileCategory::Count)> Categories{};
		//@}

		// Whether a filter is narrowing `Spans` into `FilteredSpans`.
		bool Filtering() const {
			return !Precise || HiddenCategories != 0 || OwnerFilter != engine::core::ProfileOwner::All ||
				   DomainFilter != engine::core::ProfileDomain::All;
		}
		// The spans the graph is built from.
		const std::vector<DiagnosticSpan> &Selected() const {
			return Filtering() ? FilteredSpans : Spans;
		}
		// The frame's time and idle time without what is hidden.
		//@{
		float ShownFrameMilliseconds() const {
			return FrameMilliseconds > Hidden.Milliseconds ? FrameMilliseconds - Hidden.Milliseconds : 0.0f;
		}
		float ShownIdleMilliseconds() const {
			return IdleMilliseconds > Hidden.IdleMilliseconds ? IdleMilliseconds - Hidden.IdleMilliseconds
															  : 0.0f;
		}
		//@}
	};

	// Filters, totals and lays out the reading already in `display`.
	void BuildFrameGraphDisplay(FrameGraphDisplay &display);
}
