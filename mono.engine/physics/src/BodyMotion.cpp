#include "Assemblies.hpp"
#include "BodyTargets.hpp"
#include "Inertia.hpp"
#include "PipelineInternals.hpp"
#include "RigidBlocks.hpp"
#include "RigidSolverState.hpp"
#include "RootScope.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/GravityController.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <span>
#include <vector>

namespace engine::physics {

	namespace {
		bool Finite(const core::Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		// The humanoid that steers `root`: the one its model names, the one
		// beside it that names it (a body no player has worn has no
		// `Character` row), or the root itself for a single-part character.
		ecs::Entity HumanoidOfRoot(const ecs::Store &store, ecs::Entity root) {
			if (store.Has<scene::Humanoid>(root)) return root;
			const ecs::Entity model = store.ParentOf(root);
			if (model == ecs::NULL_ENTITY) return ecs::NULL_ENTITY;
			if (const scene::Character *rig = store.Get<scene::Character>(model);
				rig != nullptr && rig->Root == root)
				return rig->Humanoid;
			ecs::Entity found = ecs::NULL_ENTITY;
			store.EachChild(model, [&](ecs::Entity child) {
				const scene::Humanoid *humanoid = store.Get<scene::Humanoid>(child);
				if (found == ecs::NULL_ENTITY && humanoid != nullptr && humanoid->RootPart == root)
					found = child;
			});
			return found;
		}

		// A character's root is moved by its controller. Its step keeps no
		// level velocity on the ground but the walk's, so a standing
		// character's knock becomes `Humanoid::ExternalVelocity`, which the
		// motor adds and the step decays. In the air the velocity itself is
		// kept, and takes the knock.
		bool ApplyCharacterImpulse(ecs::Store &store, ecs::Entity root, const core::Vector3 &impulse) {
			const ecs::Entity humanoid = HumanoidOfRoot(store, root);
			const scene::Humanoid *row = store.Get<scene::Humanoid>(humanoid);
			const scene::RigidBody *rigidBody = store.Get<scene::RigidBody>(root);
			const scene::Collider *collider = store.Get<scene::Collider>(root);
			if (row == nullptr || rigidBody == nullptr || collider == nullptr) return false;
			const float mass =
				scene::MassOf(*collider, *rigidBody, store.Get<scene::PhysicsProperties>(root));
			if (!(mass > 0.0f) || !std::isfinite(mass)) return false;
			if (!row->Grounded) {
				const scene::Motion *motion = store.Get<scene::Motion>(root);
				scene::Motion next = motion == nullptr ? scene::Motion{} : *motion;
				next.Linear = next.Linear + impulse / mass;
				store.Set(root, next);
				return true;
			}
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

		bool Finite(const core::CFrame &frame) {
			const glm::quat turn = frame.Rotation();
			return Finite(frame.Position) && std::isfinite(turn.x) && std::isfinite(turn.y) &&
				   std::isfinite(turn.z) && std::isfinite(turn.w);
		}

		// The motion that one step of integration turns into exactly the way from
		// `from` to `to`, the shorter way round.
		scene::Motion MotionTo(const core::CFrame &from, const core::CFrame &to, float seconds) {
			constexpr float HALF_TURN = 1e-3f;
			glm::quat turn = to.Rotation() * glm::conjugate(from.Rotation());
			if (turn.w < 0.0f) turn = -turn;
			const float rate = 2.0f / (std::max(turn.w, HALF_TURN) * seconds);
			return scene::Motion{
				(to.Position - from.Position) / seconds, core::Vector3{turn.x, turn.y, turn.z} * rate
			};
		}

		// How much a body's spin changes by an angular impulse about its centre of
		// mass.
		core::Vector3 SpinFrom(
			const core::CFrame &frame,
			const scene::Collider &collider,
			float mass,
			const scene::ColliderShapes &shapes,
			ecs::Entity body,
			const core::Vector3 &impulse
		) {
			if (const collision::CompoundHull *compound = CompoundOf(shapes, body, collider)) {
				float inertia[6], inverse[6] = {};
				CompoundInertia(*compound, mass, inertia);
				InvertSymmetric(inertia, inverse);
				return frame.VectorToWorldSpace(TimesTensor(inverse, frame.VectorToObjectSpace(impulse)));
			}
			const std::array<core::Vector3, 3> axes{
				frame.RightVector(),
				frame.UpVector(),
				frame.VectorToWorldSpace(core::Vector3::ZAxis),
			};
			return AngularAcceleration(axes, InverseInertiaOf(collider, mass), impulse);
		}

		// Gives a dynamic body an impulse through its centre of mass and one about
		// it.
		bool Strike(
			ecs::Store &store,
			ecs::Entity body,
			const core::Vector3 &impulse,
			const core::Vector3 &angular,
			const core::Vector3 *position
		) {
			const scene::RigidBody *rigidBody = store.Get<scene::RigidBody>(body);
			const scene::Collider *collider = store.Get<scene::Collider>(body);
			const scene::Transform *transform = store.Get<scene::Transform>(body);
			if (rigidBody == nullptr || rigidBody->Kind != scene::BodyKind::Dynamic || collider == nullptr ||
				transform == nullptr)
				return false;
			const scene::ColliderShapes shapes(store);
			const float mass =
				scene::MassOf(*collider, *rigidBody, store.Get<scene::PhysicsProperties>(body), shapes, body);
			if (!(mass > 0.0f) || !std::isfinite(mass)) return false;
			// `Motion` is at the frame's origin, and a compound's weight is not.
			const core::CFrame &frame = transform->Frame;
			core::Vector3 centre = frame.Position;
			if (const collision::CompoundHull *compound = CompoundOf(shapes, body, *collider))
				centre = frame.PointToWorldSpace(compound->Mass.Centre);
			core::Vector3 turning = angular;
			if (position != nullptr) turning = turning + (*position - centre).Cross(impulse);
			const core::Vector3 spin = SpinFrom(frame, *collider, mass, shapes, body, turning);
			const core::Vector3 push = impulse / mass + spin.Cross(frame.Position - centre);
			if (!Finite(spin) || !Finite(push)) return false;
			PhysicsWorld *world = WorldOfBodyMutable(store, body);
			if (world == nullptr) return false;
			world->Wake(body);
			const scene::Motion *previous = store.Get<scene::Motion>(body);
			const scene::Motion motion = previous == nullptr ? scene::Motion{} : *previous;
			store.Set<scene::Motion>(body, scene::Motion{motion.Linear + push, motion.Angular + spin});
			return true;
		}

		// Calls `visit` with every part welded to `body`, itself included, as the
		// last step found them.
		template <class Visit> void EachWelded(PhysicsWorld &world, ecs::Entity body, Visit &&visit) {
			const AssemblySet &set = PipelineInternals::Solver(world).Assemblies;
			const RigidAssembly *assembly = set.Find(world.RigidAssemblyRoot(body));
			if (assembly == nullptr) {
				visit(body);
				return;
			}
			for (uint32_t at = 0; at < assembly->MemberCount; at++)
				visit(set.Members[assembly->FirstMember + at].Part);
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
			EachWelded(*world, body, [&store](ecs::Entity part) {
				if (store.Has<scene::Motion>(part)) store.Remove<scene::Motion>(part);
			});
			return true;
		}
		world->Wake(body);
		if (!store.Has<scene::Motion>(body)) store.Set<scene::Motion>(body, {});
		return true;
	}

	size_t WakeTurnedGravity(ecs::Store &store) {
		if (store.Query<const scene::OwnGravity>().Count() == 0) return 0;
		// What a target drifts by while something rests on it does not count.
		constexpr float LEAST_CHANGE = 1.0e-3f;
		constexpr float LEAST_SHARE = 0.01f;
		const scene::WorldGravity world = scene::WorldGravityOf(store);
		std::vector<ecs::Entity> turned;
		store.Query<const scene::OwnGravity, const scene::RigidBody, const scene::Transform>()
			.With<scene::Simulated>()
			.Without<scene::Motion>()
			.Each([&](ecs::Entity body,
					  const scene::OwnGravity &own,
					  const scene::RigidBody &rigid,
					  const scene::Transform &placed) {
				if (rigid.Kind != scene::BodyKind::Dynamic) return;
				const core::Vector3 pull = scene::WeightOf(store, world, body, placed.Frame.Position).Pull;
				if ((pull - own.Pull).Magnitude() > LEAST_CHANGE + LEAST_SHARE * own.Pull.Magnitude())
					turned.push_back(body);
			});
		std::sort(turned.begin(), turned.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });
		size_t woken = 0;
		for (const ecs::Entity body : turned)
			woken += SetSleeping(store, body, false) ? 1 : 0;
		return woken;
	}

