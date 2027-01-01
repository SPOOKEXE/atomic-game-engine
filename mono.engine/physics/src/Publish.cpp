#include "Assemblies.hpp"
#include "ContactEvents.hpp"
#include "ObservationInternal.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "RootScope.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Contacts.hpp>
#include <engine/physics/Integrate.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>

#include <glm/gtc/quaternion.hpp>

#include <cstddef>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

namespace engine::physics {

	namespace {
		// Where the step puts a body, given where it was integrated to at `spent`
		// radians per second. The turn is undone and made again at the rate the
		// solve settled on: two turns one after the other end somewhere else, and
		// a fast joint would open by the difference.
		core::CFrame Corrected(
			const core::CFrame &frame, const SolverBody &body, const core::Vector3 &spent, float seconds
		) {
			const core::Vector3 centre = body.Centre + body.CorrectionLinear * seconds;
			if (body.CorrectionAngular == core::Vector3::Zero)
				return core::CFrame{frame.Position + body.CorrectionLinear * seconds, frame.Rotation()};
			const auto turn = [seconds](const core::Vector3 &angular) {
				const core::Vector3 half = angular * (0.5f * seconds);
				return glm::normalize(glm::quat(1.0f, half.X, half.Y, half.Z));
			};
			const glm::quat change = turn(spent + body.CorrectionAngular) * glm::conjugate(turn(spent));
			const core::Vector3 lever = frame.Position - body.Centre;
			const glm::vec3 turned = change * glm::vec3(lever.X, lever.Y, lever.Z);
			return core::CFrame{
				centre + core::Vector3{turned.x, turned.y, turned.z},
				glm::normalize(change * frame.Rotation())
			};
		}

		// The velocity a step leaves a body with, which stands at `frame` now.
		scene::Motion Settled(const SolverBody &body, const core::CFrame &frame, float seconds) {
			scene::Motion motion{body.LinearVelocity, body.AngularVelocity};
			if (body.Assembly) {
				// Motion is kept at the root's own origin.
				const core::Vector3 centre = body.Centre + body.CorrectionLinear * seconds;
				motion.Linear = motion.Linear + motion.Angular.Cross(frame.Position - centre);
			}
			return motion;
		}

		// Rows per worker for the correction write. A hash lookup per row puts
		// the crossover far below the three-add figure `Store::EachParallel`
		// quotes.
		constexpr size_t PUBLISH_TRANSFORM_GRAIN = 2048;
	}

	void Publish(ecs::Store &store) {
		Publish(store, PrimaryScope(store));
	}

