#pragma once

// Whether rain reaches a point, for gameplay and for drying moving things.
//
// The renderer answers the same question per pixel from its rain map; this is
// the CPU path Lagarde describes for a few points a frame: one ray cast up
// against the fall of the world's rain through the physics index. It reads
// the authoritative weather model, never a GPU map, so a server answers it
// too.
//
// @tier L9 · shared

#include <engine/core/types/Vector3.hpp>

namespace engine::ecs {
	class Store;
}

namespace engine::script {
	// How far up the exposure ray looks, metres.
	inline constexpr float RAIN_EXPOSURE_RAY_METRES = 1024.0f;

	// The direction rain falls in this world: down with the wind of the weather
	// `Lighting` draws, or straight down without one.
	core::Vector3 RainFallDirection(ecs::Store &store, core::Vector3 position);

	// 1 when nothing solid stands between `position` and the sky along the
	// rain's fall, 0 under a roof. Triggers do not shelter.
	float RainExposureAt(ecs::Store &store, core::Vector3 position);
}
