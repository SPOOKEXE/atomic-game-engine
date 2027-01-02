#include "HeldCharacters.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/PlatformStand.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>

#include <algorithm>
#include <array>
#include <vector>

namespace engine::physics {

	namespace {
		using core::CFrame;
		using core::Vector3;
		using ecs::Entity;

		std::vector<Entity> InOrder(std::vector<Entity> found) {
			std::sort(found.begin(), found.end(), [](Entity a, Entity b) { return a.Id < b.Id; });
			return found;
		}

		bool PlatformStanding(const scene::CharacterHold *hold) {
			return hold != nullptr && hold->Kind == scene::HoldKind::Platform;
		}

		// Puts a row back to what it was, gone included.
		template <class Row> void Restore(ecs::Store &store, Entity entity, const std::optional<Row> &was) {
			if (was)
				store.Set(entity, *was);
			else if (store.Has<Row>(entity))
				store.Remove<Row>(entity);
		}

		template <class Row> std::optional<Row> Kept(const ecs::Store &store, Entity entity) {
			const Row *row = store.Get<Row>(entity);
			return row == nullptr ? std::nullopt : std::optional<Row>(*row);
		}
	}

	std::optional<CFrame> FindPlatformStandEnd(ecs::Store &store, Entity root, const CFrame &from) {
		const auto *collider = store.Get<scene::Collider>(root);
		if (collider == nullptr) return std::nullopt;
		const std::array<Entity, 1> self{root};
		const Vector3 up = scene::WeightOf(store, scene::WorldGravityOf(store), root, from.Position).Up;
		return FindGetUpFrame(store, root, from, collider->Mask, self, up);
	}

	size_t StepPlatformStands(ecs::Store &store) {
		if (store.AdoptOnly()) return 0;
		ENGINE_PROFILE_CAT("character.platform", core::ProfileCategory::Physics);
		std::vector<Entity> asked, loose;
		store.Query<const scene::Humanoid>().Without<scene::OutsideWorld, scene::Suspended>().Each(
			[&](Entity row, const scene::Humanoid &humanoid) {
				if (humanoid.PlatformStand) asked.push_back(row);
			}
		);
		store.Each<const scene::CharacterHold>([&](Entity, const scene::CharacterHold &hold) {
			if (PlatformStanding(&hold)) loose.push_back(hold.Humanoid);
		});
		const auto wanted = [&](Entity humanoid) {
			const auto *state = store.Get<scene::CharacterState>(humanoid);
			return scene::WantsPlatformStand(
				*store.Get<scene::Humanoid>(humanoid), state == nullptr ? scene::CharacterState{} : *state
			);
		};

		size_t changed = 0;
		for (const Entity humanoid : InOrder(std::move(loose))) {
			const auto *row = store.Get<scene::Humanoid>(humanoid);
			const Entity root = scene::RootOfHumanoid(store, humanoid);
			// The dead stay where they fell.
			if (row == nullptr || scene::IsDead(*row) || wanted(humanoid) ||
				store.Has<scene::WormholeRider>(root))
				continue;
			const auto *placed = store.Get<scene::Transform>(root);
			if (placed == nullptr) continue;
			const std::optional<CFrame> at = FindPlatformStandEnd(store, root, placed->Frame);
			if (at && scene::ReleaseCharacter(store, humanoid, *at, LinearVelocity(store, root))) changed++;
		}
		for (const Entity humanoid : InOrder(std::move(asked)))
			if (scene::HoldOf(store, humanoid) == nullptr && wanted(humanoid) &&
				scene::HoldCharacter(store, humanoid, scene::HoldKind::Platform, humanoid))
				changed++;
		return changed;
	}

	size_t CarryPlatformStands(ecs::Store &store) {
		if (store.AdoptOnly()) return 0;
		static const core::Name STANDING(scene::PLATFORM_STATE), DEAD("Dead");
		std::vector<Entity> loose;
		store.Each<const scene::CharacterHold>([&](Entity, const scene::CharacterHold &hold) {
			if (PlatformStanding(&hold)) loose.push_back(hold.Humanoid);
		});
		for (const Entity humanoid : InOrder(loose)) {
			const auto *row = store.Get<scene::Humanoid>(humanoid);
			if (row == nullptr) continue;
			const auto *state = store.Get<scene::CharacterState>(humanoid);
			scene::CommitCharacterState(
				store,
				humanoid,
				scene::IsDead(*row) ? DEAD : STANDING,
				store.Time().Delta,
				state == nullptr ? 0 : state->RequestCount,
				0.0f
			);
			// A jump asked for while loose is not one for later.
			scene::ConsumeJump(store, humanoid);
		}
		return loose.size();
	}

	bool StepPlatformBody(ecs::Store &store, Entity root, CFrame &frame, Vector3 &linear, Vector3 &angular) {
		if (!store.Has<scene::Transform>(root) || !store.Has<scene::RigidBody>(root) ||
			!store.Has<scene::Collider>(root) || scene::ConstrainedAssembly(store, root).size() != 1)
			return false;
		ENGINE_PROFILE_CAT("character.platform.predict", core::ProfileCategory::Physics);
		ENGINE_DELTA("physics.characters.platform.predict");
		const scene::Transform placed = *store.Get<scene::Transform>(root);
		const scene::RigidBody body = *store.Get<scene::RigidBody>(root);
		const std::optional<scene::Motion> moving = Kept<scene::Motion>(store, root);
		const bool stepped = store.Has<scene::CharacterRoot>(root);

		Vector3 falling = linear;
		falling = falling + scene::WeightOf(store, scene::WorldGravityOf(store), root, frame.Position).Pull *
								store.Time().Delta;
		store.GetMutable<scene::Transform>(root)->Frame = frame;
		if (body.Kind != scene::BodyKind::Dynamic)
			store.GetMutableImmediate<scene::RigidBody>(root)->Kind = scene::BodyKind::Dynamic;
		if (stepped) store.Remove<scene::CharacterRoot>(root);
		store.Set(root, scene::Motion{falling, angular});

		const std::array<Entity, 1> only{root};
		const bool advanced = StepOnly(store, only);
		if (advanced) {
			frame = store.Get<scene::Transform>(root)->Frame;
			const auto *after = store.Get<scene::Motion>(root);
			linear = after == nullptr ? Vector3{} : after->Linear;
			angular = after == nullptr ? Vector3{} : after->Angular;
		}

		*store.GetMutable<scene::Transform>(root) = placed;
		if (body.Kind != scene::BodyKind::Dynamic) *store.GetMutableImmediate<scene::RigidBody>(root) = body;
		if (stepped) store.Set(root, scene::CharacterRoot{});
		Restore(store, root, moving);
		return advanced;
	}
}
