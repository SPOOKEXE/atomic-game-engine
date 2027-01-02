#pragma once

// Smooth ground meshed from a `TerrainField`, a chunk at a time, at several
// levels that meet without a crack.
//
// A chunk is 32 cells a side; a cell is one voxel at level zero and twice as
// long each level up. Every cell the surface passes through gets one vertex,
// where the surface crosses the cell's edges on average, and every edge the
// surface crosses gets one quad between the cells round it. That is the dual of
// the grid, and it stays the dual where a fine chunk meets a coarse one: the
// quad of an edge joins whatever cells share it, whatever their size. So levels
// meet with no skirts, no stitching patterns and no tables. This is the octree
// polygoniser of Ju and others, "Dual Contouring of Hermite Data" (2002), with
// the vertex of naive surface nets, which needs no solve and cannot leave its
// cell.
//
// An edge between two chunks belongs to the finer one, and of equals to the one
// that comes last. Each chunk works that out for itself from the levels round
// it, so chunks build in any order on any thread.
//
// @tier L7 · shared

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>

#include <array>
#include <compare>
#include <cstdint>
#include <vector>

namespace engine::scene {
	// Cells along one side of a chunk, at every level.
	inline constexpr int32_t TERRAIN_CHUNK_CELLS = 32;
	// Levels there can be. The last one's chunks reach over half the lattice.
	inline constexpr uint8_t TERRAIN_LEVELS = 24;
	// Levels of flat ground, whose last one's chunks are 1024 km wide with metre voxels.
	inline constexpr uint8_t TERRAIN_FLAT_LEVELS = 16;

	// A chunk, counted in chunks of its own level from the world's zero.
	struct TerrainChunkKey {
		int32_t X = 0, Y = 0, Z = 0;
		uint8_t Level = 0;
		auto operator<=>(const TerrainChunkKey &) const = default;
	};

	// The levels of what surrounds a chunk: the level of the chunk that covers the
	// place beside it, `At(-1..1, -1..1, -1..1)`. Neighbours differ by at most one
	// level. A place no chunk covers counts as the chunk's own level.
	struct TerrainSurroundings {
		std::array<uint8_t, 27> Levels{};

		static TerrainSurroundings Uniform(uint8_t level) {
			TerrainSurroundings around;
			around.Levels.fill(level);
			return around;
		}
		uint8_t &At(int32_t x, int32_t y, int32_t z) {
			return Levels[size_t((x + 1) + (y + 1) * 3 + (z + 1) * 9)];
		}
		uint8_t At(int32_t x, int32_t y, int32_t z) const {
			return Levels[size_t((x + 1) + (y + 1) * 3 + (z + 1) * 9)];
		}
		bool operator==(const TerrainSurroundings &) const = default;
	};

	// 24 bytes, as the device reads them.
	//
	// A vertex also knows where its cell's parent, one level up, puts its own. A
	// renderer that slides each vertex there before the chunk is swapped for a
	// coarser one swaps two equal shapes: when every vertex has arrived, the
	// quads inside a parent cell have folded away and the rest lie on the
	// parent's.
	struct TerrainVertex {
		// From the chunk's low corner, in 1/256 of the chunk's cells. The border
		// cells of a coarser neighbour reach two cells outside.
		std::array<int16_t, 3> Position{};
		// Index of a material, or `TERRAIN_NATURAL`.
		uint8_t Material = TERRAIN_NATURAL;
		// Levels above the chunk's own that the vertex belongs to, zero or one.
		uint8_t Above = 0;
		// The parent cell's vertex, in the same steps.
		std::array<int16_t, 3> Parent{};
		// From the edge of a river or a pond, below zero in it, in `TERRAIN_SHORE_STEPS` of
		// a metre. The most there is where no water is near.
		int16_t Shore = INT16_MAX;
		// Unit normals here and at the parent, octahedral, signed normalised.
		//@{
		std::array<int16_t, 2> Normal{};
		std::array<int16_t, 2> ParentNormal{};
		//@}

