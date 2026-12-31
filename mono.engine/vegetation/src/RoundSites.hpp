#pragma once

// Where plants may stand on a round body, with the climate there: `Sites.hpp` for a ball.
//
// Sites belong to the chunk they are in, so each is the same whoever gathers it. Which of
// them grow is settled on heights some metres apart, for near and far trees alike. Only what then
// stands is set on the very ground, and left out where somebody dug, built or painted, so
// digging moves no tree beside the hole.

#include "RoundCells.hpp"
#include "Sites.hpp"

#include <engine/scene/planets/PlanetBiomes.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace engine::vegetation {

	// A point a plant may stand on.
	struct RoundSite {
		// Names the site for as long as its ground stands.
		uint64_t Key = 0;
		// From the body's middle, at its zero height.
		PlanetPlace Foot{};
		// Metres over the zero height.
		float Altitude = 0.0f;
		// Out of the ground, and out of the body.
		core::Vector3 Normal;
		core::Vector3 Up;
		scene::PlanetClimate Climate;
		// Metres over the sea or the lake beside it.
		float OverWater = scene::NO_PLANET_WATER;
		// What the biomes take for that, `scene::PlanetSite::FromWater`.
		float FromWater = scene::NO_PLANET_WATER;
		// As `SampleClimate` takes it.
		float Hollow = 0.0f;
		// Whether it is in the square asked for, and not only in its margin.
		bool Inside = false;
	};
	using GatheredRoundSites = std::array<std::vector<RoundSite>, STRATUM_COUNT>;

	// The ground of one body as one job reads it. It keeps what it worked out, so it is not for
	// more than one thread.
	class RoundSoil {
	  public:
		// @param ground What the job holds. Its snapshot is round.
		// @param cells  Of that ground.
		// @param zero   Where the origin is in the world.
		// @param coarse Leaves the ground under a plant to the heights around it, which for a far
		//               tree nobody can tell from the very height.
		RoundSoil(
			const GeneratedGround &ground,
			const RoundCells &cells,
			const world::WorldPoint &zero,
			bool coarse = false
		);

		// The sites of a square and of each stratum's margin round it.
		GatheredRoundSites Gather(
			ChunkKey key,
			int shift,
			const std::array<StratumDemand, STRATUM_COUNT> &demands,
			uint64_t seed,
			bool ground
		);
		// Appends the sites of one stratum in one chunk alone.
		void GatherChunk(
			ChunkKey key,
			size_t stratum,
			const StratumDemand &demand,
			uint64_t seed,
			std::vector<RoundSite> &out
		);
		// Turns to the body of a chunk, before `Settle` for a site that this did not gather.
		void Enter(ChunkKey key);
		const RoundCells &Squares() const {
			return Cells;
		}
		// Metres between the sites of a stratum, in the middle of a face.
		double SpacingOf(size_t stratum) const {
			return Spacings[stratum];
		}

		// Sets a plant on the very ground.
		//
		// @param woody Whether it needs room above it, and ground less steep than a cliff.
		// @param at    Its root from the origin.
		// @return False where it may not stand.
		bool Settle(const RoundSite &site, bool woody, core::Vector3 &at, core::Vector3 &normal);

		// The site at a place that somebody asks about.
		//
		// @param way Of length one.
		RoundSite SiteAt(int32_t body, const PlanetPlace &way);

		// A signature of what was dug, built and painted where the plants of a square stand.
		uint64_t EditsIn(ChunkKey key, int shift) const;

	  private:
		// What changes little from one chunk to the next, at the corners of squares two chunks wide.
		struct Corner {
			double Temperature = 0.0;
			double Moisture = 0.0;
			double Rock = 0.0;
			// Metres over the zero height that `OverWater` and `FromWater` count from.
			//@{
			double Water = 0.0;
			double Shore = 0.0;
			//@}
			double Hollow = 0.0;
		};
		struct Square;

		// The way to a line of columns and one of rows, `steps` of them to a chunk.
		PlanetPlace WayTo(ChunkKey key, int64_t steps, int64_t x, int64_t z);
		double HeightIn(ChunkKey key, int64_t steps, int64_t across, int64_t down);
		Corner WorkCorner(ChunkKey key, int64_t across, int64_t down) const;
		const Corner &CornerAt(ChunkKey key, int64_t across, int64_t down);
		Square SquareOf(ChunkKey key, int64_t steps);
		double SpacingIn(ChunkKey key, const StratumDemand &demand) const;
		void Fill(Square &square, double across, double down, RoundSite &site);
		void Spread(
			ChunkKey key,
			ChunkKey area,
			int shift,
			size_t stratum,
			double margin,
			uint64_t seed,
			std::vector<RoundSite> &out
		);
		std::array<int32_t, 3> CornerNear(const PlanetPlace &place) const;

		const GeneratedGround &Made;
		const RoundCells &Cells;
		world::WorldPoint Zero;
		bool Coarse = false;
		bool Edited = false;
		// The one that was turned to last, whose sites `Settle` takes.
		const scene::RoundGround::Body *Body = nullptr;
		std::array<double, STRATUM_COUNT> Spacings{};
		std::unordered_map<uint64_t, double> Heights;
		std::unordered_map<uint64_t, Corner> Corners;
		// The tangents of the lines asked for, `PlanetTangentAt`.
		std::unordered_map<int64_t, double> Lines;
	};
}
