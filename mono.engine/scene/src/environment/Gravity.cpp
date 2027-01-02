#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/environment/BodyRate.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/GravityController.hpp>
#include <engine/scene/environment/TimeVolume.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>

namespace engine::scene {
	namespace {
		// Rows a worker takes at a time on a round body. A row costs about 15 ns there, and
		// waking a worker some microseconds.
		constexpr size_t ROUND_GRAIN = 1024;

		const ParkedMotion *ParkedOf(const ecs::Store &store) {
			const ParkedMotion *parked = store.Resource<ParkedMotion>();
			return parked != nullptr && parked->Any ? parked : nullptr;
		}

		// The weight of `delta` seconds where the pull depends on the place.
		void WeighRound(ecs::Store &store, const WorldGravity &world, float delta) {
			const ParkedMotion *parked = ParkedOf(store);
			const auto weigh =
				[&world,
				 parked,
				 delta](ecs::Entity entity, Motion &motion, const RigidBody &body, const Transform &placed) {
					if (body.Kind != BodyKind::Dynamic || (parked != nullptr && parked->Parks(entity)))
						return;
					motion.Linear = motion.Linear + world.At(placed.Frame.Position) * delta;
				};
			store.Query<Motion, const RigidBody, const Transform>()
				.With<Simulated>()
				.Without<OutsideWorld, Suspended, OwnGravity, BodyRate>()
				.EachParallel(weigh, ROUND_GRAIN);
		}

		// The weight of what has a rate of its own, on flat and on round ground. Its own second
		// is `rate` of the world's, and what it gains in it is seen at `rate` of its speed.
		void WeighRated(ecs::Store &store, const WorldGravity &world, float delta) {
			const ParkedMotion *parked = ParkedOf(store);
			store.Query<Motion, const BodyRate, const RigidBody, const Transform>()
				.With<Simulated>()
				.Without<OutsideWorld, Suspended, OwnGravity>()
				.EachParallel(
					[&world, parked, delta](
						ecs::Entity entity,
						Motion &motion,
						const BodyRate &rate,
						const RigidBody &body,
						const Transform &placed
					) {
						if (body.Kind != BodyKind::Dynamic || rate.Held() ||
							(parked != nullptr && parked->Parks(entity)))
							return;
						motion.Linear =
							motion.Linear + world.At(placed.Frame.Position) * (delta * rate.Rate * rate.Rate);
					},
					ROUND_GRAIN
				);
		}

		// The weight of what a `GravityController` reaches. Few rows, in any world.
		void WeighOwn(ecs::Store &store, const WorldGravity &world, float delta) {
			const ParkedMotion *parked = ParkedOf(store);
			store.Query<Motion, OwnGravity, const RigidBody, const Transform>()
				.With<Simulated>()
				.Without<OutsideWorld, Suspended>()
				.Each([&](ecs::Entity entity,
						  Motion &motion,
						  OwnGravity &own,
						  const RigidBody &body,
						  const Transform &placed) {
					if (body.Kind != BodyKind::Dynamic || (parked != nullptr && parked->Parks(entity)))
						return;
					own.Pull = WeightOf(store, world, entity, placed.Frame.Position).Pull;
					const float rate = BodyRateOf(store, entity);
					motion.Linear = motion.Linear + own.Pull * (delta * rate * rate);
				});
		}

