#include <engine/ecs/Store.hpp>
#include <engine/physics/WorkBudget.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>

#include <algorithm>
#include <studio/SimulationInspection.hpp>

namespace studio {
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;

	std::vector<CharacterTierEntry> CharacterTiers(Store &store) {
		std::vector<CharacterTierEntry> tiers;
		store.Each<const engine::scene::CharacterFidelity>([&](Entity humanoid,
															   const engine::scene::CharacterFidelity &row) {
			tiers.push_back({humanoid, row});
		});
		std::sort(tiers.begin(), tiers.end(), [](const CharacterTierEntry &a, const CharacterTierEntry &b) {
			return a.Humanoid.Id < b.Humanoid.Id;
		});
		return tiers;
	}

	const engine::scene::CharacterFidelity *
	FindCharacterTier(std::span<const CharacterTierEntry> tiers, Entity humanoid) {
		const auto found = std::lower_bound(
			tiers.begin(), tiers.end(), humanoid.Id, [](const CharacterTierEntry &entry, uint64_t id) {
				return entry.Humanoid.Id < id;
			}
		);
		return found != tiers.end() && found->Humanoid.Id == humanoid.Id ? &found->Row : nullptr;
	}

	uint32_t TierColour(engine::scene::SimulationTier tier) {
		const auto pack = [](uint32_t r, uint32_t g, uint32_t b) {
			return 0xFF000000u | (b << 16) | (g << 8) | r;
		};
		switch (tier) {
		case engine::scene::SimulationTier::Full:
			return pack(120, 220, 120);
		case engine::scene::SimulationTier::Reduced:
			return pack(230, 210, 90);
		case engine::scene::SimulationTier::Coarse:
			return pack(240, 150, 60);
		case engine::scene::SimulationTier::Dormant:
			return pack(150, 150, 150);
		}
		return pack(255, 255, 255);
	}

	CharacterTierCounts CountCharacterTiers(Store &store) {
		CharacterTierCounts counts;
		store.Each<const engine::scene::Humanoid>([&](Entity humanoid, const engine::scene::Humanoid &) {
			const auto *row = store.Get<engine::scene::CharacterFidelity>(humanoid);
			if (row == nullptr) {
				counts.Untiered++;
				return;
			}
			const auto tier = static_cast<size_t>(row->Tier);
			if (tier < std::size(counts.Tiers)) counts.Tiers[tier]++;
		});
		return counts;
	}

	Entity CharacterHumanoidOf(const Store &store, Entity instance) {
		for (Entity walk = instance; walk != NULL_ENTITY && store.Alive(walk); walk = store.ParentOf(walk)) {
			if (store.Has<engine::scene::Humanoid>(walk)) return walk;
			if (const auto *character = store.Get<engine::scene::Character>(walk);
				character != nullptr && store.Alive(character->Humanoid))
				return character->Humanoid;
		}
		return NULL_ENTITY;
	}

	Entity AnimatorOfHumanoid(const Store &store, Entity humanoid) {
		Entity found = NULL_ENTITY;
		if (!store.Alive(humanoid)) return found;
		store.EachChild(humanoid, [&](Entity child) {
			if (found == NULL_ENTITY && store.Has<engine::scene::Animator>(child)) found = child;
		});
		return found;
	}

	std::vector<AnimatorTrackEntry> AnimatorTracks(const Store &store, Entity animator) {
		std::vector<AnimatorTrackEntry> tracks;
		if (!store.Alive(animator)) return tracks;
		store.EachDescendant(animator, [&](Entity descendant) {
			const auto *row = store.Get<engine::scene::AnimationTrack>(descendant);
			if (row == nullptr) return;
			AnimatorTrackEntry entry{descendant, {}, *row};
			if (store.Alive(row->Clip)) entry.Clip = store.InstanceNameOf(row->Clip);
			tracks.push_back(entry);
		});
		return tracks;
	}

	std::string_view DescribePriority(engine::scene::AnimationPriority priority) {
		switch (priority) {
		case engine::scene::AnimationPriority::Core:
			return "Core";
		case engine::scene::AnimationPriority::Idle:
			return "Idle";
		case engine::scene::AnimationPriority::Movement:
			return "Movement";
		case engine::scene::AnimationPriority::Action:
			return "Action";
		case engine::scene::AnimationPriority::Override:
			return "Override";
		}
		return "?";
	}

	JointCapView ReadJointCap(Store &store) {
		JointCapView view;
		const engine::physics::PhysicsWorkBudget *budget = engine::physics::PhysicsWorkBudgetOf(store);
		view.Cap = budget != nullptr ? budget->Limits.Joints : engine::physics::PhysicsWorkLimits{}.Joints;
		view.Joints = store.Query<const engine::scene::JointInstance>().Count() +
					  store.Query<const engine::scene::WeldConstraint>().Count() +
					  store.Query<const engine::scene::Constraint>().Count();
		// Physics writes the resource only once a tick has been over the cap,
		// and its count is the deduplicated one.
		if (const auto *admission = store.Resource<engine::scene::JointAdmission>();
			admission != nullptr && admission->Inactive > 0) {
			view.Joints = admission->Joints;
			view.Inactive = admission->Inactive;
		}
		return view;
	}

	bool IsJointRow(const Store &store, Entity instance) {
		return store.Has<engine::scene::JointInstance>(instance) ||
			   store.Has<engine::scene::WeldConstraint>(instance) ||
			   store.Has<engine::scene::Constraint>(instance);
	}

	bool JointPastCap(const Store &store, Entity instance) {
		return IsJointRow(store, instance) && !engine::scene::JointAdmitted(store, instance);
	}
}
