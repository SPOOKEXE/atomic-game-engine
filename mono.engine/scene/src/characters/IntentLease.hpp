#pragma once

// The two lease operations only the possession transaction may perform.
// `Characters.cpp` is their one caller; `Intent.hpp` is the public surface.

#include <engine/ecs/Entity.hpp>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// Takes `humanoid` for `player`, revoking whatever lease was held, and writes
	// neutral intent. Possession outranks every other driver.
	void GrantPlayerDriver(ecs::Store &store, ecs::Entity humanoid, ecs::Entity player);

	// Drops `player`'s `Player` lease on `humanoid` and writes neutral intent.
	// Does nothing when another driver holds it.
	void RevokePlayerDriver(ecs::Store &store, ecs::Entity humanoid, ecs::Entity player);
}
