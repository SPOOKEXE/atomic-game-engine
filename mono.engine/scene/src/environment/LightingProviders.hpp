#pragma once

// The walk `LightingOf` and `EnvironmentOf` use to find Lighting's providers.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>

#include <vector>

namespace engine::scene {

	// Visits the descendants of `lighting` in `Store::EachDescendant` order,
	// except that a PVInstance (a part, a model, a rig) and everything under it
	// is neither visited nor entered.
	//
	// Providers (post effects, skies, atmosphere, clouds) are never
	// PVInstances, and may nest under one another or under a Folder, so the
	// first provider of each kind is the same one a full walk finds. What the
	// pruning skips is storage: Roblox games keep template rigs under Lighting,
	// and a place with about 1,400 instances there paid for every one of them
	// on every call, which is several per presented frame.
	//
	// @param store    The world.
	// @param lighting The Lighting service, not itself visited.
	// @param body     Called as `body(ecs::Entity)` for each visited instance.
	template <class Body>
	void EachLightingProvider(const ecs::Store &store, ecs::Entity lighting, Body &&body) {
		const ecs::ClassId placed = ecs::Classes::Find(core::Name("PVInstance"));
		// Local rather than thread_local: `body` may resolve other state, and a
		// shared stack would break if that ever walked Lighting again.
		std::vector<ecs::Entity> pending;
		std::vector<ecs::Entity> children;
		const auto push = [&](ecs::Entity parent) {
			children.clear();
			store.EachChild(parent, [&children](ecs::Entity child) { children.push_back(child); });
			// Reversed onto the stack so the first child is visited first.
			for (auto at = children.rbegin(); at != children.rend(); ++at) {
				if (!placed.IsValid() || !store.IsA(*at, placed)) pending.push_back(*at);
			}
		};
		push(lighting);
		while (!pending.empty()) {
			const ecs::Entity current = pending.back();
			pending.pop_back();
			body(current);
			push(current);
		}
	}
}
