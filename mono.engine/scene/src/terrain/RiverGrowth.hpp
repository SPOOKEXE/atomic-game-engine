#pragma once

// The rivers of a world's ground, worked out on workers while the world goes on.
//
// @tier L7 · shared

#include <engine/scene/terrain/RiverNetwork.hpp>

#include <memory>

namespace engine::scene::detail {
	// One network on its way. Worlds of one recipe share it: a server and its client in
	// one program, or a world being edited and the same one being played.
	class RiverGrowth {
	  public:
		// The growth of a recipe, begun when nobody has it.
		//
		// @threadsafe
		static std::shared_ptr<RiverGrowth> Of(const RiverRecipe &recipe);

		explicit RiverGrowth(const RiverRecipe &recipe);
		~RiverGrowth();

		const RiverRecipe &Recipe() const;
		// The network, or null while it grows.
		//
		// @param wait Whether to help until it is there.
		// @threadsafe
		std::shared_ptr<const RiverNetwork> Take(bool wait);

	  private:
		struct Work;
		std::unique_ptr<Work> Held;
	};
}