		bool operator==(const TerrainVertex &) const = default;
	};
	static_assert(sizeof(TerrainVertex) == 24);
	inline constexpr float TERRAIN_VERTEX_STEPS = 256.0f;
	inline constexpr float TERRAIN_SHORE_STEPS = 512.0f;

	// A unit vector as `TerrainVertex` packs it, and back.
	//@{
	std::array<int16_t, 2> PackTerrainNormal(const core::Vector3 &normal);
	core::Vector3 UnpackTerrainNormal(const std::array<int16_t, 2> &packed);
	//@}

	// The mesh of one chunk.
	struct TerrainChunkSurface {
		std::vector<TerrainVertex> Vertices;
		// Counter-clockwise from outside the ground. A chunk has at most a vertex for
		// each cell and for the coarser ones at its border, which 16 bits count.
		std::vector<uint16_t> Indices;
		// Metres from the chunk's low corner, round the vertices and their parents.
		core::AABB Bounds;
	};

	// Metres a cell of a level is wide.
	inline float TerrainCellSize(float voxelSize, uint8_t level) {
		return voxelSize * float(1u << level);
	}

	// The world metres of a chunk's low corner.
	std::array<double, 3> TerrainChunkCorner(const TerrainChunkKey &key, float voxelSize);

	// The height function at the corners a column of chunks needs, read once for
	// all the chunks above each other.
	struct TerrainColumn {
		// Corners on each side of the chunk's own that a border vertex reads.
		static constexpr int32_t MARGIN = 4;
		static constexpr int32_t SIDE = TERRAIN_CHUNK_CELLS + 1 + 2 * MARGIN;

		int32_t X = 0, Z = 0;
		uint8_t Level = 0;
		std::vector<float> Heights;
		float Lowest = 0.0f, Highest = 0.0f;

		// The height at a corner, counted from the column's own low one.
		float At(int32_t x, int32_t z) const {
			return Heights[size_t(z + MARGIN) * SIDE + size_t(x + MARGIN)];
		}
		static bool Holds(int32_t x, int32_t z) {
			return x >= -MARGIN && z >= -MARGIN && x < SIDE - MARGIN && z < SIDE - MARGIN;
		}
	};

	TerrainColumn SampleTerrainColumn(const TerrainField &field, int32_t x, int32_t z, uint8_t level);

	// Meshes one chunk. Pure, so any thread may run it. An empty mesh is a chunk
	// the surface does not pass through.
	//
	// @param column The heights of the chunk's own column.
	// @param keeps  Whether what is read of round ground is kept for whoever asks for the same
	//               next, as for what somebody stands on and may dig in. Only what the call costs
	//               hangs on it. Ground with edits in it always is.
	//@{
	TerrainChunkSurface MeshTerrainChunk(
		const TerrainField &field,
		const TerrainColumn &column,
		const TerrainChunkKey &key,
		const TerrainSurroundings &around
	);
	TerrainChunkSurface MeshTerrainChunk(
		const TerrainField &field,
		const TerrainChunkKey &key,
		const TerrainSurroundings &around,
		bool keeps = false
	);
	//@}

	// Whether the ground of round bodies may pass through a chunk. False is certain but
	// for a spike steeper than the blocks of the mesher see, which it would not see either.
	//
	// @param field With a `Round`. Its edits are not looked at.
	bool RoundGroundIn(const TerrainField &field, const TerrainChunkKey &key);

	// What the round ground of every world of the process cost since it began, for the
	// counters `planet.heights` and `planet.height-time`.
	struct RoundGroundCost {
		// Heights the mesher asked for, and the nanoseconds its chunks took.
		uint64_t Heights = 0;
		uint64_t Nanoseconds = 0;
		uint64_t Chunks = 0;
	};
	RoundGroundCost RoundGroundSpent();
}
