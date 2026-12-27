#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/Viewers.hpp>

namespace engine::scene {

	std::vector<core::Vector3> ViewerPositions(const ecs::Store &store) {
		std::vector<core::Vector3> viewers;
		const auto place = [&](ecs::Entity entity) {
			if (entity == ecs::NULL_ENTITY || !store.Alive(entity)) return;
			if (const Transform *transform = store.Get<Transform>(entity))
				viewers.push_back(transform->Frame.Position);
		};
		if (const ActiveCamera *camera = store.Resource<ActiveCamera>()) place(camera->Entity);
		// The walk hands out const rows only.
		const_cast<ecs::Store &>(store).Each<const Character>([&](ecs::Entity model,
																  const Character &character) {
			// A character in storage is nowhere.
			if (store.Has<RosterMember>(model) && !store.Has<OutsideWorld>(model)) place(character.Root);
		});
		// A replica keeps no roster. It makes things for its own player and nobody else.
		if (const LocalPlayer *own = store.Resource<LocalPlayer>(); own != nullptr && store.AdoptOnly()) {
			const ecs::Entity model = CharacterOf(store, own->Instance);
			if (const Character *character = store.Get<Character>(model);
				character != nullptr && !store.Has<RosterMember>(model) && !store.Has<OutsideWorld>(model))
				place(character->Root);
		}
		return viewers;
	}
}
