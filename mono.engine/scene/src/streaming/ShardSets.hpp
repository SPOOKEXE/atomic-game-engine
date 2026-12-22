#pragma once

// What `ShardCrossing.cpp` asks of the lists `CellSimulation.cpp` keeps.

#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// Subtrees that joints connect and that are past the border of this shard.
	struct LeavingSet {
		// The shard whose cells they are in.
		uint32_t To = 0;
		std::vector<ecs::Entity> Roots;
	};

	// Hands over the sets the last step found, by the handle that leads each. One that
	// is not taken after all is found again some ticks later.
	void TakeLeavingSets(ecs::Store &store, size_t most, std::vector<LeavingSet> &out);
}
