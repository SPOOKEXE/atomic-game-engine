#include "Inertia.hpp"
#include "RootScope.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>

#include <array>
#include <cmath>
#include <vector>

namespace engine::physics {

	namespace {
		bool Finite(const core::Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		// A character's root is moved by its controller, so an impulse on it
		// becomes `Humanoid::ExternalVelocity`, which the motor adds and the
		// step decays. The humanoid is the one the root's model names, or the
		// root itself for a single-part character.
		bool ApplyCharacterImpulse(ecs::Store &store, ecs::Entity root, const core::Vector3 &impulse) {
			ecs::Entity humanoid = store.Has<scene::Humanoid>(root) ? root : ecs::NULL_ENTITY;
			if (const scene::Character *rig = store.Get<scene::Character>(store.ParentOf(root));
				humanoid == ecs::NULL_ENTITY && rig != nullptr && rig->Root == root)
				humanoid = rig->Humanoid;
			const scene::Humanoid *row = store.Get<scene::Humanoid>(humanoid);
			const scene::RigidBody *rigidBody = store.Get<scene::RigidBody>(root);
			const scene::Collider *collider = store.Get<scene::Collider>(root);
			if (row == nullptr || rigidBody == nullptr || collider == nullptr) return false;
			const float mass =
				scene::MassOf(*collider, *rigidBody, store.Get<scene::PhysicsProperties>(root));
			if (!(mass > 0.0f) || !std::isfinite(mass)) return false;
			scene::Humanoid next = *row;
			next.ExternalVelocity = next.ExternalVelocity + impulse / mass;
			store.Set(humanoid, next);
			return true;
		}

		bool CanSetVelocity(const ecs::Store &store, ecs::Entity body) {
			const scene::RigidBody *rigidBody = store.Get<scene::RigidBody>(body);
			return rigidBody != nullptr && rigidBody->Kind != scene::BodyKind::Static &&
				   store.Has<scene::Simulated>(body);
		}

		bool CanApplyLoad(const ecs::Store &store, ecs::Entity body) {
			const scene::RigidBody *rigidBody = store.Get<scene::RigidBody>(body);
			const scene::Collider *collider = store.Get<scene::Collider>(body);
			if (rigidBody == nullptr || collider == nullptr || rigidBody->Kind != scene::BodyKind::Dynamic ||
				!store.Has<scene::Simulated>(body)) {
				return false;
			}
			const float mass =
				scene::MassOf(*collider, *rigidBody, store.Get<scene::PhysicsProperties>(body));
			return mass > 0.0f && std::isfinite(mass);
		}

		bool Wake(ecs::Store &store, ecs::Entity body) {
			PhysicsWorld *world = WorldOfBodyMutable(store, body);
			if (world == nullptr) {
				return false;
			}
			world->Wake(body);
			return true;
		}
	}

	core::Vector3 LinearVelocity(const ecs::Store &store, ecs::Entity body) {
		const scene::Motion *motion = store.Get<scene::Motion>(body);
		return motion == nullptr ? core::Vector3::Zero : motion->Linear;
	}

	core::Vector3 AngularVelocity(const ecs::Store &store, ecs::Entity body) {
		const scene::Motion *motion = store.Get<scene::Motion>(body);
		return motion == nullptr ? core::Vector3::Zero : motion->Angular;
	}

	core::Vector3 AppliedForce(const ecs::Store &store, ecs::Entity body) {
		const scene::RigidBody *rigidBody = store.Get<scene::RigidBody>(body);
		return rigidBody == nullptr ? core::Vector3::Zero : rigidBody->AppliedForce;
	}

	core::Vector3 AppliedTorque(const ecs::Store &store, ecs::Entity body) {
		const scene::RigidBody *rigidBody = store.Get<scene::RigidBody>(body);
		return rigidBody == nullptr ? core::Vector3::Zero : rigidBody->AppliedTorque;
	}

	bool Sleeping(const ecs::Store &store, ecs::Entity body) {
		const PhysicsWorld *world = WorldOfBody(store, body);
		return world != nullptr && world->Sleeping(body);
	}

	bool SetSleeping(ecs::Store &store, ecs::Entity body, bool sleeping) {
		const scene::RigidBody *rigidBody = store.Get<scene::RigidBody>(body);
		PhysicsWorld *world = WorldOfBodyMutable(store, body);
		if (world == nullptr || rigidBody == nullptr || rigidBody->Kind != scene::BodyKind::Dynamic ||
			!store.Has<scene::Simulated>(body)) {
			return false;
		}
		if (sleeping) {
			world->Sleep(body);
			if (store.Has<scene::Motion>(body)) store.Remove<scene::Motion>(body);
			return true;
		}
		world->Wake(body);
		if (!store.Has<scene::Motion>(body)) store.Set<scene::Motion>(body, {});
		return true;
	}

	bool SetLinearVelocity(ecs::Store &store, ecs::Entity body, const core::Vector3 &velocity) {
		if (!Finite(velocity) || !CanSetVelocity(store, body) || !Wake(store, body)) {
			return false;
		}

		const scene::Motion *previous = store.Get<scene::Motion>(body);
		store.Set<scene::Motion>(
			body, scene::Motion{velocity, previous == nullptr ? core::Vector3::Zero : previous->Angular}
		);
		return true;
	}

	bool SetAngularVelocity(ecs::Store &store, ecs::Entity body, const core::Vector3 &velocity) {
		if (!Finite(velocity) || !CanSetVelocity(store, body) || !Wake(store, body)) {
			return false;
		}

		const scene::Motion *previous = store.Get<scene::Motion>(body);
		store.Set<scene::Motion>(
			body, scene::Motion{previous == nullptr ? core::Vector3::Zero : previous->Linear, velocity}
		);
		return true;
	}

