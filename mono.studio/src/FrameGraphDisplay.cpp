// Turns one reading of the frame graph into what its panel draws.

#include "FrameGraphFlame.hpp"

#include <engine/core/SystemSpans.hpp>
#include <engine/core/WorkerLanes.hpp>

#include <algorithm>
#include <studio/Diagnostics.hpp>
#include <utility>
#include <vector>

namespace studio {
	namespace {
		using engine::core::FrameGraph;
		using engine::core::ProfileCategory;

		bool IsHidden(const DiagnosticSpan &span, uint32_t hidden) {
			return (hidden >> static_cast<uint32_t>(span.Category) & 1u) != 0;
		}

		// Whether a child's time is inside its parent's, as `FrameGraph` counts it.
		bool CountsInParent(const DiagnosticSpan &child, const DiagnosticSpan &parent) {
			return !child.Concurrent && (!child.Reported || parent.Summary);
		}

		// The stretches of the frame that hidden work filled by itself, in order,
		// and how much of them lies before a given moment.
		class RemovedTimeline {
		  public:
			void Remove(float start, float end) {
				if (end > start) Parts.push_back({start, end, 0.0f});
			}

			void Close() {
				std::ranges::sort(Parts, {}, &Part::Start);
				size_t kept = 0;
				float before = 0.0f;
				for (const Part &part : Parts) {
					// An averaged tree can overlap itself; time is taken out once.
					Part next = part;
					if (kept > 0) next.Start = std::max(next.Start, Parts[kept - 1].End);
					if (next.End <= next.Start) continue;
					next.Before = before;
					before += next.End - next.Start;
					Parts[kept++] = next;
				}
				Parts.resize(kept);
			}

			float Moved(float at) const {
				const auto after = std::ranges::upper_bound(Parts, at, {}, &Part::Start);
				if (after == Parts.begin()) return at;
				const Part &part = *std::prev(after);
				return at - part.Before - (std::min(at, part.End) - part.Start);
			}

		  private:
			struct Part {
				float Start = 0.0f;
				float End = 0.0f;
				float Before = 0.0f;
			};
			std::vector<Part> Parts;
		};
	}

	HiddenTime HideDiagnosticCategories(
		std::span<const DiagnosticSpan> spans, uint32_t hidden, std::vector<DiagnosticSpan> &kept
	) {
		kept.clear();
		kept.reserve(spans.size());
		HiddenTime lost;

		// Children come after their parents, so walking backwards has every
		// subtree's hidden time ready when its root is reached.
		std::vector<HiddenTime> inside(spans.size());
		for (size_t index = spans.size(); index-- > 0;) {
			const DiagnosticSpan &span = spans[index];
			HiddenTime &own = inside[index];
			if (IsHidden(span, hidden)) {
				const float self = std::max(span.SelfMilliseconds, 0.0f);
				own.Milliseconds += self;
				if (span.Category == ProfileCategory::Idle) own.IdleMilliseconds += self;
			}
			if (span.Parent < index) {
				if (!CountsInParent(span, spans[span.Parent])) continue;
				inside[span.Parent].Milliseconds += own.Milliseconds;
				inside[span.Parent].IdleMilliseconds += own.IdleMilliseconds;
			} else if (!span.Reported) {
				lost.Milliseconds += own.Milliseconds;
				lost.IdleMilliseconds += own.IdleMilliseconds;
			}
		}

		// A hidden measured span fills its interval except where its measured
		// children ran. `filled` is how far each one has been accounted for.
		RemovedTimeline removed;
		std::vector<float> filled(spans.size());
		for (size_t index = 0; index < spans.size(); index++) {
			const DiagnosticSpan &span = spans[index];
			filled[index] = span.StartMilliseconds;
			if (span.Reported || span.Parent >= index || !IsHidden(spans[span.Parent], hidden)) continue;
			float &until = filled[span.Parent];
			removed.Remove(until, span.StartMilliseconds);
			until = std::max(until, span.StartMilliseconds + std::max(span.Milliseconds, 0.0f));
		}
		for (size_t index = 0; index < spans.size(); index++) {
			const DiagnosticSpan &span = spans[index];
			if (span.Reported || !IsHidden(span, hidden)) continue;
			removed.Remove(filled[index], span.StartMilliseconds + std::max(span.Milliseconds, 0.0f));
		}
		removed.Close();

		// What stands in a worker's lane moves with the lane. The wait beside it is on
		// another thread and takes nothing out of it.
		std::vector<uint8_t> inLane;
		engine::core::MarkLaneSpans(spans, inLane);
		std::vector<float> laneMoved(spans.size(), 0.0f);

		// Where each span went, or where the nearest kept span above it did.
		std::vector<uint32_t> placed(spans.size(), FrameGraph::NO_PARENT);
		for (size_t index = 0; index < spans.size(); index++) {
			const DiagnosticSpan &span = spans[index];
			const uint32_t parent = span.Parent < index ? placed[span.Parent] : FrameGraph::NO_PARENT;
			if (inLane[index] != 0) {
				laneMoved[index] = engine::core::IsWorkerLane(span.Name)
									   ? removed.Moved(span.StartMilliseconds) - span.StartMilliseconds
									   : laneMoved[span.Parent];
			}
			if (IsHidden(span, hidden)) {
				placed[index] = parent;
				continue;
			}
			placed[index] = static_cast<uint32_t>(kept.size());
			DiagnosticSpan &copy = kept.emplace_back(span);
			copy.Parent = parent;
			copy.Depth = parent == FrameGraph::NO_PARENT ? 0 : kept[parent].Depth + 1;
			copy.Milliseconds = std::max(span.Milliseconds - inside[index].Milliseconds, 0.0f);
			copy.IdleMilliseconds = std::max(span.IdleMilliseconds - inside[index].IdleMilliseconds, 0.0f);
			if (!span.Reported) copy.StartMilliseconds = removed.Moved(span.StartMilliseconds);
			if (inLane[index] != 0) copy.StartMilliseconds += laneMoved[index];
		}
		return lost;
	}

