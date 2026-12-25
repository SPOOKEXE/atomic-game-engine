#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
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
		return viewers;
	}
}