	bool ApplyImpulse(ecs::Store &store, ecs::Entity body, const core::Vector3 &impulse) {
		if (!Finite(impulse) || !CanSetVelocity(store, body)) {
			return false;
		}
		if (store.Has<scene::CharacterRoot>(body)) {
			return ApplyCharacterImpulse(store, body, impulse);
		}

		const scene::RigidBody *rigidBody = store.Get<scene::RigidBody>(body);
		const scene::Collider *collider = store.Get<scene::Collider>(body);
		if (rigidBody == nullptr || rigidBody->Kind != scene::BodyKind::Dynamic || collider == nullptr) {
			return false;
		}

		const float mass = scene::MassOf(*collider, *rigidBody, store.Get<scene::PhysicsProperties>(body));
		if (!(mass > 0.0f) || !std::isfinite(mass)) {
			return false;
		}
		if (!Wake(store, body)) {
			return false;
		}

		const scene::Motion *previous = store.Get<scene::Motion>(body);
		const core::Vector3 linear = previous == nullptr ? core::Vector3::Zero : previous->Linear;
		const core::Vector3 angular = previous == nullptr ? core::Vector3::Zero : previous->Angular;
		store.Set<scene::Motion>(body, scene::Motion{linear + impulse / mass, angular});
		return true;
	}

	bool SetAppliedForce(ecs::Store &store, ecs::Entity body, const core::Vector3 &force) {
		if (!Finite(force) || !CanApplyLoad(store, body) ||
			(force != core::Vector3::Zero && !Wake(store, body))) {
			return false;
		}
		store.GetMutable<scene::RigidBody>(body)->AppliedForce = force;
		return true;
	}

	bool SetAppliedTorque(ecs::Store &store, ecs::Entity body, const core::Vector3 &torque) {
		if (!Finite(torque) || !CanApplyLoad(store, body) ||
			(torque != core::Vector3::Zero && !Wake(store, body))) {
			return false;
		}
		store.GetMutable<scene::RigidBody>(body)->AppliedTorque = torque;
		return true;
	}

	void ApplyPersistentLoads(ecs::Store &store) {
		ApplyPersistentLoads(store, PrimaryScope(store));
	}

	void ApplyPersistentLoads(ecs::Store &store, const PhysicsScope &scope) {
		ChargePhysicsWork(scope, PhysicsWorkStage::Integration, 0);
		PhysicsWorld *world = scope.World;
		if (world == nullptr) return;
		// The collider cap is counted once, for the world, by the primary root.
		if (const auto *budget = scope.Budget; budget != nullptr && scope.Primary)
			AdmitPhysicsCount(
				store,
				PhysicsWorkStage::Integration,
				Scoped(store.Query<const scene::Collider>(), scope).Count(),
				budget->Limits.Colliders
			);
		ChargePhysicsWork(
			scope,
			PhysicsWorkStage::Integration,
			store.Query<const scene::Transform, const scene::Motion>().Count()
		);
		const float delta = PhysicsStepSeconds(store);

		// Sleep removes `Motion` as the archetype move that takes a body out of
		// the dynamic set. An active persistent load is an instruction to keep
		// simulating, so restore that row before this step's integration. The
		// structural writes stay outside the query that discovers them.
		std::vector<ecs::Entity> loadedSleepers;
		Scoped(store.Query<const scene::Collider, const scene::RigidBody>().With<scene::Simulated>(), scope)
			.Each([&](ecs::Entity entity, const scene::Collider &, const scene::RigidBody &body) {
				if (!InScopeRow(store, entity, scope)) return;
				if (body.Kind != scene::BodyKind::Dynamic ||
					(body.AppliedForce == core::Vector3::Zero && body.AppliedTorque == core::Vector3::Zero)) {
					return;
				}
				world->Wake(entity);
				if (!store.Has<scene::Motion>(entity)) {
					loadedSleepers.push_back(entity);
				}
			});
		for (const ecs::Entity entity : loadedSleepers) {
			store.Set<scene::Motion>(entity, scene::Motion{});
		}

		const PhysicsWorkBudget *budget = scope.Budget;
		Scoped(
			store
				.Query<scene::Motion, const scene::Transform, const scene::Collider, const scene::RigidBody>()
				.With<scene::Simulated>(),
			scope
		)
			.Each([&store, &scope, delta, budget](
					  ecs::Entity entity,
					  scene::Motion &motion,
					  const scene::Transform &transform,
					  const scene::Collider &collider,
					  const scene::RigidBody &body
				  ) {
				// A parked body takes its load on the tick it is simulated.
				if (body.Kind != scene::BodyKind::Dynamic || PhysicsBodyParked(budget, entity) ||
					!InScopeRow(store, entity, scope)) {
					return;
				}
				// Drag, exponential so the speed lost over a second does not
				// depend on how many steps the second was cut into.
				if (body.LinearDamping > 0.0f) {
					motion.Linear = motion.Linear * std::exp(-body.LinearDamping * delta);
				}
				if (body.AngularDamping > 0.0f) {
					motion.Angular = motion.Angular * std::exp(-body.AngularDamping * delta);
				}
				const float mass = scene::MassOf(collider, body, store.Get<scene::PhysicsProperties>(entity));
				if (!(mass > 0.0f) || !std::isfinite(mass)) {
					return;
				}
				const std::array<core::Vector3, 3> axes{
					transform.Frame.RightVector(),
					transform.Frame.UpVector(),
					transform.Frame.VectorToWorldSpace(core::Vector3::ZAxis),
				};
				motion.Linear = motion.Linear + body.AppliedForce * (delta / mass);
				motion.Angular =
					motion.Angular +
					AngularAcceleration(axes, InverseInertiaOf(collider, mass), body.AppliedTorque) * delta;
			});
	}
}
