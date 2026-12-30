// The land of a round body. See `PlanetGround.hpp`.
//
// The map gives the shape of the land down to its cells. What is finer is put on here:
// ridges along the folds, furrows down the slope, dunes, and hills and stones on all of it.
// Each has a weight that the map changes smoothly from place to place and none is switched on.
// Last come the shores, which see to it that land beside water stays over it.
//
// `+ - * /`, `floor` and the square root alone: see `IslandGround.cpp`.

#include "PlanetCraters.hpp"
#include "PlanetNoise.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetRivers.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <mutex>
#include <vector>

namespace engine::scene {
	namespace {
		// Waves of a ball without a map, across its radius.
		constexpr double WAVES = 1.6;
		// The finest one is about four metres long.
		constexpr double FINEST = 4.0;
		constexpr int MOST_OCTAVES = 20;
		// The finest furrows, in metres.
		constexpr double NARROWEST = 45.0;
		// Counts up when the same numbers and map come to give other land.
		constexpr uint64_t LAID = 2;
		// How far the ground may lie off the map, as a share of its cell.
		constexpr double OFF = 0.55;

		int OctavesOf(double radius, double finest) {
			int octaves = 1;
			for (double wave = radius / WAVES; wave > finest && octaves < MOST_OCTAVES; wave *= 0.5)
				++octaves;
			return octaves;
		}
		double Dot(const PlanetPlace &a, const PlanetPlace &b) {
			return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
		}
		PlanetPlace Cross(const PlanetPlace &a, const PlanetPlace &b) {
			return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
		}
		PlanetPlace Times(const PlanetPlace &a, double by) {
			return {a[0] * by, a[1] * by, a[2] * by};
		}
		void Add(PlanetPlace &to, const PlanetPlace &what, double by) {
			for (size_t axis = 0; axis < 3; ++axis)
				to[axis] += what[axis] * by;
		}
		// The larger of two, round where they meet.
		double Larger(double a, double b, double round) {
			const double off = a - b;
			return 0.5 * (a + b + std::sqrt(off * off + round * round));
		}
		// Of a body with craters.
		detail::CraterNumbers CratersOn(const TerrainPlanet &planet) {
			return {
				detail::Mix(uint64_t(planet.Seed) + 1),
				double(planet.Radius),
				double(planet.Relief),
				double(planet.Craters)
			};
		}
		// A lattice of its own for each set of waves, or their lattices would show together.
		PlanetPlace Turned(const PlanetPlace &at) {
			return {
				-(at[1] * 0.8 + at[2] * 0.6),
				at[0] * 0.8 + at[1] * 0.36 - at[2] * 0.48,
				at[0] * 0.6 - at[1] * 0.48 + at[2] * 0.64,
			};
		}
	}

	namespace {
		// The rivers of one map on a ball of one size.
		struct KeptRivers {
			uint64_t Map = 0;
			float Radius = 0.0f;
			uint32_t Seed = 0;
			// Whose they are. They are kept for as long as somebody has it.
			std::weak_ptr<const PlanetMap> Of;
			// Null for a map that has none, once `Laid`.
			std::shared_ptr<const PlanetRivers> Rivers;
			std::atomic<bool> Laid{false};
			// Last, so that its task ends before what it writes to.
			parallel::TaskScope Laying{
				"planet rivers", parallel::TaskLane::Background, core::ProfileCategory::Terrain
			};
		};

		// Everybody in a process that makes the same land shares its rivers.
		struct RiverShelf {
			std::mutex Guard;
			std::vector<std::unique_ptr<KeptRivers>> Rows;

			// Of a planet, or null. Call it and use the row under `Guard`.
			KeptRivers *Find(const TerrainPlanet &planet, const std::shared_ptr<const PlanetMap> &map) {
				for (const std::unique_ptr<KeptRivers> &row : Rows)
					if (row->Map == map->Signature() && row->Radius == planet.Radius &&
						row->Seed == planet.Seed) {
						if (row->Of.expired()) row->Of = map;
						return row.get();
					}
				return nullptr;
			}
			KeptRivers &Add(const TerrainPlanet &planet, const std::shared_ptr<const PlanetMap> &map) {
				// Somebody who drags the radius of a planet leaves a net behind at every step.
				constexpr size_t UNUSED = 2;
				size_t unused = 0;
				for (size_t at = Rows.size(); at-- > 0;) {
					const KeptRivers &row = *Rows[at];
					if (!row.Laid.load(std::memory_order_acquire) || row.Laying.Outstanding() > 0) continue;
					if (row.Of.expired() || (row.Rivers.use_count() <= 1 && ++unused > UNUSED))
						Rows.erase(Rows.begin() + ptrdiff_t(at));
				}
				KeptRivers &row = *Rows.emplace_back(std::make_unique<KeptRivers>());
				row.Map = map->Signature(), row.Radius = planet.Radius, row.Seed = planet.Seed;
				row.Of = map;
				return row;
			}
		};
		RiverShelf &Shelf() {
			// Never taken down, for a worker may still be at it when the process ends.
			static RiverShelf *const SHELF = new RiverShelf;
			return *SHELF;
		}
	}

