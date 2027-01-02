#pragma once

// The islands and the rivers of a world's ground, worked out on workers while the world
// goes on.
//
// @tier L7 · shared

#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/TerrainIsles.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace engine::scene::detail {
	// What a ground is grown from.
	struct GroundRecipe {
		// `Isles` in it is null: those are grown first. A catchment of zero is no rivers.
		RiverRecipe Rivers;
		// Of `TerrainIslesSignature`, or zero for a land that is all in its height function.
		uint64_t Isles = 0;
		std::vector<TerrainIsland> Islands;

		bool operator==(const GroundRecipe &other) const {
			return Isles == other.Isles && Rivers == other.Rivers;
		}
	};

	struct GrownGround {
		// Null for a land that is all in its height function.
		std::shared_ptr<const TerrainIsles> Isles;
		// Null for a catchment of zero.
		std::shared_ptr<const RiverNetwork> Rivers;
	};

	// One ground on its way. Worlds of one recipe share it: a server and its client in
	// one program, or a world being edited and the same one being played.
	class GroundGrowth {
	  public:
		// The growth of a recipe, begun when nobody has it.
		//
		// @threadsafe
		static std::shared_ptr<GroundGrowth> Of(const GroundRecipe &recipe);

		explicit GroundGrowth(const GroundRecipe &recipe);
		~GroundGrowth();

		const GroundRecipe &Recipe() const;
		// What came of it, for as long as this object lives, or null while it grows.
		//
		// @param wait Whether to help until it is there.
		// @threadsafe
		const GrownGround *Take(bool wait);

	  private:
		struct Work;
		std::unique_ptr<Work> Held;
	};
}
