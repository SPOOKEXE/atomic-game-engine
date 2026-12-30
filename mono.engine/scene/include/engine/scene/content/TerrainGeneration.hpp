#pragma once

// The runtime half of `Terrain`: chunked ground built from the recipe and
// streamed around whoever is looking.
//
// A chunk is a `TerrainChunk` instance under `Workspace.Terrain`: a `MeshPart`
// whose own `EditableMesh` holds a height grid, drawn through the editable mesh
// uploader and collided through `RefreshEditableMeshCollision`, so neither
// renderer nor physics knows terrain exists. The class is runtime-local, so
// every host mints its chunks in the predicted range, a game file skips them
// and replication never sends them: each machine derives the same ground from
// the replicated recipe instead.
//
// `Terrain::Generator` names a height function registered here. Five ship
// built in (`Flat`, `Hills`, `Ridges`, `Island` and `Isles`, which `TerrainIsland`
// instances shape on smooth ground); a game may register more before
// its worlds tick. An unregistered name generates nothing, like an invalid one.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::world {
	class CellSpill;
}

namespace engine::scene {

	// A height function: the ground at world `(x, z)` for `seed`, in `[-1, 1]`.
	// The recipe's `VerticalExtent` scales it to metres. Must be a pure
	// function of its arguments, because every host evaluates it separately and
	// they have to agree on where the floor is.
	using TerrainHeightFunction = float (*)(uint64_t seed, double x, double z);

	// Registers (or replaces) the height function `name` selects.
	//
	// @param name     What `Terrain::Generator` spells.
	// @param function The height function; null removes the entry.
	// @param island   Whether it is a land round the world's zero with sea, below zero,
	//                 all about it inside `RIVER_LAND`. Only such a land has rivers. It
	//                 must then give the same bits on every machine: no `sin`, `exp` or
	//                 `pow`, and no product fused with a sum.
	void RegisterTerrainGenerator(core::Name name, TerrainHeightFunction function, bool island = false);

	// The height function `name` selects, or null when none is registered.
	TerrainHeightFunction FindTerrainGenerator(core::Name name);

	// Whether `name` was registered as an island.
	bool IsIslandGenerator(core::Name name);

	// Most chunks one tick builds. Fixed rather than timed, so the set of chunks
	// present after tick N is the same on every machine.
	inline constexpr size_t TERRAIN_CHUNK_BUILDS_PER_TICK = 8;

	// Most chunks a world keeps at once, nearest first. Caps what a large
	// `ViewDistance` over a small `ChunkExtent` can ask for.
	inline constexpr size_t MAX_TERRAIN_CHUNKS = 1024;

	// Which chunk a `TerrainChunk` instance is, and which recipe built it.
	// Local derived state: never saved (a restored row reads as stale and is
	// rebuilt), never replicated.
	//
	// @since v0.26
	struct TerrainChunk {
		// Chunk coordinates: the chunk covers `[X, X + 1) * ChunkExtent` along
		// world X and the same along Z.
		int32_t X = 0;
		int32_t Z = 0;

		// `TerrainRecipeSignature` of the recipe it was built from; zero is stale.
		uint64_t Signature = 0;

		// Which of the cubes above each other it is, for round ground alone. Else zero.
		int32_t Y = 0;
		// Explicit padding.
		uint32_t Reserved = 0;
	};

	// A non-zero process-local signature of everything that shapes a chunk:
	// seed, generator, chunk extent, vertical extent and resolution.
	uint64_t TerrainRecipeSignature(const Terrain &terrain);

	// One chunk's grid, in metres relative to `Centre`.
	struct TerrainChunkMesh {
		// World position of the chunk's box centre; the part sits here.
		core::Vector3 Centre;
		// Half the chunk's box, at least a centimetre on every axis.
		core::Vector3 HalfExtent;
		EditableMeshGeometry Geometry;
	};

	// Builds chunk `(x, z)` of `terrain` with `height`. Pure, so a test or a
	// worker can run it without a world. Edge vertices sample the same world
	// points as the neighbouring chunk's, so seams close exactly.
	TerrainChunkMesh
	BuildTerrainChunk(const Terrain &terrain, TerrainHeightFunction height, int32_t x, int32_t z);

	// Brings this world's chunks in line with its recipe and viewers.
	//
	// Viewers are the active camera and every player-owned character's root.
	// A chunk whose square comes within `ViewDistance` of a viewer on the
	// horizontal plane is wanted; a present chunk is kept until it is half a
	// chunk further than that, so a viewer on a border does not rebuild it every
	// tick. Missing chunks are built nearest first, at most `maxBuilds` per
	// call. Smooth ground costs two of them for a square and one more for each
	// height of 32 voxels somebody edited there. When the recipe does not `GeneratesGround`, or names no
	// registered generator, every chunk is removed and nothing is built.
	//
	// Round ground that was edited is meshed on other threads and replaced by the call after the
	// one that finds it changed.
	//
	// @param store     The world.
	// @param maxBuilds Most chunks built by this call.
	// @return How many chunks were built, begun for the next call or removed.
	size_t StreamTerrain(ecs::Store &store, size_t maxBuilds = TERRAIN_CHUNK_BUILDS_PER_TICK);

	// Runs `PageTerrainEdits` and `StreamTerrain` in `PreSimulation`, before
	// `physics.editable-mesh` when that is registered, so a chunk built this tick is baked this
	// tick.
	//
	// @param spill Where the edits of a planet that nobody is near are laid down, or null to
	//              keep them in memory.
	void RegisterTerrainSystem(ecs::Scheduler &scheduler, std::shared_ptr<world::CellSpill> spill = {});
}