	void BuildFrameGraphDisplay(FrameGraphDisplay &display) {
		display.Categories.fill({});
		for (const DiagnosticSpan &span : display.Spans) {
			FrameGraphDisplay::CategoryTotal &total = display.Categories[static_cast<size_t>(span.Category)];
			total.SelfMilliseconds += span.SelfMilliseconds;
			total.Spans++;
		}

		display.Hidden = {};
		display.FilteredSpans.clear();
		if (display.Filtering()) {
			std::vector<DiagnosticSpan> from;
			if (display.HiddenCategories != 0) {
				display.Hidden =
					HideDiagnosticCategories(display.Spans, display.HiddenCategories, display.FilteredSpans);
			} else {
				display.FilteredSpans = display.Spans;
			}
			if (display.OwnerFilter != engine::core::ProfileOwner::All) {
				from.swap(display.FilteredSpans);
				FilterDiagnosticSpans(from, display.OwnerFilter, display.FilteredSpans);
			}
			if (display.DomainFilter != engine::core::ProfileDomain::All) {
				from.swap(display.FilteredSpans);
				FilterDiagnosticSpans(from, display.DomainFilter, display.FilteredSpans);
			}
			// Last, so that hidden work inside a system is not in its bar.
			if (!display.Precise) {
				from.swap(display.FilteredSpans);
				engine::core::FoldToSystems(from, display.FilteredSpans);
			}
		}

		display.OwnerMilliseconds.fill(0.0f);
		display.DomainMilliseconds.fill(0.0f);
		for (const DiagnosticSpan &span : display.Spans) {
			if (span.Category == ProfileCategory::Gpu || IsHidden(span, display.HiddenCategories)) continue;
			display.OwnerMilliseconds[static_cast<size_t>(engine::core::ProfileOwner::All)] +=
				span.SelfMilliseconds;
			if (span.Owner != engine::core::ProfileOwner::All) {
				display.OwnerMilliseconds[static_cast<size_t>(span.Owner)] += span.SelfMilliseconds;
			}
			display.DomainMilliseconds[static_cast<size_t>(engine::core::DomainOf(span.Category))] +=
				span.SelfMilliseconds;
		}

		const std::vector<DiagnosticSpan> &selected = display.Selected();
		display.DisplaySpans = selected;
		display.TimelineMilliseconds = display.ShownFrameMilliseconds();
		if (display.Timeline != DiagnosticTimeline::Measured) {
			display.TimelineMilliseconds =
				NestDiagnosticTimeline(display.DisplaySpans, display.TimelineMilliseconds, display.Timeline);
		} else if (display.HiddenCategories != 0) {
			PackWorkerLanes(display.DisplaySpans);
		}
		FitReportedDiagnosticTimeline(display.DisplaySpans, display.TimelineMilliseconds);
		// The gaps of a coarse graph are the work left out on purpose, which its bars hold.
		if (display.Precise) AppendUnaccountedDiagnosticSpans(display.DisplaySpans);
		display.DisplayRows = LayoutDiagnosticRows(display.DisplaySpans, display.Rows);
		frame_graph_detail::BuildFlameCache(
			display.DisplaySpans, display.Rows, {}, selected.size(), display.DisplayRows, display.Flame
		);
	}
}
