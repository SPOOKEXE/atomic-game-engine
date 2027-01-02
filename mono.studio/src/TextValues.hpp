#pragma once

// A document kept as the text of an instance's `Value`: a localization table, an
// input action map.

#include <engine/ecs/Entity.hpp>

#include <string>

namespace engine::ecs {
	class Store;
}
namespace engine::world {
	struct WorldId;
}

namespace studio {
	class CommandLog;

	// Writes the text and records it whole, so undo restores it exactly. Called inside
	// `Universe::Enter` while a recording is open.
	//
	// @param changed Whether the text is another one now.
	// @return False when the instance is gone or would not take it.
	bool WriteTextValue(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity instance,
		CommandLog &commands,
		std::string description,
		std::string text,
		bool &changed
	);
}