	bool SetLinearVelocity(ecs::Store &store, ecs::Entity body, const core::Vector3 &velocity) {
		if (!Finite(velocity) || !CanSetVelocity(store, body) || !Wake(store, body)) {
			return false;
		}

		const scene::Motion *previous = store.Get<scene::Motion>(body);
		store.Set<scene::Motion>(
			body, scene::Motion{velocity, previous == nullptr ? core::Vector3::Zero : previous->Angular}
		);
		// Standing, a character's next step drops everything but the walk, so
		// what the walk does not supply goes where the motor reads it.
		if (store.Has<scene::CharacterRoot>(body)) {
			const ecs::Entity humanoid = HumanoidOfRoot(store, body);
			const scene::Humanoid *row = store.Get<scene::Humanoid>(humanoid);
			if (row != nullptr && row->Grounded) {
				scene::Humanoid next = *row;
				next.ExternalVelocity = velocity - row->MoveDirection * row->WalkSpeed;
				store.Set(humanoid, next);
			}
		}
		SpreadVelocity(store, *WorldOfBodyMutable(store, body), body);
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
		SpreadVelocity(store, *WorldOfBodyMutable(store, body), body);
		return true;
	}

	bool ApplyImpulse(ecs::Store &store, ecs::Entity body, const core::Vector3 &impulse) {
		if (!Finite(impulse) || !CanSetVelocity(store, body)) {
			return false;
		}
		if (store.Has<scene::CharacterRoot>(body)) {
			return ApplyCharacterImpulse(store, body, impulse);
		}

		return Strike(store, body, impulse, {}, nullptr);
	}

