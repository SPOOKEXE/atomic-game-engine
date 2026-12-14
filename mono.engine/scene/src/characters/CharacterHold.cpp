#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>

namespace engine::scene {

	namespace {
		constexpr ecs::ComponentDoc HOLD_DOCS[] = {
			{"scene.CharacterHold",
			 "On the root of a character a seat or a ragdoll carries: who holds it and the collision mask "
			 "its "
			 "capsule gets back. Its controller does not step while the row is there."},
		};
	}

	ecs::Entity RootOfHumanoid(const ecs::Store &store, ecs::Entity humanoid) {
		const Humanoid *steering = store.Get<Humanoid>(humanoid);
		if (steering == nullptr) return ecs::NULL_ENTITY;
		return steering->RootPart == ecs::NULL_ENTITY ? humanoid : steering->RootPart;
	}

	const CharacterHold *HoldOf(const ecs::Store &store, ecs::Entity humanoid) {
		return store.Get<CharacterHold>(RootOfHumanoid(store, humanoid));
	}

	bool HoldCharacter(ecs::Store &store, ecs::Entity humanoid, HoldKind kind, ecs::Entity by) {
		const ecs::Entity root = RootOfHumanoid(store, humanoid);
		if (store.AdoptOnly() || !store.Alive(root) || !store.Alive(by) || store.Has<OutsideWorld>(root) ||
			!store.Has<Simulated>(root) || !store.Has<Transform>(root))
			return false;
		if (kind == HoldKind::Seat && IsDead(*store.Get<Humanoid>(humanoid))) return false;
		Collider *collider = store.GetMutable<Collider>(root);
		if (collider == nullptr) return false;

		CharacterHold hold;
		if (const CharacterHold *held = store.Get<CharacterHold>(root)) {
			if (held->Kind != HoldKind::Seat || kind != HoldKind::Ragdoll) return false;
			hold = *held;
		} else {
			hold.Layer = collider->Layer;
			hold.Mask = collider->Mask;
			Collider own = *collider;
			const spatial::CollisionGroups &groups = CollisionGroupsOf(store);
			hold.GroupMask =
				SetCollisionGroup(groups, own, CollisionGroupOf(store, own)) == CollisionGroupStatus::Ok &&
				own.Mask == collider->Mask;
		}
		hold.By = by;
		hold.Humanoid = humanoid;
		hold.Kind = kind;
		collider->Mask = spatial::LayerMask::None();
		if (kind == HoldKind::Ragdoll) collider->Layer = spatial::LayerMask::None();
		store.Set(root, hold);
		ConsumeJump(store, humanoid);
		return true;
	}

	bool ReleaseCharacter(
		ecs::Store &store, ecs::Entity humanoid, const core::CFrame &frame, const core::Vector3 &velocity
	) {
		const ecs::Entity root = RootOfHumanoid(store, humanoid);
		const CharacterHold *held = store.Get<CharacterHold>(root);
		if (store.AdoptOnly() || held == nullptr) return false;
		const CharacterHold hold = *held;
		if (Collider *collider = store.GetMutable<Collider>(root)) {
			collider->Layer = hold.Layer;
			collider->Mask = hold.Mask;
			if (hold.GroupMask)
				(void)SetCollisionGroup(
					CollisionGroupsOf(store), *collider, CollisionGroupOf(store, *collider)
				);
		}
		if (Transform *placed = store.GetMutable<Transform>(root)) placed->Frame = frame;
		store.Set(root, Motion{velocity, core::Vector3::Zero});
		// In the air until a step finds the ground, so the velocity is kept.
		if (Humanoid *steering = store.GetMutable<Humanoid>(humanoid)) {
			steering->Grounded = false;
			steering->GroundEntity = ecs::NULL_ENTITY;
		}
		ConsumeJump(store, humanoid);
		store.Remove<CharacterHold>(root);
		return true;
	}

	void RegisterCharacterHoldComponent() {
		ecs::Components::Register<CharacterHold>("scene.CharacterHold");
		ecs::Components::Document(HOLD_DOCS);
	}
}
