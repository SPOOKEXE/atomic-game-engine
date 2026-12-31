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

	InheritedLodWalk::InheritedLodWalk(ecs::Store &store)
		: From(&store), Automatics(store.CountMatching<LODAuto>() != 0),
		  Floors(store.CountMatching<LODSettings>() != 0), Hiders(store.CountMatching<LODHider>() != 0),
		  Impostors(store.CountMatching<LODImpostor>() != 0) {}

	InheritedLodWalk::Nearest InheritedLodWalk::Over(ecs::Entity instance, const Nearest &above) const {
		Nearest found = above;
		if (Automatics)
			if (const auto *own = From->Get<LODAuto>(instance)) found.Automatic = own;
		if (Floors)
			if (const auto *own = From->Get<LODSettings>(instance)) found.Settings = own;
		if (Hiders)
			if (const auto *own = From->Get<LODHider>(instance)) found.Hider = own;
		if (Impostors)
			if (const auto *own = From->Get<LODImpostor>(instance)) found.Impostor = own;
		return found;
	}

	const InheritedLodWalk::Nearest &InheritedLodWalk::FromAbove(ecs::Entity parent) {
		static constexpr Nearest NOTHING;
		const auto placeOf = [this](ecs::Entity instance) -> Known & {
			return Parents[instance.Id % Parents.size()];
		};
		// Up to the root or the first that is known, and down again.
		Path.clear();
		ecs::Entity at = parent;
		while (at != ecs::NULL_ENTITY && placeOf(at).Instance != at) {
			Path.push_back(at);
			at = From->ParentOf(at);
		}
		if (at == ecs::NULL_ENTITY && Path.empty()) return NOTHING;
		Nearest found = at == ecs::NULL_ENTITY ? NOTHING : placeOf(at).Found;
		for (; !Path.empty(); Path.pop_back()) {
			found = Over(Path.back(), found);
			placeOf(Path.back()) = {Path.back(), found};
		}
		return placeOf(parent).Found;
	}

	InheritedLod InheritedLodWalk::Resolve(ecs::Entity entity) {
		const Nearest &above = FromAbove(From->ParentOf(entity));
		const Nearest found = Over(entity, above);
		InheritedLod resolved{{}, found.Settings, found.Hider, found.Impostor};
		if (found.Automatic != nullptr)
			resolved.Automatic = found.Automatic == above.Automatic ? InheritedAutoPolicy(*found.Automatic)
																	: *found.Automatic;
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
