#pragma once

// Where a layer's plants may stand: points on its painted mask, or on the ground
// the terrain generates when it names none.

#include <engine/ecs/Store.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/vegetation/Layer.hpp>

#include <span>
#include <vector>

namespace engine::vegetation {

	using GatheredSites = std::array<std::vector<PlantSite>, STRATUM_COUNT>;

	// The sites `PlacePlants` needs for `area`, each stratum with its margin, on
	// what is painted with `mask`. Reads the world, so on its owner's thread.
	//
	// @param moving Surfaces to leave out, because they are in motion.
	GatheredSites GatherPainted(
		const ecs::Store &store,
		const core::Name &mask,
		const PlacementArea &area,
		const std::array<StratumDemand, STRATUM_COUNT> &demands,
		uint64_t seed,
		bool ground,
		std::span<const ecs::Entity> moving = {}
	);

	// The same on the ground a terrain recipe generates, on the very triangles
	// its chunks are built of.
	//
	// @threadsafe
	GatheredSites GatherGenerated(
		const scene::Terrain &terrain,
		const PlacementArea &area,
		const std::array<StratumDemand, STRATUM_COUNT> &demands,
		uint64_t seed,
		bool ground
	);

	// A content hash of gathered sites, those of ground cover only when `ground`.
	uint64_t HashSites(const GatheredSites &sites, bool ground);
}