	void Publish(ecs::Store &store, const PhysicsScope &scope) {
		ChargePhysicsWork(scope, PhysicsWorkStage::Solver, 0);
		ENGINE_PROFILE_CAT("physics.publish", core::ProfileCategory::Physics);
		StageRecord observed(store, scope, PhysicsObservationBoundary::Publish);

		PhysicsWorld *world = scope.World;
		if (world == nullptr) {
			return;
		}

		ReleaseRestingTouches(store, scope);
		// Reserve publication before any transform, sleep or event mutation,
		// including retirement of contacts absent from this step's manifolds.
		ChargePhysicsWork(scope, PhysicsWorkStage::Solver, PipelineInternals::TouchingLast(*world).size());
		ChargePhysicsWork(scope, PhysicsWorkStage::Solver, world->Manifolds().size());
		ChargePhysicsWork(scope, PhysicsWorkStage::Solver, store.Query<const scene::Motion>().Count());
		ChargePhysicsWork(scope, PhysicsWorkStage::Solver, PipelineInternals::Bodies(*world).size());
		ChargePhysicsWork(
			scope, PhysicsWorkStage::Welds, PipelineInternals::Solver(*world).Assemblies.Members.size()
		);

		// --- overlaps --------------------------------------------------------
		//
		// The correction velocity, added to the transforms and then dropped.
		// This is the one place physics moves something outside
		// `IntegrateMotion`, and it moves positions only - see
		// `SolverBody::CorrectionLinear`, which is why there is no quaternion
		// step here to keep in agreement with the integrator's.
		//
		// **Written through the reference a query hands out, and never
		// through `Store::Set`.** A write through `Set` stamps the row, and
		// `SyncBroadphase` reads those stamps to decide whether *static*
		// geometry moved - a stamp left on a body that later falls asleep, and
		// therefore has no `Motion` to exclude it, rebuilds the static index
		// every tick forever. `Store::Each` documents a write through the
		// reference as a direct memory write, which is exactly what is wanted.
		const float delta = PhysicsStepSeconds(store);
		const std::span<const SolverBody> bodies = world->Bodies();
		const std::span<const ecs::Entity> owners = PipelineInternals::BodyOwners(*world);
		const OwnerIndex &bodyIndex = PipelineInternals::Solver(*world).BodyIndex;
		// By row and by body, whether the velocity was written beside the transform.
		static thread_local std::vector<uint8_t> ownerSettled, ownerPlaced;
		std::vector<uint8_t> &settled = ownerSettled, &placed = ownerPlaced;
		settled.clear();
		placed.assign(bodies.size(), 0);
		{
			ENGINE_PROFILE_CAT("physics.publish-transform", core::ProfileCategory::Physics);
			if (!bodies.empty() && delta > 0.0f) {
				// Each row reads the solver's arrays and writes only its own
				// components, so rows run on workers.
				// Rows of another root are not in this world's body index.
				auto rows = store.Query<scene::Transform, scene::Motion>();
				if (scope.Primary)
					rows.Without<scene::OutsideWorld>();
				else
					rows.With<scene::PhysicsRootMember>();
				// The marks need a walk of the same rows, which there is for the world alone.
				const bool settles = scope.Primary;
				if (settles) settled.resize(rows.Count());
				rows.EachBatchEntitiesParallel(
					[&](size_t first,
						size_t count,
						const ecs::Entity *entities,
						scene::Transform *transforms,
						scene::Motion *motions) {
						for (size_t row = 0; row < count; row++) {
							if (settles) settled[first + row] = 0;
							const uint32_t at = bodyIndex.Find(owners, entities[row]);
							if (at >= bodies.size() || !bodies[at].Movable) continue;
							const SolverBody &body = bodies[at];
							core::CFrame &frame = transforms[row].Frame;
							frame = Corrected(frame, body, motions[row].Angular, delta);
							if (!settles || body.Asleep) continue;
							motions[row] = Settled(body, frame, delta);
							settled[first + row] = 1;
							placed[at] = 1;
						}
					},
					PUBLISH_TRANSFORM_GRAIN
				);
			}
		}

		// --- velocities ------------------------------------------------------
		//
		// The only writes the pipeline makes to a component after
		// `SyncBroadphase`, and they are all here rather than spread through
		// the solver's iteration. Eight sweeps writing through `Store::Set`
		// would be eight sparse-set lookups per body per contact for a value
		// only the last one is true.
		{
			ENGINE_PROFILE_CAT("physics.publish-velocity", core::ProfileCategory::Physics);
			// The marks of what the workers wrote, while its rows stand where they stood.
			if (!settled.empty()) {
				size_t next = 0;
				store.MarkChangedWhere<scene::Motion, scene::Transform, scene::OutsideWorld>(
					[&](ecs::Entity) { return settled[next++] != 0; }
				);
			}
			for (size_t at = 0; at < bodies.size(); at++) {
				if (placed[at] != 0) continue;
				const SolverBody &body = bodies[at];
				if (body.Asleep) {
					// **The archetype move.** Losing `scene::Motion` takes the row
					// out of `IntegrateMotion`'s query and out of the dynamic half
					// of the broad phase - the query never visits it, which a tag
					// could not deliver without a "without this component" query
					// term the ECS does not have.
					if (store.Has<scene::Motion>(body.Owner)) {
						store.Remove<scene::Motion>(body.Owner);
					}
					continue;
				}

				// A kinematic body and a piece of static geometry are both in the
				// body array - they take part in every contact - and neither has a
				// velocity the solver is allowed to have changed. Writing one back
				// would overwrite whatever moves the platform.
				if (!body.Movable) {
					continue;
				}

				// `Set` rather than `GetMutable`, because a body that has just
				// woken has no `scene::Motion` at all and this is the write that
				// gives it one back.
				const scene::Transform *transform = store.Get<scene::Transform>(body.Owner);
				store.Set<scene::Motion>(
					body.Owner, Settled(body, transform == nullptr ? core::CFrame{} : transform->Frame, delta)
				);
			}
			PlaceAssemblies(store, scope, true);
		}

		// --- what moved ------------------------------------------------------
		//
		// **The transform, which nothing was claiming.** `IntegrateMotion` moves
		// it through `EachParallel` and says in as many words that it will not
		// mark it - a parallel body may not write a shared bitset, and
		// `MarkAllChanged` would cover the anchored rows and rebuild the static
		// index every tick for ever. It leaves the claim to "a consumer that
		// needs a replication delta out of an integrated world", and for three
		// versions there was no such consumer, so a physics-driven body was
		// invisible to `replication`: a character walked on the server and stood
		// still on every client.
		//
		// **Every row with a `Motion`, and not the solver's body array**, which
		// is the correction. `PhysicsWorld::Bodies` holds only the bodies a
		// manifold names - a body nothing touches has no constraint to solve -
		// so marking from that loop marks exactly the bodies that are *resting
		// on something* and misses every body in the air. A character standing
		// on a floor replicated; the moment it jumped it was in contact with
		// nothing, its transform stopped being marked, and every client watched
		// it hang motionless at the height it left the ground while the server
		// sailed it through a full arc. Falling scenery had the same bug and
		// nothing was watching for it.
		//
		// The right set is the one `IntegrateMotion` moved, which is among the rows
		// carrying a `Motion` - awake, dynamic, and therefore integrated. A
		// sleeping body has had its `Motion` taken away by the loop above, so it
		// is excluded by construction rather than by a second test, and
		// `SyncBroadphase`'s inner gate - "was a changed row one without a
		// `Motion`" - still answers no for every row this touches.
		{
			ENGINE_PROFILE_CAT("physics.publish-structural", core::ProfileCategory::Physics);
			// A body that stands where the tick found it did not move: a crowd that waits
			// would else be news to every reader in each tick. The frame it is compared with
			// is captured before anything moves, and who writes both claims the row itself.
			const auto moved = [&store](ecs::Entity entity, const scene::Transform &transform) {
				const auto *previous = store.Get<scene::PreviousTransform>(entity);
				return previous == nullptr ||
					   std::memcmp(&previous->Frame, &transform.Frame, sizeof(transform.Frame)) != 0;
			};
			if (scope.Primary) {
				// Told on workers, marked here: only the owner may write the marks. Both
				// walks visit the same rows in table order, so a row is found by its place.
				static thread_local std::vector<uint8_t> ownerNews;
				std::vector<uint8_t> &news = ownerNews;
				auto rows =
					store.Query<const scene::Transform, const scene::Motion>().Without<scene::OutsideWorld>();
				news.resize(rows.Count());
				// A parked body was not integrated, so its transform did not move.
				const PhysicsWorkBudget *window = scope.Budget;
				rows.EachBatchEntitiesParallel(
					[&](size_t first,
						size_t count,
						const ecs::Entity *entities,
						const scene::Transform *transforms,
						const scene::Motion *) {
						for (size_t row = 0; row < count; row++)
							news[first + row] = !PhysicsBodyParked(window, entities[row]) &&
														moved(entities[row], transforms[row])
													? 1
													: 0;
					},
					PUBLISH_TRANSFORM_GRAIN
				);
				size_t next = 0;
				store.MarkChangedWhere<scene::Transform, scene::Motion, scene::OutsideWorld>(
					[&](ecs::Entity) { return news[next++] != 0; }
				);
			} else {
				// A ViewportFrame's contents are never `Unpresented`, so the
				// exclusion drops nothing; the root is checked per row.
				store.MarkChangedWhere<scene::Transform, scene::PhysicsRootMember, scene::Unpresented>(
					[&](ecs::Entity entity) {
						return store.Has<scene::Motion>(entity) && InScopeRow(store, entity, scope) &&
							   moved(entity, *store.Get<scene::Transform>(entity));
					}
				);
			}
		}

		PublishContactEvents(store, scope);
		world->ReleaseSpare();
	}
}
