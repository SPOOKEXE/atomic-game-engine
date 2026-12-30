#pragma once

#include <engine/core/WorkerLanes.hpp>

#include <studio/Diagnostics.hpp>
#include <vector>

namespace studio {
	// The lanes of the workers that one join waited for, each followed by its direct
	// children, which are worlds. Lanes are siblings of the join and come after it.
	//
	// @return Indices into `spans`, in order.
	inline std::vector<uint32_t> JoinedWorkerSpans(std::span<const DiagnosticSpan> spans, size_t joinIndex) {
		std::vector<uint32_t> found;
		if (joinIndex >= spans.size() || spans[joinIndex].Name != "jobs.join.assigned") return found;
		const uint32_t dispatch = spans[joinIndex].Parent;
		if (dispatch >= joinIndex) return found;
		uint32_t lane = engine::core::FrameGraph::NO_PARENT;
		for (size_t index = joinIndex + 1; index < spans.size(); ++index) {
			const DiagnosticSpan &span = spans[index];
			if (span.Depth <= spans[dispatch].Depth) break;
			const bool isLane =
				span.Parent == dispatch && span.Reported && engine::core::IsWorkerLane(span.Name);
			if (isLane) lane = static_cast<uint32_t>(index);
			if (isLane || span.Parent == lane) found.push_back(static_cast<uint32_t>(index));
		}
		return found;
	}

	inline void
	MeasuredProfilerSpans(std::span<const DiagnosticSpan> source, std::vector<DiagnosticSpan> &out) {
		out.clear();
		out.reserve(source.size());
		std::vector<uint32_t> retained(source.size(), engine::core::FrameGraph::NO_PARENT);
		for (size_t index = 0; index < source.size(); ++index) {
			if (source[index].Reported) continue;
			uint32_t parent = source[index].Parent;
			while (parent < index && retained[parent] == engine::core::FrameGraph::NO_PARENT)
				parent = source[parent].Parent;
			DiagnosticSpan copy = source[index];
			copy.Parent = parent < index ? retained[parent] : engine::core::FrameGraph::NO_PARENT;
			copy.Depth = copy.Parent == engine::core::FrameGraph::NO_PARENT ? 0 : out[copy.Parent].Depth + 1;
			retained[index] = static_cast<uint32_t>(out.size());
			out.push_back(std::move(copy));
		}
	}
}
