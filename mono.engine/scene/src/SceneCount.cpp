#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/SceneCount.hpp>
#include <engine/scene/Services.hpp>

#include <algorithm>
#include <vector>

namespace engine::scene {

	size_t CountSceneInstances(ecs::Store &store) {
		size_t counted = store.CountMatching<ecs::InstanceClass>();

		// Collected first: a walk inside `Each` would read the store the
		// iteration is holding.
		std::vector<ecs::Entity> transient;
		store.Each<const TransientComponent>([&](ecs::Entity entity, const TransientComponent &) {
			transient.push_back(entity);
		});

		for (const ecs::Entity root : transient) {
			// A tagged instance under another tagged one is already inside the
			// outer subtree.
			bool nested = false;
			for (ecs::Entity above = store.ParentOf(root); above != ecs::NULL_ENTITY;
				 above = store.ParentOf(above)) {
				if (store.Has<TransientComponent>(above)) {
					nested = true;
					break;
				}
			}
			if (nested) continue;

			size_t inside = store.Has<ecs::InstanceClass>(root) ? 1u : 0u;
			store.EachDescendant(root, [&](ecs::Entity descendant) {
				inside += store.Has<ecs::InstanceClass>(descendant) ? 1u : 0u;
			});
			counted -= std::min(inside, counted);
		}
		return counted;
	}
}