		// Gives every body physics moves this tick the weight of `delta` seconds.
		void Weigh(ecs::Store &store, float delta) {
			const WorldGravity pulls = WorldGravityOf(store);
			const bool own = store.Query<const OwnGravity>().Count() != 0;
			if (own) WeighOwn(store, pulls, delta);
			if (pulls.Round()) WeighRound(store, pulls, delta);
			if (AnyBodyRate(store)) WeighRated(store, pulls, delta);
			const Gravity *gravity = store.Resource<Gravity>();
			if (gravity == nullptr) {
				return;
			}

			// **Read once, outside the walk.** A resource lookup per row is a
			// hash per body per tick to fetch three floats that cannot change
			// while the walk runs.
			const core::Vector3 acceleration = gravity->Acceleration;
			const ParkedMotion *parked = ParkedOf(store);

			// **`Simulated` is named even though `Motion` already implies it**,
			// because it no longer follows from `RigidBody`: every part carries
			// one of those now, so the term that means "the world may move this"
			// has to be written down. A static part has no `Motion` either, so
			// the set is the same one - and saying so keeps it the same one the
			// day something hands a `Motion` to a row that should not have had
			// it.
			//
			// A positive term since v0.18, where it was a `Without` before. The
			// ECS matches archetypes on the terms a query names, so this costs
			// nothing where the exclusion cost a test per table per plan.
			//
			// `With` rather than naming it in the `Query<>` row, because it is a
			// tag: there is nothing to hand the callback, and a parameter for an
			// empty struct would be a parameter every reader has to look up.
			// Never a body in storage or in a resting cell: neither is
			// integrated, so velocity added here would only pile up until
			// it set off with all of it.
			const auto weigh = [=](ecs::Entity, Motion &motion, const RigidBody &body) {
				// Dynamic only. A static or kinematic body is moved by
				// whatever owns it, and accelerating it here would fight
				// that owner rather than adding weight to it.
				if (body.Kind != BodyKind::Dynamic) {
					return;
				}
				motion.Linear = motion.Linear + acceleration * delta;
			};
			if (!pulls.Round()) {
				// Each body is weighed by itself, so many of them are shared out.
				auto world = store.Query<Motion, const RigidBody>()
								 .With<Simulated>()
								 .Without<OutsideWorld, Suspended, BodyRate>();
				if (own) (void)world.Without<OwnGravity>();
				if (parked == nullptr) {
					world.EachParallel(weigh);
				} else {
					// A parked body takes its weight on the tick it is simulated.
					world.EachParallel([&](ecs::Entity entity, Motion &motion, const RigidBody &body) {
						if (!parked->Parks(entity)) weigh(entity, motion, body);
					});
				}
			}
			// Bodies in a physics-enabled ViewportFrame fall under the same
			// gravity in their own physics world. The world's gravity is
			// read-only configuration every root shares. A frame inside
			// Workspace has its bodies in the walk above already.
			store.Query<Motion, const RigidBody>().With<Simulated, PhysicsRootMember, OutsideWorld>().Each(
				weigh
			);
		}
	}

	WorldGravity WorldGravityOf(const ecs::Store &store) {
		const Gravity *gravity = store.Resource<Gravity>();
		return {gravity == nullptr ? core::Vector3{} : gravity->Acceleration, LocalPlanetsOf(store)};
	}

	void RegisterGravitySystem(ecs::Scheduler &scheduler) {
		// Before anything moves: weight is the first to ask how fast time runs.
		scheduler.Add(
			"scene.time-field",
			ecs::Phase::PreSimulation,
			SyncTimeField,
			ecs::SystemOrder{{"scene.gravity"}, {}, {"character.tier", "character.step"}, {}}
		);
		scheduler.SetCategory("scene.time-field", core::ProfileCategory::Physics);
		// Before anybody asks what pulls a character.
		scheduler.Add(
			"scene.gravity-controllers",
			ecs::Phase::PreSimulation,
			SyncGravityControllers,
			ecs::SystemOrder{{"scene.gravity"}, {}, {"character.tier", "character.step"}, {}}
		);
		scheduler.SetCategory("scene.gravity-controllers", core::ProfileCategory::Physics);
		scheduler.Add(
			"scene.gravity",
			ecs::Phase::PreSimulation,
			[](ecs::Store &store) {
				if (!store.HasResource<ParkedMotion>()) store.SetResource(ParkedMotion{});
				store.ResourceMutable<ParkedMotion>()->WeighedTick = store.Time().Tick;
				Weigh(store, store.Time().Delta);
			},
			ecs::SystemOrder{{}, {}, {}, {"character.step", "physics.editable-mesh"}}
		);
		scheduler.SetCategory("scene.gravity", core::ProfileCategory::Physics);
	}

	void TakeBackWeight(ecs::Store &store) {
		auto *parked = store.ResourceMutable<ParkedMotion>();
		if (parked == nullptr || parked->WeighedTick != store.Time().Tick) return;
		parked->WeighedTick = UINT64_MAX;
		Weigh(store, -store.Time().Delta);
	}

	void PrepareGravity(ecs::Store &store) {
		// **Not overwritten**, so a host may call this on every world it opens
		// without undoing what a game file authored. The default is what a world
		// gets for saying nothing, which is the only thing a default should be.
		if (!store.HasResource<Gravity>()) {
			store.SetResource(Gravity{});
		}
	}
}
