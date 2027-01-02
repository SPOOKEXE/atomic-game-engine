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
#include <functional>
#include <span>
#include <vector>

namespace engine::scene {
	class RoundGround;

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
		// Round ground in place of what lies between those heights, or null. All of it that
		// can be seen from the eye and lies within `Distance` is chosen, and that ends at its
		// horizon by itself. A little beyond, so that an eye that rises finds ground there.
		const RoundGround *Round = nullptr;
		// Whether somebody edited round ground in or near a chunk. Finds towers over the highest
		// land and shafts under the deepest. May be empty.
		std::function<bool(const TerrainChunkKey &)> Edited = {};
		// The level no node is split below, for an eye that passes finer chunks faster than they
		// are made.
		uint8_t Finest = 0;
		// When over zero, `Detail` holds for so many metres round the eye, and from there on it sinks
		// towards one width. For round ground that has to be there soon, with all of it later.
		double Near = 0.0;
	};

	// The chunks, in key order.
	//
	// @param eye Metres from the world's zero.
	void SelectTerrainChunks(
		const std::array<double, 3> &eye, const TerrainReach &reach, std::vector<TerrainChunkKey> &out
	);

	// Metres an eye has to move before the finest chunks round it would be others, or more:
	// a quarter of the width of one. High over a planet that is kilometres.
	double TerrainStep(const std::array<double, 3> &eye, const TerrainReach &reach);

	// How many levels coarser the ground nearest to an eye is than it would be chosen for that
	// eye now, zero when it is as fine or finer. `TerrainReach::Finest` is no excuse.
	//
	// @param selected Chosen for another eye.
	uint32_t TerrainLevelsBehind(
		std::span<const TerrainChunkKey> selected, const std::array<double, 3> &eye, const TerrainReach &reach
	);

	// The levels round a chunk of a selection.
	TerrainSurroundings
	TerrainSurroundingsOf(std::span<const TerrainChunkKey> selected, const TerrainChunkKey &key);
}
