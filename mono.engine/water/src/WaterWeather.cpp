#include "WaterWeather.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/water/WaterField.hpp>
#include <engine/weather/Consumers.hpp>
#include <engine/weather/Runtime.hpp>

namespace engine::water {
	ecs::Entity WeatherProviderOf(const ecs::Store &store) {
		const scene::Environment environment = scene::EnvironmentOf(store);
		return environment.HasWeatherCompute && environment.Weather.Enabled ? environment.CloudProvider
																			: ecs::NULL_ENTITY;
	}

	std::optional<WaterWeather>
	WeatherOver(ecs::Store &store, ecs::Entity provider, const core::Vector3 &place) {
		if (provider == ecs::NULL_ENTITY) return std::nullopt;
		const auto sample = weather::QueryWeather(store, provider, place, place.Y);
		if (!sample) return std::nullopt;
		// Snow and hail that land in open water melt there.
		const weather::PrecipitationSample &fall = sample->Precipitation;
		return WaterWeather{
			.Wind = sample->Air.WindMetresPerSecond,
			.Rain = fall.LiquidMillimetresPerHour + fall.SnowMillimetresPerHour + fall.HailMillimetresPerHour,
			.TemperatureCelsius = sample->Air.TemperatureCelsius,
		};
	}
}
