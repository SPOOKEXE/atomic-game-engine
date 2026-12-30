// The land of a round body. See `PlanetGround.hpp`.

#include "PlanetNoise.hpp"

#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>

#include <algorithm>
#include <cmath>

namespace engine::scene {
	namespace {
		// Waves of a ball without a map, across its radius.
		constexpr double WAVES = 1.6;
		// The finest one is about four metres long.
		constexpr double FINEST = 4.0;
		constexpr int MOST_OCTAVES = 20;

		int OctavesOf(double radius) {
			int octaves = 1;
			for (double wave = radius / WAVES; wave > FINEST && octaves < MOST_OCTAVES; wave *= 0.5)
				++octaves;
			return octaves;
		}
	}

	std::shared_ptr<const PlanetGround>
	PlanetGround::Make(const TerrainPlanet &planet, std::shared_ptr<const PlanetMap> map) {
		auto ground = std::make_shared<PlanetGround>();
		ground->Of = SanitizedPlanet(planet);
		ground->Baked = std::move(map);
		ground->Key = PlanetSignature(ground->Of);
		ground->Top = ground->Of.Relief;
		ground->Bottom = -ground->Of.Relief;
		return ground;
	}

	double PlanetGround::HeightAt(const PlanetPlace &way) const {
		const double noise = detail::Rolling(
			detail::Mix(uint64_t(Of.Seed) + 1),
			{way[0] * WAVES, way[1] * WAVES, way[2] * WAVES},
			OctavesOf(double(Of.Radius))
		);
		return std::clamp(noise * 1.6, -1.0, 1.0) * double(Of.Relief);
	}

	PlanetClimate PlanetGround::ClimateAt(const PlanetPlace &way, double height) const {
		PlanetClimate climate;
		// Colder to the poles by the square of the latitude's sine, whose mean is a third.
		const double cold = (way[1] * way[1] - 1.0 / 3.0) * 45.0;
		const double over = std::max(height - double(Of.SeaLevel), 0.0);
		climate.Temperature = float(double(Of.Temperature) - cold - over * 0.0065);
		const double damp = detail::Rolling(
			detail::Mix(uint64_t(Of.Seed) + 2), {way[0] * 3.0, way[1] * 3.0, way[2] * 3.0}, 5
		);
		climate.Moisture = float(std::clamp(0.5 + damp * 0.8, 0.0, 1.0));
		return climate;
	}
}