	bool ApplyImpulseAtPosition(
		ecs::Store &store, ecs::Entity body, const core::Vector3 &impulse, const core::Vector3 &position
	) {
		if (!Finite(impulse) || !Finite(position) || !CanSetVelocity(store, body)) return false;
		if (store.Has<scene::CharacterRoot>(body)) return ApplyCharacterImpulse(store, body, impulse);
		return Strike(store, body, impulse, {}, &position);
	}

	bool ApplyAngularImpulse(ecs::Store &store, ecs::Entity body, const core::Vector3 &impulse) {
		if (!Finite(impulse) || !CanSetVelocity(store, body) || store.Has<scene::CharacterRoot>(body))
			return false;
		return Strike(store, body, {}, impulse, nullptr);
	}

	bool SetKinematicTarget(ecs::Store &store, ecs::Entity body, const core::CFrame &target) {
		const scene::RigidBody *rigidBody = store.Get<scene::RigidBody>(body);
		PhysicsWorld *world = WorldOfBodyMutable(store, body);
		if (world == nullptr || rigidBody == nullptr || rigidBody->Kind != scene::BodyKind::Kinematic ||
			!store.Has<scene::Simulated>(body) || !store.Has<scene::Transform>(body) || !Finite(target))
			return false;
		std::vector<BodyTarget> &targets = PipelineInternals::Solver(*world).Targets;
		const auto found = std::lower_bound(
			targets.begin(), targets.end(), body, [](const BodyTarget &entry, ecs::Entity wanted) {
				return entry.Body.Id < wanted.Id;
			}
		);
		if (found != targets.end() && found->Body == body)
			*found = {body, target, false};
		else
			targets.insert(found, {body, target, false});
		return true;
	}

	void AimKinematics(ecs::Store &store, const PhysicsScope &scope) {
		if (scope.World == nullptr) return;
		std::vector<BodyTarget> &targets = PipelineInternals::Solver(*scope.World).Targets;
		if (targets.empty()) return;
		ChargePhysicsWork(scope, PhysicsWorkStage::Integration, targets.size());
		const float delta = PhysicsStepSeconds(store);
		std::erase_if(targets, [&](BodyTarget &target) {
			const scene::RigidBody *rigidBody = store.Get<scene::RigidBody>(target.Body);
			const scene::Transform *transform = store.Get<scene::Transform>(target.Body);
			if (rigidBody == nullptr || rigidBody->Kind != scene::BodyKind::Kinematic ||
				transform == nullptr || !store.Has<scene::Simulated>(target.Body))
				return true;
			// It got there last step and was given nowhere else to go.
			if (target.Reached) {
				store.Set(target.Body, scene::Motion{});
				return true;
			}
			store.Set(target.Body, MotionTo(transform->Frame, target.Frame, delta));
			target.Reached = true;
			return false;
		});
	}

