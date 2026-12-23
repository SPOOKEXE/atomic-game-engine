#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/lod/InheritedLod.hpp>

namespace engine::scene {

	bool AnyInheritedLod(ecs::Store &store) {
		return store.CountMatching<LODAuto>() != 0 || store.CountMatching<LODSettings>() != 0 ||
			   store.CountMatching<LODHider>() != 0 || store.CountMatching<LODImpostor>() != 0;
	}

	InheritedLod ResolveInheritedLod(const ecs::Store &store, ecs::Entity entity) {
		InheritedLod resolved;
		const LODAuto *automatic = nullptr;
		bool automaticInherited = false;
		for (ecs::Entity at = entity; at != ecs::NULL_ENTITY; at = store.ParentOf(at)) {
			if (automatic == nullptr) {
				automatic = store.Get<LODAuto>(at);
				automaticInherited = automatic != nullptr && at != entity;
			}
			if (resolved.Settings == nullptr) resolved.Settings = store.Get<LODSettings>(at);
			if (resolved.Hider == nullptr) resolved.Hider = store.Get<LODHider>(at);
			if (resolved.Impostor == nullptr) resolved.Impostor = store.Get<LODImpostor>(at);
			if (automatic != nullptr && resolved.Settings != nullptr && resolved.Hider != nullptr &&
				resolved.Impostor != nullptr)
				break;
		}
		if (automatic != nullptr) {
			resolved.Automatic = automaticInherited ? InheritedAutoPolicy(*automatic) : *automatic;
		}
		return resolved;
	}

	LODAuto InheritedAutoPolicy(LODAuto policy) {
		for (core::Name &mesh : policy.Meshes) {
			mesh = {};
		}
		policy.Billboard = {};
		return policy;
	}

	void EachAutomaticLod(
		ecs::Store &store, const std::function<void(ecs::Entity, const Visual &, const LODAuto &)> &body
	) {
		if (store.CountMatching<LODAuto>() == 0) return;
		const auto nearestHolder = [&store](ecs::Entity entity) {
			for (ecs::Entity at = entity; at != ecs::NULL_ENTITY; at = store.ParentOf(at)) {
				if (store.Get<LODAuto>(at) != nullptr) return at;
			}
			return ecs::NULL_ENTITY;
		};
		store.Each<const LODAuto>([&](ecs::Entity holder, const LODAuto &policy) {
			if (const Visual *visual = store.Get<Visual>(holder)) body(holder, *visual, policy);
			const LODAuto inherited = InheritedAutoPolicy(policy);
			store.EachDescendant(holder, [&](ecs::Entity descendant) {
				const Visual *visual = store.Get<Visual>(descendant);
				if (visual == nullptr || nearestHolder(descendant) != holder) return;
				body(descendant, *visual, inherited);
			});
		});
	}
}