	std::shared_ptr<const PlanetRivers> PlanetGround::LayRivers(const PlanetGround &ground) {
		return PlanetRivers::Make(
			*ground.Baked,
			double(ground.Of.Radius),
			detail::PlacesSeed(ground.Of.Seed),
			[&](const PlanetPlace &way) { return ground.BakedHeightAt(way, 60.0); }
		);
	}

	bool PlanetGround::Ready(const TerrainPlanet &planet, const std::shared_ptr<const PlanetMap> &map) {
		if (map == nullptr) return true;
		const TerrainPlanet of = SanitizedPlanet(planet);
		RiverShelf &shelf = Shelf();
		const std::scoped_lock lock(shelf.Guard);
		KeptRivers *row = shelf.Find(of, map);
		if (row == nullptr) {
			row = &shelf.Add(of, map);
			row->Laying.Start("lay rivers", [row, ground = WithoutRivers(of, map)] {
				row->Rivers = LayRivers(*ground);
				row->Laid.store(true, std::memory_order_release);
			});
		}
		if (row->Laying.Outstanding() > 0) row->Laying.Poll();
		return row->Laid.load(std::memory_order_acquire);
	}

	std::shared_ptr<PlanetGround>
	PlanetGround::WithoutRivers(const TerrainPlanet &planet, std::shared_ptr<const PlanetMap> map) {
		auto ground = std::make_shared<PlanetGround>();
		ground->Of = SanitizedPlanet(planet);
		ground->Key = PlanetSignature(ground->Of);
		ground->Top = ground->Of.Relief;
		ground->Bottom = -ground->Of.Relief;
		if (map != nullptr) {
			const PlanetMapAbout &about = map->About();
			ground->Cell = double(ground->Of.Radius) * (0.5 * std::numbers::pi) / about.Side;
			const double most = double(ground->Of.Radius) * double(PLANET_RELIEF_SHARE);
			ground->Top = std::min(double(about.Highest) + OFF * ground->Cell, most);
			ground->Bottom = std::max(double(about.Lowest) - OFF * ground->Cell, -most);
			ground->Key = std::max<uint64_t>(detail::Mix(ground->Key + map->Signature() + LAID), 1);
			ground->Baked = std::move(map);
		}
		return ground;
	}

	std::shared_ptr<const PlanetGround>
	PlanetGround::Make(const TerrainPlanet &planet, std::shared_ptr<const PlanetMap> map) {
		auto ground = WithoutRivers(planet, std::move(map));
		if (ground->Baked == nullptr) return ground;
		RiverShelf &shelf = Shelf();
		{
			const std::scoped_lock lock(shelf.Guard);
			if (const KeptRivers *row = shelf.Find(ground->Of, ground->Baked);
				row != nullptr && row->Laid.load(std::memory_order_acquire)) {
				ground->Rivers = row->Rivers;
				return ground;
			}
		}
		// Not under the lock, for this waits for workers, and one of those may want ground as well.
		ground->Rivers = LayRivers(*ground);
		const std::scoped_lock lock(shelf.Guard);
		if (const KeptRivers *row = shelf.Find(ground->Of, ground->Baked); row == nullptr) {
			KeptRivers &kept = shelf.Add(ground->Of, ground->Baked);
			kept.Rivers = ground->Rivers;
			kept.Laid.store(true, std::memory_order_release);
		} else if (row->Laid.load(std::memory_order_acquire)) {
			ground->Rivers = row->Rivers;
		}
		return ground;
	}

	double PlanetGround::HeightAt(const PlanetPlace &way) const {
		return HeightAt(way, 0.0);
	}

