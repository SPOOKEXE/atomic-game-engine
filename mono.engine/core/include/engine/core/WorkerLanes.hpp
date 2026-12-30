#pragma once

// Lanes of the frame graph: what each worker of a joined loop did, and when.
//
// Reported work has a duration and no place in the frame. A lane has both: it is a
// reported span named for its worker, it begins when the worker did, and so does all
// that the worker recorded inside it. Lanes of one loop run side by side below the wait
// that joined them.

#include <engine/core/FrameGraph.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace engine::core {
	// What the name of a lane begins with. The worker's number follows.
	inline constexpr std::string_view WORKER_LANE_SPAN = "worker ";

	constexpr bool IsWorkerLane(std::string_view name) {
		return name.size() > WORKER_LANE_SPAN.size() && name.starts_with(WORKER_LANE_SPAN) &&
			   name[WORKER_LANE_SPAN.size()] >= '0' && name[WORKER_LANE_SPAN.size()] <= '9';
	}

	// Says for each span whether it stands at the time it ran on a worker: a lane, or
	// work of the lane's own thread inside one. What a third thread reported into a lane
	// has a duration only, as anywhere else.
	//
	// @param spans A tree in open order, of `FrameSpan` or a copy with the same fields.
	template <typename SPANS> void MarkLaneSpans(const SPANS &spans, std::vector<uint8_t> &inLane) {
		inLane.assign(spans.size(), 0);
		for (size_t index = 0; index < spans.size(); index++) {
			const auto &span = spans[index];
			if (!span.Reported || span.Category == ProfileCategory::Gpu) continue;
			inLane[index] = IsWorkerLane(span.Name) ||
							(!span.Concurrent && span.Parent < index && inLane[span.Parent] != 0);
		}
	}

	// Puts what one worker recorded under the span now open, as a lane, and empties the
	// trace. Call on the frame's thread, after the join.
	//
	// @param worker  The worker's number in its pool.
	// @param started When it began, by `Clock::Nanoseconds`, just before `trace` did.
	// @param ended   When it was done.
	void SpliceLane(unsigned worker, uint64_t started, uint64_t ended, FrameGraph::Trace &trace);
}
