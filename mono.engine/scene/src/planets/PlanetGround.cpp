// The land of a round body. See `PlanetGround.hpp`.
//
// The map gives the shape of the land down to its cells. What is finer is put on here:
// ridges along the folds, furrows down the slope, dunes, and hills and stones on all of it.
// Each has a weight that the map changes smoothly from place to place and none is switched on.
// Last come the shores, which see to it that land beside water stays over it.
//
// `+ - * /`, `floor` and the square root alone: see `IslandGround.cpp`.

#include "PlanetCraters.hpp"
#include "PlanetGrid.hpp"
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
#include <span>
#include <type_traits>
#include <vector>

namespace engine::scene::detail {
	// What `LandHeight` goes by.
	struct LandNumbers {
		const PlanetMap *Map = nullptr;
		// Null where none run.
		const PlanetRivers *Rivers = nullptr;
		uint32_t Seed = 0;
		// Metres. The `Cell` is one of the map's.
		double Radius = 1.0, Cell = 1.0, Bottom = 0.0, Top = 0.0;
	};

	namespace {
		// The finest hills and furrows, in metres.
		constexpr double FINEST = 4.0, NARROWEST = 45.0;

#define ENGINE_EIGHT_WIDE 0
#define ENGINE_EIGHT_LAMBDA
#include "EightLand.inl"
#undef ENGINE_EIGHT_LAMBDA
#undef ENGINE_EIGHT_WIDE

		// The same again for registers twice as wide, which makes it nearly twice as fast. Only
		// processors with AVX2 may run it, so nothing outside of this namespace may be made of it.
#if ENGINE_EIGHT_TWICE
#if defined(__clang__)
#pragma clang attribute push(__attribute__((target("avx2"))), apply_to = function)
#else
#pragma GCC push_options
#pragma GCC target("avx2")
#endif
#define ENGINE_EIGHT_WIDE 1
#define ENGINE_EIGHT_LAMBDA __attribute__((target("avx2")))
		namespace wide {
			using detail::Any, detail::Both, detail::Least, detail::Mix, detail::Most, detail::Noise,
				detail::Pick, detail::Root, detail::Size, detail::Step;
#include "EightLanes.inl"

// Made of the lanes, so it comes after them.
#include "EightLand.inl"
		}
#undef ENGINE_EIGHT_LAMBDA
#undef ENGINE_EIGHT_WIDE
#if defined(__clang__)
#pragma clang attribute pop
#else
#pragma GCC pop_options
#endif
#endif
	}
}

namespace engine::scene {
	namespace {
		using detail::FINEST;
		// Waves of a ball without a map, across its radius.
		constexpr double WAVES = 1.6;
		constexpr int MOST_OCTAVES = 20;
		// Counts up when the same numbers and map come to give other land.
		constexpr uint64_t LAID = 4;
		// How far the ground may lie off the map, as a share of its cell.
		constexpr double OFF = 0.55;

