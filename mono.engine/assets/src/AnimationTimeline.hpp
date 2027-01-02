#pragma once

// The part both clip formats end with: markers and named curves.

#include <engine/assets/Animation.hpp>
#include <engine/core/Bytes.hpp>

#include <vector>

namespace engine::assets {
	void WriteTimeline(
		core::ByteWriter &writer,
		const std::vector<AnimationMarker> &markers,
		const std::vector<AnimationCurve> &curves
	);

	// Reads bounded counts and names. The times are judged by `ValidTimeline`.
	AnimationReadError ReadTimeline(
		core::ByteReader &reader, std::vector<AnimationMarker> &markers, std::vector<AnimationCurve> &curves
	);

	bool ValidTimeline(
		float duration, const std::vector<AnimationMarker> &markers, const std::vector<AnimationCurve> &curves
	);
}
