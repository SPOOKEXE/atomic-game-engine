#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/portals/WormholeRider.hpp>

#include <algorithm>

namespace engine::scene {

	namespace {
		constexpr ecs::ComponentDoc HOLD_DOCS[] = {
			{"scene.CharacterHold",
			 "On the root of a character a seat or a ragdoll carries, or that is platform standing: who "
			 "holds it, and the collision mask and body kind its capsule gets back. Its controller does not "
			 "step while the row is there."},
		};

		// Gives a platform standing root back to its controller.
		void Tighten(ecs::Store &store, ecs::Entity root, const CharacterHold &hold) {
			if (RigidBody *body = store.GetMutableImmediate<RigidBody>(root)) body->Kind = hold.Body;
			store.Set(root, CharacterRoot{});
		}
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
		if (kind != HoldKind::Ragdoll && IsDead(*store.Get<Humanoid>(humanoid))) return false;
		if (kind == HoldKind::Platform && (!store.Has<RigidBody>(root) || store.Has<WormholeRider>(root)))
			return false;
		const Collider *collider = store.Get<Collider>(root);
		if (collider == nullptr) return false;

		CharacterHold hold;
		if (const CharacterHold *held = store.Get<CharacterHold>(root)) {
			if (held->Kind == HoldKind::Ragdoll || kind != HoldKind::Ragdoll) return false;
			hold = *held;
			if (hold.Kind == HoldKind::Platform) Tighten(store, root, hold);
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
		if (kind == HoldKind::Platform) {
			RigidBody *body = store.GetMutableImmediate<RigidBody>(root);
			hold.Body = body->Kind;
			body->Kind = BodyKind::Dynamic;
			const Motion *motion = store.Get<Motion>(root);
			Motion loose = motion == nullptr ? Motion{} : *motion;
			loose.Linear = LoosenedVelocity(
				store,
				*store.GetMutableImmediate<Humanoid>(humanoid),
				store.Get<Transform>(root)->Frame.Position,
				loose.Linear
			);
			store.Set(root, loose);
			store.Remove<CharacterRoot>(root);
			store.Set(root, hold);
			ConsumeJump(store, humanoid);
			return true;
		}
		Collider *held = store.GetMutableImmediate<Collider>(root);
		held->Mask = spatial::LayerMask::None();
		if (kind == HoldKind::Ragdoll) held->Layer = spatial::LayerMask::None();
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
		if (hold.Kind == HoldKind::Platform) Tighten(store, root, hold);
		if (Collider *collider = store.GetMutableImmediate<Collider>(root)) {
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
		if (Humanoid *steering = store.GetMutableImmediate<Humanoid>(humanoid)) {
			steering->Grounded = false;
			steering->GroundEntity = ecs::NULL_ENTITY;
		}
		ConsumeJump(store, humanoid);
		store.Remove<CharacterHold>(root);
		return true;
	}

	bool WantsPlatformStand(const Humanoid &humanoid, const CharacterState &state) {
		const core::Name *end = state.Disabled + state.DisabledCount;
		return humanoid.PlatformStand && !IsDead(humanoid) &&
			   std::find(state.Disabled, end, core::Name(PLATFORM_STATE)) == end;
	}

	core::Vector3 LoosenedVelocity(
		const ecs::Store &store, Humanoid &humanoid, const core::Vector3 &position, core::Vector3 velocity
	) {
		if (humanoid.Grounded) {
			// A knock since the last step is not in its velocity yet.
			if (humanoid.ExternalVelocity != core::Vector3{})
				velocity = humanoid.MoveDirection * humanoid.WalkSpeed + humanoid.ExternalVelocity;
			const Motion *support = store.Get<Motion>(humanoid.GroundEntity);
			const Transform *placed = store.Get<Transform>(humanoid.GroundEntity);
			if (support != nullptr && placed != nullptr)
				velocity =
					velocity + support->Linear + support->Angular.Cross(position - placed->Frame.Position);
		}
		humanoid.Grounded = false;
		humanoid.GroundEntity = ecs::NULL_ENTITY;
		humanoid.GroundNormal = core::Vector3{0.0f, 1.0f, 0.0f};
		humanoid.ExternalVelocity = {};
		humanoid.MoveDirection = {};
		return velocity;
	}

	bool SetPlatformStand(ecs::Store &store, ecs::Entity humanoid, bool standing) {
		if (store.AdoptOnly() && !ecs::Store::IsPredicted(humanoid)) return false;
		if (!ecs::WriteField<&Humanoid::PlatformStand>(store, humanoid, standing)) return false;
		const Humanoid *row = store.Get<Humanoid>(humanoid);
		const CharacterState *state = store.Get<CharacterState>(humanoid);
		if (WantsPlatformStand(*row, state == nullptr ? CharacterState{} : *state))
			(void)HoldCharacter(store, humanoid, HoldKind::Platform, humanoid);
		return true;
	}

	void RegisterCharacterHoldComponent() {
		ecs::Components::Register<CharacterHold>("scene.CharacterHold");
		ecs::Components::Document(HOLD_DOCS);
	}
}
