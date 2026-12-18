#include "ImpulseCacheCursor.hpp"
#include "Inertia.hpp"
#include "Islands.hpp"
#include "JointRows.hpp"
#include "ObservationInternal.hpp"
#include "OnWorkers.hpp"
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
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <span>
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
			core::Vector3 Bend{};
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
						lead[at] = PipelineInternals::Solver(world).BodyIndex.Find(
							PipelineInternals::BodyOwners(world), root
						);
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

		// Where the row of `owner`, or the first one past it, is in a list sorted by
		// owner. A worker's start in a merge of that list with the bodies.
		size_t FirstResting(const std::vector<RestingBody> &resting, ecs::Entity owner) {
			const auto at = std::lower_bound(resting.begin(), resting.end(), RestingBody{owner});
			return static_cast<size_t>(at - resting.begin());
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
			OwnerIndex &bodyIndex = state.BodyIndex;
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
					bodyIndex.Build(owners);
				}

				// Filled below, where each is loaded.
				bodies.resize(owners.size());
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
					[&located, &manifolds, &bodyIndex, &owners](size_t begin, size_t end) {
						for (size_t at = begin; at < end; at++) {
							located[at] = {
								bodyIndex.Find(owners, manifolds[at].A),
								bodyIndex.Find(owners, manifolds[at].B),
							};
						}
					},
					LOCATE_GRAIN
				);
			}

			for (ActiveJoint &joint : joints) {
				joint.First = bodyIndex.Find(owners, joint.Part0);
				joint.Second = bodyIndex.Find(owners, joint.Part1);
			}

			// Sorted by entity, which keeps the body array a function of the scene
			// rather than of the order rows happen to sit in their archetypes. The
			// lookup table above answers membership without changing that order.

			// **Both passes are dispatched**: every access is a read of the store and
			// each body is written by the one row or the one index that names it.
			// The fallback makes seven sparse-set lookups a body, so it runs in
			// grains of `BODY_LOAD_GRAIN`, which keep a worker on a run of
			// neighbouring bodies.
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
							.EachParallel(
								[&bodies, &loaded, &bodyIndex, &owners, &reader](
									ecs::Entity entity,
									const scene::Transform &transform,
									const scene::Collider &collider,
									const scene::RigidBody &rigid,
									const scene::PhysicsProperties &physical
								) {
									const uint32_t index = bodyIndex.Find(owners, entity);
									if (index == OwnerIndex::NONE) return;
									bodies[index] = SolverBody{};
									bodies[index].Owner = entity;
									LoadBody(
										bodies[index],
										&transform,
										reader.Get<scene::Motion>(entity),
										&collider,
										&rigid,
										&physical,
										reader.Has<scene::Simulated>(entity)
									);
									loaded[index] = 1;
								},
								BODY_LOAD_GRAIN
							);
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
								body = SolverBody{};
								body.Owner = owners[index];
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
			// says what last step's constraints did to the ones awake. A body that
			// is in neither the list nor a sleeping set was not resting.
			const std::vector<RestingBody> &resting = PipelineInternals::Resting(*world);
			const float scale = state.LastDelta > 0.0f ? delta / state.LastDelta : 1.0f;
			state.Sleeping.resize(bodies.size());
			state.Held.resize(bodies.size());
			std::atomic<bool> sleeping{false};
			parallel::Jobs::For(
				bodies.size(),
				BODY_LOAD_GRAIN,
				[&](size_t begin, size_t end) {
					size_t cursor = FirstResting(resting, bodies[begin].Owner);
					for (size_t at = begin; at < end; at++) {
						SolverBody &body = bodies[at];
						state.Held[at] = body.LinearVelocity;
						state.Sleeping[at] = 0;
						while (cursor < resting.size() && resting[cursor].Owner.Id < body.Owner.Id)
							cursor++;
						if (!body.Movable) continue;
						if (cursor < resting.size() && resting[cursor].Owner == body.Owner) {
							state.Held[at] = body.LinearVelocity + resting[cursor].LastChange * scale;
						} else if (const RestingBody *row = state.Sleep.Sleeper(body.Owner)) {
							body.Asleep = true;
							state.Sleeping[at] = state.Sleep.Find(row->Island);
							sleeping.store(true, std::memory_order_relaxed);
						}
					}
				},
				BODY_LOAD_GRAIN
			);
			state.AnySleeping = sleeping.load(std::memory_order_relaxed);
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
			for (size_t at = 0; state.AnySleeping && at < manifolds.size(); at++) {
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

		// Adds the part sleepers whose awake neighbour now moves faster than
		// `WAKE_SPEED`, and forgets the watches of sleepers that woke. The two may
		// rest a speculative gap apart, which the broad phase does not pair a
		// moving body with a still one across, so no manifold would say so.
		void WatchedDisturbed(
			const PhysicsWorld &world,
			RigidSolverState &state,
			std::span<const SolverBody> bodies,
			std::vector<ecs::Entity> &disturbed
		) {
			std::erase_if(state.PartWatches, [&](const PartWatch &watch) {
				if (!world.Sleeping(watch.Sleeper)) return true;
				const auto found = std::lower_bound(
					bodies.begin(),
					bodies.end(),
					watch.Neighbour,
					[](const SolverBody &body, ecs::Entity owner) { return body.Owner.Id < owner.Id; }
				);
				if (found == bodies.end() || found->Owner != watch.Neighbour || found->Asleep) return false;
				const size_t index = static_cast<size_t>(found - bodies.begin());
				// As in `TouchSpeed`, a body at rest comes in with one step of
				// gravity, which `Held` takes off.
				const float linear =
					std::min(found->LinearVelocity.Magnitude(), state.Held[index].Magnitude());
				if (linear <= WAKE_SPEED && found->AngularVelocity.Magnitude() <= SLEEP_ANGULAR_SPEED)
					return false;
				disturbed.push_back(watch.Sleeper);
				return true;
			});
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
		if (PhysicsWorkActive(scope)) {
			const uint64_t work = SumOnWorkers(manifolds.size(), LOCATE_GRAIN, [&](size_t at) -> uint64_t {
				return 1 + static_cast<uint64_t>(manifolds[at].PointCount) * (SOLVER_ITERATIONS + 1);
			});
			ChargePhysicsWork(scope, PhysicsWorkStage::Solver, work);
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
			if (state.SleepInMovingIslands) WatchedDisturbed(*world, state, bodies, disturbed);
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
			state.Movable.resize(bodies.size());
			parallel::Jobs::For(
				bodies.size(),
				BODY_LOAD_GRAIN,
				[&](size_t begin, size_t end) {
					for (size_t at = begin; at < end; at++) {
						SolverBody &body = bodies[at];
						body.Parked = body.Movable && !body.Asleep && PhysicsBodyParked(window, body.Owner);
						// Asleep or parked is immovable for this tick, which is the
						// whole benefit: the impulse arithmetic treats it exactly as a
						// floor.
						if (body.Asleep || body.Parked) body.Movable = false;
						// And a floor that stands still. The velocity it waits with is
						// not one it moves at, and a contact would be driven by it.
						if (body.Parked) {
							body.LinearVelocity = core::Vector3::Zero;
							body.AngularVelocity = core::Vector3::Zero;
						}
						state.Movable[at] = body.Movable ? 1 : 0;
					}
				},
				BODY_LOAD_GRAIN
			);
		}
		const std::vector<std::pair<uint32_t, uint32_t>> &located = PipelineInternals::ManifoldBodies(*world);
		const std::vector<ecs::Entity> &owners = PipelineInternals::BodyOwners(*world);
		const std::vector<uint32_t> &lead = state.Lead;

		// --- prepare ---------------------------------------------------------
		RigidBlocks &blocks = state.Blocks;
		{
			ENGINE_PROFILE_CAT("physics.solve-prepare", core::ProfileCategory::Physics);
			state.Spent.assign(bodies.size(), 1.0f);
			state.Start.resize(bodies.size());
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
				const uint32_t at = state.BodyIndex.Find(owners, stopped.Owner);
				if (at == OwnerIndex::NONE) continue;
				state.Spent[at] = 0.0f;
				if (hit) state.Bends[at] = stopped.Normal;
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
				const auto mark = [](uint8_t &flag) {
					std::atomic_ref<uint8_t>(flag).store(1, std::memory_order_relaxed);
				};
				parallel::Jobs::For(
					manifolds.size(),
					LOCATE_GRAIN,
					[&](size_t begin, size_t end) {
						for (size_t at = begin; at < end; at++) {
							const uint32_t first = lead[located[at].first], second = lead[located[at].second];
							const ContactManifold &manifold = manifolds[at];
							if (manifold.Trigger || manifold.PointCount == 0 || first == second) continue;
							if (state.Movable[first] != 0 && state.Movable[second] != 0) {
								mark(crowded[first]);
								mark(crowded[second]);
								continue;
							}
							const uint32_t body = state.Movable[first] != 0 ? first : second;
							if (std::abs(manifold.Normal.Dot(state.Bends[body])) < ACROSS_HIT)
								mark(held[body]);
						}
					},
					LOCATE_GRAIN * 2
				);
				for (const JointedBody &jointed : state.Jointed) {
					const uint32_t at = state.BodyIndex.Find(owners, jointed.Body);
					if (at != OwnerIndex::NONE) crowded[at] = 1;
				}
				for (const StoppedBody &stopped : stops) {
					const uint32_t at = state.BodyIndex.Find(owners, stopped.Owner);
					if (at == OwnerIndex::NONE || stopped.Normal == core::Vector3{}) continue;
					if (held[at] != 0 && crowded[at] == 0)
						state.Across[at] = stopped.Fraction;
					else
						state.Bends[at] = core::Vector3{};
				}
			}
			// One that met something on the way moved only this far at the speed it
			// has now.
			for (const PlacedBody &placed : moved) {
				const uint32_t at = state.BodyIndex.Find(owners, placed.Owner);
				if (at == OwnerIndex::NONE) continue;
				state.Spent[at] = placed.Carried;
				state.Bends[at] = placed.Bend;
				state.Across[at] = 1.0f;
			}
			// A body woken just now was not moved this step either.
			for (const ecs::Entity roused : state.Roused) {
				const uint32_t at = state.BodyIndex.Find(owners, roused);
				if (at != OwnerIndex::NONE) state.Spent[at] = 0.0f;
			}
			// A body held by the same push as last step, a resting one above all,
			// starts where that solve left it. Both lists are sorted by owner.
			{
				const std::vector<RestingBody> &resting = PipelineInternals::Resting(*world);
				parallel::Jobs::For(
					bodies.size(),
					BODY_LOAD_GRAIN,
					[&](size_t begin, size_t end) {
						size_t cursor = FirstResting(resting, bodies[begin].Owner);
						for (size_t index = begin; index < end; index++) {
							const SolverBody &body = bodies[index];
							state.Start[index] = body.LinearVelocity;
							while (cursor < resting.size() && resting[cursor].Owner.Id < body.Owner.Id)
								cursor++;
							if (cursor == resting.size() || resting[cursor].Owner != body.Owner ||
								!body.Movable)
								continue;
							const core::Vector3 pushed = body.LinearVelocity - resting[cursor].LastLinear;
							const core::Vector3 left = pushed + resting[cursor].LastChange;
							if (left.Magnitude() <= SOLVER_STEADY_FRACTION * pushed.Magnitude())
								state.Start[index] = resting[cursor].LastLinear;
						}
					},
					BODY_LOAD_GRAIN
				);
			}

			// A trigger reports and never pushes, and two immovable bodies have
			// nothing to solve.
			state.Solid.resize(manifolds.size());
			state.ContactEdges.resize(manifolds.size());
			const size_t solids = KeepOnWorkers(
				manifolds.size(),
				LOCATE_GRAIN,
				[&](size_t at, size_t to) {
					const uint32_t first = lead[located[at].first], second = lead[located[at].second];
					const ContactManifold &manifold = manifolds[at];
					if (manifold.Trigger || manifold.PointCount == 0 || first == second ||
						(state.Movable[first] == 0 && state.Movable[second] == 0))
						return false;
					state.Solid[to] = static_cast<uint32_t>(at);
					state.ContactEdges[to] = BlockEdge{first, second};
					return true;
				},
				[&](size_t from, size_t to, size_t count) {
					std::copy_n(state.Solid.data() + from, count, state.Solid.data() + to);
					std::copy_n(state.ContactEdges.data() + from, count, state.ContactEdges.data() + to);
				}
			);
			state.Solid.resize(solids);
			state.ContactEdges.resize(solids);
			PrepareJoints(state, bodies, delta);
			{
				ENGINE_PROFILE_CAT("physics.solve-order", core::ProfileCategory::Physics);
				OrderBlocks(state.Movable, state.ContactEdges, state.PackEdges, state.Order, blocks);
			}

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
			{
				ENGINE_PROFILE_CAT("physics.solve-link", core::ProfileCategory::Physics);
				LinkBlocks(state.Order, blocks);
			}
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
							const core::Vector3 owed =
								blocks.Velocities[slot].Linear - blocks.Kept[slot].Linear +
								share.Of(blocks.Kept[slot].Linear - body.LinearVelocity);
							body.CorrectionLinear = owed - share.Bend * share.Bend.Dot(owed);
						} else if (spent > 0.0f) {
							// What pushes it out of an overlap is owed whole, and
							// only the share of the step it moved for is redone.
							const BlockVelocity &kept = blocks.Kept[slot];
							const BlockVelocity &pushed = blocks.Velocities[slot];
							body.CorrectionLinear =
								pushed.Linear - kept.Linear + share.Of(kept.Linear - body.LinearVelocity);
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
			parallel::Jobs::For(
				state.Solid.size(),
				LOCATE_GRAIN,
				[&](size_t begin, size_t end) {
					for (size_t solid = begin; solid < end; solid++)
						state.ImpulseStart[solid] = manifolds[state.Solid[solid]].PointCount;
				},
				LOCATE_GRAIN * 2
			);
			uint32_t rows = 0;
			for (uint32_t &start : state.ImpulseStart)
				rows += std::exchange(start, rows);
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

			// An island sleeps whole unless `SleepInMovingIslands`: a body at rest
			// beside a moving one would only be woken by it on the next step.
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
			state.BodyRest.resize(bodies.size());
			parallel::Jobs::For(
				bodies.size(),
				BODY_LOAD_GRAIN,
				[&](size_t begin, size_t end) {
					size_t cursor = FirstResting(resting, bodies[begin].Owner);
					for (size_t index = begin; index < end; index++) {
						const SolverBody &body = bodies[index];
						if (!body.Movable) continue;
						while (cursor < resting.size() && resting[cursor].Owner.Id < body.Owner.Id)
							cursor++;
						// Woken this step: it has to settle all over again.
						const bool known = cursor < resting.size() && resting[cursor].Owner == body.Owner;
						const float rest =
							settled(body) ? (known ? resting[cursor].RestingSeconds : 0.0f) + delta : 0.0f;
						state.BodyRest[index] = rest;
						const uint32_t island = state.Order.Island[index];
						if (island == BlockOrder::NONE) continue;
						const std::atomic_ref<float> least(state.IslandRest[island]);
						float seen = least.load(std::memory_order_relaxed);
						while (rest < seen &&
							   !least.compare_exchange_weak(seen, rest, std::memory_order_relaxed)) {}
					}
				},
				BODY_LOAD_GRAIN
			);

			SettleIslands(*world, state, state.IslandRest, state.Sleeping, delta, state.IslandGroup);
			if (state.SleepInMovingIslands)
				SettlePartsOfIslands(
					*world, state, state.BodyRest, state.IslandRest, state.Sleeping, delta, state.PartSet
				);
			const bool parts = state.SleepInMovingIslands;

			// Each run of bodies, and the rows of the old list from its first body to
			// the next run's, makes its piece of the new list. What it says to the
			// sleeping sets waits for the owner, in body order.
			struct Run {
				std::vector<RestingBody> Kept;
				// Bodies that lie down, and, not marked asleep, immovable ones that
				// may still be listed.
				std::vector<RestingBody> Sleep;
				size_t First = 0;
			};
			static thread_local std::vector<Run> ownerRuns;
			std::vector<Run> &runs = ownerRuns;
			const size_t runCount =
				std::max<size_t>(1, (bodies.size() + BODY_LOAD_GRAIN - 1) / BODY_LOAD_GRAIN);
			if (runs.size() < runCount) runs.resize(runCount);
			const PhysicsWorkBudget *window = scope.Budget;
			const auto settle = [&](size_t at) {
				Run &run = runs[at];
				run.Kept.clear();
				run.Sleep.clear();
				const size_t begin = at * BODY_LOAD_GRAIN;
				const size_t end = std::min(begin + BODY_LOAD_GRAIN, bodies.size());
				size_t carried = at == 0 ? 0 : FirstResting(resting, bodies[begin].Owner);
				const auto carryUntil = [&](uint64_t limit) {
					while (carried < resting.size() && resting[carried].Owner.Id < limit) {
						const RestingBody &existing = resting[carried];
						// A parked body was not simulated and so cannot have stopped
						// resting.
						if (PhysicsBodyParked(window, existing.Owner) && store.Alive(existing.Owner))
							run.Kept.push_back(existing);
						carried++;
					}
				};
				for (size_t index = begin; index < end; index++) {
					SolverBody &body = bodies[index];
					carryUntil(body.Owner.Id);

					RestingBody entry{body.Owner};
					const bool known = carried < resting.size() && resting[carried].Owner == body.Owner;
					if (known) {
						entry = resting[carried];
						carried++;
					}

					// A parked body was not simulated, so its resting time stands.
					if (body.Parked) {
						if (known) run.Kept.push_back(entry);
						continue;
					}

					// Nothing woke it, so it sleeps on as it lay down.
					if (body.Asleep) continue;

					// Only a dynamic body sleeps. A kinematic one is moved by whoever
					// owns it, and taking its `scene::Motion` away would stop that
					// owner's writes from moving anything.
					if (!body.Movable) {
						if (state.Sleep.Sleeper(body.Owner)) run.Sleep.push_back(RestingBody{body.Owner});
						continue;
					}

					entry.RestingSeconds = state.BodyRest[index];
					const uint32_t island = state.Order.Island[index];
					entry.Island = island == BlockOrder::NONE ? 0 : state.IslandGroup[island];
					if (parts && entry.Island == 0 && island != BlockOrder::NONE)
						entry.Island = state.PartSet[index];
					entry.Asleep = island == BlockOrder::NONE ? entry.RestingSeconds >= SLEEP_SETTLE_SECONDS
															  : entry.Island != 0;
					const uint32_t slot = state.Order.Slot[index];
					entry.LastLinear = body.LinearVelocity;
					entry.LastChange = slot < state.Order.MovableSlots
										   ? body.LinearVelocity - blocks.Inertias[slot].TargetLinear
										   : core::Vector3{};
					// Publish takes the `Motion` of a body marked asleep here.
					body.Asleep = entry.Asleep;
					(entry.Asleep ? run.Sleep : run.Kept).push_back(entry);
				}
				carryUntil(end == bodies.size() ? UINT64_MAX : bodies[end].Owner.Id);
			};
			parallel::Jobs::For(
				runCount,
				1,
				[&](size_t first, size_t last) {
					for (size_t at = first; at < last; at++)
						settle(at);
				},
				2
			);
			size_t restingCount = 0;
			for (size_t at = 0; at < runCount; at++) {
				runs[at].First = restingCount;
				restingCount += runs[at].Kept.size();
				for (const RestingBody &entry : runs[at].Sleep) {
					if (entry.Asleep) {
						state.Sleep.Lay(entry);
					} else if (const RestingBody *row = state.Sleep.Sleeper(entry.Owner)) {
						state.Sleep.Disturb(row->Island);
						state.Sleep.Lift(entry.Owner);
					}
				}
			}
			restingNext.resize(restingCount);
			parallel::Jobs::For(
				runCount,
				1,
				[&](size_t first, size_t last) {
					for (size_t at = first; at < last; at++)
						std::copy(
							runs[at].Kept.begin(),
							runs[at].Kept.end(),
							restingNext.begin() + static_cast<std::ptrdiff_t>(runs[at].First)
						);
				},
				2
			);

			std::swap(resting, restingNext);
			CompactIslands(state);
			PipelineInternals::Counters(*world).SleepingIslands = state.Sleep.Live;
		}
	}

	void SetSleepInMovingIslands(ecs::Store &store, bool on) {
		if (PhysicsWorld *world = PreparedWorldMutable(store))
			PipelineInternals::Solver(*world).SleepInMovingIslands = on;
	}

}
