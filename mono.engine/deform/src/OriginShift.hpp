#pragma once

// Moving a deform system's kept frames and points with the world's origin
// (`world::RegisterOriginShift`).

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace engine::deform::detail {

	inline void MovePoints(std::vector<core::Vector3> &points, const core::Vector3 &delta) {
		for (core::Vector3 &point : points)
			point = point + delta;
	}

	inline void MoveFrame(std::optional<core::CFrame> &frame, const core::Vector3 &delta) {
		if (frame) frame->Position = frame->Position + delta;
	}

	// Each collider's frame at the last step, by entity.
	inline void MoveFrames(std::map<uint64_t, core::CFrame> &frames, const core::Vector3 &delta) {
		for (auto &[entity, frame] : frames)
			frame.Position = frame.Position + delta;
	}
}
