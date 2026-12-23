#include "WaterWeather.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/weather/Consumers.hpp>
#include <engine/weather/Runtime.hpp>

namespace engine::water {
	std::optional<WaterWeather> WeatherOver(ecs::Store &store, const core::Vector3 &place) {
		const auto &environment = scene::LightingOf(store).EnvironmentState;
		if (!environment.HasWeatherCompute || !environment.Weather.Enabled) return std::nullopt;
		const auto sample = weather::QueryWeather(store, environment.CloudProvider, place, place.Y);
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
