#include "Seeds.hpp"

#include <engine/vegetation/Climate.hpp>

#include <algorithm>
#include <cmath>

namespace engine::vegetation {

	namespace {
		constexpr int CLIMATE_OCTAVES = 3;
		// Metres above the water over which the ground dries out.
		constexpr float SHORE = 5.0f;
		// What the deepest gully gains over an even slope and the sharpest rib lacks.
		constexpr float GATHERED_WATER = 0.15f;
		constexpr float GATHERED_SOIL = 0.4f;

		void Bound(float &value, float fallback, float minimum, float maximum) {
			value = std::clamp(std::isfinite(value) ? value : fallback, minimum, maximum);
		}
	}

	void ClampClimate(ClimateSettings &settings) {
		const ClimateSettings defaults;
		Bound(settings.Temperature, defaults.Temperature, -60.0f, 60.0f);
		Bound(settings.TemperatureVariation, defaults.TemperatureVariation, 0.0f, 60.0f);
		Bound(settings.Moisture, defaults.Moisture, 0.0f, 1.0f);
		Bound(settings.MoistureVariation, defaults.MoistureVariation, 0.0f, 1.0f);
		Bound(settings.Fertility, defaults.Fertility, 0.0f, 1.0f);
		Bound(settings.FertilityVariation, defaults.FertilityVariation, 0.0f, 1.0f);
		Bound(settings.Scale, defaults.Scale, 4.0f, 100000.0f);
		Bound(settings.LapseRate, defaults.LapseRate, 0.0f, 100.0f);
		Bound(settings.WaterLevel, defaults.WaterLevel, -10000.0f, 10000.0f);
	}

	float SlopeOf(const core::Vector3 &normal) {
		// Abramowitz and Stegun 4.4.45. `std::acos` differs between C libraries.
		const float x = std::clamp(normal.Y, 0.0f, 1.0f);
		const float series = 1.5707288f + x * (-0.2121144f + x * (0.0742610f + x * -0.0187293f));
		return std::sqrt(1.0f - x) * series * 57.29578f;
	}

	ClimateMaps::ClimateMaps(const ClimateSettings &settings)
		: Temperature(Combine(settings.Seed, 1), CLIMATE_OCTAVES),
		  Moisture(Combine(settings.Seed, 2), CLIMATE_OCTAVES),
		  Fertility(Combine(settings.Seed, 3), CLIMATE_OCTAVES) {}

	ClimateSample SampleClimate(
		const ClimateSettings &settings,
		const world::WorldPoint &place,
		const core::Vector3 &normal,
		float water,
		float hollow
	) {
		ClimateMaps maps(settings);
		return SampleClimate(settings, maps, place, normal, water, hollow);
	}

	ClimateSample SampleClimate(
		const ClimateSettings &settings,
		ClimateMaps &maps,
		const world::WorldPoint &place,
		const core::Vector3 &normal,
		float water,
		float hollow
	) {
		const double x = place.X / settings.Scale;
		const double z = place.Z / settings.Scale;
		const auto map = [&](core::math::noise::FractalMap &of) {
			// Octaves cancel out, so the sum rarely nears its ends; the gain gives a
			// layer the variation it asked for.
			return std::clamp(of.At(x, z) * 1.7f, -1.0f, 1.0f);
		};
		const auto height = static_cast<float>(place.Y);
		ClimateSample sample;
		sample.Slope = SlopeOf(normal);
		const float steep = std::min(sample.Slope * (1.0f / 60.0f), 1.0f);
		// How squarely the slope faces the noon sun.
		const float sunny = std::clamp(normal.Z, -1.0f, 1.0f);
		sample.Temperature = settings.Temperature + map(maps.Temperature) * settings.TemperatureVariation -
							 height * 0.01f * settings.LapseRate + sunny * 5.0f;
		sample.WaterDistance = std::clamp(height - std::max(settings.WaterLevel, water), -10000.0f, 10000.0f);
		float moisture = settings.Moisture + map(maps.Moisture) * settings.MoistureVariation - sunny * 0.14f -
						 steep * 0.2f + hollow * GATHERED_WATER;
		const float shore = std::clamp(1.0f - sample.WaterDistance * (1.0f / SHORE), 0.0f, 1.0f);
		moisture = moisture + (1.0f - moisture) * shore * shore;
		sample.Moisture = std::clamp(moisture, 0.0f, 1.0f);
		sample.Fertility = std::clamp(
			settings.Fertility + map(maps.Fertility) * settings.FertilityVariation - steep * 0.35f +
				hollow * GATHERED_SOIL,
			0.0f,
			1.0f
		);
		return sample;
	}
}
