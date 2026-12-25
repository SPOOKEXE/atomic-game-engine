#pragma once

// What the world's weather does to water at one place, or nothing.
//
// @tier L9 · shared, private

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <optional>

namespace engine::water {
	struct WaterWeather {
		// Metres per second.
		core::Vector3 Wind;
		// Millimetres an hour of rain and of what snow and hail melt to.
		float Rain = 0.0f;
		float TemperatureCelsius = 20.0f;
	};

	// The accepted weather of `provider`, from `WeatherProviderOf`, at `place`. Nothing without one.
	[[nodiscard]] std::optional<WaterWeather>
	WeatherOver(ecs::Store &store, ecs::Entity provider, const core::Vector3 &place);
}
