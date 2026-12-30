#pragma once

// How far round ground as it grew is from the corners near its surface, kept for the whole
// process.
//
// Each corner costs a height of its own, and those who edit ground ask for the same ones over
// and over: the edit, what collides with it and what is drawn of it, and then the next edit
// beside it. An edit does not change what grew, so none of it ever goes stale. Whether something
// is kept changes what an answer costs and never the answer.
//
// @tier L7 · shared

#include <engine/scene/terrain/TerrainSurface.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>

#include <array>
#include <atomic>
#include <bitset>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace engine::scene::detail {
	// The corners of one brick that somebody asked for. Any thread may read and write it: who
	// comes first writes the same number as who comes second.
	class GrownBrick {
	  public:
		GrownBrick();

		// Metres from the ground, or not a number where nobody has asked yet.
		float At(size_t corner) const {
			return Held[corner].load(std::memory_order_relaxed);
		}
		void Set(size_t corner, float distance) {
			Held[corner].store(distance, std::memory_order_relaxed);
		}

	  private:
		std::array<std::atomic<float>, TERRAIN_BRICK_CORNERS> Held;
	};

	// The brick of a place.
	//
	// @param ground `RoundGround::Signature`.
	// @param make   Whether to begin one where none is kept, or else to give null. The one that
	//               was not used for longest makes room.
	// @threadsafe
	std::shared_ptr<GrownBrick>
	GrownBrickOf(uint64_t ground, float voxelSize, const TerrainBrickKey &key, bool make);

	// On which side of the ground the corners of a chunk of the finest level are, both ends
	// included.
	struct GrownSides {
		static constexpr size_t SIDE = size_t(TERRAIN_CHUNK_CELLS) + 1;
		std::bitset<SIDE * SIDE * SIDE> Inside;
		// Whether any was near enough to be measured by itself.
		bool IsNear = false;
	};
	//@{
	// Null where nothing is kept.
	//
	// @threadsafe
	std::shared_ptr<const GrownSides>
	GrownSidesOf(uint64_t ground, float voxelSize, const std::array<int32_t, 3> &chunk);
	void KeepGrownSides(
		uint64_t ground,
		float voxelSize,
		const std::array<int32_t, 3> &chunk,
		std::shared_ptr<const GrownSides> sides
	);
	//@}
}
