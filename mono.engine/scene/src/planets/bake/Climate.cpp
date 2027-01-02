// See `Climate.hpp`.

#include "Climate.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace engine::scene::bake {
	double WarmthAt(const TerrainPlanet &planet, const Vec &way, double metresOverSea) {
		return double(planet.Temperature) - (way.Y * way.Y - 1.0 / 3.0) * 45.0 -
			   std::max(metresOverSea, 0.0) * 0.0065;
	}
	double ThirstOf(double celsius) {
		return std::clamp(0.22 + 0.052 * celsius, 0.1, 2.2);
	}

	std::vector<float> RainOver(
		const TerrainPlanet &planet, const Grid &grid, const std::vector<float> &heights, const Watch &watch
	) {
		const uint64_t seed = detail::Mix(uint64_t(planet.Seed) + 0x5be0cd19137e2179ull);
		const size_t count = grid.Count;
		const double apart = 0.5 * std::numbers::pi / grid.Side;
		// Where the wind at a cell comes from, as four cells and their shares, and what it does
		// there on the whole.
		struct Air {
			std::array<uint32_t, 4> From{};
			std::array<float, 4> Share{};
			// How much of its water it lets go of on its way through, and how much it can hold.
			float Falls = 0.0f, Holds = 1.0f, Fills = 0.0f;
		};
		std::vector<Air> air(count);
		// Heights as the wind meets them, smoothed.
		std::vector<float> smooth(count), next(count);
		Each(count, 512, [&](size_t cell) { smooth[cell] = std::max(heights[cell], 0.0f); });
		for (int round = 0; round < 2; ++round) {
			Each(count, 512, [&](size_t cell) {
				double sum = 2.0 * double(smooth[cell]), total = 2.0;
				for (uint32_t way = 0; way < 8; ++way)
					if (const uint32_t beside = grid.Beside(uint32_t(cell), way);
						beside != PlanetMap::NO_CELL)
						sum += double(smooth[beside]), total += 1.0;
				next[cell] = float(sum / total);
			});
			smooth.swap(next);
		}
		// A planet of another size has mountains of another height, and its air is as thick.
		const double tall = 1.0 / std::clamp(double(planet.Radius) / 600'000.0, 1.0e-3, 1.0);

		Each(count, 256, [&](size_t cell) {
			const Vec way = grid.WayOf(cell);
			const Vec east = Unit(Cross({0.0, 1.0, 0.0}, way), {1.0, 0.0, 0.0});
			const Vec north = Cross(way, east);
			// The belts lie a little to the north or the south from place to place.
			const double angle = std::asin(std::clamp(way.Y, -1.0, 1.0)) * (180.0 / std::numbers::pi) +
								 7.0 * Hills(seed + 1, way, 6'000.0, 3);
			const double side = angle < 0.0 ? -1.0 : 1.0, off = std::abs(angle);
			// From the east near the equator, from the west in the middle, from the east at a pole.
			const double trade = 1.0 - Step(24.0, 36.0, off), pole = Step(56.0, 68.0, off);
			const double west = 1.0 - trade - pole;
			const double alongEast = west - 0.95 * trade - 0.6 * pole;
			const double alongNorth = side * (0.5 * west - 0.5 * trade - 0.45 * pole);
			const Vec gusts{
				Hills(seed + 2, way, 3'500.0, 3),
				Hills(seed + 3, way, 3'500.0, 3),
				Hills(seed + 4, way, 3'500.0, 3)
			};
			Vec wind = east * alongEast + north * alongNorth + Level(gusts, way) * 0.75;
			const double speed = std::clamp(Length(wind), 0.25, 1.3);
			wind = Unit(wind, east);
			Air &to = air[cell];
			for (size_t part = 0; part < 4; ++part) {
				// A little apart, so that it spreads as it goes.
				const Vec cross = Cross(way, wind) * ((double(part) - 1.5) * 0.55);
				to.From[part] = grid.CellAt(Unit(way - (wind + cross) * (1.15 * apart)));
				to.Share[part] = part == 1 || part == 2 ? 0.34f : 0.16f;
			}
			const double before = double(smooth[to.From[1]]) + double(smooth[to.From[2]]);
			const double climb = std::max(double(smooth[cell]) - 0.5 * before, 0.0) * tall;
			// Air rises at the equator and in the middle belts, and sinks at 28 degrees.
			double rises = 1.05 * std::exp(-(off / 11.0) * (off / 11.0)) +
						   0.62 * std::exp(-((off - 50.0) / 13.0) * ((off - 50.0) / 13.0)) +
						   0.3 * Step(60.0, 75.0, off) + 0.06;
			// Here and there the land draws wet air in all the same, as where a monsoon blows.
			rises += 0.4 * Step(-0.1, 0.9, Hills(seed + 5, way, 5'500.0, 3)) * trade;
			// Land warms up by day, and what is wet over it falls sooner.
			const double land = heights[cell] >= 0.0f ? 2.6 : 1.0;
			const double kilometres = apart * EARTH;
			to.Falls = float(
				1.0 - std::exp(-kilometres * (land * rises / 1'300.0) - climb / 1'800.0 * (0.3 + 0.7 * rises))
			);
			const double warm = WarmthAt(planet, way, double(heights[cell]) * tall);
			// Warm air holds more: twice as much for every ten degrees.
			to.Holds = float(std::exp2((warm - 15.0) / 11.0));
			const bool wet = heights[cell] < 0.0f && planet.HasSea;
			const double ice = Step(-12.0, 0.0, warm);
			to.Fills = float(wet ? (0.05 + 0.95 * ice) * (1.0 - std::exp(-kilometres * speed / 420.0)) : 0.0);
		});

		// Water in the air, let run until it is the same from round to round.
		std::vector<float> water(count, 0.3f), fallen(count, 0.0f), wetter(count);
		const int rounds = int(5.0 / apart * 0.55) + 40;
		for (int round = 0; round < rounds; ++round) {
			if (round % 16 == 0 && !watch.Tell(PlanetBakeStep::Climate, double(round) / rounds)) return {};
			Each(count, 512, [&](size_t cell) {
				const Air &at = air[cell];
				double held = 0.0;
				for (size_t part = 0; part < 4; ++part)
					held += double(at.Share[part]) * double(water[at.From[part]]);
				held += (double(at.Holds) - held) * double(at.Fills) * (held < double(at.Holds) ? 1.0 : 0.0);
				double falls = held * double(at.Falls);
				held -= falls;
				// What the air cannot hold rains out over some way.
				if (held > double(at.Holds)) {
					const double more = 0.4 * (held - double(at.Holds));
					falls += more, held -= more;
				}
				// Woods and wet ground give some of it back.
				held += 0.62 * falls * (heights[cell] >= 0.0f ? 1.0 : 0.0);
				wetter[cell] = float(held), fallen[cell] = float(falls);
			});
			water.swap(wetter);
		}
		// From water in the air to metres a year, smoothed a little.
		const double metres = 11.0 * (0.5 * std::numbers::pi / 128.0) / apart;
		Each(count, 512, [&](size_t cell) { fallen[cell] = float(double(fallen[cell]) * metres); });
		for (int round = 0; round < 2; ++round) {
			Each(count, 512, [&](size_t cell) {
				double sum = 4.0 * double(fallen[cell]), total = 4.0;
				for (uint32_t way = 0; way < 8; ++way)
					if (const uint32_t beside = grid.Beside(uint32_t(cell), way);
						beside != PlanetMap::NO_CELL)
						sum += double(fallen[beside]), total += 1.0;
				next[cell] = float(std::min(sum / total, 9.0));
			});
			fallen.swap(next);
		}
		return fallen;
	}
}
