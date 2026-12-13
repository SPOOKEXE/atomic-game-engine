#pragma once

// Puts a project world's streaming cells in place before anybody plays in it.

#include <engine/delivery/Source.hpp>
#include <engine/world/Universe.hpp>

#include <string_view>

namespace server {

	// Opens one world as `game::OpenStreamedWorld` does, fetching its bundles
	// through a delivery client of its own.
	//
	// Blocks until every cell is in. A server has nothing to serve before then.
	//
	// @param place    The name the world was baked under.
	// @param settings Where this server's content comes from. No usable source is
	//                 fine for a world whose document left nothing out.
	// @return False when a cell cannot be put back, which is logged.
	bool OpenStreamedCells(
		engine::world::Universe &universe,
		engine::world::WorldId world,
		std::string_view place,
		const engine::delivery::DeliverySettings &settings
	);
}
