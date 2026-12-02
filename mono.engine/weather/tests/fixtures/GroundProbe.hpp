#pragma once

// Adapts a one-probe ground function to `WeatherGroundQuery::Heights`, so a
// test can state its terrain as a height per point.
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/weather/Runtime.hpp>

#include <cstddef>
#include <optional>
#include <span>

namespace engine::weather::testing {
	template <auto Height>
	void PerProbe(
		const ecs::Store &store,
		std::span<const WeatherGroundProbe> probes,
		std::span<std::optional<float>> heights
	) {
		for (size_t at = 0; at < probes.size() && at < heights.size(); ++at)
			heights[at] = Height(store, probes[at].Origin, probes[at].MaximumDistance);
	}
}
