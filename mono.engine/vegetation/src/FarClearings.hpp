#pragma once

// The clearings of a layer as whoever draws its woods from afar can show them: few and wide.

#include <engine/scene/planets/FarWoods.hpp>
#include <engine/vegetation/Layer.hpp>

#include <functional>
#include <span>
#include <vector>

namespace engine::vegetation {
	// The least radius of a cleared place that is seen from past the last tree, in metres.
	inline constexpr float CLEARED_SEEN = 8.0f;

	// Appends each clearing that is so wide, and for smaller ones that lie side by side the places they make
	// together: a field where one tree after the other was felled. A tree felled by itself makes none.
	//
	// @param upAt The up of a place.
	void AppendClearedPlaces(
		std::span<const VegetationClearing> clearings,
		const std::function<core::Vector3(const core::Vector3 &)> &upAt,
		std::vector<scene::ClearedPlace> &out
	);
}
