#pragma once

// Makes what a script asked for where the script runs. What a player's script makes is that
// player's own and marked so, which lets the script change it and keeps it off the wire. A
// player's copy of a world can hold nothing else beside what the server sent.

#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>

#include <string_view>

namespace engine::vegetation {
	// @param playersOwn Whether a player's script asks. True in any case in a player's copy.
	// @return The new instance, or null when the world has no place for it.
	inline ecs::Entity
	MakeFor(ecs::Store &store, bool playersOwn, ecs::ClassId klass, std::string_view name) {
		if (!playersOwn && !store.AdoptOnly()) return store.CreateInstance(klass, name);
		const ecs::Entity made = store.CreatePredictedInstance(klass, name);
		if (made != ecs::NULL_ENTITY) store.Set(made, ecs::ClientLocal{});
		return made;
	}
}
