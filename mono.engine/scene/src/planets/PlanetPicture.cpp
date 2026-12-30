// The climate of a round body as a cube picture. See `PlanetPicture.hpp`.

#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetPicture.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace engine::scene {
	namespace {
		// @param x, y From -1 to 1 over a face. A little more than that is on the plane of the face too.
		PlanetPlace WayOnFace(uint32_t face, double x, double y) {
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

		double Dot(const PlanetPlace &a, const PlanetPlace &b) {
			return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
		}

		// How steep the ground is in whole rows of one face, from the heights of the texels beside each.
		void PaintRelief(
			const PlanetGround &ground,
			uint32_t side,
			uint32_t face,
			uint32_t first,
			std::span<PlanetTexel> out
		) {
			const double radius = double(ground.Planet().Radius), texel = 2.0 / side;
			const size_t rows = out.size() / side, wide = size_t(side) + 2;
			std::vector<PlanetPlace> ways((rows + 2) * wide);
			std::vector<double> heights(ways.size());
			for (size_t row = 0; row < rows + 2; ++row)
				for (size_t column = 0; column < wide; ++column) {
					const size_t at = row * wide + column;
					ways[at] = WayOnFace(
						face, (double(column) - 0.5) * texel - 1.0, (double(first + row) - 0.5) * texel - 1.0
					);
					heights[at] = ground.HeightAt(ways[at], texel * radius);
				}
			const auto byte = [](double slope) {
				const double part = std::clamp(slope / double(PLANET_PICTURE_STEEPEST), -1.0, 1.0);
				return uint8_t(std::lround(part * 127.0) + 128);
			};
			for (size_t row = 0; row < rows; ++row)
				for (size_t column = 0; column < side; ++column) {
					const size_t at = (row + 1) * wide + column + 1;
					const PlanetPlace &way = ways[at], east = PlanetEastOf(way);
					const PlanetPlace north{
						way[1] * east[2] - way[2] * east[1],
						way[2] * east[0] - way[0] * east[2],
						way[0] * east[1] - way[1] * east[0]
					};
					// How far the texels to both sides are to the east and to the north, and higher.
					const auto across = [&](size_t step) {
						const PlanetPlace &to = ways[at + step], &from = ways[at - step];
						const PlanetPlace off{to[0] - from[0], to[1] - from[1], to[2] - from[2]};
						return std::array<double, 3>{
							Dot(off, east) * radius,
							Dot(off, north) * radius,
							heights[at + step] - heights[at - step]
						};
					};
					const auto u = across(1), v = across(wide);
					const double over = 1.0 / (u[0] * v[1] - u[1] * v[0]);
					PlanetTexel &texelOf = out[row * side + column];
					texelOf.Moisture = byte((u[2] * v[1] - v[2] * u[1]) * over);
					texelOf.Waver = byte((v[2] * u[0] - u[2] * v[0]) * over);
				}
		}
	}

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
		if (ground.Map() != nullptr) return std::clamp(ground.Map()->About().Side / 2, 256u, 2048u);
		const TerrainPlanet &planet = ground.Planet();
		if (planet.Craters <= 0.0f) return 256u;
		// Rays of dust are thinner than belts of climate.
		if (planet.Radius >= PLANET_HEAVY) return 512u;
		return planet.HasAir ? 256u : 0u;
	}

	bool PlanetPictureHasRelief(const PlanetGround &ground) {
		return ground.Map() == nullptr && ground.Planet().Craters > 0.0f && !ground.Planet().HasAir &&
			   PlanetPictureSide(ground) != 0;
	}

	PlanetPlace PlanetEastOf(const PlanetPlace &way) {
		const double level = std::sqrt(way[0] * way[0] + way[2] * way[2]);
		if (level < 1.0e-6) return {1.0, 0.0, 0.0};
		return {way[2] / level, 0.0, -way[0] / level};
	}

	PlanetPlace PlanetPictureWay(uint32_t side, uint32_t face, uint32_t row, uint32_t column) {
		return WayOnFace(face, (2.0 * column + 1.0) / side - 1.0, (2.0 * row + 1.0) / side - 1.0);
	}

	void PaintPlanetPicture(
		const PlanetGround &ground, uint32_t side, uint32_t first, std::span<PlanetTexel> out
	) {
		for (size_t at = 0; at < out.size(); ++at) {
			const uint32_t row = first + uint32_t(at / side);
			out[at] =
				PlanetTexelAt(ground, PlanetPictureWay(side, row / side, row % side, uint32_t(at % side)));
		}
		if (!PlanetPictureHasRelief(ground)) return;
		for (size_t done = 0; done < out.size();) {
			const uint32_t row = first + uint32_t(done / side);
			const uint32_t rows = std::min(uint32_t((out.size() - done) / side), side - row % side);
			PaintRelief(ground, side, row / side, row % side, out.subspan(done, size_t(rows) * side));
			done += size_t(rows) * side;
		}
	}
}
