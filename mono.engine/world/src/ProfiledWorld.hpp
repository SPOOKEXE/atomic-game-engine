#pragma once

#include <engine/world/World.hpp>

#include <string_view>

namespace engine::world {
	// What the frame graph calls the scope of one world's work, where several worlds
	// share a dispatch. The text lives as long as the process, as a scope's must.
	inline std::string_view ProfiledName(const World &world) {
		const std::string_view name = world.Name().Text();
		return name.empty() ? std::string_view("world") : name;
	}
}
