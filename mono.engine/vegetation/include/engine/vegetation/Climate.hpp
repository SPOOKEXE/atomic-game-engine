#pragma once

// Temperature, moisture and fertility over the world.
//
// Three smooth noise maps set the climate of the level ground. Height cools it,
// a slope that faces the noon sun is warmer and drier, steep ground sheds its
// soil and water, a gully gathers what the ribs beside it lose, and ground near the
// water line is wet. The sun stands over +Z, which is south.
//
// Which plant grows where follows from these numbers, and a server and its
// clients each work them out, so this is hashing, arithmetic and square roots
// only: the same bits on every machine.
//
// @tier L8 · shared

#include <engine/core/math/Noise.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <cstdint>

namespace engine::vegetation {

	// What a layer says about its climate. Distances are metres.
	struct ClimateSettings {
		uint64_t Seed = 1;
		// Degrees Celsius at height zero, and how far the map moves it either way.
		float Temperature = 14.0f;
		float TemperatureVariation = 7.0f;
		// 0 is desert and 1 is swamp.
		float Moisture = 0.55f;
		float MoistureVariation = 0.3f;
		// 0 is bare rock and 1 is garden soil.
		float Fertility = 0.55f;
		float FertilityVariation = 0.3f;
		// Width of the warm and wet regions.
		float Scale = 220.0f;
		// Degrees lost for each 100 m climbed. The default is the air of the real world.
		float LapseRate = 0.65f;
		// Height of the water. The default is far below any ground.
		float WaterLevel = -10000.0f;

		bool operator==(const ClimateSettings &) const = default;
	};

	// Far below any ground: no water beside a place.
	inline constexpr float NO_WATER = -10000.0f;

	// Brings settings into the ranges the maps are defined for. A number that is
	// not finite takes the default.
	void ClampClimate(ClimateSettings &settings);

	// The climate of one place.
	struct ClimateSample {
		float Temperature = 14.0f;
		float Moisture = 0.55f;
		float Fertility = 0.55f;
		// Degrees from level.
		float Slope = 0.0f;
		// Metres above the water line; negative is under water.
		float WaterDistance = 10000.0f;
	};

	// The three maps of a climate for a caller with many places close together.
	struct ClimateMaps {
		explicit ClimateMaps(const ClimateSettings &settings);

		core::math::noise::FractalMap Temperature;
		core::math::noise::FractalMap Moisture;
		core::math::noise::FractalMap Fertility;
	};

	// @param settings A value `ClampClimate` has passed.
	// @param place    Where in the world, which stays put when the world's origin
	//                 moves.
	// @param normal   Unit normal of the ground there.
	// @param water    Height of water beside the place, a stream's or a pond's. It counts
	//                 where it is higher than the layer's own `WaterLevel`.
	// @param hollow   1 in a deep gully, -1 on a sharp rib, 0 on an even slope.
	// @threadsafe
	ClimateSample SampleClimate(
		const ClimateSettings &settings,
		const world::WorldPoint &place,
		const core::Vector3 &normal,
		float water = NO_WATER,
		float hollow = 0.0f
	);
	// @param maps Made from the same settings, and not shared with another thread.
	ClimateSample SampleClimate(
		const ClimateSettings &settings,
		ClimateMaps &maps,
		const world::WorldPoint &place,
		const core::Vector3 &normal,
		float water,
		float hollow
	);

	// The angle of a unit normal from straight up, in degrees, within 0.01.
	float SlopeOf(const core::Vector3 &normal);
}