		int OctavesOf(double radius, double finest) {
			int octaves = 1;
			for (double wave = radius / WAVES; wave > finest && octaves < MOST_OCTAVES; wave *= 0.5)
				++octaves;
			return octaves;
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

	detail::LandNumbers PlanetGround::Numbers() const {
		return {Baked.get(), Rivers.get(), Of.Seed, double(Of.Radius), Cell, Bottom, Top};
	}

	double PlanetGround::BakedHeightAt(const PlanetPlace &way, double cell) const {
		return detail::LandHeight<double>(Numbers(), way, cell);
	}

	void
	PlanetGround::HeightsAt(std::span<const PlanetPlace> ways, double cell, std::span<double> out) const {
		size_t at = 0;
		if (Baked != nullptr) {
			const detail::LandNumbers land = Numbers();
			auto *heights = &detail::LandHeights;
#if ENGINE_EIGHT_TWICE
			static const bool TWICE = __builtin_cpu_supports("avx2") != 0;
			if (TWICE && !detail::NarrowHeights.Armed()) heights = &detail::wide::LandHeights;
#endif
			for (; at + 8 <= ways.size(); at += 8)
				heights(land, &ways[at], cell, &out[at]);
			// Three or fewer cost less one by one.
			if (const size_t left = ways.size() - at; left > 3) {
				std::array<PlanetPlace, 8> last;
				last.fill(ways.back());
				std::ranges::copy(ways.subspan(at), last.begin());
				std::array<double, 8> found{};
				heights(land, last.data(), cell, found.data());
				std::copy_n(found.begin(), left, out.begin() + std::ptrdiff_t(at));
				at = ways.size();
			}
		}
		for (; at < ways.size(); ++at)
			out[at] = HeightAt(ways[at], cell);
	}

	bool PlanetGround::RiverAt(const PlanetPlace &way, double within, PlanetRiver &out) const {
		return Rivers != nullptr && Rivers->At(way, Baked->CellAt(way), within, out);
	}

	PlanetLake PlanetGround::LakeAt(const PlanetPlace &way) const {
		if (Baked == nullptr || !Baked->LakeNear(Baked->CellAt(way))) return {};
		// As `BakedHeightAt` asks, or the water would lie beside its hollow.
		const PlanetMapPlace place =
			Baked->SoilAt(detail::Wavered(detail::PlacesSeed(Of.Seed), way, double(Of.Radius) / Cell));
		const PlanetLake lake{place.Lake, place.Water};
		return lake.Share <= 0.0 || RunsOut(way, lake) ? PlanetLake{} : lake;
	}

	bool PlanetGround::RunsOut(const PlanetPlace &way, const PlanetLake &beside) const {
		PlanetRiver river;
		return beside.Share > 0.0 && Rivers != nullptr &&
			   Rivers->At(way, Baked->CellAt(way), Rivers->Reach(), river) &&
			   std::abs(river.Source - beside.Level) < 0.01 && river.Surface < beside.Level - 0.02;
	}

	// `TerrainClimateAt` of `terrain-weights.glsl` is the same.
	double PlanetGround::EvenTemperatureAt(const PlanetPlace &way, double height) const {
		// Colder to the poles by the square of the latitude's sine, whose mean is a third.
		const double cold = (way[1] * way[1] - 1.0 / 3.0) * 45.0;
		const double over = std::max(height - double(Of.SeaLevel), 0.0);
		return double(Of.Temperature) - cold - over * 0.0065;
	}

	PlanetClimate PlanetGround::ClimateAt(const PlanetPlace &way, double height) const {
		PlanetLake beside;
		return ClimateAt(way, height, beside);
	}

	PlanetClimate PlanetGround::ClimateAt(const PlanetPlace &way, double height, PlanetLake &beside) const {
		beside = {};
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
		const PlanetMapPlace place = Baked->SoilAt(detail::Wavered(detail::PlacesSeed(Of.Seed), way, cells));
		if (place.Lake > 0.0) beside = {place.Lake, place.Water};
		const uint64_t seed = detail::Mix(uint64_t(Of.Seed) + 4);
		// Its borders are ragged, down to some hundred metres, or they would run as drawn.
		const double ragged = detail::Rolling(seed, detail::Times(way, 7.0), 5);
		climate.Temperature += float(4.5 * ragged);
		const double by = 1.0 / std::max(24.0 * Cell, 2'000.0) * double(Of.Radius);
		const double patches = detail::Rolling(seed + 1, detail::Times(way, by), 6);
		const double damp = place.Moisture;
		climate.Moisture = float(
			std::clamp(damp + (0.1 + 1.5 * damp * (1.0 - damp)) * (0.75 * patches + 0.2 * ragged), 0.0, 1.0)
		);
		climate.Rock = float(std::clamp(place.Rock + 0.3 * patches, 0.0, 1.0));
		return climate;
	}
}
