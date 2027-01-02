// See `engine/scene/terrain/TerrainIsles.hpp`.
//
// Every machine must come to the same bits, so this file uses `+ - * /`, `floor` and the
// square root alone. `CMakeLists.txt` keeps the compiler from fusing its products.

#include "GroundNoise.hpp"
#include "IsleMap.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace engine::scene {
	namespace {
		using namespace detail;

		// Metres under the sea that its bed never quite reaches, far from all land.
		constexpr double DEEPEST = 46.0;
		// The highest that a stack, a dune or a crag stands over the land of the map.
		constexpr double OVER = 40.0;

		// The larger of two, and in between over `width` where they are near each other.
		double Joined(double a, double b, double width) {
			const double part = std::max(width - std::abs(a - b), 0.0) / width;
			return std::max(a, b) + part * part * width * 0.25;
		}

		// What the maps of all islands say of a place, together.
		struct Lay {
			double Height = 0.0, Inland = -1.0e9, Cliff = 0.0, Low = 0.0;
			double SlopeX = 0.0, SlopeZ = 0.0;
			// Of the islands there, by how much they count.
			double Rugged = 0.0, Coast = 0.0, Beach = 0.0;
			bool Known = false;
		};

		// The bed of the sea so many metres from land.
		double BedAt(double away) {
			return -DEEPEST * away / (away + 850.0);
		}

		// Ledges: rises and near level steps, `high` metres from one to the next. No two bands
		// are alike: some hardly show, and their edges lie where the rock was laid down.
		double Ledges(uint64_t seed, double height, double high) {
			const double step = height / high, whole = std::floor(step), part = step - whole;
			const uint64_t band = Hash(seed, int64_t(whole), 0);
			const double hard = 0.5 + 0.5 * Part(band, 0), at = 0.2 + 0.25 * (0.5 + 0.5 * Part(band, 20));
			return (whole + Mix(part, Step(at, at + 0.5, part), 0.9 * hard)) * high;
		}

		// Rocks that stand alone in the sea, one at most to a cell. How high the highest one
		// at a place stands over the sea, or `bed` for none.
		//
		// @param some The share of the cells that have one.
		// @param wide,high Metres across and over the sea, least and most.
		// @param here How much of the width a rock has at this place, 0 to 1, so that they end
		//             where none belong and none is cut through.
		double RocksAt(
			uint64_t seed,
			double x,
			double z,
			double bed,
			double cell,
			double some,
			std::array<double, 2> wide,
			std::array<double, 2> high,
			double sharp,
			double here
		) {
			const double lowX = std::floor(x / cell), lowZ = std::floor(z / cell);
			double most = bed;
			for (int up = -1; up <= 1; ++up)
				for (int right = -1; right <= 1; ++right) {
					const uint64_t hash = Hash(seed, int64_t(lowX) + right, int64_t(lowZ) + up);
					if (0.5 + 0.5 * Part(hash, 40) >= some) continue;
					const uint64_t more = Mix(hash);
					const double fromX = x - (lowX + right + 0.5 + 0.3 * Part(hash, 0)) * cell;
					const double fromZ = z - (lowZ + up + 0.5 + 0.3 * Part(hash, 20)) * cell;
					const double size = 0.5 + 0.5 * Part(more, 0);
					const double radius = Mix(wide[0], wide[1], size);
					const double away = Length(fromX, fromZ);
					if (away > radius * 1.7) continue;
					// No rock is round.
					const double edge =
						here * radius * (1.0 + 0.5 * Rolling(seed + 5, x, z, radius * 1.3, 3));
					const double inside = std::clamp(1.0 - away / edge, 0.0, 1.0);
					const double top =
						Mix(high[0], high[1], size * size * 0.6 + 0.4 * (0.5 + 0.5 * Part(more, 20)));
					if (inside <= 0.0) continue;
					const double rise = std::min(inside * sharp, 1.0);
					const double rough = 1.0 + 0.45 * Rolling(seed + 6, x, z, 13.0, 3) * inside;
					most = std::max(most, Mix(bed, top * rough, rise * (1.7 - 0.7 * rise)));
				}
			return most;
		}

		// Dells in gentle land, one at most to a cell, in which a pond can stand. How deep a
		// place lies in one.
		//
		// @param level 0 to 1, how level the land is.
		double DellAt(uint64_t seed, double x, double z, double level) {
			constexpr double CELL = 270.0;
			if (level <= 0.0) return 0.0;
			const double lowX = std::floor(x / CELL), lowZ = std::floor(z / CELL);
			const uint64_t hash = Hash(seed, int64_t(lowX), int64_t(lowZ));
			if (Part(hash, 40) < 0.0) return 0.0;
			const double radius = 52.0 + 14.0 * Part(Mix(hash), 0);
			// So far from the sides of its cell that none reaches the next.
			const double fromX = x - (lowX + 0.5 + 0.18 * Part(hash, 0)) * CELL;
			const double fromZ = z - (lowZ + 0.5 + 0.18 * Part(hash, 20)) * CELL;
			const double away = Length(fromX, fromZ);
			if (away > radius * 1.25) return 0.0;
			const double inside =
				1.0 - Step(0.0, 1.0, away / (radius * (1.0 + 0.8 * Rolling(seed + 1, x, z, 85.0, 3))));
			return 8.0 * level * inside;
		}

		Lay LayAt(
			std::span<const TerrainIsland> islands,
			std::span<const std::shared_ptr<const IsleMap>> maps,
			double x,
			double z
		) {
			Lay out;
			for (size_t index = 0; index < maps.size(); ++index) {
				const TerrainIsland &island = islands[index];
				const double atX = x - island.Position.X, atZ = z - island.Position.Z;
				const IsleMap::Place place = maps[index]->At(atX, atZ);
				if (!place.Known) {
					out.Inland = out.Known ? Joined(out.Inland, place.Inland, 90.0)
										   : std::max(out.Inland, place.Inland);
					continue;
				}
				if (!out.Known) {
					const double inland = std::max(out.Inland, place.Inland);
					out = {
						place.Height,
						inland,
						place.Cliff,
						place.Low,
						place.SlopeX,
						place.SlopeZ,
						double(island.Ruggedness),
						double(island.Coast),
						double(island.Beach),
						true
					};
					continue;
				}
				// The island a place lies further inside of says what kind of land it is.
				const double share = Step(-120.0, 120.0, place.Inland - out.Inland);
				out.Inland = Joined(out.Inland, place.Inland, 90.0);
				const double over = Step(-14.0, 14.0, place.Height - out.Height);
				out.SlopeX = Mix(out.SlopeX, place.SlopeX, over);
				out.SlopeZ = Mix(out.SlopeZ, place.SlopeZ, over);
				out.Height = Joined(
					out.Height, place.Height, std::clamp(2.0 * std::min(out.Height, place.Height), 0.01, 14.0)
				);
				out.Cliff = Mix(out.Cliff, place.Cliff, share);
				out.Low = Mix(out.Low, place.Low, share);
				out.Rugged = Mix(out.Rugged, double(island.Ruggedness), share);
				out.Coast = Mix(out.Coast, double(island.Coast), share);
				out.Beach = Mix(out.Beach, double(island.Beach), share);
			}
			return out;
		}

		// The ground of a place, from what the maps say and what is too small for them.
		double Shape(uint64_t seed, uint64_t rocks, double x, double z, const Lay &lay) {
			if (lay.Inland < -420.0 || !lay.Known) {
				const double bed = BedAt(-lay.Inland);
				return bed * (1.0 + 0.16 * Rolling(seed + 2, x, z, 700.0, 4));
			}
			const double cliff = lay.Cliff;
			// Nooks too small for the map. A cliff has more of them than a beach.
			const double nooks = Rolling(seed + 3, x, z, 64.0, 4);
			const double inland = lay.Inland + nooks * Mix(6.0, 17.0, cliff) * Mix(0.5, 1.2, lay.Coast);

			double sea = 0.0;
			if (inland < 60.0) {
				const double away = std::max(-inland, 0.0);
				// Deep water comes close to a cliff, and lies far out from a beach.
				sea = BedAt(away) * (1.0 + 0.16 * Rolling(seed + 2, x, z, 700.0, 4)) -
					  5.0 * cliff * Step(4.0, 40.0, away) * (1.0 - Step(120.0, 390.0, away));
				if (away > 30.0)
					sea += 0.5 * Rolling(seed + 13, x, z, 90.0, 3) * Step(30.0, 90.0, away) *
						   (1.0 - Step(250.0, 390.0, away));
				if (lay.Coast > 0.05 && lay.Inland < 0.0) {
					// Stacks off a cliff, and further out rocks the waves break on.
					const double near =
						Step(-150.0, -80.0, lay.Inland) * (1.0 - Step(-34.0, -14.0, lay.Inland));
					const double stacks = near * Step(0.2, 0.6, cliff);
					if (stacks > 0.2)
						sea = RocksAt(
							rocks + 4,
							x,
							z,
							sea,
							74.0,
							0.55 * lay.Coast,
							{7.0, 17.0},
							{4.0, 30.0},
							2.2,
							stacks
						);
					// They lie in shoals, with open water between.
					const double far = Step(-420.0, -330.0, lay.Inland) *
									   (1.0 - Step(-90.0, -40.0, lay.Inland)) *
									   Step(0.12, 0.3, Rolling(rocks + 6, x, z, 620.0, 2));
					if (far > 0.2)
						sea = RocksAt(
							rocks + 5, x, z, sea, 92.0, 0.75 * lay.Coast, {7.0, 40.0}, {-3.5, 5.5}, 1.5, far
						);
				}
				if (inland <= -30.0) return sea;
			}

			// Gullies and crags on the land of the map, down its own slope.
			double land = lay.Height;
			const double slope = Length(lay.SlopeX, lay.SlopeZ);
			// Plains stand a little over the sea, and gentle land rolls.
			const double back = Step(lay.Beach, 320.0, inland);
			land += 7.0 * lay.Low * back;
			const double gentle = 1.0 - Step(0.06, 0.24, slope);
			if (gentle * back > 0.0) {
				land += 5.0 * gentle * back * Rolling(seed + 18, x, z, 210.0, 3);
				land -= DellAt(seed + 19, x, z, 1.0 - Step(0.1, 0.2, slope)) * back;
			}
			double downX = lay.SlopeX, downZ = lay.SlopeZ, steep = slope;
			if (slope > 0.02) {
				double wave = 74.0, turnX = 0.921, turnZ = 0.3895760259565;
				for (int octave = 0; octave < 3; ++octave, wave *= 0.5) {
					const Furrow cut = Furrows(
						seed + 7 + uint64_t(octave) * 0xe7037ed1a0b428dbull,
						(x * turnX - z * turnZ) / wave + 0.37 * octave,
						(x * turnZ + z * turnX) / wave + 0.71 * octave,
						(downX * turnX - downZ * turnZ) / steep,
						(downX * turnZ + downZ * turnX) / steep
					);
					const double deep =
						wave * Mix(0.02, 0.125, lay.Rugged) * steep * steep / (0.16 + steep * steep);
					land += cut.Height * deep;
					downX += (cut.X * turnX + cut.Z * turnZ) * deep / wave;
					downZ += (cut.Z * turnX - cut.X * turnZ) * deep / wave;
					steep = std::max(Length(downX, downZ), 1.0e-6);
					const double turned = turnX * 0.8 - turnZ * 0.6;
					turnZ = turnX * 0.6 + turnZ * 0.8;
					turnX = turned;
				}
			}
			const double rough = Rolling(seed + 9, x, z, 52.0, 5);
			// Rock stands out of the steepest land, and not all along it.
			double crags = Step(0.62, 1.1, slope) * lay.Rugged;
			if (crags > 0.0) crags *= Step(-0.12, 0.4, Rolling(seed + 17, x, z, 310.0, 3));
			land +=
				rough * Mix(0.9, 0.45, lay.Low) * (1.0 + 2.2 * std::min(slope, 1.2)) + rough * crags * 7.0;
			if (crags > 0.0) {
				const double lies = 9.0 * nooks + 0.06 * (x + 0.6 * z);
				land = Mix(land, Ledges(seed, land + lies, 15.0) - lies, 0.75 * std::min(crags * 1.6, 1.0));
			}
			land = std::max(land, 0.6);

			if (inland > 700.0) return land;
			// A beach: out of the water, over its crest, dunes, and up to the land.
			double shore = 0.0;
			if (cliff < 0.999) {
				const double wide = lay.Beach * (1.0 + 0.5 * Rolling(seed + 14, x, z, 240.0, 2));
				const double up = std::max(inland, 0.0) / wide;
				double sand = 1.9 * (up < 1.0 ? up * (2.0 - up) : 1.0) + 0.012 * std::max(inland - wide, 0.0);
				const double dunes = Step(0.75, 1.25, up) * (1.0 - Step(wide + 55.0, wide + 130.0, inland));
				if (dunes > 0.0) {
					const double lumps = Rolling(seed + 15, x, z, 31.0, 3);
					sand += dunes * std::max(1.6 + 4.2 * lumps, 0.0) * Step(8.0, 30.0, lay.Beach);
				}
				const double rises = Step(0.0, 1.0, (inland - wide * 1.1) / (34.0 + 1.4 * land));
				shore = Mix(std::min(sand, land + 2.5), land, rises);
				if (inland <= 0.0) shore = sea;
			}
			// A cliff: rocks at its foot, a face with ledges, and a round edge on top.
			double wall = 0.0;
			if (cliff > 0.001) {
				const double foot =
					1.6 * Step(-16.0, 5.0, inland) * (0.6 + 1.6 * Rolling(seed + 16, x, z, 9.0, 3));
				// Buttresses stand out of it and clefts run up between them.
				const double cleft = Rolling(seed + 20, x, z, 38.0, 3);
				const double within = inland - 3.0 - 9.0 * Step(-0.1, 0.45, cleft) * Step(12.0, 60.0, land);
				const double face = std::clamp(within / (5.0 + 0.34 * land), 0.0, 1.0);
				const double rise = land * (1.0 - (1.0 - face) * (1.0 - face) * (1.0 - 0.4 * face));
				const double lies = 5.0 * nooks + 0.05 * (x - 0.7 * z);
				// Thick beds of rock with thin ones in them.
				const double thick = Ledges(seed + 1, rise + lies, 21.0);
				const double band = Mix(thick, Ledges(seed + 21, thick, 6.0), 0.5) - lies;
				const double bare = Step(0.0, 0.08, face) * (1.0 - Step(0.75, 1.0, face));
				wall = std::max(Mix(rise, band, 0.9 * bare), inland < 24.0 ? foot : 0.0);
				if (inland <= 3.0)
					wall = std::max(
						Mix(sea, 0.3, Step(-26.0, 3.0, inland)), Mix(sea, foot, Step(-16.0, -4.0, inland))
					);
			}
			const double height = Mix(shore, wall, cliff);
			return inland <= 0.0 ? std::max(height, sea) : height;
		}
	}

	std::shared_ptr<const TerrainIsles>
	TerrainIsles::Grow(std::span<const TerrainIsland> islands, uint64_t seed) {
		auto made = std::make_shared<TerrainIsles>();
		std::vector<TerrainIsland> rows;
		for (const TerrainIsland &island : islands.first(std::min(islands.size(), MAXIMUM_TERRAIN_ISLANDS)))
			rows.push_back(SanitizedIsland(island));
		if (rows.empty()) rows.push_back({.Seed = uint32_t(seed)});
		double highest = 0.0;
		for (const TerrainIsland &island : rows) {
			made->Maps.push_back(IsleMap::Of(island));
			made->Islands.push_back(island);
			highest = std::max(highest, double(island.Height));
			for (const double at : {std::abs(double(island.Position.X)), std::abs(double(island.Position.Z))})
				made->Side = std::max(made->Side, at + made->Maps.back()->Half());
		}
		made->Seed = Mix(seed + 0x2f4a7c15d1b54a33ull);
		made->Rocks = made->Seed;
		for (const TerrainIsland &island : rows)
			made->Rocks += Mix(island.Seed + 0x51ed270b7a3c9e15ull);
		made->Key = TerrainIslesSignature(islands, seed);
		made->Reach = float(highest * 1.25 + OVER + DEEPEST);
		return made;
	}

	float TerrainIsles::HeightAt(double x, double z) const {
		if (!std::isfinite(x) || !std::isfinite(z)) return float(-DEEPEST);
		return float(
			std::clamp(Shape(Seed, Rocks, x, z, LayAt(Islands, Maps, x, z)), -double(Reach), double(Reach))
		);
	}
	float TerrainIsles::InlandAt(double x, double z) const {
		if (!std::isfinite(x) || !std::isfinite(z)) return -1.0e9f;
		return float(LayAt(Islands, Maps, x, z).Inland);
	}
}