	bool Teleport(ecs::Store &store, ecs::Entity body, const core::CFrame &frame) {
		const scene::Transform *transform = store.Get<scene::Transform>(body);
		PhysicsWorld *world = WorldOfBodyMutable(store, body);
		if (world == nullptr || transform == nullptr || !Finite(frame)) return false;
		const core::CFrame before = transform->Frame;
		std::vector<ecs::Entity> parts;
		EachWelded(*world, body, [&parts](ecs::Entity part) { parts.push_back(part); });
		std::sort(parts.begin(), parts.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });
		const auto moved = [&parts](ecs::Entity part) {
			return std::binary_search(parts.begin(), parts.end(), part, [](ecs::Entity a, ecs::Entity b) {
				return a.Id < b.Id;
			});
		};
		RigidSolverState &state = PipelineInternals::Solver(*world);
		// What slept against it has lost what held it, even a wall's.
		for (const ecs::Entity part : parts)
			state.Sleep.Pairs.Each(part, [&state](uint32_t slot) {
				state.Sleep.Disturb(state.Sleep.Contacts[slot].Group);
			});
		const auto touches = [&moved](const auto &entry) { return moved(entry.A) || moved(entry.B); };
		std::erase_if(PipelineInternals::ImpulseCache(*world), touches);
		std::erase_if(PipelineInternals::PersistentManifolds(*world), touches);
		for (const ecs::Entity part : parts) {
			const scene::Transform *old = store.Get<scene::Transform>(part);
			if (old == nullptr) continue;
			store.Set(
				part, scene::Transform{part == body ? frame : frame * before.ToObjectSpace(old->Frame)}
			);
			const scene::RigidBody *rigidBody = store.Get<scene::RigidBody>(part);
			world->Wake(part);
			if (rigidBody != nullptr && rigidBody->Kind == scene::BodyKind::Dynamic &&
				store.Has<scene::Simulated>(part) && !store.Has<scene::Motion>(part))
				store.Set(part, scene::Motion{});
		}
		return true;
	}

	bool SetAppliedForce(ecs::Store &store, ecs::Entity body, const core::Vector3 &force) {
		if (!Finite(force) || !CanApplyLoad(store, body) ||
			(force != core::Vector3::Zero && !Wake(store, body))) {
			return false;
		}
		store.GetMutableImmediate<scene::RigidBody>(body)->AppliedForce = force;
		return true;
	}

	bool SetAppliedTorque(ecs::Store &store, ecs::Entity body, const core::Vector3 &torque) {
		if (!Finite(torque) || !CanApplyLoad(store, body) ||
			(torque != core::Vector3::Zero && !Wake(store, body))) {
			return false;
		}
		store.GetMutableImmediate<scene::RigidBody>(body)->AppliedTorque = torque;
		return true;
	}

	namespace {
		// Moving bodies to a worker while their loads and damping are applied.
		constexpr size_t LOAD_GRAIN = 512;

		bool Loaded(const scene::RigidBody &body) {
			return body.AppliedForce != core::Vector3::Zero || body.AppliedTorque != core::Vector3::Zero;
		}

