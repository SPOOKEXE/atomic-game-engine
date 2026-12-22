#include "LiveWelds.hpp"

#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/MotorRigs.hpp>

#include <algorithm>
#include <array>

namespace engine::physics {

	namespace {
		bool Moves(const ecs::Store &store, ecs::Entity first, ecs::Entity second) {
			return store.Has<scene::Simulated>(first) || store.Has<scene::Simulated>(second);
		}
	}

	template <class Joint> void LiveWelds::Look(const ecs::Store &store, Kind &kind, ecs::Entity row) {
		const Joint *joint = store.Alive(row) ? store.Get<Joint>(row) : nullptr;
		if (joint != nullptr && (joint->Part0 == ecs::NULL_ENTITY || joint->Part1 == ecs::NULL_ENTITY ||
								 scene::MovesBone(store, row) || store.Has<scene::OutsideWorld>(row) ||
								 store.Has<scene::PhysicsRootMember>(row)))
			joint = nullptr;
		uint32_t slot = kind.Slots.Find(row.Id);
		if (slot != core::IdMap::NOTHING &&
			(joint == nullptr || kind.Parts.A(slot) != joint->Part0 || kind.Parts.B(slot) != joint->Part1)) {
			kind.Stale = kind.Stale || kind.Moves[slot] != 0;
			kind.Parts.Erase(slot);
			kind.Slots.Erase(row.Id);
			kind.Owners[slot] = ecs::NULL_ENTITY;
			kind.Moves[slot] = 0;
			slot = core::IdMap::NOTHING;
		}
		if (joint == nullptr) return;
		if (slot == core::IdMap::NOTHING) {
			slot = kind.Parts.Add(joint->Part0, joint->Part1);
			if (slot == kind.Owners.size()) {
				kind.Owners.emplace_back();
				kind.Moves.push_back(0);
			}
			kind.Owners[slot] = row;
			kind.Slots.Set(row.Id, slot);
		}
		const uint8_t moves = Moves(store, joint->Part0, joint->Part1) ? 1 : 0;
		kind.Stale = kind.Stale || kind.Moves[slot] != moves;
		kind.Moves[slot] = moves;
	}

	template <class Joint> void LiveWelds::LookAll(ecs::Store &store, Kind &kind) {
		store.Query<const Joint>().template Without<scene::OutsideWorld, scene::PhysicsRootMember>().Each(
			[&](ecs::Entity row, const Joint &) { Look<Joint>(store, kind, row); }
		);
	}

	void LiveWelds::Sync(ecs::Store &store) {
		static const core::Name reader("physics.live-welds");
		const std::array subjects{
			ecs::Components::Of<scene::JointInstance>(),
			ecs::Components::Of<scene::WeldConstraint>(),
			ecs::Components::Of<scene::Simulated>(),
			ecs::Components::Of<scene::OutsideWorld>(),
			ecs::Components::Of<scene::PhysicsRootMember>(),
		};
		static thread_local std::vector<ecs::Entity> changed;
		const bool listed =
			store.Observed<scene::JointInstance>() && store.Observed<scene::WeldConstraint>() &&
			ecs::TakeMembership(store, reader, subjects, changed, std::span(subjects).first(2));
		if (listed && Gathered) {
			const auto look = [&](ecs::Entity row) {
				Look<scene::JointInstance>(store, Kinds[0], row);
				Look<scene::WeldConstraint>(store, Kinds[1], row);
			};
			for (const ecs::Entity entity : changed) {
				look(entity);
				// Or a part, anchored or let go.
				for (Kind &kind : Kinds)
					kind.Parts.Each(entity, [&](uint32_t slot) {
						const uint8_t moves = Moves(store, kind.Parts.A(slot), kind.Parts.B(slot)) ? 1 : 0;
						kind.Stale = kind.Stale || kind.Moves[slot] != moves;
						kind.Moves[slot] = moves;
					});
			}
			store.EachChanged<const scene::JointInstance>([&](ecs::Entity row, const scene::JointInstance &) {
				look(row);
			});
			store.EachChanged<const scene::WeldConstraint>([&](ecs::Entity row,
															   const scene::WeldConstraint &) { look(row); });
		} else {
			*this = LiveWelds{};
			LookAll<scene::JointInstance>(store, Kinds[0]);
			LookAll<scene::WeldConstraint>(store, Kinds[1]);
			Gathered = true;
		}
		for (Kind &kind : Kinds) {
			if (!kind.Stale) continue;
			kind.Stale = false;
			kind.Live.clear();
			for (size_t slot = 0; slot < kind.Owners.size(); slot++)
				if (kind.Moves[slot] != 0) kind.Live.push_back(kind.Owners[slot]);
			std::ranges::sort(kind.Live, {}, &ecs::Entity::Id);
		}
	}

	size_t LiveWelds::RetainedBytes() const {
		size_t bytes = 0;
		for (const Kind &kind : Kinds)
			bytes += kind.Parts.RetainedBytes() + kind.Slots.RetainedBytes() + kind.Moves.capacity() +
					 (kind.Owners.capacity() + kind.Live.capacity()) * sizeof(ecs::Entity);
		return bytes;
	}
}
