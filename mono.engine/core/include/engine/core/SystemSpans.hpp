#pragma once

// The frame graph at the level of systems: one bar for each piece of work a system did,
// without the scopes inside it.
//
// Kept are the systems of a scheduler, work of another system inside one, waiting, and the
// machinery that leads to any of them. The time of what is left out stays in the bar that
// held it, so the coarse graph and the full one add up to the same frame.
//
// @tier L0 · shared

#include <engine/core/FrameGraph.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace engine::core {
	// The span a scheduler opens round its phases. A phase is a child of it, and a system a
	// child of that.
	inline constexpr std::string_view SCHEDULER_SPAN = "ecs.systems";

	// Says for each span whether the coarse graph keeps it.
	//
	// @param spans A tree in open order, of `FrameSpan` or a copy with the same fields.
	// @since v0.28
	template <typename SPANS> void MarkSystemSpans(const SPANS &spans, std::vector<uint8_t> &kept) {
		// What only leads to systems: drivers, phases, the application's own steps.
		const auto isMachinery = [](ProfileCategory category) {
			return category == ProfileCategory::Engine || category == ProfileCategory::ECS ||
				   category == ProfileCategory::Simulation;
		};
		kept.assign(spans.size(), 0);
		// The category of the system each span stands in, itself included. `Count` for none.
		std::vector<ProfileCategory> inside(spans.size(), ProfileCategory::Count);
		for (size_t index = 0; index < spans.size(); index++) {
			const auto &span = spans[index];
			const bool nested = span.Parent < index;
			const ProfileCategory outer = nested ? inside[span.Parent] : ProfileCategory::Count;
			inside[index] = outer;
			if (span.Category == ProfileCategory::Idle) {
				kept[index] = 1;
				continue;
			}
			const uint32_t phase = nested ? span.Parent : FrameGraph::NO_PARENT;
			const bool scheduled = nested && spans[phase].Parent < phase &&
								   std::string_view(spans[spans[phase].Parent].Name) == SCHEDULER_SPAN;
			if (scheduled || (!isMachinery(span.Category) && span.Category != outer)) {
				kept[index] = 1;
				inside[index] = span.Category;
			}
		}
		// Children come after their parents, so walking backwards knows what is below.
		std::vector<uint8_t> leads(spans.size(), 0);
		for (size_t index = spans.size(); index-- > 0;) {
			const auto &span = spans[index];
			const bool leading = leads[index] != 0 && inside[index] == ProfileCategory::Count;
			// What ran beside its parent has another clock, so nothing moves up out of it.
			const bool aside = leads[index] != 0 && span.Reported;
			if (span.Depth <= 1 || leading || aside) kept[index] = 1;
			if ((kept[index] != 0 || leads[index] != 0) && span.Parent < index) leads[span.Parent] = 1;
		}
	}

	// Fills `folded` with the spans `MarkSystemSpans` keeps. The self time of the others goes
	// to the kept span above them, but for what ran beside it on another thread.
	//
	// @since v0.28
	template <typename SPANS, typename SPAN>
	void FoldToSystems(const SPANS &spans, std::vector<SPAN> &folded) {
		std::vector<uint8_t> kept;
		MarkSystemSpans(spans, kept);
		folded.clear();
		// Where each span went, or where the kept one above it did.
		std::vector<uint32_t> placed(spans.size(), FrameGraph::NO_PARENT);
		// Whether a span's time is no part of the bar it is placed in.
		std::vector<uint8_t> beside(spans.size(), 0);
		for (size_t index = 0; index < spans.size(); index++) {
			const auto &span = spans[index];
			const bool nested = span.Parent < index;
			const uint32_t above = nested ? placed[span.Parent] : FrameGraph::NO_PARENT;
			if (kept[index] != 0 || above == FrameGraph::NO_PARENT) {
				placed[index] = static_cast<uint32_t>(folded.size());
				SPAN copy = span;
				copy.Parent = above;
				copy.Depth = above == FrameGraph::NO_PARENT ? 0 : folded[above].Depth + 1;
				folded.push_back(std::move(copy));
				continue;
			}
			placed[index] = above;
			const bool counts = !span.Concurrent && (!span.Reported || spans[span.Parent].Summary);
			beside[index] = !counts || (kept[span.Parent] == 0 && beside[span.Parent] != 0) ? 1 : 0;
			if (beside[index] != 0) continue;
			folded[above].SelfMilliseconds += span.SelfMilliseconds;
			folded[above].DroppedMilliseconds += span.DroppedMilliseconds;
		}
	}
}
