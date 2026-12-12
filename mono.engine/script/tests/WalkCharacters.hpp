#pragma once

// A stand-in for the bound Luau controller in suites of this module, which
// links no VM to run it: each character walks at its intent times
// `WalkSpeed` through `physics::MoveCharacter` (no gravity; the worlds these
// suites build have none), committed as the character step commits.

#include <engine/ecs/Store.hpp>
#include <engine/physics/MoveCharacter.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>

#include <utility>
#include <vector>

namespace script_test {
	inline void WalkCharacters(engine::ecs::Store &store) {
		using namespace engine;
		std::vector<std::pair<ecs::Entity, ecs::Entity>> walkers;
		store.Each<const scene::Humanoid>([&](ecs::Entity row, const scene::Humanoid &humanoid) {
			const ecs::Entity root = humanoid.RootPart == ecs::NULL_ENTITY ? row : humanoid.RootPart;
			if (store.Has<scene::CharacterRoot>(root) && store.Has<scene::Simulated>(root))
				walkers.emplace_back(row, root);
		});
		const float delta = static_cast<float>(store.Time().Delta);
		for (const auto &[row, root] : walkers) {
			scene::Humanoid humanoid = *store.Get<scene::Humanoid>(row);
			const scene::IntentCommand intent = scene::CommandOf(store, row);
			const physics::CharacterMoveResult moved = physics::MoveCharacter(
				store,
				root,
				*store.Get<scene::Collider>(root),
				store.Get<scene::Transform>(root)->Frame,
				intent.Move * humanoid.WalkSpeed,
				delta,
				{}
			);
			store.GetMutable<scene::Transform>(root)->Frame = moved.Frame;
			store.Set(root, scene::Motion{moved.Velocity, {}});
			humanoid.MoveDirection = intent.Move;
			store.Set(row, humanoid);
		}
	}
}