		// The sleepers of `scope` whose load may have come or who may have just
		// fallen asleep under one. A load is an instruction to keep simulating, so
		// a body with one is awake unless something happened to it, and only those
		// rows are looked at. Every sleeper, when the world cannot say what
		// changed.
		void LoadedSleepers(ecs::Store &store, const PhysicsScope &scope, std::vector<ecs::Entity> &loaded) {
			loaded.clear();
			const auto look = [&](ecs::Entity entity, const scene::RigidBody &body) {
				if (body.Kind == scene::BodyKind::Dynamic && Loaded(body)) loaded.push_back(entity);
			};
			static const core::Name reader("physics.loads");
			const std::array subjects{
				ecs::Components::Of<scene::RigidBody>(),
				ecs::Components::Of<scene::Motion>(),
				ecs::Components::Of<scene::Collider>(),
				ecs::Components::Of<scene::Simulated>(),
				ecs::Components::Of<scene::OutsideWorld>(),
				ecs::Components::Of<scene::PhysicsRootMember>(),
			};
			static thread_local std::vector<ecs::Entity> changed;
			if (scope.Primary && store.Observed<scene::RigidBody>() &&
				ecs::TakeMembership(
					store, reader, subjects, changed, std::span(subjects).first(1), subjects[1]
				)) {
				store.EachChanged<const scene::RigidBody>([&](ecs::Entity entity, const scene::RigidBody &) {
					changed.push_back(entity);
				});
				ChargePhysicsWork(scope, PhysicsWorkStage::Integration, changed.size());
				for (const ecs::Entity entity : changed) {
					if (!store.Alive(entity) || store.Has<scene::Motion>(entity) ||
						!store.Has<scene::Simulated>(entity) || !store.Has<scene::Collider>(entity) ||
						!InScope(store, entity, scope))
						continue;
					if (const auto *body = store.Get<scene::RigidBody>(entity)) look(entity, *body);
				}
			} else {
				store.Query<const scene::Collider, const scene::RigidBody>()
					.With<scene::Simulated>()
					.Without<scene::Motion>()
					.Each([&](ecs::Entity entity, const scene::Collider &, const scene::RigidBody &body) {
						if (InScope(store, entity, scope)) look(entity, body);
					});
			}
			// By entity, so the order does not say which way they were found.
			std::ranges::sort(loaded, {}, &ecs::Entity::Id);
			loaded.erase(std::unique(loaded.begin(), loaded.end()), loaded.end());
		}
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
		static thread_local std::vector<ecs::Entity> loadedSleepers;
		LoadedSleepers(store, scope, loadedSleepers);
		for (const ecs::Entity entity : loadedSleepers) {
			world->Wake(entity);
			store.Set<scene::Motion>(entity, scene::Motion{});
		}
		const PhysicsWorkBudget *budget = scope.Budget;
		const scene::ColliderShapes shapes(store);
		// Each row writes its own motion, so rows run on workers. The few that are
		// loaded are noted, because waking one is the owner's to do.
		static thread_local std::vector<ecs::Entity> ownerLoaded;
		std::vector<ecs::Entity> &loaded = ownerLoaded;
		loaded.clear();
		std::mutex loadedGuard;
		const ecs::Store &reader = store;
		Scoped(
			store
				.Query<scene::Motion, const scene::Transform, const scene::Collider, const scene::RigidBody>()
				.With<scene::Simulated>(),
			scope
		)
			.EachParallel(
				[&reader, &scope, &loaded, &loadedGuard, delta, budget, &shapes](
					ecs::Entity entity,
					scene::Motion &motion,
					const scene::Transform &transform,
					const scene::Collider &collider,
					const scene::RigidBody &body
				) {
					if (body.Kind != scene::BodyKind::Dynamic || !InScopeRow(reader, entity, scope)) return;
					if (Loaded(body)) {
						const std::lock_guard lock(loadedGuard);
						loaded.push_back(entity);
					}
					// A parked body takes its load on the tick it is simulated.
					if (PhysicsBodyParked(budget, entity)) return;
					// Drag, exponential so the speed lost over a second does not
					// depend on how many steps the second was cut into.
					if (body.LinearDamping > 0.0f) {
						motion.Linear = motion.Linear * std::exp(-body.LinearDamping * delta);
					}
					if (body.AngularDamping > 0.0f) {
						motion.Angular = motion.Angular * std::exp(-body.AngularDamping * delta);
					}
					const float mass = scene::MassOf(
						collider, body, reader.Get<scene::PhysicsProperties>(entity), shapes, entity
					);
					if (!(mass > 0.0f) || !std::isfinite(mass)) {
						return;
					}
					motion.Linear = motion.Linear + body.AppliedForce * (delta / mass);
					motion.Angular =
						motion.Angular +
						SpinFrom(transform.Frame, collider, mass, shapes, entity, body.AppliedTorque * delta);
				},
				LOAD_GRAIN
			);
		std::sort(loaded.begin(), loaded.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });
		for (const ecs::Entity entity : loaded)
			world->Wake(entity);
	}
}
