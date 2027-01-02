#pragma once

// A large edit of round ground, worked out in parts by whoever has time.
//
// Every surface corner costs a height of its own, so a hole of 100 metres is a quarter of a second
// of work, and no tick has room for that. See `LateEdits.cpp` for who begins one and takes it.
//
// @tier L7 · shared

#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>

#include <cstddef>
#include <memory>
#include <vector>

namespace engine::scene::detail {
	class LargeEdit {
	  public:
		// @param ground What the edit reads: round ground.
		// @param edit   Not of `Heights`, whose list is somebody else's.
		LargeEdit(TerrainSnapshot ground, const TerrainEdit &edit);
		~LargeEdit();
		LargeEdit(const LargeEdit &) = delete;
		LargeEdit &operator=(const LargeEdit &) = delete;

		// How many bricks the box round an edit has, or zero where it reaches too far.
		static size_t BricksOf(const TerrainEdit &edit, float voxelSize);

		// Works on parts until none is left to begin.
		//
		// @threadsafe
		void Help();
		// Does what is left and waits for the others. Just what `WorkOutTerrainEdit` makes.
		std::vector<TerrainPlacedBrick> Take();

		const TerrainSnapshot &Ground() const;

	  private:
		struct Parts;
		std::unique_ptr<Parts> Held;
	};

	// Reads the ground round a small edit ahead for the next one beside it: whoever digs by hand
	// goes on where they are. It changes what that costs and nothing else.
	//
	// @threadsafe
	void GrowBeside(const TerrainSnapshot &ground, const TerrainEdit &edit);
	// Whether an edit is so small that `GrowBeside` is worth it.
	bool IsDugByHand(const TerrainEdit &edit, float voxelSize);
}
