#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/characters/CharacterHold.hpp>

#include <bit>
#include <vector>

namespace engine::scene {

	namespace {
		using spatial::CollisionGroups;
		using spatial::LayerMask;

		bool NameFits(std::string_view name) {
			return !name.empty() && name.size() <= MAXIMUM_COLLISION_GROUP_NAME;
		}

		// The rows of one component with a layer and a mask that an edit changes.
		template <class T> struct Rewrite {
			ecs::Entity Owner;
			LayerMask Layer;
			LayerMask Mask;

			static std::vector<Rewrite> Find(
				ecs::Store &store,
				const CollisionGroups &before,
				const CollisionGroups &after,
				uint32_t released
			) {
				std::vector<Rewrite> rewrites;
				store.Each<const T>([&](ecs::Entity entity, const T &held) {
					LayerMask layer = held.Layer;
					if ((layer.Bits & released) != 0)
						layer = LayerMask((layer.Bits & ~released) | LayerMask::Only(0).Bits);
					const uint32_t from = static_cast<uint32_t>(std::countr_zero(held.Layer.Bits));
					const uint32_t to = static_cast<uint32_t>(std::countr_zero(layer.Bits));
					LayerMask mask = held.Mask;
					if (from < LayerMask::LAYER_COUNT && mask == before.MaskFor(from))
						mask = after.MaskFor(to);
					if (layer != held.Layer || mask != held.Mask) rewrites.push_back({entity, layer, mask});
				});
				return rewrites;
			}
			static void Write(ecs::Store &store, const std::vector<Rewrite> &rewrites) {
				for (const Rewrite &rewrite : rewrites) {
					T *held = store.GetMutable<T>(rewrite.Owner);
					held->Layer = rewrite.Layer;
					held->Mask = rewrite.Mask;
				}
			}
		};

		// Applies an edited table and brings every collider's bits with it, and those a held
		// character gets back.
		void Apply(ecs::Store &store, const CollisionGroups &after) {
			const CollisionGroups before = CollisionGroupsOf(store);
			if (after == before) return;

			uint32_t released = 0;
			for (uint32_t index = 0; index < LayerMask::LAYER_COUNT; index++)
				if (before.NameOf(index).IsValid() && !after.NameOf(index).IsValid())
					released |= LayerMask::Only(index).Bits;

			const auto colliders = Rewrite<Collider>::Find(store, before, after, released);
			const auto holds = Rewrite<CharacterHold>::Find(store, before, after, released);
			store.SetResource(after);
			Rewrite<Collider>::Write(store, colliders);
			Rewrite<CharacterHold>::Write(store, holds);
		}
	}

	std::string_view Describe(CollisionGroupStatus status) {
		switch (status) {
		case CollisionGroupStatus::Ok:
			return "done";
		case CollisionGroupStatus::InvalidName:
			return "a collision group name must hold 1 to 100 characters";
		case CollisionGroupStatus::Full:
			return "all 32 collision groups are in use";
		case CollisionGroupStatus::Unknown:
			return "no collision group has that name";
		case CollisionGroupStatus::Taken:
			return "another collision group already has that name";
		case CollisionGroupStatus::Reserved:
			return "the Default collision group cannot be removed or renamed";
		}
		return "unknown collision group status";
	}

	const CollisionGroups &CollisionGroupsOf(const ecs::Store &store) {
		static const CollisionGroups UNCONFIGURED;
		const auto *groups = store.Resource<CollisionGroups>();
		return groups == nullptr ? UNCONFIGURED : *groups;
	}

	core::Name CollisionGroupOf(const ecs::Store &store, const Collider &collider) {
		return CollisionGroupsOf(store).NameOf(static_cast<uint32_t>(std::countr_zero(collider.Layer.Bits)));
	}

	CollisionGroupStatus RegisterCollisionGroup(ecs::Store &store, std::string_view name) {
		if (!NameFits(name)) return CollisionGroupStatus::InvalidName;
		CollisionGroups groups = CollisionGroupsOf(store);
		if (groups.Register(core::Name(name)) == spatial::NO_GROUP) return CollisionGroupStatus::Full;
		Apply(store, groups);
		return CollisionGroupStatus::Ok;
	}

	CollisionGroupStatus RemoveCollisionGroup(ecs::Store &store, std::string_view name) {
		if (name == CollisionGroups::DEFAULT) return CollisionGroupStatus::Reserved;
		CollisionGroups groups = CollisionGroupsOf(store);
		if (!NameFits(name) || !groups.Remove(core::Name(name))) return CollisionGroupStatus::Unknown;
		Apply(store, groups);
		return CollisionGroupStatus::Ok;
	}

	CollisionGroupStatus RenameCollisionGroup(ecs::Store &store, std::string_view from, std::string_view to) {
		if (from == CollisionGroups::DEFAULT) return CollisionGroupStatus::Reserved;
		if (!NameFits(to)) return CollisionGroupStatus::InvalidName;
		CollisionGroups groups = CollisionGroupsOf(store);
		if (!NameFits(from) || groups.IndexOf(core::Name(from)) == spatial::NO_GROUP)
			return CollisionGroupStatus::Unknown;
		if (from == to) return CollisionGroupStatus::Ok;
		if (!groups.Rename(core::Name(from), core::Name(to))) return CollisionGroupStatus::Taken;
		Apply(store, groups);
		return CollisionGroupStatus::Ok;
	}

	CollisionGroupStatus SetCollisionGroupsCollidable(
		ecs::Store &store, std::string_view first, std::string_view second, bool collidable
	) {
		CollisionGroups groups = CollisionGroupsOf(store);
		if (!NameFits(first) || !NameFits(second) ||
			!groups.SetCollidable(core::Name(first), core::Name(second), collidable))
			return CollisionGroupStatus::Unknown;
		Apply(store, groups);
		return CollisionGroupStatus::Ok;
	}

	void ReplaceCollisionGroups(ecs::Store &store, const CollisionGroups &groups) {
		Apply(store, groups);
	}

	CollisionGroupStatus
	SetCollisionGroup(const CollisionGroups &groups, Collider &collider, core::Name group) {
		const uint32_t index = groups.IndexOf(group);
		if (index == spatial::NO_GROUP) return CollisionGroupStatus::Unknown;
		collider.Layer = LayerMask::Only(index);
		collider.Mask = groups.MaskFor(index);
		return CollisionGroupStatus::Ok;
	}
}
