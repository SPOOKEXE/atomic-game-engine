#pragma once

// What can be read of the bytes of `Store::Shelve` without a store.
//
// @tier L2 · shared

#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace engine::ecs {
	// The handle of every instance in them, as they were shelved: each root and then
	// what is under it.
	//
	// @return Nothing for bytes that do not begin as a shelf does.
	std::optional<std::vector<Entity>> ShelvedInstances(std::span<const std::byte> bytes);
}
