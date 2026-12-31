// See `engine/scene/planets/PlanetBiomes.hpp`. One of the files `CMakeLists.txt` compiles without
// fusing products: `+ - * /` alone.

#include <engine/scene/planets/PlanetBiomes.hpp>
#include <engine/scene/planets/PlanetMap.hpp>

#include <algorithm>
#include <cmath>

namespace engine::scene {
	namespace {
		constexpr float ANY = 1000.0f;
		// How far past its ends a biome has a sixteenth of its weight left, in degrees and in
		// moisture.
		constexpr float SOFT_DEGREES = 4.0f;
		constexpr float SOFT_MOISTURE = 0.13f;
		// A share under this is none, so that a place has a few biomes and not a trace of all.
		constexpr float TRACE = 0.05f;
		// Beside water the biomes of water stand before those of the climate, by this much.
		constexpr float BY_WATER = 8.0f;

		constexpr std::array<PlanetBiomeWish, PLANET_BIOMES> TABLE{{
			{"Ice", -ANY, -12.0f, -ANY, ANY, 0.0f},
			{"Tundra", -12.0f, -3.0f, -ANY, ANY, 0.0f},
			{"Boreal Forest", -3.0f, 6.0f, 0.35f, ANY, 0.0f},
			{"Cold Steppe", -2.0f, 9.0f, 0.0f, 0.32f, 0.0f},
			{"Temperate Forest", 7.0f, 19.0f, 0.46f, 0.76f, 0.0f},
			{"Temperate Rain Forest", 7.0f, 19.0f, 0.8f, ANY, 0.0f},
			{"Meadow", 6.0f, 18.0f, 0.26f, 0.42f, 0.0f},
			{"Dry Scrub", 13.0f, 21.0f, 0.18f, 0.32f, 0.0f},
			{"Desert", 11.0f, ANY, -ANY, 0.15f, 0.0f},
			{"Savanna", 21.0f, ANY, 0.18f, 0.42f, 0.0f},
			{"Dry Tropical Forest", 21.0f, ANY, 0.46f, 0.68f, 0.0f},
			{"Rain Forest", 21.0f, ANY, 0.74f, ANY, 0.0f},
			{"Wetland", 0.0f, 20.0f, 0.35f, ANY, 36.0f},
			{"Tropical Shore", 21.0f, ANY, 0.2f, ANY, 30.0f},
		}};

		// How much of a wish is met `past` its end, in units of its softness. Smooth, and never
		// quite nothing, so that every climate has a biome.
		float Falls(float past) {
			const float under = 1.0f + past * past;
			const float half = 1.0f / (under * under);
			return half * half;
		}
		float Meets(float value, float least, float most, float soft) {
			return Falls(std::max({least - value, value - most, 0.0f}) / soft);
		}

		// Metres over a lake at which the biomes of water have as much of a place as this much of
		// the lake round it is to give them. The share of a lake goes from nothing to all within a
		// kilometre or two, so what they have grows evenly with it, all of the way.
		double ShoreAway(double share) {
			// From where on they have all they get, which is past the shore.
			constexpr double WHOLE = 0.75;
			// What that is beside a biome that suits as well, and how `Falls` is turned round.
			constexpr double MOST = double(BY_WATER) / (double(BY_WATER) + 1.0);
			constexpr double SOFT = 36.0;
			const double wet = std::min(share / WHOLE, 1.0) * MOST;
			const double under = std::sqrt(std::sqrt(double(BY_WATER) * (1.0 - wet) / wet));
			return SOFT * std::sqrt(std::max(under - 1.0, 0.0));
		}
	}

	std::span<const PlanetBiomeWish, PLANET_BIOMES> PlanetBiomeTable() {
		return TABLE;
	}

	size_t FindPlanetBiome(std::string_view name) {
		return size_t(std::ranges::find(TABLE, name, &PlanetBiomeWish::Name) - TABLE.begin());
	}

	PlanetBiomeShares PlanetBiomesOf(const PlanetClimate &climate, float overWater) {
		PlanetBiomeShares shares{};
		float total = 0.0f;
		for (size_t index = 0; index < PLANET_BIOMES; ++index) {
			const PlanetBiomeWish &wish = TABLE[index];
			float weight = Meets(climate.Temperature, wish.Coldest, wish.Warmest, SOFT_DEGREES) *
						   Meets(climate.Moisture, wish.Driest, wish.Wettest, SOFT_MOISTURE);
			if (wish.OverWater > 0.0f) weight *= BY_WATER * Meets(overWater, -ANY, 0.0f, wish.OverWater);
			shares[index] = weight;
			total += weight;
		}
		// The largest is over a tenth, so something is always left.
		float left = 0.0f;
		for (float &share : shares) {
			share = std::max(share / total - TRACE, 0.0f);
			left += share;
		}
		for (float &share : shares)
			share /= left;
		return shares;
	}

	double PlanetLakeAway(double share) {
		// Nowhere near it at first, and at its shore from a quarter on.
		constexpr double NEAR = 0.25, FAR = 400.0;
		const double off = std::max(1.0 - share / NEAR, 0.0);
		return FAR * off * off;
	}

	float PlanetOverWaterAt(const PlanetGround &ground, const PlanetPlace &way, double height) {
		double over = double(NO_PLANET_WATER);
		if (ground.Planet().HasSea) over = height - double(ground.Planet().SeaLevel);
		if (const PlanetLake lake = ground.LakeAt(way); lake.Share > 0.0)
			over = std::min(over, height - lake.Level + PlanetLakeAway(lake.Share));
		return float(over);
	}

	PlanetSite PlanetSiteAt(const PlanetGround &ground, const PlanetPlace &way, double height) {
		PlanetSite site;
		PlanetLake lake;
		site.Climate = ground.ClimateAt(way, height, lake);
		const double sea =
			ground.Planet().HasSea ? height - double(ground.Planet().SeaLevel) : double(NO_PLANET_WATER);
		site.OverWater = site.FromWater = float(sea);
		if (lake.Share <= 0.0) return site;
		const double over = height - lake.Level;
		if (!ground.RunsOut(way, lake))
			site.OverWater = float(std::min(sea, over + PlanetLakeAway(lake.Share)));
		site.FromWater = float(std::min(sea, std::max(over, 0.0) + ShoreAway(lake.Share)));
		return site;
	}

	PlanetBiomeShares PlanetBiomesAt(const PlanetGround &ground, const PlanetPlace &way, double height) {
		const PlanetSite site = PlanetSiteAt(ground, way, height);
		return PlanetBiomesOf(site.Climate, site.FromWater);
	}
}
