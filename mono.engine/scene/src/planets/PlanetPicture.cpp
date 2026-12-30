// The climate of a round body as a cube picture. See `PlanetPicture.hpp`.

#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetPicture.hpp>

#include <algorithm>
#include <cmath>

namespace engine::scene {
	PlanetTexel PlanetTexelAt(const PlanetGround &ground, const PlanetPlace &way) {
		// The height takes nothing but its own degrees off, so any will do.
		const PlanetClimate climate = ground.ClimateAt(way, 0.0);
		const double waver = double(climate.Temperature) - ground.EvenTemperatureAt(way, 0.0);
		const auto part = [](float share) { return uint8_t(std::clamp(share, 0.0f, 1.0f) * 255.0f + 0.5f); };
		return {
			part(climate.Moisture),
			part(climate.Rock),
			uint8_t(std::lround(std::clamp(waver / double(PLANET_PICTURE_WAVER), -1.0, 1.0) * 127.0) + 128),
			255
		};
	}

	uint32_t PlanetPictureSide(const PlanetGround &ground) {
		return ground.Map() != nullptr ? std::clamp(ground.Map()->About().Side / 2, 256u, 2048u) : 256u;
	}

	PlanetPlace PlanetPictureWay(uint32_t side, uint32_t face, uint32_t row, uint32_t column) {
		const double x = (2.0 * column + 1.0) / side - 1.0, y = (2.0 * row + 1.0) / side - 1.0;
		const double length = 1.0 / std::sqrt(x * x + y * y + 1.0);
		const double u = x * length, v = y * length;
		switch (face) {
		case 0:
			return {length, -v, -u};
		case 1:
			return {-length, -v, u};
		case 2:
			return {u, length, v};
		case 3:
			return {u, -length, -v};
		case 4:
			return {u, -v, length};
		default:
			return {-u, -v, -length};
		}
	}

	void PaintPlanetPicture(
		const PlanetGround &ground, uint32_t side, uint32_t first, std::span<PlanetTexel> out
	) {
		for (size_t at = 0; at < out.size(); ++at) {
			const uint32_t row = first + uint32_t(at / side);
			out[at] =
				PlanetTexelAt(ground, PlanetPictureWay(side, row / side, row % side, uint32_t(at % side)));
		}
	}
}
