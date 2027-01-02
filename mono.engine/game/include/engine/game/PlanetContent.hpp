#pragma once

// Fills `scene::PlanetMaps` from the content a host holds, so that a `TerrainPlanet` finds the
// map it names. `mono.tools/planetbake` makes the files.
//
// @tier L12 · shared
// @since v0.28

#include <engine/core/Name.hpp>

#include <cstddef>
#include <span>

namespace engine::assets {
	class ChunkStore;
	class Manifest;
}

namespace engine::scene {
	struct PlanetMaps;
}

namespace engine::game {

	// Records one map from the bytes of its file.
	// @return `false`, after a warning that says why, for bytes that are not a map.
	bool AddPlanetMap(scene::PlanetMaps &into, core::Name name, std::span<const std::byte> bytes);

	// Records every map in a content store's manifest, by its published name. Each holds eight
	// bytes a cell, so 200 MB with faces of 2048.
	// @return How many were recorded.
	size_t AddPlanetMapsFrom(
		scene::PlanetMaps &into, const assets::ChunkStore &chunks, const assets::Manifest &manifest
	);
}
