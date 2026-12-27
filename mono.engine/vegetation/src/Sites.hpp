#pragma once

// Where a layer's plants may stand: points on its painted mask, or on the ground
// the terrain generates when it names none.

#include <engine/ecs/Store.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <optional>
#include <span>
#include <vector>

namespace engine::vegetation {

	using GatheredSites = std::array<std::vector<PlantSite>, STRATUM_COUNT>;

	// The sites `PlacePlants` needs for `area`, each stratum with its margin, on
	// what is painted. A worker may hold the ground and ask from it.
	//
	// @param moving Surfaces to leave out, because they are in motion.
	// @threadsafe
	GatheredSites GatherPainted(
		const scene::ScatterGround &painted,
		const PlacementArea &area,
		const std::array<StratumDemand, STRATUM_COUNT> &demands,
		uint64_t seed,
		bool ground,
		std::span<const ecs::Entity> moving = {}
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
	// @param zero Where the zero of `area` and of the sites is in the world.
	// @threadsafe
	GatheredSites GatherGenerated(
		const GeneratedGround &generated,
		const world::WorldPoint &zero,
		const PlacementArea &area,
		const std::array<StratumDemand, STRATUM_COUNT> &demands,
		uint64_t seed,
		bool ground
	);

	// A content hash of gathered sites, those of ground cover only when `ground`.
	uint64_t HashSites(const GatheredSites &sites, bool ground);
}
