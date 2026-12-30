// See `engine/script/RainExposure.hpp`.

#include <engine/ecs/Store.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/script/RainExposure.hpp>
#include <engine/weather/Consumers.hpp>
#include <engine/weather/Runtime.hpp>

#include <cmath>

namespace engine::script {
	namespace {
		// A way down through weather, which is said for level ground, on the ground there.
		core::Vector3 FallingAt(const ecs::Store &store, core::Vector3 position, core::Vector3 way) {
			return scene::TurnedGravity(store, scene::WorldGravityOf(store), ecs::NULL_ENTITY, position, way);
		}
	}

	core::Vector3 RainFallDirection(ecs::Store &store, core::Vector3 position) {
		const core::Vector3 down{0.0f, -1.0f, 0.0f};
		const auto &environment = scene::LightingOf(store).EnvironmentState;
		if (!environment.HasWeatherCompute || !environment.Weather.Enabled)
			return FallingAt(store, position, down);
		const auto sample = weather::QueryWeather(store, environment.CloudProvider, position);
		return FallingAt(store, position, sample ? weather::RainDirection(*sample) : down);
	}

	float RainExposureAt(ecs::Store &store, core::Vector3 position) {
		if (!std::isfinite(position.X) || !std::isfinite(position.Y) || !std::isfinite(position.Z))
			return 0.0f;
		const core::Vector3 up = -RainFallDirection(store, position);
		physics::PhysicsQueryParams filter;
		filter.Triggers = physics::QueryTriggers::Exclude;
		const auto hit = physics::Raycast(store, core::Ray{position, up}, RAIN_EXPOSURE_RAY_METRES, filter);
		return hit ? 0.0f : 1.0f;
	}
}
