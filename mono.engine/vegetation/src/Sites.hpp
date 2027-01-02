#pragma once

// Where a layer's plants may stand: points on its painted mask, or on the ground
// the terrain generates when it names none.

#include "Squares.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace engine::vegetation {

	using GatheredSites = std::array<std::vector<PlantSite>, STRATUM_COUNT>;

	// The sites of trees and shrubs that chunks placed side by side share. The margin of
	// one chunk's canopy covers a dozen others, and without this each would gather it.
	//
	// One object is for one ground, one set of rules and one `zero`: the caller makes
	// another when any of them changes.
	class SharedSites {
	  public:
		explicit SharedSites(const world::WorldPoint &zero) : Zero(zero) {}

		using Fill = std::function<void(const PlacementArea &area, std::vector<PlantSite> &out)>;

		// Adds the sites in `area` to `out`, gathering the squares nobody has yet with
		// `fill`. A square two workers want at once is gathered by one of them.
		//
		// @threadsafe
		void Append(
			size_t stratum,
			const PlacementArea &area,
			float spacing,
			const Fill &fill,
			std::vector<PlantSite> &out
		);

	  private:
		struct Square {
			std::once_flag Once;
			std::vector<PlantSite> Sites;
		};
		Square &At(size_t stratum, ChunkKey key);

		world::WorldPoint Zero;
		std::mutex Guard;
		// Never taken out, so a square stays where it is.
		std::array<std::map<ChunkKey, std::unique_ptr<Square>>, STRATUM_COUNT> Squares;
	};

	// The sites `PlacePlants` needs for `area`, each stratum with its margin, on
	// what is painted. A worker may hold the ground and ask from it.
	//
	// @param shared What is known of the ground, or null for a call on its own. The
	//               sites are the same and come in another order.
	// @param moving Surfaces to leave out, because they are in motion.
	// @threadsafe
	GatheredSites GatherPainted(
		const scene::ScatterGround &painted,
		const PlacementArea &area,
		const std::array<StratumDemand, STRATUM_COUNT> &demands,
		uint64_t seed,
		bool ground,
		std::span<const ecs::Entity> moving = {},
		SharedSites *shared = nullptr
	);

	// The ground of a world at one moment, for a worker to keep.
	struct GeneratedGround {
		// arch-waiver ecs-copy: a worker places plants from it while the world goes on.
		scene::Terrain Recipe;
		// Set when the ground is smooth. Digging and filling are in it.
		std::optional<scene::TerrainSnapshot> Smooth;

		// What of it shapes every chunk, so not the digging.
		uint64_t Signature() const;
	};
	GeneratedGround GroundOf(ecs::Store &store);

	// How high the water of a stream or a pond beside a place stands for a plant there:
	// its surface, and less the further away it is. `NO_WATER` without any.
	//
	// @param x,z Metres from the world's zero.
	// @threadsafe
	float WaterBeside(const scene::TerrainSnapshot &ground, double x, double z);

	// How hollow the ground lies about a place, as `SampleClimate` takes it. Read off the
	// ground as it was made, so digging moves no tree around the hole.
	//
	// @param x,z Metres from the world's zero.
	// @threadsafe
	float HollowAt(const GeneratedGround &ground, double x, double z);

	// The sites on the ground a world generates: on the very triangles its chunks
	// are built of, or on its surface when it is smooth.
	//
	// @param zero   Where the zero of `area` and of the sites is in the world.
	// @param coarse Reads smooth ground at corners metres apart instead of each voxel's, for
	//               plants too far off to see that they stand some decimetres high or low.
	//               Where it was dug it is read whole.
	// @threadsafe
	GatheredSites GatherGenerated(
		const GeneratedGround &generated,
		const world::WorldPoint &zero,
		const PlacementArea &area,
		const std::array<StratumDemand, STRATUM_COUNT> &demands,
		uint64_t seed,
		bool ground,
		SharedSites *shared = nullptr,
		bool coarse = false
	);

	// A content hash of gathered sites, those of ground cover only when `ground`.
	uint64_t HashSites(const GatheredSites &sites, bool ground);
}
