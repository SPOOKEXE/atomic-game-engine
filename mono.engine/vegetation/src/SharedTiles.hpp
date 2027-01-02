#pragma once

#include "PlantGeometry.hpp"
#include "Squares.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

// Tiles of far trees that several worlds of one process stand, each placed once.
//
// Play in Studio has the same wood in the server's world and in each client's, and there are
// thousands of tiles in it. A tile follows from its layer's rules and its place alone, so
// worlds divide the work: each passes over what another is placing and takes it when it is
// there.

namespace engine::vegetation {

	// The trees of one tile, in the frame of its grove's field.
	struct TilePlants {
		// Written by the worker that places it, and by nobody once `Ready` is set.
		std::vector<PackedPlants> Packed;
		double Milliseconds = 0.0;
		std::atomic<bool> Ready = false;
	};

	struct TileClaim {
		std::shared_ptr<TilePlants> Plants;
		// Whether the caller is the one to place it.
		bool Mine = false;
	};

	// The tile at `key` under these rules. Whoever placed it or stands it holds it, so the tile
	// of a world that went before it was `Ready` is the next caller's to place.
	//
	// @param rules `Generation::Rules`. The ground must be as generated: what is dug is in no rule.
	// @param fine  Whether the ground under it is read at each voxel, which gives other trees.
	// @threadsafe
	TileClaim ClaimTile(uint64_t rules, ChunkKey key, bool fine);
}
