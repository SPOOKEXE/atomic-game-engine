#include "ImpulseCacheCursor.hpp"
#include "Inertia.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "RootScope.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Contacts.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/SurfaceTable.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::physics {

	namespace {
		// Bodies per worker when loading bodies the archetype walk missed.
		constexpr size_t BODY_LOAD_GRAIN = 1024;
		// Manifolds per worker while their two bodies are located.
		constexpr size_t LOCATE_GRAIN = 256;

		// A pair-sorted read over the public touching manifolds and the private
		// speculative ones. The order vector is four words per pair rather than a
		// second copy of every four-point manifold.
		struct SolverManifoldView {
			const std::vector<ContactManifold> &Touching;
			const std::vector<ContactManifold> &Predicted;
			const std::vector<SolverManifoldIndex> &Order;

			size_t size() const {
				return Order.empty() ? Touching.size() : Order.size();
			}

			// Whether a manifold predicts a touch rather than being one.
			bool Speculative(size_t index) const {
				return !Order.empty() && Order[index].Speculative;
			}

			const ContactManifold &operator[](size_t index) const {
				if (Order.empty()) {
					return Touching[index];
				}
				const SolverManifoldIndex entry = Order[index];
				return entry.Speculative ? Predicted[entry.Index] : Touching[entry.Index];
			}
		};

		// An entity id has a fixed width, so ordering the compact solver bodies
		// takes at most six stable passes instead of comparison-sorting every
		// contact's two owners. A digit shared by every owner is an identity
		// pass, including generation bits. Eleven-bit buckets fit in L1.
		constexpr size_t OWNER_RADIX_BITS = 11;
		constexpr size_t OWNER_RADIX_BUCKETS = size_t{1} << OWNER_RADIX_BITS;
		constexpr size_t OWNER_RADIX_PASSES =
			(sizeof(uint64_t) * 8 + OWNER_RADIX_BITS - 1) / OWNER_RADIX_BITS;

		void SortOwners(std::vector<ecs::Entity> &owners, std::vector<ecs::Entity> &scratch) {
			if (owners.size() < 2) {
				return;
			}

			uint64_t varyingBits = 0;
			const uint64_t firstId = owners.front().Id;
			for (ecs::Entity owner : owners) {
				varyingBits |= owner.Id ^ firstId;
			}

			scratch.resize(owners.size());
			for (size_t pass = 0; pass < OWNER_RADIX_PASSES; pass++) {
				const size_t shift = pass * OWNER_RADIX_BITS;
				if (((varyingBits >> shift) & (OWNER_RADIX_BUCKETS - 1)) == 0) {
					continue;
				}
				std::array<size_t, OWNER_RADIX_BUCKETS> offsets{};
				for (ecs::Entity owner : owners) {
					const size_t bucket =
						static_cast<size_t>((owner.Id >> shift) & (OWNER_RADIX_BUCKETS - 1));
					offsets[bucket]++;
				}

				size_t next = 0;
				for (size_t &offset : offsets) {
					const size_t count = offset;
					offset = next;
					next += count;
				}

				for (ecs::Entity owner : owners) {
					const size_t bucket =
						static_cast<size_t>((owner.Id >> shift) & (OWNER_RADIX_BUCKETS - 1));
					scratch[offsets[bucket]++] = owner;
				}
				owners.swap(scratch);
			}
		}

		// Last tick's impulse for the contact nearest `position` in the current
		// pair's run, if one lies within `WARM_START_MATCH_DISTANCE` and no
		// earlier point of this manifold has claimed it.
		//
		// **Matched by place, not by `ContactPoint::Feature`.** The face clip
		// numbers its points in the order it emits them, and that order moves
		// whenever a resting box tilts by a fraction of a degree or its manifold
		// gains or loses a corner: a sixteen-box column lost the warm start on a
		// sixth of its points every tick, and a stack that restarts its
		// impulses from zero sags and rocks. The nearest unclaimed point is the
		// same physical contact; ties keep the earlier cache entry, so the
		// choice is a function of the cache order alone.
		//
		// @param claimed Bit per run entry, set when a point takes it.
		const ContactImpulse *MatchImpulse(
			std::span<const ContactImpulse> cache, const core::Vector3 &position, uint32_t &claimed
		) {
			size_t best = cache.size();
			float bestDistance = WARM_START_MATCH_DISTANCE * WARM_START_MATCH_DISTANCE;
			const size_t considered = std::min<size_t>(cache.size(), 32);
			for (size_t at = 0; at < considered; at++) {
				if ((claimed >> at) & 1u) {
					continue;
				}
				const float distance = (cache[at].Position - position).MagnitudeSquared();
				if (distance <= bestDistance && (best == cache.size() || distance < bestDistance)) {
					best = at;
					bestDistance = distance;
				}
			}
			if (best == cache.size()) {
				return nullptr;
			}
			claimed |= 1u << best;
			return &cache[best];
		}

		float FindSpeculativeClosingSpeed(std::span<const ContactImpulse> cache) {
			float speed = 0.0f;
			for (const ContactImpulse &impulse : cache) {
				speed = std::max(speed, impulse.SpeculativeClosingSpeed);
			}
			return speed;
		}

		// A world tensor from principal moments and the axes they are about.
		void WorldInertia(const core::Vector3 &inverse, const core::CFrame &frame, float (&out)[6]) {
			const core::Vector3 axes[3] = {
				frame.RightVector(),
				frame.UpVector(),
				frame.VectorToWorldSpace(core::Vector3::ZAxis),
			};
			const float moments[3] = {1.0f / inverse.X, 1.0f / inverse.Y, 1.0f / inverse.Z};
			for (float &entry : out)
				entry = 0.0f;
			for (size_t axis = 0; axis < 3; axis++) {
				const core::Vector3 &a = axes[axis];
				const float m = moments[axis];
				out[0] += m * a.X * a.X;
				out[1] += m * a.Y * a.Y;
				out[2] += m * a.Z * a.Z;
				out[3] += m * a.X * a.Y;
				out[4] += m * a.X * a.Z;
				out[5] += m * a.Y * a.Z;
			}
		}

		// Loads the physics facts shared by the compact body's normal archetype
		// walk and the uncommon fallback. Custom entities may omit BasePart
		// columns, so absence remains a supported input rather than a shortcut.
		void LoadBody(
			SolverBody &body,
			const scene::Transform *transform,
			const scene::Motion *motion,
			const scene::Collider *collider,
			const scene::RigidBody *rigid,
			const scene::Surface *surface,
			const scene::PhysicsProperties *physical,
			bool simulated,
			const scene::SurfaceTable *surfaces
		) {
			const core::CFrame frame = transform == nullptr ? core::CFrame{} : transform->Frame;
			body.Centre = frame.Position;
			if (motion != nullptr) {
				body.LinearVelocity = motion->Linear;
				body.AngularVelocity = motion->Angular;
			}

			scene::SurfaceProperties properties;
			if (surfaces != nullptr && surface != nullptr) {
				const scene::SurfaceProperties *row = surfaces->Find(surface->Material);
				if (row != nullptr) {
					properties = *row;
				}
			}
			body.Friction = properties.Friction;
			body.Restitution = properties.Restitution;
			if (physical != nullptr && physical->Custom) {
				body.Friction = physical->Friction;
				body.Restitution = physical->Elasticity;
			}

			// **Whether the world may move it is `scene::Simulated`**, and not
			// whether it has a `RigidBody`: every part carries one, an anchored
			// floor included. A sleeping body is still simulated - it has no
			// `Motion`, but it has a real mass and the wake pass needs it
			// recognised as a body.
			if (!simulated || rigid == nullptr || collider == nullptr ||
				rigid->Kind != scene::BodyKind::Dynamic) {
				return;
			}
			// `scene::MassOf` and not `rigid->Mass`: a part with custom
			// properties weighs its density times its volume, and the properties
			// panel shows that same number.
			const float mass = scene::MassOf(*collider, *rigid, physical);
			if (!(mass > 0.0f) || !std::isfinite(mass)) {
				return;
			}
			body.Movable = true;
			body.Mass = mass;
			const core::Vector3 inverse = InverseInertiaOf(*collider, mass);
			body.Turns = inverse.X > 0.0f && inverse.Y > 0.0f && inverse.Z > 0.0f;
			if (body.Turns) WorldInertia(inverse, frame, body.Inertia);
		}

		// Builds one contact constraint from its manifold.
		void PrepareContact(
			const ContactManifold &manifold,
			bool speculative,
			const SolverBody &a,
			const SolverBody &b,
			bool stoppedA,
			bool stoppedB,
			std::span<const ContactImpulse> cached,
			float impulseScale,
			float delta,
			ContactBlock &c
		) {
			c.Points = manifold.PointCount;
			c.Normal = manifold.Normal;
			ContactTangentBasis(manifold.Normal, c.Tangent[0], c.Tangent[1]);
			const float friction = std::sqrt(std::max(a.Friction * b.Friction, 0.0f));
			c.StaticFriction = friction;
			c.DynamicFriction = friction;
			const float restitution = std::max(a.Restitution, b.Restitution);
			c.Mass = !a.Movable ? b.Mass : (!b.Movable ? a.Mass : a.Mass * b.Mass / (a.Mass + b.Mass));
			const float rate = 1.0f / delta;
			const float earlier = FindSpeculativeClosingSpeed(cached);
			uint32_t claimed = 0;
			for (size_t i = 0; i < c.Points; i++) {
				const ContactPoint &point = manifold.Points[i];
				const core::Vector3 ra = point.Position - a.Centre, rb = point.Position - b.Centre;
				c.LeverA[0][i] = ra.X;
				c.LeverA[1][i] = ra.Y;
				c.LeverA[2][i] = ra.Z;
				c.LeverB[0][i] = rb.X;
				c.LeverB[1][i] = rb.Y;
				c.LeverB[2][i] = rb.Z;
				const core::Vector3 va = a.LinearVelocity + a.AngularVelocity.Cross(ra);
				const core::Vector3 vb = b.LinearVelocity + b.AngularVelocity.Cross(rb);
				// The part of the motion already spent on reaching this pose. A
				// body the sweep stopped has none: its pose is the impact.
				const float lead =
					((stoppedB ? core::Vector3{} : vb) - (stoppedA ? core::Vector3{} : va)).Dot(c.Normal);
				c.Lead[i] = (vb - va).Dot(c.Normal);
				const float gap = point.Separation > 0.0f ? point.Separation : -point.Penetration;
				// Overlap from before this step is held, not undone: undoing it
				// here would leave the bodies with that speed.
				const float held = std::min(gap - lead * delta + PENETRATION_SLOP, 0.0f);
				c.NormalBias[i] = (gap + PENETRATION_SLOP - held) * rate - lead;
				c.Recover[i] = std::min(-held * POSITION_CORRECTION * rate, MAXIMUM_CORRECTION_SPEED);
				if (speculative) continue;
				const float closing = std::max((va - vb).Dot(c.Normal), earlier);
				if (closing > BOUNCE_THRESHOLD && gap <= 0.0f && restitution > 0.0f)
					c.NormalBias[i] = std::min(c.NormalBias[i], -restitution * closing);
				if (const ContactImpulse *last = MatchImpulse(cached, point.Position, claimed)) {
					c.NormalImpulse[i] = last->Normal * impulseScale;
					c.TangentImpulse[0][i] = last->Tangent[0] * impulseScale;
					c.TangentImpulse[1][i] = last->Tangent[1] * impulseScale;
				}
			}
			if (speculative) {
				// It predicts a touch, it is not one: nothing to slide on yet.
				c.StaticFriction = 0.0f;
				c.DynamicFriction = 0.0f;
			}
		}

		void Report(const SolverCounters &counters, const PhysicsWorld &world) {
			core::Metrics::SetGauge("physics.solve.islands", static_cast<double>(counters.Islands));
			core::Metrics::SetGauge(
				"physics.solve.island-bodies.max", static_cast<double>(counters.LargestIslandBodies)
			);
			core::Metrics::SetGauge("physics.solve.contact-rows", static_cast<double>(counters.ContactRows));
			core::Metrics::SetGauge("physics.solve.joint-rows", static_cast<double>(counters.JointRows));
			core::Metrics::SetGauge(
				"physics.solve.serial-constraints", static_cast<double>(counters.SerialConstraints)
			);
			core::Metrics::SetGauge("physics.solve.waves", static_cast<double>(counters.Waves));
			core::Metrics::SetGauge("physics.solve.worker-seconds", counters.WorkerSeconds);
			core::Metrics::SetGauge("physics.solve.join-seconds", counters.JoinSeconds);
			core::Metrics::SetGauge("physics.solve.sleeping", static_cast<double>(world.SleepingBodies()));
		}
	}

	void Solve(ecs::Store &store) {
		Solve(store, PrimaryScope(store));
	}

	void Solve(ecs::Store &store, const PhysicsScope &scope) {
		ChargePhysicsWork(scope, PhysicsWorkStage::Solver, 0);
		ENGINE_PROFILE_CAT("physics.solve", core::ProfileCategory::Physics);

		PhysicsWorld *world = scope.World;
		if (world == nullptr) {
			return;
		}

		// Retired rows still cost work when the new contact set is empty.
		ChargePhysicsWork(scope, PhysicsWorkStage::Solver, PipelineInternals::Bodies(*world).size());
		ChargePhysicsWork(scope, PhysicsWorkStage::Solver, PipelineInternals::Resting(*world).size());
		ChargePhysicsWork(scope, PhysicsWorkStage::Solver, PipelineInternals::ImpulseCache(*world).size());
		const float delta = PhysicsStepSeconds(store);
		const SolverManifoldView manifolds{
			PipelineInternals::Manifolds(*world),
			PipelineInternals::SpeculativeManifolds(*world),
			PipelineInternals::SolverManifoldOrder(*world),
		};
		// Reserve every point and sweep on the owner before parallel kernels.
		for (size_t at = 0; at < manifolds.size(); ++at) {
			ChargePhysicsWork(
				scope,
				PhysicsWorkStage::Solver,
				1 + static_cast<uint64_t>(manifolds[at].PointCount) * (SOLVER_ITERATIONS + 1)
			);
		}
		std::vector<SolverBody> &bodies = PipelineInternals::Bodies(*world);
		RigidSolverState &state = PipelineInternals::Solver(*world);

		// --- gather ----------------------------------------------------------
		//
		// Only the bodies a manifold names. A body nothing touches has no
		// constraint to solve and no velocity for `Publish` to write back, so
		// gathering every dynamic row would be a pass over the world to find
		// the few that are in contact - the shape `CODE_QUALITY.md` names.
		//
		// Sort entity ids rather than full bodies. Consecutive equal endpoints can
		// be omitted before the full-width sort; unique still removes distant repeats.
		std::vector<ecs::Entity> &owners = PipelineInternals::BodyOwners(*world);
		std::unordered_map<uint64_t, size_t> &bodyIndex = PipelineInternals::BodyIndexByOwner(*world);
		{
			ENGINE_PROFILE_CAT("physics.solve-gather", core::ProfileCategory::Physics);
			{
				ENGINE_PROFILE_CAT("physics.solve-gather-owners", core::ProfileCategory::Physics);
				owners.clear();
				owners.reserve(manifolds.size() * 2);
				ecs::Entity previousFirst, previousSecond;
				for (size_t at = 0; at < manifolds.size(); at++) {
					const ContactManifold &manifold = manifolds[at];
					if (at == 0 || manifold.A != previousFirst) owners.push_back(manifold.A);
					if (at == 0 || manifold.B != previousSecond) owners.push_back(manifold.B);
					previousFirst = manifold.A;
					previousSecond = manifold.B;
				}
			}
			{
				ENGINE_PROFILE_CAT("physics.solve-gather-sort", core::ProfileCategory::Physics);
				SortOwners(owners, PipelineInternals::BodyOwnerSortScratch(*world));
				owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
			}

			{
				ENGINE_PROFILE_CAT("physics.solve-gather-index", core::ProfileCategory::Physics);
				// Keep surviving nodes: clear/emplace allocates once per contacted body every step.
				size_t current = 0;
				for (const SolverBody &previous : bodies) {
					while (current < owners.size() && owners[current].Id < previous.Owner.Id) {
						current++;
					}
					if (current == owners.size() || owners[current] != previous.Owner) {
						bodyIndex.erase(previous.Owner.Id);
					}
				}
				const double bucketCapacity =
					static_cast<double>(bodyIndex.bucket_count()) * bodyIndex.max_load_factor();
				if (static_cast<double>(owners.size()) > bucketCapacity) {
					bodyIndex.reserve(owners.size());
				}
				for (size_t index = 0; index < owners.size(); index++) {
					bodyIndex.insert_or_assign(owners[index].Id, index);
				}
			}

			bodies.resize(owners.size());
			for (size_t index = 0; index < owners.size(); index++) {
				bodies[index] = SolverBody{};
				bodies[index].Owner = owners[index];
			}
		}

		// **Every manifold's two body indices, resolved once.** Three later
		// passes want them, so a retained lookup table saves repeatedly searching
		// the sorted body array for the same two known owners.
		// **Dispatched, because the lookups are reads and the answers do not share
		// a slot.** Each manifold owns one result, and the table is complete
		// before workers start reading it.
		std::vector<std::pair<uint32_t, uint32_t>> &located = PipelineInternals::ManifoldBodies(*world);
		located.resize(manifolds.size());
		{
			ENGINE_PROFILE_CAT("physics.solve-locate", core::ProfileCategory::Physics);
			parallel::Jobs::For(
				manifolds.size(),
				LOCATE_GRAIN,
				[&located, &manifolds, &bodyIndex](size_t begin, size_t end) {
					for (size_t at = begin; at < end; at++) {
						located[at] = {
							static_cast<uint32_t>(bodyIndex.at(manifolds[at].A.Id)),
							static_cast<uint32_t>(bodyIndex.at(manifolds[at].B.Id)),
						};
					}
				},
				LOCATE_GRAIN
			);
		}

		// Sorted by entity, which keeps the body array a function of the scene
		// rather than of the order rows happen to sit in their archetypes. The
		// lookup table above answers membership without changing that order.
		// Safe to reach typed, and only because of the guard at the top of this
		// function. `RegisterPhysicsComponents` registers the `scene` types
		// before its own, so a store that got past `PreparedWorldMutable` has
		// `scene.SurfaceTable` registered under its explicit name - and a store
		// that did not never reaches this line. That is the ordering the guard
		// buys, and moving this above it would reintroduce the hazard
		// `WorldResource.hpp` describes with a different type.
		const scene::SurfaceTable *surfaces = store.Resource<scene::SurfaceTable>();

		// **The archetype walk is serial; the fallback is dispatched.** Every
		// access below is a read and the rows are disjoint. At ten thousand
		// bodies a dispatch was measured twice as slow (1375 us serial against
		// 2977 us over twenty-three workers in `engine.physics.bench.solver`):
		// seven sparse-set lookups per body chase the entity directory and
		// twenty-three threads doing that at once thrash the shared cache. The
		// fallback now runs in grains of `BODY_LOAD_GRAIN`, which keeps each
		// worker on a run of neighbouring bodies: StressPhysics (about a hundred
		// thousand bodies) went from 3.36 to 0.70 ms, and Cube, which the
		// archetype walk covers, pays 0.02 ms for the empty dispatch.
		const ecs::Store &reader = store;
		{
			ENGINE_PROFILE_CAT("physics.solve-bodies", core::ProfileCategory::Physics);
			std::vector<uint8_t> &loaded = PipelineInternals::BodyLoaded(*world);
			loaded.assign(bodies.size(), 0);
			{
				ENGINE_PROFILE_CAT("physics.solve-bodies-archetype", core::ProfileCategory::Physics);
				// Parts in storage are never bodies, so they neither count
				// toward the choice of path nor get walked.
				const size_t baseParts = Scoped(
											 store.Query<
												 const scene::Transform,
												 const scene::Collider,
												 const scene::RigidBody,
												 const scene::Surface,
												 const scene::PhysicsProperties>(),
											 scope
				)
											 .Count();
				if (bodies.size() >= (baseParts + 1) / 2) {
					Scoped(
						store.Query<
							const scene::Transform,
							const scene::Collider,
							const scene::RigidBody,
							const scene::Surface,
							const scene::PhysicsProperties>(),
						scope
					)
						.Each([&bodies, &loaded, &bodyIndex, &reader, surfaces](
								  ecs::Entity entity,
								  const scene::Transform &transform,
								  const scene::Collider &collider,
								  const scene::RigidBody &rigid,
								  const scene::Surface &surface,
								  const scene::PhysicsProperties &physical
							  ) {
							const auto found = bodyIndex.find(entity.Id);
							if (found == bodyIndex.end()) {
								return;
							}

							const size_t index = found->second;
							LoadBody(
								bodies[index],
								&transform,
								reader.Get<scene::Motion>(entity),
								&collider,
								&rigid,
								&surface,
								&physical,
								reader.Has<scene::Simulated>(entity),
								surfaces
							);
							loaded[index] = true;
						});
				}
			}

			{
				ENGINE_PROFILE_CAT("physics.solve-bodies-fallback", core::ProfileCategory::Physics);
				parallel::Jobs::For(
					bodies.size(),
					BODY_LOAD_GRAIN,
					[&](size_t begin, size_t end) {
						for (size_t index = begin; index < end; index++) {
							if (loaded[index]) {
								continue;
							}
							SolverBody &body = bodies[index];
							const scene::Transform *transform = reader.Get<scene::Transform>(body.Owner);
							const scene::Motion *motion = reader.Get<scene::Motion>(body.Owner);
							const scene::Collider *collider = reader.Get<scene::Collider>(body.Owner);
							const scene::RigidBody *rigid = reader.Get<scene::RigidBody>(body.Owner);

							const scene::Surface *surface = reader.Get<scene::Surface>(body.Owner);
							const scene::PhysicsProperties *physical =
								reader.Get<scene::PhysicsProperties>(body.Owner);
							LoadBody(
								body,
								transform,
								motion,
								collider,
								rigid,
								surface,
								physical,
								reader.Has<scene::Simulated>(body.Owner),
								surfaces
							);
						}
					},
					BODY_LOAD_GRAIN
				);
			}
		}

		// **The sleeping flag is resolved on one thread and not in the walk
		// above.** `PhysicsWorld::Sleeping` is a binary search over the resting
		// list, which is a read like any other - but it is a read of the *world*
		// rather than of the store, and keeping every worker's reach limited to
		// the store is what makes the claim above short enough to check.
		{
			ENGINE_PROFILE_CAT("physics.solve-wake", core::ProfileCategory::Physics);
			// Bodies and the resting list are both sorted by owner, so one merge
			// answers `PhysicsWorld::Sleeping` for every body.
			{
				const std::vector<RestingBody> &resting = PipelineInternals::Resting(*world);
				size_t cursor = 0;
				for (SolverBody &body : bodies) {
					while (cursor < resting.size() && resting[cursor].Owner.Id < body.Owner.Id)
						cursor++;
					const bool listed = cursor < resting.size() && resting[cursor].Owner == body.Owner &&
										resting[cursor].Asleep;
					body.Asleep = body.Movable && listed;
				}
			}

			// --- wake ------------------------------------------------------------
			//
			// A sleeping body has no `scene::Motion`, so the broad phase has it in
			// the static index and only an *awake* neighbour can produce a pair
			// with it. One pass in pair order, so a stack wakes one layer per tick
			// - bounded, deterministic, and visibly a settling stack rather than a
			// whole scene jumping at once.
			//
			// **The speed tested is what the warm start will leave.** A body
			// resting on a sleeper arrives here carrying one tick of its host's
			// gravity - 0.16 m/s at sixty hertz, above `WAKE_SPEED` - which last
			// tick's contact impulses are about to cancel. Tested raw, every body
			// standing on a sleeper woke it, the woken body had no contact with
			// the sleeper under it and fell for a tick, and a settled column came
			// apart one layer per tick from wherever it first fell asleep. So each
			// awake body's linear velocity is first advanced by the normal
			// impulses all of its cached contacts will apply - the one beneath
			// and the ones above together - held in `CorrectionLinear`, which is
			// otherwise zero until the sweeps.
			bool anyAsleep = false;
			for (const SolverBody &body : bodies) {
				anyAsleep = anyAsleep || body.Asleep;
			}
			if (anyAsleep) {
				ImpulseCacheCursor cacheCursor{PipelineInternals::ImpulseCache(*world)};
				for (size_t at = 0; at < manifolds.size(); at++) {
					SolverBody &first = bodies[located[at].first];
					SolverBody &second = bodies[located[at].second];
					float pushed = 0.0f;
					for (const ContactImpulse &cached : cacheCursor.Pair(manifolds[at].A, manifolds[at].B)) {
						pushed += cached.Normal;
					}
					const core::Vector3 &normal = manifolds[at].Normal;
					if (!first.Asleep && first.Movable) {
						first.CorrectionLinear = first.CorrectionLinear - normal * (pushed / first.Mass);
					}
					if (!second.Asleep && second.Movable) {
						second.CorrectionLinear = second.CorrectionLinear + normal * (pushed / second.Mass);
					}
				}
			}
			for (size_t at = 0; at < manifolds.size(); at++) {
				SolverBody &first = bodies[located[at].first];
				SolverBody &second = bodies[located[at].second];

				const float firstSpeed = (first.LinearVelocity + first.CorrectionLinear).Magnitude();
				const float secondSpeed = (second.LinearVelocity + second.CorrectionLinear).Magnitude();
				if (first.Asleep && !second.Asleep && secondSpeed > WAKE_SPEED) {
					first.Asleep = false;
				}
				if (second.Asleep && !first.Asleep && firstSpeed > WAKE_SPEED) {
					second.Asleep = false;
				}
			}
			for (SolverBody &body : bodies) {
				body.CorrectionLinear = core::Vector3::Zero;
			}

			const PhysicsWorkBudget *window = scope.Budget;
			for (SolverBody &body : bodies) {
				body.Parked = body.Movable && !body.Asleep && PhysicsBodyParked(window, body.Owner);
				if (!body.Asleep && !body.Parked) {
					continue;
				}
				// Asleep or parked is immovable for this tick, which is the whole
				// benefit: the impulse arithmetic treats it exactly as a floor.
				body.Movable = false;
			}
		}

		// --- prepare ---------------------------------------------------------
		RigidBlocks &blocks = state.Blocks;
		{
			ENGINE_PROFILE_CAT("physics.solve-prepare", core::ProfileCategory::Physics);
			state.Movable.resize(bodies.size());
			state.Stopped.assign(bodies.size(), 0);
			state.Start.resize(bodies.size());
			for (size_t index = 0; index < bodies.size(); index++)
				state.Movable[index] = bodies[index].Movable ? 1 : 0;
			for (const ecs::Entity stopped : PipelineInternals::ContinuousStopped(*world)) {
				const auto found = bodyIndex.find(stopped.Id);
				if (found != bodyIndex.end()) state.Stopped[found->second] = 1;
			}
			// A body held by the same push as last step, a resting one above all,
			// starts where that solve left it. Both lists are sorted by owner.
			{
				const std::vector<RestingBody> &resting = PipelineInternals::Resting(*world);
				size_t cursor = 0;
				for (size_t index = 0; index < bodies.size(); index++) {
					const SolverBody &body = bodies[index];
					state.Start[index] = body.LinearVelocity;
					while (cursor < resting.size() && resting[cursor].Owner.Id < body.Owner.Id)
						cursor++;
					if (cursor == resting.size() || resting[cursor].Owner != body.Owner || !body.Movable)
						continue;
					const core::Vector3 pushed = body.LinearVelocity - resting[cursor].LastLinear;
					const core::Vector3 left = pushed + resting[cursor].LastChange;
					if (left.Magnitude() <= SOLVER_STEADY_FRACTION * pushed.Magnitude())
						state.Start[index] = resting[cursor].LastLinear;
				}
			}

			// A trigger reports and never pushes, and two immovable bodies have
			// nothing to solve.
			state.Solid.clear();
			state.ContactEdges.clear();
			for (size_t at = 0; at < manifolds.size(); at++) {
				const auto [first, second] = located[at];
				if (manifolds[at].Trigger || manifolds[at].PointCount == 0 ||
					(!bodies[first].Movable && !bodies[second].Movable))
					continue;
				state.Solid.push_back(static_cast<uint32_t>(at));
				state.ContactEdges.push_back(BlockEdge{first, second});
			}
			OrderBlocks(state.Movable, state.ContactEdges, {}, state.Order, blocks);

			const std::vector<uint32_t> &slots = state.Order.Slot;
			const uint32_t movable = state.Order.MovableSlots;
			blocks.Velocities.resize(bodies.size());
			blocks.Inertias.resize(movable);
			blocks.Kept.resize(movable);
			parallel::Jobs::For(
				bodies.size(),
				BODY_LOAD_GRAIN,
				[&](size_t begin, size_t end) {
					for (size_t slot = begin; slot < end; slot++) {
						const uint32_t index = state.Order.Body[slot];
						const SolverBody &body = bodies[index];
						blocks.Velocities[slot].Linear = state.Start[index];
						blocks.Velocities[slot].Angular = body.AngularVelocity;
						if (slot >= movable) continue;
						BlockInertia &own = blocks.Inertias[slot];
						own.TargetLinear = body.LinearVelocity;
						own.TargetAngular = body.AngularVelocity;
						own.Mass = body.Mass;
						own.Turns = body.Turns;
						std::copy(std::begin(body.Inertia), std::end(body.Inertia), std::begin(own.Inertia));
					}
				},
				BODY_LOAD_GRAIN
			);

			const std::vector<ContactImpulse> &cache = PipelineInternals::ImpulseCache(*world);
			const float impulseScale = state.LastDelta > 0.0f ? delta / state.LastDelta : 1.0f;
			blocks.Contacts.resize(state.Solid.size());
			blocks.Joints.clear();
			parallel::Jobs::For(
				blocks.Contacts.size(),
				SOLVER_PREPARE_GRAIN,
				[&](size_t begin, size_t end) {
					for (size_t at = begin; at < end; at++) {
						const uint32_t solid = state.Order.Contacts[at];
						const uint32_t source = state.Solid[solid];
						const auto [first, second] = state.ContactEdges[solid];
						const ContactManifold &manifold = manifolds[source];
						ContactBlock &contact = blocks.Contacts[at];
						contact = ContactBlock{};
						contact.A = slots[first];
						contact.B = slots[second];
						contact.Source = solid;
						// Islands do not keep pair order, so each manifold
						// searches for its own run of the cache.
						ImpulseCacheCursor cursor{cache};
						PrepareContact(
							manifold,
							manifolds.Speculative(source),
							bodies[first],
							bodies[second],
							state.Stopped[first] != 0,
							state.Stopped[second] != 0,
							cursor.Pair(manifold.A, manifold.B),
							impulseScale,
							delta,
							contact
						);
					}
				},
				SOLVER_PREPARE_GRAIN
			);
			LinkBlocks(state.Order, blocks);
		}

		{
			ENGINE_PROFILE_CAT("physics.solve-descent", core::ProfileCategory::Physics);
			SolveBlocks(blocks);
		}

		// --- remember --------------------------------------------------------
		{
			ENGINE_PROFILE_CAT("physics.solve-remember", core::ProfileCategory::Physics);
			state.LastDelta = delta;
			parallel::Jobs::For(
				state.Order.MovableSlots,
				BODY_LOAD_GRAIN,
				[&](size_t begin, size_t end) {
					for (size_t slot = begin; slot < end; slot++) {
						const uint32_t index = state.Order.Body[slot];
						SolverBody &body = bodies[index];
						if (state.Stopped[index] == 0) {
							body.CorrectionLinear = blocks.Velocities[slot].Linear - body.LinearVelocity;
							body.CorrectionAngular = blocks.Velocities[slot].Angular - body.AngularVelocity;
						}
						body.LinearVelocity = blocks.Kept[slot].Linear;
						body.AngularVelocity = blocks.Kept[slot].Angular;
					}
				},
				BODY_LOAD_GRAIN
			);

			// The cache comes out sorted by pair because the solid manifolds
			// are, whatever order they were solved in.
			std::vector<ContactImpulse> &next = PipelineInternals::ImpulseNext(*world);
			state.ImpulseStart.resize(state.Solid.size());
			uint32_t rows = 0;
			for (size_t solid = 0; solid < state.Solid.size(); solid++) {
				state.ImpulseStart[solid] = rows;
				rows += manifolds[state.Solid[solid]].PointCount;
			}
			next.resize(rows);
			const std::vector<ContactImpulse> &cache = PipelineInternals::ImpulseCache(*world);
			parallel::Jobs::For(
				blocks.Contacts.size(),
				SOLVER_PREPARE_GRAIN,
				[&](size_t begin, size_t end) {
					for (size_t at = begin; at < end; at++) {
						const ContactBlock &contact = blocks.Contacts[at];
						const uint32_t source = state.Solid[contact.Source];
						const ContactManifold &manifold = manifolds[source];
						const bool speculative = manifolds.Speculative(source);
						float closing = 0.0f;
						if (speculative) {
							// What the prediction took off the pair, for the
							// bounce once it does touch.
							ImpulseCacheCursor cursor{cache};
							closing = FindSpeculativeClosingSpeed(cursor.Pair(manifold.A, manifold.B));
						}
						ContactImpulse *out = next.data() + state.ImpulseStart[contact.Source];
						for (size_t i = 0; i < contact.Points; i++) {
							ContactImpulse &entry = out[i];
							entry = ContactImpulse{
								manifold.A,
								manifold.B,
								manifold.Points[i].Feature,
								0.0f,
								{},
								0.0f,
								manifold.Points[i].Position
							};
							if (speculative) {
								entry.SpeculativeClosingSpeed = contact.NormalImpulse[i] > 0.0f
																	? std::max(closing, -contact.Lead[i])
																	: 0.0f;
								continue;
							}
							entry.Normal = contact.NormalImpulse[i];
							entry.Tangent[0] = contact.TangentImpulse[0][i];
							entry.Tangent[1] = contact.TangentImpulse[1][i];
						}
						std::sort(out, out + contact.Points);
					}
				},
				SOLVER_PREPARE_GRAIN
			);
			std::swap(PipelineInternals::ImpulseCache(*world), next);

			SolverCounters counters;
			counters.Islands = blocks.Islands.size();
			for (const BlockIsland &island : blocks.Islands) {
				counters.LargestIslandBodies =
					std::max<size_t>(counters.LargestIslandBodies, island.BodyCount);
				counters.Waves = std::max<size_t>(counters.Waves, island.WaveCount);
			}
			counters.ContactRows = rows;
			counters.SerialConstraints = blocks.Times.SerialConstraints;
			counters.WorkerSeconds = blocks.Times.Work;
			counters.JoinSeconds = blocks.Times.Span;
			PipelineInternals::Counters(*world) = counters;
		}

		// --- rest ------------------------------------------------------------
		{
			ENGINE_PROFILE_CAT("physics.solve-rest", core::ProfileCategory::Physics);
			std::vector<RestingBody> &resting = PipelineInternals::Resting(*world);
			std::vector<RestingBody> &restingNext = PipelineInternals::RestingNext(*world);
			restingNext.clear();

			size_t carried = 0;
			const PhysicsWorkBudget *window = scope.Budget;
			const auto carryUntil = [&](uint64_t limit) {
				while (carried < resting.size() && resting[carried].Owner.Id < limit) {
					const RestingBody &existing = resting[carried];
					// A sleeper keeps its entry, and so does a parked body, which was
					// not simulated and so cannot have stopped resting.
					if ((existing.Asleep || PhysicsBodyParked(window, existing.Owner)) &&
						store.Alive(existing.Owner)) {
						restingNext.push_back(existing);
					}
					carried++;
				}
			};

			for (SolverBody &body : bodies) {
				carryUntil(body.Owner.Id);

				RestingBody entry{body.Owner, 0.0f, false, {}, {}};
				const bool known = carried < resting.size() && resting[carried].Owner == body.Owner;
				if (known) {
					entry = resting[carried];
					carried++;
				}

				// A parked body was not simulated, so its resting time stands.
				if (body.Parked) {
					if (known) restingNext.push_back(entry);
					continue;
				}

				// Only a dynamic body sleeps. A kinematic one is moved by whoever
				// owns it, and taking its `scene::Motion` away would stop that
				// owner's writes from moving anything.
				if (!body.Movable && !body.Asleep) {
					continue;
				}

				// Woken this step: it has to settle all over again.
				if (entry.Asleep && !body.Asleep) entry.RestingSeconds = 0.0f;
				entry.Asleep = body.Asleep;
				if (!entry.Asleep) {
					// A body being eased out of an overlap has no speed to show for
					// it, and would be frozen halfway.
					const uint32_t slot = state.Order.Slot[static_cast<size_t>(&body - bodies.data())];
					const bool eased =
						slot < state.Order.MovableSlots &&
						(blocks.Velocities[slot].Linear - blocks.Kept[slot].Linear).Magnitude() >
							SLEEP_LINEAR_SPEED;
					const bool still = !eased && body.LinearVelocity.Magnitude() < SLEEP_LINEAR_SPEED &&
									   body.AngularVelocity.Magnitude() < SLEEP_ANGULAR_SPEED;
					entry.RestingSeconds = still ? entry.RestingSeconds + delta : 0.0f;
					entry.Asleep = entry.RestingSeconds >= SLEEP_SETTLE_SECONDS;
				}
				// Publish runs after this merge. Keep the gathered body in sync with
				// the authoritative entry so it can remove Motion without searching
				// the resting list again.
				body.Asleep = entry.Asleep;
				if (body.Movable) {
					const size_t index = static_cast<size_t>(&body - bodies.data());
					const uint32_t slot = state.Order.Slot[index];
					entry.LastLinear = body.LinearVelocity;
					entry.LastChange = slot < state.Order.MovableSlots
										   ? body.LinearVelocity - blocks.Inertias[slot].TargetLinear
										   : core::Vector3{};
				}
				restingNext.push_back(entry);
			}
			carryUntil(UINT64_MAX);

			std::swap(resting, restingNext);
		}
		Report(world->Counters(), *world);
	}
}
