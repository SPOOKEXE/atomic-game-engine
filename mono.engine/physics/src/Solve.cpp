#include "ImpulseCacheCursor.hpp"
#include "Inertia.hpp"
#include "Islands.hpp"
#include "JointRows.hpp"
#include "ObservationInternal.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "RootScope.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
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

			// Where a manifold sits in the list it came from.
			size_t Source(size_t index) const {
				return Order.empty() ? index : Order[index].Index;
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

		// Loads the physics facts shared by the compact body's normal archetype
		// walk and the uncommon fallback. Custom entities may omit BasePart
		// columns, so absence remains a supported input rather than a shortcut.
		void LoadBody(
			SolverBody &body,
			const scene::Transform *transform,
			const scene::Motion *motion,
			const scene::Collider *collider,
			const scene::RigidBody *rigid,
			const scene::PhysicsProperties *physical,
			bool simulated
		) {
			const core::CFrame frame = transform == nullptr ? core::CFrame{} : transform->Frame;
			body.Centre = frame.Position;
			if (motion != nullptr) {
				body.LinearVelocity = motion->Linear;
				body.AngularVelocity = motion->Angular;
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
			if (body.Turns) InertiaTensor(inverse, frame, body.Inertia);
		}

		// A contact holds a body across a hit when the cosine between their
		// normals is below this.
		constexpr float ACROSS_HIT = 0.5f;

		// How much of a body's motion was behind it when it reached the pose the
		// solver reads.
		struct StepShare {
			float Spent = 1.0f;
			// `PlacedBody::Bend`, or the way a hit that stopped the body pushes it.
			// What lies across it was carried for `Across` of the step.
			core::Vector3 Bend;
			float Across = 1.0f;

			core::Vector3 Of(const core::Vector3 &linear) const {
				if (Bend == core::Vector3{}) return linear * Spent;
				return linear * Across - Bend * (Bend.Dot(linear) * (Across - Spent));
			}
		};

		StepShare ShareOf(const RigidSolverState &state, uint32_t body) {
			if (state.Bends.empty()) return {state.Spent[body]};
			return {state.Spent[body], state.Bends[body], state.Across[body]};
		}

		// Builds one contact constraint from its manifold and what its surfaces
		// agreed on.
		void PrepareContact(
			const ContactManifold &manifold,
			bool speculative,
			const SolverBody &a,
			const SolverBody &b,
			const ContactResponse &response,
			const StepShare &shareA,
			const StepShare &shareB,
			std::span<const ContactImpulse> cached,
			float impulseScale,
			float delta,
			ContactBlock &c
		) {
			c.Points = manifold.PointCount;
			c.Normal = manifold.Normal;
			ContactTangentBasis(manifold.Normal, c.Tangent[0], c.Tangent[1]);
			c.StaticFriction = response.StaticFriction;
			c.DynamicFriction = response.DynamicFriction;
			c.Predicted = speculative;
			c.Rolling = response.RollingResistance;
			for (size_t axis = 0; axis < 2; axis++)
				c.TangentBias[axis] = -response.TangentVelocity.Dot(c.Tangent[axis]);
			const float restitution = response.Restitution;
			c.Mass = !a.Movable ? b.Mass : (!b.Movable ? a.Mass : a.Mass * b.Mass / (a.Mass + b.Mass));
			const float rate = 1.0f / delta;
			const float earlier = FindSpeculativeClosingSpeed(cached);
			// A body the continuous step sent off part way is past anything it has
			// not reached yet, so a predicted touch counts its step as whole.
			const StepShare leadA = speculative && shareA.Spent > 0.0f ? StepShare{} : shareA;
			const StepShare leadB = speculative && shareB.Spent > 0.0f ? StepShare{} : shareB;
			const core::Vector3 cameA = leadA.Of(a.LinearVelocity), turnedA = a.AngularVelocity * leadA.Spent;
			const core::Vector3 cameB = leadB.Of(b.LinearVelocity), turnedB = b.AngularVelocity * leadB.Spent;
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
				const float lead = ((cameB + turnedB.Cross(rb)) - (cameA + turnedA.Cross(ra))).Dot(c.Normal);
				c.Lead[i] = (vb - va).Dot(c.Normal);
				const float slipS = (vb - va).Dot(c.Tangent[0]) + c.TangentBias[0];
				const float slipT = (vb - va).Dot(c.Tangent[1]) + c.TangentBias[1];
				c.Slid[i] = std::sqrt(slipS * slipS + slipT * slipT);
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
			if (c.Rolling > 0.0f && c.Points > 0) {
				// Off a movable body: a fixed one can be any size.
				const core::Vector3 arm = manifold.Points[0].Position - (b.Movable ? b.Centre : a.Centre);
				c.RollingArm = arm.MagnitudeSquared();
			}
			if (speculative) {
				// It predicts a touch, it is not one: nothing to slide on yet.
				c.StaticFriction = 0.0f;
				c.DynamicFriction = 0.0f;
				c.Rolling = 0.0f;
			}
		}

		// One body as a joint sees it.
		JointEnd EndOf(const SolverBody &body, const StepShare &share) {
			JointEnd end;
			end.Centre = body.Centre;
			// A body the sweep stopped stands at its impact, so the joint
			// measures the rest of the step from there.
			end.Linear = share.Of(body.LinearVelocity);
			end.Angular = body.AngularVelocity * share.Spent;
			if (!body.Movable) return end;
			end.InverseMass = 1.0f / body.Mass;
			if (body.Turns) InvertSymmetric(body.Inertia, end.InverseInertia);
			return end;
		}

		// Points every body at the one it is solved as, and gives the root of each
		// assembly what the whole weighs.
		void LeadAssemblies(
			const ecs::Store &store,
			PhysicsWorld &world,
			std::vector<SolverBody> &bodies,
			std::vector<uint32_t> &lead
		) {
			lead.resize(bodies.size());
			std::iota(lead.begin(), lead.end(), 0u);
			const std::vector<RigidNode> &nodes = PipelineInternals::RigidNodes(world);
			const AssemblySet &set = PipelineInternals::Solver(world).Assemblies;
			size_t node = 0;
			for (size_t at = 0; at < bodies.size() && !nodes.empty(); at++) {
				SolverBody &body = bodies[at];
				while (node < nodes.size() && nodes[node].Part.Id < body.Owner.Id)
					node++;
				if (node == nodes.size()) break;
				if (nodes[node].Part != body.Owner) continue;
				const ecs::Entity root = nodes[node].Root;
				const RigidAssembly *assembly = set.Find(root);
				if (assembly == nullptr) continue;
				if (root != body.Owner) {
					// Held by its root. Under one the solver may move it is solved
					// as that root; under any other it is as fixed as the root is.
					body.Movable = false;
					if (assembly->Movable)
						lead[at] =
							static_cast<uint32_t>(PipelineInternals::BodyIndexByOwner(world).at(root.Id));
					continue;
				}
				const scene::Transform *transform = store.Get<scene::Transform>(root);
				if (!assembly->Movable || transform == nullptr) continue;
				const core::CFrame &frame = transform->Frame;
				body.Assembly = true;
				body.Movable = true;
				body.Mass = assembly->Mass;
				body.Turns = assembly->Turns;
				TurnTensor(assembly->Inertia, frame, body.Inertia);
				body.Centre = frame.PointToWorldSpace(assembly->Centre);
				body.LinearVelocity =
					body.LinearVelocity + body.AngularVelocity.Cross(body.Centre - frame.Position);
			}
		}

		// Whether a body can disturb what it is joined to.
		bool Moving(const SolverBody &body) {
			return body.Movable ? !body.Asleep
								: body.LinearVelocity != core::Vector3::Zero ||
									  body.AngularVelocity != core::Vector3::Zero;
		}

		// Loads the bodies this step's manifolds and joints name, in entity order,
		// and finds each manifold's two among them.
		void GatherBodies(
			ecs::Store &store, const PhysicsScope &scope, const SolverManifoldView &manifolds, float delta
		) {
			PhysicsWorld *world = scope.World;
			RigidSolverState &state = PipelineInternals::Solver(*world);
			std::vector<SolverBody> &bodies = PipelineInternals::Bodies(*world);
			std::vector<ActiveJoint> &joints = state.Joints;
			std::vector<ecs::Entity> &owners = PipelineInternals::BodyOwners(*world);
			std::unordered_map<uint64_t, size_t> &bodyIndex = PipelineInternals::BodyIndexByOwner(*world);
			{
				ENGINE_PROFILE_CAT("physics.solve-gather", core::ProfileCategory::Physics);
				{
					ENGINE_PROFILE_CAT("physics.solve-gather-owners", core::ProfileCategory::Physics);
					owners.clear();
					owners.reserve(manifolds.size() * 2 + joints.size() * 2);
					ecs::Entity previousFirst, previousSecond;
					for (size_t at = 0; at < manifolds.size(); at++) {
						const ContactManifold &manifold = manifolds[at];
						if (at == 0 || manifold.A != previousFirst) owners.push_back(manifold.A);
						if (at == 0 || manifold.B != previousSecond) owners.push_back(manifold.B);
						previousFirst = manifold.A;
						previousSecond = manifold.B;
					}
					// A joint pinned to the world names the null entity, which loads
					// as a body nothing moves.
					for (const ActiveJoint &joint : joints) {
						owners.push_back(joint.Part0);
						owners.push_back(joint.Part1);
					}
				}
				{
					ENGINE_PROFILE_CAT("physics.solve-gather-sort", core::ProfileCategory::Physics);
					SortOwners(owners, PipelineInternals::BodyOwnerSortScratch(*world));
					owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
					// A part of an assembly brings the root it is solved as.
					const std::vector<RigidNode> &nodes = PipelineInternals::RigidNodes(*world);
					const size_t named = owners.size();
					size_t node = 0;
					for (size_t at = 0; at < named && node < nodes.size(); at++) {
						while (node < nodes.size() && nodes[node].Part.Id < owners[at].Id)
							node++;
						if (node < nodes.size() && nodes[node].Part == owners[at] &&
							nodes[node].Root != owners[at])
							owners.push_back(nodes[node].Root);
					}
					if (owners.size() != named) {
						SortOwners(owners, PipelineInternals::BodyOwnerSortScratch(*world));
						owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
					}
				}

				{
					ENGINE_PROFILE_CAT("physics.solve-gather-index", core::ProfileCategory::Physics);
					// Keep surviving nodes: clear/emplace allocates once per contacted body
					// every step.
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

			for (ActiveJoint &joint : joints) {
				joint.First = static_cast<uint32_t>(bodyIndex.at(joint.Part0.Id));
				joint.Second = static_cast<uint32_t>(bodyIndex.at(joint.Part1.Id));
			}

			// Sorted by entity, which keeps the body array a function of the scene
			// rather than of the order rows happen to sit in their archetypes. The
			// lookup table above answers membership without changing that order.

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
								const scene::PhysicsProperties>(),
							scope
						)
							.Each([&bodies, &loaded, &bodyIndex, &reader](
									  ecs::Entity entity,
									  const scene::Transform &transform,
									  const scene::Collider &collider,
									  const scene::RigidBody &rigid,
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
									&physical,
									reader.Has<scene::Simulated>(entity)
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

								const scene::PhysicsProperties *physical =
									reader.Get<scene::PhysicsProperties>(body.Owner);
								LoadBody(
									body,
									transform,
									motion,
									collider,
									rigid,
									physical,
									reader.Has<scene::Simulated>(body.Owner)
								);
							}
						},
						BODY_LOAD_GRAIN
					);
				}
				LeadAssemblies(store, *world, bodies, state.Lead);
			}
			// Joints act on the bodies that move.
			for (ActiveJoint &joint : joints) {
				joint.First = state.Lead[joint.First];
				joint.Second = state.Lead[joint.Second];
			}

			// Bodies and the resting list are both sorted by owner, so one merge
			// says which are asleep, and what last step's constraints did to the
			// rest.
			const std::vector<RestingBody> &resting = PipelineInternals::Resting(*world);
			const float scale = state.LastDelta > 0.0f ? delta / state.LastDelta : 1.0f;
			state.Sleeping.assign(bodies.size(), 0);
			state.Held.resize(bodies.size());
			size_t cursor = 0;
			for (size_t at = 0; at < bodies.size(); at++) {
				SolverBody &body = bodies[at];
				state.Held[at] = body.LinearVelocity;
				while (cursor < resting.size() && resting[cursor].Owner.Id < body.Owner.Id)
					cursor++;
				if (!body.Movable || cursor == resting.size() || resting[cursor].Owner != body.Owner)
					continue;
				const RestingBody &entry = resting[cursor];
				body.Asleep = entry.Asleep;
				if (entry.Asleep)
					state.Sleeping[at] = state.Sleep.Find(entry.Island);
				else
					state.Held[at] = body.LinearVelocity + entry.LastChange * scale;
			}
		}

		// How fast a body moves at the contact. A body at rest on another comes
		// in carrying one step of gravity, which the contact is about to take
		// off, so the lower of its two speeds speaks for it.
		float TouchSpeed(
			const RigidSolverState &state,
			const SolverBody &body,
			size_t index,
			const ContactManifold &manifold
		) {
			const auto speed = [&](const core::Vector3 &linear) {
				float most = linear.Magnitude();
				for (size_t point = 0; point < manifold.PointCount; point++)
					most = std::max(
						most,
						(linear + body.AngularVelocity.Cross(manifold.Points[point].Position - body.Centre))
							.Magnitude()
					);
				return most;
			};
			return std::min(speed(body.LinearVelocity), speed(state.Held[index]));
		}

		// Lists the sleepers this step disturbs: those a moving body touches, and
		// the ends of a joint that moves, changed, or is gone.
		void FindDisturbed(
			const PhysicsWorld &world,
			const RigidSolverState &state,
			std::span<const SolverBody> bodies,
			std::span<const std::pair<uint32_t, uint32_t>> located,
			const SolverManifoldView &manifolds,
			std::vector<ecs::Entity> &disturbed
		) {
			disturbed.clear();
			for (size_t at = 0; at < manifolds.size(); at++) {
				const uint32_t first = state.Lead[located[at].first], second = state.Lead[located[at].second];
				if (bodies[first].Asleep == bodies[second].Asleep || manifolds[at].Trigger) continue;
				const uint32_t mover = bodies[first].Asleep ? second : first;
				const uint32_t part = bodies[first].Asleep ? located[at].second : located[at].first;
				// A part of something the solver cannot move has its own motion.
				const uint32_t moving = bodies[mover].Movable ? mover : part;
				if (TouchSpeed(state, bodies[moving], moving, manifolds[at]) > WAKE_SPEED)
					disturbed.push_back(bodies[bodies[first].Asleep ? first : second].Owner);
			}

			size_t cursor = 0;
			const auto part = [&](ecs::Entity entity) {
				if (entity != ecs::NULL_ENTITY && world.Sleeping(entity))
					disturbed.push_back(PipelineInternals::RestingOwner(world, entity));
			};
			const auto gone = [&](const JointRecord &record) {
				part(record.Part0);
				part(record.Part1);
			};
			for (const ActiveJoint &joint : state.Joints) {
				while (cursor < state.Records.size() && state.Records[cursor].Owner.Id < joint.Owner.Id)
					gone(state.Records[cursor++]);
				const bool known =
					cursor < state.Records.size() && state.Records[cursor].Owner == joint.Owner;
				const JointRecord *record = known ? &state.Records[cursor++] : nullptr;
				const SolverBody &first = bodies[joint.First], &second = bodies[joint.Second];
				if (!first.Asleep && !second.Asleep) continue;
				if (record == nullptr || record->Signature != joint.Signature ||
					record->Placement != joint.Placement || Moving(first) || Moving(second)) {
					part(joint.Part0);
					part(joint.Part1);
				}
			}
			while (cursor < state.Records.size())
				gone(state.Records[cursor++]);
		}

		// Builds the blocks of every active joint, in joint order.
		void PrepareJoints(RigidSolverState &state, std::span<const SolverBody> bodies, float delta) {
			const std::vector<ActiveJoint> &joints = state.Joints;
			const float scale = state.LastDelta > 0.0f ? delta / state.LastDelta : 1.0f;
			// The last step's records are sorted as the joints are.
			state.RecordsNext.resize(joints.size());
			size_t cursor = 0;
			for (size_t at = 0; at < joints.size(); at++) {
				const ActiveJoint &joint = joints[at];
				JointRecord &record = state.RecordsNext[at];
				record = JointRecord{joint.Owner, joint.Part0, joint.Part1, joint.Signature, joint.Placement};
				while (cursor < state.Records.size() && state.Records[cursor].Owner.Id < joint.Owner.Id)
					cursor++;
				if (cursor == state.Records.size() || state.Records[cursor].Owner != joint.Owner ||
					state.Records[cursor].Signature != record.Signature)
					continue;
				for (size_t row = 0; row < JOINT_ROWS; row++)
					record.Impulse[row] = state.Records[cursor].Impulse[row] * scale;
				record.Force = state.Records[cursor].Force;
				record.Torque = state.Records[cursor].Torque;
			}
			std::swap(state.Records, state.RecordsNext);

			state.Packs.resize(joints.size() * JOINT_BLOCKS);
			state.Blocks.Shapes.resize(joints.size());
			state.PackJoint.assign(joints.size() * JOINT_BLOCKS, BlockOrder::NONE);
			parallel::Jobs::For(
				joints.size(),
				SOLVER_PREPARE_GRAIN,
				[&](size_t begin, size_t end) {
					for (size_t at = begin; at < end; at++) {
						const ActiveJoint &joint = joints[at];
						const SolverBody &first = bodies[joint.First], &second = bodies[joint.Second];
						if (state.JointActive[at] == 0 || (!first.Movable && !second.Movable)) continue;
						JointBlock built[JOINT_BLOCKS];
						const size_t count = BuildJoint(
							joint,
							EndOf(first, ShareOf(state, joint.First)),
							EndOf(second, ShareOf(state, joint.Second)),
							state.Records[at].Impulse,
							delta,
							state.Blocks.Shapes[at],
							built
						);
						for (size_t block = 0; block < count; block++) {
							state.Packs[at * JOINT_BLOCKS + block] = built[block];
							state.PackJoint[at * JOINT_BLOCKS + block] = static_cast<uint32_t>(at);
						}
					}
				},
				SOLVER_PREPARE_GRAIN
			);
			size_t kept = 0;
			state.PackEdges.clear();
			for (size_t at = 0; at < state.PackJoint.size(); at++) {
				const uint32_t joint = state.PackJoint[at];
				if (joint == BlockOrder::NONE) continue;
				if (kept != at) state.Packs[kept] = state.Packs[at];
				state.PackJoint[kept++] = joint;
				state.PackEdges.push_back(BlockEdge{joints[joint].First, joints[joint].Second});
			}
			state.Packs.resize(kept);
			state.PackJoint.resize(kept);
		}

		// Keeps what each joint row ended the step applying, and reports the
		// joints that came to more than they bear.
		void RememberJoints(RigidSolverState &state, float delta, uint64_t tick, uint32_t step) {
			for (size_t at = 0; at < state.Joints.size(); at++)
				if (state.JointActive[at] != 0) std::fill_n(state.Records[at].Impulse, JOINT_ROWS, 0.0f);
			const RigidBlocks &blocks = state.Blocks;
			const auto velocity = [&blocks](uint32_t slot) -> const BlockVelocity & {
				return slot < blocks.Kept.size() ? blocks.Kept[slot] : blocks.Velocities[slot];
			};
			for (const JointBlock &block : blocks.Joints) {
				JointRecord &record = state.Records[state.PackJoint[block.Source]];
				// A spring's row holds its fixed push and not what it came to.
				float reached[JointBlock::LANES];
				JointImpulses(block, velocity(block.A), velocity(block.B), reached);
				for (size_t lane = 0; lane < block.Rows; lane++)
					record.Impulse[block.Row[lane]] =
						block.Hard[lane] != 0.0f ? block.Impulse[lane] : reached[lane];
			}

			if (state.BreakTick != tick) {
				state.BreakTick = tick;
				state.Breaks.clear();
				state.BreaksApplied = 0;
			}
			for (size_t at = 0; at < state.Joints.size(); at++) {
				if (state.JointActive[at] == 0) continue;
				JointRecord &record = state.Records[at];
				float squares[2] = {};
				for (size_t axis = 0; axis < 3; axis++) {
					const float pull =
						record.Impulse[JOINT_HOLD_LINEAR + axis] + record.Impulse[JOINT_DRIVE_LINEAR + axis];
					const float twist = record.Impulse[JOINT_HOLD_ANGULAR + axis] +
										record.Impulse[JOINT_DRIVE_ANGULAR + axis];
					squares[0] += pull * pull;
					squares[1] += twist * twist;
				}
				record.Force = std::sqrt(squares[0]) / delta;
				record.Torque = std::sqrt(squares[1]) / delta;
				const scene::Constraint &joint = *state.Joints[at].Joint;
				const bool pulled = joint.BreakForce > 0.0f && record.Force > joint.BreakForce;
				const bool twisted = joint.BreakTorque > 0.0f && record.Torque > joint.BreakTorque;
				if (pulled || twisted)
					state.Breaks.push_back(
						JointBreak{
							record.Owner,
							record.Part0,
							record.Part1,
							record.Force,
							record.Torque,
							pulled ? JointBreakReason::Force : JointBreakReason::Torque,
							tick,
							step
						}
					);
			}
		}
	}

	void Solve(ecs::Store &store) {
		Solve(store, PrimaryScope(store));
	}

	void Solve(ecs::Store &store, const PhysicsScope &scope) {
		ChargePhysicsWork(scope, PhysicsWorkStage::Solver, 0);
		ENGINE_PROFILE_CAT("physics.solve", core::ProfileCategory::Physics);
		StageRecord observed(store, scope, PhysicsObservationBoundary::CompletedSolver);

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
		// be omitted before the full-width sort; unique still removes distant
		// repeats.
		std::vector<ActiveJoint> &joints = state.Joints;
		{
			ENGINE_PROFILE_CAT("physics.solve-joints", core::ProfileCategory::Physics);
			GatherJoints(store, scope, joints);
			// Reserve every row and sweep here too.
			ChargePhysicsWork(
				scope,
				PhysicsWorkStage::Welds,
				static_cast<uint64_t>(joints.size()) * JOINT_ROWS * (SOLVER_ITERATIONS + 1)
			);
		}
		GatherBodies(store, scope, manifolds, delta);

		// --- wake ------------------------------------------------------------
		//
		// A sleeper disturbed now is solved now, with its whole set and the
		// contacts they slept with, so the bodies are gathered once more. What it
		// was not asleep with is left to the next step.
		{
			ENGINE_PROFILE_CAT("physics.solve-wake", core::ProfileCategory::Physics);
			std::vector<ecs::Entity> &disturbed = PipelineInternals::BodyOwnerSortScratch(*world);
			FindDisturbed(
				*world, state, bodies, PipelineInternals::ManifoldBodies(*world), manifolds, disturbed
			);
			if (!disturbed.empty()) {
				const std::vector<ecs::Entity> waking = disturbed;
				WakeIslands(store, scope, waking);
				GatherBodies(store, scope, manifolds, delta);
			}

			state.JointActive.assign(joints.size(), 0);
			for (size_t at = 0; at < joints.size(); at++) {
				const SolverBody &first = bodies[joints[at].First], &second = bodies[joints[at].Second];
				if ((Moving(first) || Moving(second)) && (first.Movable || second.Movable) &&
					joints[at].First != joints[at].Second)
					state.JointActive[at] = 1;
			}

			const PhysicsWorkBudget *window = scope.Budget;
			for (SolverBody &body : bodies) {
				body.Parked = body.Movable && !body.Asleep && PhysicsBodyParked(window, body.Owner);
				// Asleep or parked is immovable for this tick, which is the whole
				// benefit: the impulse arithmetic treats it exactly as a floor.
				if (body.Asleep || body.Parked) body.Movable = false;
			}
		}
		const std::vector<std::pair<uint32_t, uint32_t>> &located = PipelineInternals::ManifoldBodies(*world);
		const std::unordered_map<uint64_t, size_t> &bodyIndex = PipelineInternals::BodyIndexByOwner(*world);
		const std::vector<uint32_t> &lead = state.Lead;

		// --- prepare ---------------------------------------------------------
		RigidBlocks &blocks = state.Blocks;
		{
			ENGINE_PROFILE_CAT("physics.solve-prepare", core::ProfileCategory::Physics);
			state.Movable.resize(bodies.size());
			state.Spent.assign(bodies.size(), 1.0f);
			state.Start.resize(bodies.size());
			for (size_t index = 0; index < bodies.size(); index++)
				state.Movable[index] = bodies[index].Movable ? 1 : 0;
			// One the sweep stopped stands at its impact.
			const std::vector<StoppedBody> &stops = PipelineInternals::ContinuousStopped(*world);
			const std::vector<PlacedBody> &moved = PipelineInternals::ContinuousPlaced(*world);
			const bool hit = std::any_of(stops.begin(), stops.end(), [](const StoppedBody &s) {
				return s.Normal != core::Vector3{};
			});
			const bool bent = !moved.empty() || hit;
			state.Bends.assign(bent ? bodies.size() : 0, core::Vector3{});
			state.Across.assign(bent ? bodies.size() : 0, 1.0f);
			for (const StoppedBody &stopped : stops) {
				const auto found = bodyIndex.find(stopped.Owner.Id);
				if (found == bodyIndex.end()) continue;
				state.Spent[found->second] = 0.0f;
				if (hit) state.Bends[found->second] = stopped.Normal;
			}
			// One a fixed hit stopped came its share of the step across the hit
			// at the speed it had, and sank into what else holds it, a floor
			// under it, on the way: the solve redoes that share. One nothing else
			// fixed holds has nothing to give back. One among movable bodies
			// stays at its impact: the solve puts those where they stand against
			// each other, and a settling heap that stops its own parts every
			// step, moved again, never comes to rest.
			if (hit) {
				std::vector<uint8_t> held(bodies.size(), 0), crowded(bodies.size(), 0);
				for (size_t at = 0; at < manifolds.size(); at++) {
					const uint32_t first = lead[located[at].first], second = lead[located[at].second];
					if (manifolds[at].Trigger || manifolds[at].PointCount == 0 || first == second) continue;
					if (bodies[first].Movable && bodies[second].Movable) {
						crowded[first] = crowded[second] = 1;
						continue;
					}
					const uint32_t body = bodies[first].Movable ? first : second;
					if (std::abs(manifolds[at].Normal.Dot(state.Bends[body])) < ACROSS_HIT) held[body] = 1;
				}
				for (const JointedBody &jointed : state.Jointed) {
					const auto found = bodyIndex.find(jointed.Body.Id);
					if (found != bodyIndex.end()) crowded[found->second] = 1;
				}
				for (const StoppedBody &stopped : stops) {
					const auto found = bodyIndex.find(stopped.Owner.Id);
					if (found == bodyIndex.end() || stopped.Normal == core::Vector3{}) continue;
					if (held[found->second] != 0 && crowded[found->second] == 0)
						state.Across[found->second] = stopped.Fraction;
					else
						state.Bends[found->second] = core::Vector3{};
				}
			}
			// One that met something on the way moved only this far at the speed it
			// has now.
			for (const PlacedBody &placed : moved) {
				const auto found = bodyIndex.find(placed.Owner.Id);
				if (found == bodyIndex.end()) continue;
				state.Spent[found->second] = placed.Carried;
				state.Bends[found->second] = placed.Bend;
				state.Across[found->second] = 1.0f;
			}
			// A body woken just now was not moved this step either.
			for (const ecs::Entity roused : state.Roused) {
				const auto found = bodyIndex.find(roused.Id);
				if (found != bodyIndex.end()) state.Spent[found->second] = 0.0f;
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
				const uint32_t first = lead[located[at].first], second = lead[located[at].second];
				if (manifolds[at].Trigger || manifolds[at].PointCount == 0 || first == second ||
					(!bodies[first].Movable && !bodies[second].Movable))
					continue;
				state.Solid.push_back(static_cast<uint32_t>(at));
				state.ContactEdges.push_back(BlockEdge{first, second});
			}
			PrepareJoints(state, bodies, delta);
			OrderBlocks(state.Movable, state.ContactEdges, state.PackEdges, state.Order, blocks);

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
			// A prediction, or a manifold no narrow phase resolved, has no
			// surface of its own.
			const ContactResponse plain;
			const std::vector<ContactResponse> &responses = PipelineInternals::SurfaceState(*world).Responses;
			blocks.Contacts.resize(state.Solid.size());
			blocks.Joints.resize(state.Packs.size());
			for (size_t at = 0; at < blocks.Joints.size(); at++) {
				const uint32_t pack = state.Order.Joints[at];
				JointBlock &joint = blocks.Joints[at];
				joint = state.Packs[pack];
				joint.A = slots[state.PackEdges[pack].A];
				joint.B = slots[state.PackEdges[pack].B];
				joint.Source = pack;
				joint.Shape = state.PackJoint[pack];
			}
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
							manifolds.Speculative(source) || manifolds.Source(source) >= responses.size()
								? plain
								: responses[manifolds.Source(source)],
							ShareOf(state, first),
							ShareOf(state, second),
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
						const StepShare share = ShareOf(state, index);
						const float spent = share.Spent;
						if (spent == 1.0f) {
							body.CorrectionLinear = blocks.Velocities[slot].Linear - body.LinearVelocity;
							body.CorrectionAngular = blocks.Velocities[slot].Angular - body.AngularVelocity;
						} else if (spent == 0.0f && share.Across > 0.0f && share.Across < 1.0f) {
							// One a fixed hit stopped stays at its impact along the
							// hit. Across it, what pushes it out of an overlap is owed
							// whole, and the share of the step it came is redone.
							const core::Vector3 owed = blocks.Velocities[slot].Linear - blocks.Kept[slot].Linear +
													   share.Of(blocks.Kept[slot].Linear - body.LinearVelocity);
							body.CorrectionLinear = owed - share.Bend * share.Bend.Dot(owed);
						} else if (spent > 0.0f) {
							// What pushes it out of an overlap is owed whole, and
							// only the share of the step it moved for is redone.
							const BlockVelocity &kept = blocks.Kept[slot];
							const BlockVelocity &pushed = blocks.Velocities[slot];
							body.CorrectionLinear =
								pushed.Linear - kept.Linear +
								share.Of(kept.Linear - body.LinearVelocity);
							body.CorrectionAngular =
								pushed.Angular - kept.Angular + (kept.Angular - body.AngularVelocity) * spent;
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

			const PhysicsClock *clock = PhysicsClockOf(store);
			RememberJoints(
				state,
				delta,
				store.Time().Tick,
				clock == nullptr ? 0u : static_cast<uint32_t>(std::max(clock->StepInTick - 1, 0))
			);

			SolverCounters counters;
			for (const JointBlock &joint : blocks.Joints)
				counters.JointRows += joint.Rows;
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

			// An island sleeps whole: a body at rest beside a moving one would only
			// be woken by it on the next step.
			const auto settled = [&](const SolverBody &body) {
				const uint32_t slot = state.Order.Slot[static_cast<size_t>(&body - bodies.data())];
				// A body being eased out of an overlap has no speed to show for it,
				// and would be frozen halfway.
				const bool eased = slot < state.Order.MovableSlots &&
								   (blocks.Velocities[slot].Linear - blocks.Kept[slot].Linear).Magnitude() >
									   SLEEP_LINEAR_SPEED;
				return !eased && body.LinearVelocity.Magnitude() < SLEEP_LINEAR_SPEED &&
					   body.AngularVelocity.Magnitude() < SLEEP_ANGULAR_SPEED;
			};
			state.IslandRest.assign(blocks.Islands.size(), std::numeric_limits<float>::infinity());
			// A working actuator keeps its bodies up, however slowly it moves them.
			for (const JointBlock &joint : blocks.Joints) {
				if (!blocks.Shapes[joint.Shape].Working) continue;
				const uint32_t island = state.Order.Island[state.Order.Body[joint.A]];
				const uint32_t other = state.Order.Island[state.Order.Body[joint.B]];
				for (const uint32_t at : {island, other})
					if (at != BlockOrder::NONE) state.IslandRest[at] = 0.0f;
			}
			const auto islandOf = [&](const SolverBody &body) -> float * {
				const uint32_t island = state.Order.Island[static_cast<size_t>(&body - bodies.data())];
				return island == BlockOrder::NONE ? nullptr : &state.IslandRest[island];
			};
			{
				size_t cursor = 0;
				for (const SolverBody &body : bodies) {
					if (!body.Movable) continue;
					while (cursor < resting.size() && resting[cursor].Owner.Id < body.Owner.Id)
						cursor++;
					// Woken this step: it has to settle all over again.
					const bool known = cursor < resting.size() && resting[cursor].Owner == body.Owner &&
									   !resting[cursor].Asleep;
					const float rest =
						settled(body) ? (known ? resting[cursor].RestingSeconds : 0.0f) + delta : 0.0f;
					if (float *least = islandOf(body)) *least = std::min(*least, rest);
				}
			}

			SettleIslands(*world, state, state.IslandRest, state.Sleeping, delta, state.IslandGroup);

			size_t carried = 0;
			const PhysicsWorkBudget *window = scope.Budget;
			const auto carryUntil = [&](uint64_t limit) {
				while (carried < resting.size() && resting[carried].Owner.Id < limit) {
					const RestingBody &existing = resting[carried];
					// A sleeper keeps its entry, and so does a parked body, which was
					// not simulated and so cannot have stopped resting.
					const bool alive = store.Alive(existing.Owner);
					if ((existing.Asleep || PhysicsBodyParked(window, existing.Owner)) && alive) {
						restingNext.push_back(existing);
					} else if (existing.Asleep) {
						// What it was asleep with may have been leaning on it.
						state.Sleep.Disturb(existing.Island);
					}
					carried++;
				}
			};

			for (SolverBody &body : bodies) {
				carryUntil(body.Owner.Id);

				RestingBody entry{body.Owner};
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
					entry.RestingSeconds = settled(body) ? entry.RestingSeconds + delta : 0.0f;
					const uint32_t island = state.Order.Island[static_cast<size_t>(&body - bodies.data())];
					entry.Island = island == BlockOrder::NONE ? 0 : state.IslandGroup[island];
					entry.Asleep = island == BlockOrder::NONE ? entry.RestingSeconds >= SLEEP_SETTLE_SECONDS
															  : entry.Island != 0;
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
			CompactIslands(*world, state);
			PipelineInternals::Counters(*world).SleepingIslands = state.Sleep.Live;
		}
	}
}