	double PlanetGround::HeightAt(const PlanetPlace &way, double cell) const {
		if (Baked != nullptr) return BakedHeightAt(way, cell);
		if (Of.Craters > 0.0f)
			return std::clamp(detail::CrateredAt(CratersOn(Of), way, cell, false).Height, Bottom, Top);
		const double noise = detail::Rolling(
			detail::Mix(uint64_t(Of.Seed) + 1),
			{way[0] * WAVES, way[1] * WAVES, way[2] * WAVES},
			OctavesOf(double(Of.Radius), FINEST)
		);
		return std::clamp(noise * 1.6, -1.0, 1.0) * double(Of.Relief);
	}

	double PlanetGround::BakedHeightAt(const PlanetPlace &way, double cell) const {
		// The one that asks for the land without rivers is `PlanetRivers::Make`, before there are any.
		using detail::Mix, detail::Step;
		const uint64_t seed = detail::Mix(uint64_t(Of.Seed) + 3);
		const double radius = double(Of.Radius);
		const PlanetMapPlace place =
			Baked->At(detail::Wavered(detail::PlacesSeed(Of.Seed), way, radius / Cell));
		const PlanetMapAbout &about = Baked->About();
		const double sea = double(about.SeaLevel);
		const PlanetPlace at = Times(way, radius);
		// Of a map that was baked for another size, and so stretched.
		const double stretch = double(about.Radius) / radius;
		PlanetPlace rise = Times(place.Slope, stretch);
		const double given = std::sqrt(Dot(rise, rise));
		double height = place.Height;

		// Little is put on beside water, or a level shore would be all pools and mounds.
		const double over = height - sea;
		const double calm = Mix(0.25, 1.0, Step(0.0, 0.035 * Cell, std::abs(over) - 0.002 * Cell)) *
							(1.0 - 0.8 * Step(0.05, 0.6, place.Lake));
		const double land = about.HasSea ? Step(-0.02 * Cell, 0.02 * Cell, over) : 1.0;
		const double steepLand = Step(0.03, 0.3, given);

		// Furrows down the slope, each smaller set down the slope with the larger ones in it,
		// so gullies join into valleys. See `IslandGround.cpp`.
		PlanetPlace from = at;
		double wave = 1.1 * Cell;
		const auto furrow = [&](uint64_t octave, double share) {
			constexpr double PATCH = 1.25;
			from = Turned(from);
			Add(rise, way, -Dot(rise, way));
			const double square = Dot(rise, rise);
			// Some centimetres less, so that level land has none and costs nothing.
			const double deep =
				0.085 * wave * calm * share * Mix(0.5, 1.0, land) * square / (0.1 + square) - 0.05;
			if (deep > 0.0) {
				const PlanetPlace across = Times(Cross(way, rise), 1.0 / std::sqrt(square));
				const detail::Fold cut = detail::Folds(
					seed + 21 + octave * 0xe7037ed1a0b428dbull,
					Times(from, 1.0 / (wave * PATCH)),
					// The lattice is turned, so the way across is as well.
					Turned(across),
					PATCH
				);
				height += deep * cut.Height;
				Add(rise, across, deep / wave * cut.Rise);
			}
			wave *= 0.47;
		};
		if (wave * 0.4 > cell) furrow(0, 1.0);

		// Ridges along the folds: sharp ones on a young chain and round ones on an old.
		// Close to a sharp crest the way down turns round within some metres, and furrows that
		// turned with it would stand up as walls.
		double clear = 1.0;
		if (const double much = place.Folded * steepLand * calm; much > 0.0) {
			const double wide = 1.5 * Cell;
			constexpr double PATCH = 1.6;
			const PlanetPlace across = Cross(way, place.Fold);
			const detail::Fold fold =
				detail::Folds(seed + 11, Times(at, 1.0 / (wide * PATCH)), across, PATCH);
			const double root = std::sqrt(fold.Height * fold.Height + 0.03);
			const double sharp = Step(0.25, 0.75, place.Folded);
			const double deep = 0.075 * wide * much;
			height += deep * Mix(fold.Height, 1.0 - 2.0 * root, sharp);
			Add(rise, across, deep / wide * fold.Rise * Mix(1.0, -2.0 * fold.Height / root, sharp));
			clear = Mix(1.0, Step(0.0, 0.5, std::abs(fold.Height)), much * sharp);
		}

		for (uint64_t octave = 1; octave < 8 && wave > NARROWEST && wave * 0.4 > cell; ++octave)
			furrow(octave, clear);
		const double steep = std::sqrt(Dot(rise, rise));

		// Hills on level land and stones on steep land, sharp where the rock is bare.
		{
			const double rough =
				Mix(0.0045 + 0.007 * place.Rock, 0.03, Step(0.05, 0.7, steep)) * calm * Mix(0.55, 1.0, land);
			const double bare = place.Rock * Step(0.25, 0.8, steep);
			from = at, wave = std::min(1.9 * Cell, 2'400.0);
			for (int octave = 0; octave < 14 && wave > FINEST && wave > cell; ++octave, wave *= 0.49) {
				from = Turned(from);
				const double by = 1.0 / wave;
				const double noise = detail::Noise(
					seed + 41 + uint64_t(octave) * 0x8ebc6af09c88c6e3ull,
					from[0] * by,
					from[1] * by,
					from[2] * by
				);
				// Tussocks, hollows and knolls stand out more for their size than hills do, or level
				// land would be a floor to somebody on foot.
				const double close =
					Mix(1.0, Mix(4.0, 1.3, Step(0.05, 0.4, steep)), Step(1.0 / 90.0, 1.0 / 30.0, by));
				height +=
					rough * close * wave * Mix(noise, 0.7 - 2.0 * std::sqrt(noise * noise + 0.002), bare);
			}
		}

		// Dunes on dry, soft and level land, across the wind that blows along the belts.
		const double sandy = 1.0 - Step(0.08, 0.2, place.Moisture);
		if (double much = sandy * land * calm * (1.0 - Step(0.05, 0.14, given)) *
						  (1.0 - Step(0.4, 0.62, place.Rock)) * (1.0 - Step(0.75, 0.9, std::abs(way[1])));
			much > 0.0) {
			// They lie together in seas of sand, with bare plains between.
			const double wide = 1.0 / std::max(9.0 * Cell, 3'000.0);
			much *= Step(-0.15, 0.3, detail::Noise(seed + 61, at[0] * wide, at[1] * wide, at[2] * wide));
			if (much > 0.0) {
				constexpr double WAVE = 210.0, PATCH = 2.2, TALL = 24.0;
				const double ring = 1.0 / std::sqrt(way[0] * way[0] + way[2] * way[2]);
				const PlanetPlace wind{way[2] * ring, 0.0, -way[0] * ring};
				const detail::Fold dune =
					detail::Folds(seed + 62, Times(at, 1.0 / (WAVE * PATCH)), wind, PATCH);
				// Long up the wind and short down it.
				const double part =
					std::clamp(0.5 + 0.5 * (0.8 * dune.Height + 0.45 * dune.Height * dune.Behind), 0.0, 1.0);
				height += much * TALL * part * (0.4 + 0.6 * part);
			}
		}

		if (about.HasSea) {
			// Hard rock that falls steeply to the sea stands as a cliff, and all else runs out
			// in a beach.
			const double up = height - sea;
			if (up > 0.0 && up < 90.0) {
				const double cliff = Step(0.025, 0.09, given) * Step(0.42, 0.62, place.Rock);
				const double beach = up * Mix(0.4, 1.0, Step(0.0, 9.0, up));
				const double top = 26.0 * Step(0.2, 2.6, up) * (1.0 - Step(20.0, 90.0, up));
				height = sea + Mix(beach, up + top, cliff);
			}
			// Dry land that no sea is near lies over it, and the sea that no land is near under it.
			// Each bound is gone where there is as much of the one as of the other.
			const auto slack = [&](double share) {
				const double gone = Step(0.0, 0.5, share);
				return 0.03 * Cell * gone / std::max(1.0 - gone, 1.0e-3);
			};
			if (const double wet = std::max(place.Sea, place.Lake); wet < 0.5)
				height = Larger(height, sea + 1.2 - slack(wet), 1.0);
			if (const double dry = 1.0 - place.Sea; dry < 0.5)
				height = -Larger(-height, -(sea - 1.2 + slack(dry)), 1.0);
		}
		if (place.Lake > 0.0) {
			// The shore runs where half of what is round it is lake, and wavers a little. The
			// land keeps over the water as far as the share of the lake tells of it.
			const double by = 1.0 / (0.7 * Cell);
			const double waver = 0.16 * detail::Noise(seed + 71, at[0] * by, at[1] * by, at[2] * by) *
								 Step(0.1, 0.3, place.Lake) * (1.0 - Step(0.7, 0.9, place.Lake));
			// From 0.5 far out to -0.5 in the middle.
			const double off = 0.5 - place.Lake - waver;
			const double near = 0.006 * Cell * off;
			const double far =
				off > 0.0 ? 1.2 * Cell * off : 0.12 * Cell * off - 2.0 * Cell * Step(0.65, 1.0, place.Lake);
			const double fades =
				0.1 * Cell * (1.0 - Step(0.02, 0.14, place.Lake)) * (1.0 + 0.05 / place.Lake);
			height = std::clamp(
				height, place.Water + std::min(near, far) - fades, place.Water + std::max(near, far) + fades
			);
		}
		// Last, for a river runs through the shore it comes to.
		if (Rivers != nullptr && cell < Rivers->Reach())
			height =
				Rivers->Carve(way, Baked->CellAt(way), height, place.Rock, given, {place.Lake, place.Water});
		return std::clamp(height, Bottom, Top);
	}

	bool PlanetGround::RiverAt(const PlanetPlace &way, double within, PlanetRiver &out) const {
		return Rivers != nullptr && Rivers->At(way, Baked->CellAt(way), within, out);
	}

	PlanetLake PlanetGround::LakeAt(const PlanetPlace &way) const {
		if (Baked == nullptr) return {};
		// As `BakedHeightAt` asks, or the water would lie beside its hollow.
		const PlanetMapPlace place =
			Baked->At(detail::Wavered(detail::PlacesSeed(Of.Seed), way, double(Of.Radius) / Cell));
		if (place.Lake <= 0.0) return {};
		// Its water ends where a river that comes out of it begins to fall.
		if (PlanetRiver river;
			Rivers != nullptr && Rivers->At(way, Baked->CellAt(way), Rivers->Reach(), river) &&
			std::abs(river.Source - place.Water) < 0.01 && river.Surface < place.Water - 0.02)
			return {};
		return {place.Lake, place.Water};
	}

	// `TerrainClimateAt` of `terrain-weights.glsl` is the same.
	double PlanetGround::EvenTemperatureAt(const PlanetPlace &way, double height) const {
		// Colder to the poles by the square of the latitude's sine, whose mean is a third.
		const double cold = (way[1] * way[1] - 1.0 / 3.0) * 45.0;
		const double over = std::max(height - double(Of.SeaLevel), 0.0);
		return double(Of.Temperature) - cold - over * 0.0065;
	}

	PlanetClimate PlanetGround::ClimateAt(const PlanetPlace &way, double height) const {
		PlanetClimate climate;
		climate.Temperature = float(EvenTemperatureAt(way, height));
		if (Baked == nullptr && Of.Craters > 0.0f) {
			const detail::CrateredGround ground = detail::CrateredAt(CratersOn(Of), way, 0.0, true);
			climate.Rock = float(std::clamp(0.5 - 0.5 * ground.Dark + 0.5 * ground.Bright, 0.0, 1.0));
			if (!Of.HasAir) {
				climate.Moisture = 0.0f;
				return climate;
			}
		}
		if (Baked == nullptr) {
			const double damp = detail::Rolling(
				detail::Mix(uint64_t(Of.Seed) + 2), {way[0] * 3.0, way[1] * 3.0, way[2] * 3.0}, 5
			);
			climate.Moisture = float(std::clamp(0.5 + damp * 0.8, 0.0, 1.0));
			return climate;
		}
		const double cells = double(Of.Radius) / Cell;
		const PlanetMapPlace place = Baked->At(detail::Wavered(detail::PlacesSeed(Of.Seed), way, cells));
		const uint64_t seed = detail::Mix(uint64_t(Of.Seed) + 4);
		// Its borders are ragged, down to some hundred metres, or they would run as drawn.
		const double ragged = detail::Rolling(seed, Times(way, 7.0), 5);
		climate.Temperature += float(4.5 * ragged);
		const double by = 1.0 / std::max(24.0 * Cell, 2'000.0) * double(Of.Radius);
		const double patches = detail::Rolling(seed + 1, Times(way, by), 6);
		const double damp = place.Moisture;
		climate.Moisture = float(
			std::clamp(damp + (0.1 + 1.5 * damp * (1.0 - damp)) * (0.75 * patches + 0.2 * ragged), 0.0, 1.0)
		);
		climate.Rock = float(std::clamp(place.Rock + 0.3 * patches, 0.0, 1.0));
		return climate;
	}
}
