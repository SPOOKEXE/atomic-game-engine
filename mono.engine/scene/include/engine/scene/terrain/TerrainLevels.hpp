#pragma once

// Which chunks of which level stand for the ground round an eye.
//
// The chunks are the leaves of an octree that splits wherever the eye is nearer
// than some number of the node's own widths. That keeps a cell about as wide on
// the screen near and far, and neighbours never differ by more than one level.
//
// @tier L7 · shared

#include <engine/scene/terrain/TerrainSurface.hpp>

#include <array>
#include <span>
#include <vector>

namespace engine::scene {
	// How far smooth ground is drawn and how finely.
	struct TerrainReach {
		float VoxelSize = 1.0f;
		// Metres from the eye the ground goes on for.
		double Distance = 2048.0;
		// Widths of a node from which it stays whole. At least one.
		float Detail = 3.0f;
		// The heights the surface lies between, in metres.
		double Lowest = -512.0;
		double Highest = 512.0;
	};

	// The chunks, in key order.
	//
	// @param eye Metres from the world's zero.
	void SelectTerrainChunks(
		const std::array<double, 3> &eye, const TerrainReach &reach, std::vector<TerrainChunkKey> &out
	);

	// The levels round a chunk of a selection.
	TerrainSurroundings
	TerrainSurroundingsOf(std::span<const TerrainChunkKey> selected, const TerrainChunkKey &key);
}
