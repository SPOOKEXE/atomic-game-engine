#include "Assemblies.hpp"
#include "Inertia.hpp"
#include "JointsInternal.hpp"
#include "LiveWelds.hpp"
#include "ObservationInternal.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "RootScope.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Integrate.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Welds.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/MotorRigs.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/content/ShapedColliders.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace engine::physics {

	namespace welds {
		using core::CFrame;
		using core::Vector3;
		using ecs::Entity;
		using ecs::NULL_ENTITY;

		constexpr uint32_t NONE = UINT32_MAX;

		// How far two routes to one part may disagree before the welds on them
		// contradict each other, in metres and radians. Captured welds agree to
		// a rounding error.
		constexpr float CYCLE_DISTANCE = 0.005f;
		constexpr float CYCLE_ANGLE = 0.01f;

		// Whether `entity` is an instance in the scope's physics root, read
		// from the membership markers rather than an ancestor walk.
		bool InRoot(ecs::Store &store, const PhysicsScope &scope, Entity entity) {
			ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
			return store.Has<ecs::Hierarchy>(entity) && InScope(store, entity, scope);
		}

		// Whether both ends of a link are anchored. Neither follows the other, so
		// the link does nothing, and the offset it holds is the one its parts have
		// when the first of them is let go.
		bool Still(const ecs::Store &store, Entity part0, Entity part1) {
			return !store.Has<scene::Simulated>(part0) && !store.Has<scene::Simulated>(part1);
		}

		// Whether a link joins two parts of the scope's root. A link whose
		// parts another root simulates is refused and reported once. The
		// primary root of a world with no Workspace links nothing.
		//
		// @param refused Set when a link was refused.
		bool ActiveLink(
			ecs::Store &store,
			const PhysicsScope &scope,
			Entity owner,
			Entity part0,
			Entity part1,
			const char *kind,
			bool &refused
		) {
			if (scope.Root == NULL_ENTITY || part0 == NULL_ENTITY || part1 == NULL_ENTITY || part0 == part1 ||
				store.Get<scene::Transform>(part0) == nullptr ||
				store.Get<scene::Transform>(part1) == nullptr || !InRoot(store, scope, owner))
				return false;
			if (InRoot(store, scope, part0) && InRoot(store, scope, part1)) return true;
			const bool simulated = store.Has<ecs::Hierarchy>(part0) && store.Has<ecs::Hierarchy>(part1) &&
								   !scene::PhysicsInert(store, part0) && !scene::PhysicsInert(store, part1);
			if (simulated) ReportCrossRootJoint(scope.Joints, owner, kind);
			refused = refused || simulated;
			return false;
		}

		uint32_t IndexOf(const std::vector<RigidNode> &nodes, Entity part) {
			const auto found =
				std::lower_bound(nodes.begin(), nodes.end(), part, [](const RigidNode &node, Entity wanted) {
					return node.Part.Id < wanted.Id;
				});
			return found != nodes.end() && found->Part == part ? static_cast<uint32_t>(found - nodes.begin())
															   : NONE;
		}

		bool Agrees(const CFrame &first, const CFrame &second) {
			if ((first.Position - second.Position).Magnitude() > CYCLE_DISTANCE) return false;
			const float same = std::abs(glm::dot(first.Rotation(), second.Rotation()));
			return 2.0f * std::acos(std::min(same, 1.0f)) <= CYCLE_ANGLE;
		}

		// How strongly a part claims to lead its assembly: what nothing moves
		// first, then what moves itself, then anything else.
		int RootRank(const ecs::Store &store, Entity part) {
			if (!store.Has<scene::Simulated>(part)) return 0;
			const scene::RigidBody *body = store.Get<scene::RigidBody>(part);
			if (body == nullptr || body->Kind != scene::BodyKind::Dynamic ||
				store.Has<scene::CharacterRoot>(part))
				return 1;
			return 2;
		}

		// Adds `mass` kilograms at `offset` to an inertia tensor.
		void AddPoint(float (&tensor)[6], float mass, const Vector3 &offset) {
			const float x = offset.X, y = offset.Y, z = offset.Z;
			tensor[0] += mass * (y * y + z * z);
			tensor[1] += mass * (x * x + z * z);
			tensor[2] += mass * (x * x + y * y);
			tensor[3] -= mass * x * y;
			tensor[4] -= mass * x * z;
			tensor[5] -= mass * y * z;
		}

		// What the part weighs, in its root's axes.
		void Weigh(
			const ecs::Store &store, const scene::ColliderShapes &shapes, AssemblyMember &member, bool &turns
		) {
			member.Centre = member.Local.Position;
			member.Mass = 0.0f;
			std::ranges::fill(member.Inertia, 0.0f);
			const scene::RigidBody *body = store.Get<scene::RigidBody>(member.Part);
			const scene::Collider *collider = store.Get<scene::Collider>(member.Part);
			if (body == nullptr || collider == nullptr || body->Kind != scene::BodyKind::Dynamic) return;
			const float mass = scene::MassOf(
				*collider, *body, store.Get<scene::PhysicsProperties>(member.Part), shapes, member.Part
			);
			if (!(mass > 0.0f) || !std::isfinite(mass)) return;
			member.Mass = mass;
			if (const collision::CompoundHull *compound = CompoundOf(shapes, member.Part, *collider)) {
				float inertia[6];
				CompoundInertia(*compound, mass, inertia);
				TurnTensor(inertia, member.Local, member.Inertia);
				member.Centre = member.Local.PointToWorldSpace(compound->Mass.Centre);
				return;
			}
			const Vector3 inverse = InverseInertiaOf(*collider, mass);
			if (inverse.X > 0.0f && inverse.Y > 0.0f && inverse.Z > 0.0f)
				InertiaTensor(inverse, member.Local, member.Inertia);
			else
				turns = false;
		}

		// Wakes a part and gives it back the motion a sleeper lacks.
		void Rouse(ecs::Store &store, PhysicsWorld &world, Entity part) {
			world.Wake(part);
			const scene::RigidBody *body = store.Get<scene::RigidBody>(part);
			if (body != nullptr && body->Kind == scene::BodyKind::Dynamic &&
				store.Has<scene::Simulated>(part) && !store.Has<scene::Motion>(part))
				store.Set(part, scene::Motion{});
		}

		// Wakes every part whose root is not what it was: it, what it left and
		// what it joined may all have been asleep. Roots that gained or lost one
		// are added to `changed`.
		void RouseChanged(
			ecs::Store &store,
			PhysicsWorld &world,
			const std::vector<RigidNode> &before,
			const std::vector<RigidNode> &after,
			std::vector<Entity> &changed
		) {
			const auto rouse = [&](const RigidNode &node) {
				for (const Entity part : {node.Part, node.Root})
					if (store.Alive(part)) Rouse(store, world, part);
				changed.push_back(node.Root);
			};
			size_t old = 0, now = 0;
			while (old < before.size() || now < after.size()) {
				const bool left =
					now == after.size() || (old < before.size() && before[old].Part.Id < after[now].Part.Id);
				const bool joined =
					old == before.size() || (now < after.size() && after[now].Part.Id < before[old].Part.Id);
				if (!left && !joined && before[old].Root == after[now].Root) {
					old++;
					now++;
					continue;
				}
				if (!joined) rouse(before[old++]);
				if (!left) rouse(after[now++]);
			}
			std::sort(changed.begin(), changed.end(), [](Entity a, Entity b) { return a.Id < b.Id; });
			changed.erase(std::unique(changed.begin(), changed.end()), changed.end());
		}

		// Reports a set of welds that contradict each other, once for as long as
		// they do.
		void ReportCycle(JointState *state, std::vector<uint64_t> &seen, const std::vector<Entity> &owners) {
			const uint64_t lowest = std::min_element(owners.begin(), owners.end(), [](Entity a, Entity b) {
										return a.Id < b.Id;
									})->Id;
			seen.push_back(lowest);
			if (state != nullptr &&
				std::find(state->CyclesReported.begin(), state->CyclesReported.end(), lowest) !=
					state->CyclesReported.end())
				return;
			std::string ids;
			for (const Entity owner : owners)
				ids += (ids.empty() ? "" : ", ") + std::to_string(owner.Id);
			ENGINE_WARN(
				"welds {} join the same parts in places that disagree; all of them are switched off until "
				"they agree",
				ids
			);
		}

		// Joins nodes into components and places each from its root. Links that
		// contradict the ones before them take their whole cycle out and are
		// marked in `off`.
		//
		// @param alone Parts that are an assembly whether or not a link names them.
		// @return Whether any link was switched off.
		bool Connect(
			ecs::Store &store,
			const PhysicsScope &scope,
			const std::vector<RigidEdge> &edges,
			const std::vector<Entity> &alone,
			std::vector<uint8_t> &off,
			std::vector<RigidNode> &nodes,
			AssemblySet &set,
			std::vector<uint64_t> &cycles
		) {
			nodes.clear();
			set.List.clear();
			set.Members.clear();
			for (size_t at = 0; at < edges.size(); at++) {
				if (off[at] != 0) continue;
				nodes.push_back(RigidNode{edges[at].Part0, NULL_ENTITY});
				nodes.push_back(RigidNode{edges[at].Part1, NULL_ENTITY});
			}
			for (const Entity part : alone)
				nodes.push_back(RigidNode{part, NULL_ENTITY});
			std::sort(nodes.begin(), nodes.end(), [](const RigidNode &a, const RigidNode &b) {
				return a.Part.Id < b.Part.Id;
			});
			nodes.erase(
				std::unique(
					nodes.begin(),
					nodes.end(),
					[](const RigidNode &a, const RigidNode &b) { return a.Part == b.Part; }
				),
				nodes.end()
			);
			ChargePhysicsWork(scope, PhysicsWorkStage::Welds, nodes.size() * 3 + edges.size() * 3);

			// Each part's links, in link order.
			const uint32_t count = static_cast<uint32_t>(nodes.size());
			std::vector<std::pair<uint32_t, uint32_t>> ends(edges.size(), {NONE, NONE});
			std::vector<uint32_t> start(static_cast<size_t>(count) + 1, 0);
			for (size_t at = 0; at < edges.size(); at++) {
				if (off[at] != 0) continue;
				ends[at] = {IndexOf(nodes, edges[at].Part0), IndexOf(nodes, edges[at].Part1)};
				start[ends[at].first + 1]++;
				start[ends[at].second + 1]++;
			}
			for (uint32_t node = 0; node < count; node++)
				start[node + 1] += start[node];
			std::vector<uint32_t> links(start[count]);
			std::vector<uint32_t> cursor(start.begin(), start.end() - 1);
			for (uint32_t at = 0; at < edges.size(); at++) {
				if (off[at] != 0) continue;
				links[cursor[ends[at].first]++] = at;
				links[cursor[ends[at].second]++] = at;
			}

			bool contradicted = false;
			std::vector<uint32_t> parent(count, NONE), reached(count, NONE), queue, component;
			std::vector<uint32_t> depth(count, 0);
			std::vector<uint8_t> seen(count, 0);
			for (uint32_t first = 0; first < count; first++) {
				if (seen[first] != 0) continue;
				// The component, and the part that leads it.
				component.assign(1, first);
				seen[first] = 1;
				for (size_t at = 0; at < component.size(); at++) {
					const uint32_t node = component[at];
					for (uint32_t link = start[node]; link < start[node + 1]; link++) {
						const auto [a, b] = ends[links[link]];
						const uint32_t other = a == node ? b : a;
						if (seen[other] != 0) continue;
						seen[other] = 1;
						component.push_back(other);
					}
				}
				uint32_t root = first;
				int rank = RootRank(store, nodes[first].Part);
				for (const uint32_t node : component) {
					const int claim = RootRank(store, nodes[node].Part);
					if (claim < rank || (claim == rank && node < root)) {
						root = node;
						rank = claim;
					}
				}

				// Outwards from the root, nearest first, links in their own order.
				const size_t begin = set.Members.size();
				queue.assign(1, root);
				reached[root] = root;
				nodes[root].Frame = CFrame{};
				for (size_t at = 0; at < queue.size(); at++) {
					const uint32_t node = queue[at];
					nodes[node].Root = nodes[root].Part;
					set.Members.push_back(AssemblyMember{nodes[node].Part, nodes[node].Frame});
					for (uint32_t link = start[node]; link < start[node + 1]; link++) {
						const uint32_t index = links[link];
						const auto [a, b] = ends[index];
						const uint32_t other = a == node ? b : a;
						const CFrame frame =
							nodes[node].Frame *
							(a == node ? edges[index].Part0ToPart1 : edges[index].Part0ToPart1.Inverse());
						if (reached[other] == NONE) {
							reached[other] = node;
							parent[other] = index;
							depth[other] = depth[node] + 1;
							nodes[other].Frame = frame;
							queue.push_back(other);
							continue;
						}
						if (index == parent[node] || Agrees(nodes[other].Frame, frame) || off[index] != 0)
							continue;
						// Two routes to one part that end in different places:
						// every link on the way round is part of the disagreement.
						contradicted = true;
						std::vector<Entity> owners{edges[index].Owner};
						off[index] = 1;
						uint32_t left = node, right = other;
						while (left != right) {
							uint32_t &deeper = depth[left] >= depth[right] ? left : right;
							owners.push_back(edges[parent[deeper]].Owner);
							off[parent[deeper]] = 1;
							deeper = reached[deeper];
						}
						ReportCycle(scope.Joints, cycles, owners);
					}
				}
				RigidAssembly assembly;
				assembly.Root = nodes[root].Part;
				assembly.FirstMember = static_cast<uint32_t>(begin);
				assembly.MemberCount = static_cast<uint32_t>(set.Members.size() - begin);
				assembly.Movable = rank == 2;
				set.List.push_back(assembly);
			}
			std::sort(set.List.begin(), set.List.end(), [](const RigidAssembly &a, const RigidAssembly &b) {
				return a.Root.Id < b.Root.Id;
			});
			return contradicted;
		}

		// The velocity at `offset` from a body's centre.
		Vector3 At(const Vector3 &linear, const Vector3 &angular, const Vector3 &offset) {
			return linear + angular.Cross(offset);
		}

		// Calls `visit` with each weld of the root: those in `live` for Workspace,
		// every row for any other.
		template <class Joint, class Visit>
		void
		EachWeld(ecs::Store &store, const PhysicsScope &scope, std::span<const Entity> live, Visit &&visit) {
			if (scope.Primary) {
				for (const Entity owner : live)
					visit(owner, *store.Get<Joint>(owner));
				return;
			}
			Scoped(store.Query<const Joint>(), scope).Each([&](Entity owner, const Joint &joint) {
				if (InScopeRow(store, owner, scope) && !scene::MovesBone(store, owner)) visit(owner, joint);
			});
		}

		// The parts whose centre of mass is not where their frame is.
		std::vector<Entity>
		LoneParts(ecs::Store &store, const PhysicsScope &scope, const scene::ColliderShapes &shapes) {
			std::vector<Entity> alone;
			const scene::CollisionShapes *named = scene::CollisionShapesOf(store);
			if (named == nullptr || named->CompoundCount() == 0) return alone;
			const std::span<const Entity> owners = scene::ShapedCollidersOf(store).CompoundOwners();
			for (const Entity part : owners) {
				const auto *body = store.Get<scene::RigidBody>(part);
				if (body == nullptr || body->Kind != scene::BodyKind::Dynamic ||
					!store.Has<scene::Simulated>(part) || store.Has<scene::CharacterRoot>(part) ||
					store.Get<scene::Transform>(part) == nullptr || !InScope(store, part, scope) ||
					CompoundOf(shapes, part, *store.Get<scene::Collider>(part)) == nullptr)
					continue;
				ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
				alone.push_back(part);
			}
			return alone;
		}

		// Whether each of `owners` still says what it did, byte for byte.
		template <class Joint>
		bool Says(const ecs::Store &store, std::span<const Entity> owners, const std::vector<Joint> &said) {
			static_assert(std::is_trivially_copyable_v<Joint>);
			for (size_t at = 0; at < owners.size(); at++) {
				const Joint *joint = store.Get<Joint>(owners[at]);
				if (joint == nullptr || std::memcmp(joint, &said[at], sizeof(Joint)) != 0) return false;
			}
			return true;
		}

		bool IsDynamic(const ecs::Store &store, Entity part) {
			const auto *body = store.Get<scene::RigidBody>(part);
			return body != nullptr && body->Kind == scene::BodyKind::Dynamic;
		}

		// What the search for assemblies reads that is one value for the world.
		// Not valid where nothing tells which rows came and went.
		AssemblySource SourceNow(ecs::Store &store, const PhysicsScope &scope) {
			AssemblySource now;
			// A stamp makes the journal, and a resource added during a stage would
			// move the ones `scope` points at.
			if (!scope.Primary || store.Resource<ecs::MembershipJournal>() == nullptr) return now;
			const std::array subjects{
				ecs::Components::Of<scene::Simulated>(),
				ecs::Components::Of<scene::Transform>(),
				ecs::Components::Of<scene::RigidBody>(),
				ecs::Components::Of<scene::CharacterRoot>(),
				ecs::Components::Of<ecs::Hierarchy>(),
				ecs::Components::Of<scene::OutsideWorld>(),
				ecs::Components::Of<scene::PhysicsRootMember>(),
			};
			now.Valid = true;
			now.Counted = PhysicsWorkActive(scope);
			now.Store = store.Identity();
			now.Root = scope.Root;
			const auto *admission = store.Resource<scene::JointAdmission>();
			now.LastAdmitted = admission == nullptr ? UINT64_MAX : admission->LastAdmitted;
			now.Rows = ecs::MembershipStamp(store, subjects);
			return now;
		}

		// Whether a search now would find the assemblies `kept` was filled for.
		bool Holds(
			const ecs::Store &store,
			const AssemblySource &kept,
			const AssemblySource &now,
			const LiveWelds &live,
			const std::vector<Entity> &alone,
			const AssemblySet &set
		) {
			if (!kept.Valid || !now.Valid || kept.Counted != now.Counted || kept.Store != now.Store ||
				kept.Root != now.Root || kept.LastAdmitted != now.LastAdmitted || !(kept.Rows == now.Rows) ||
				kept.Alone != alone || kept.Dynamic.size() != set.Members.size() ||
				!std::ranges::equal(kept.JointOwners, live.Joints()) ||
				!std::ranges::equal(kept.WeldOwners, live.Constraints()) ||
				!Says(store, live.Joints(), kept.Joints) || !Says(store, live.Constraints(), kept.Welds))
				return false;
			for (size_t at = 0; at < set.Members.size(); at++)
				if (IsDynamic(store, set.Members[at].Part) != (kept.Dynamic[at] != 0)) return false;
			return true;
		}

		template <class Joint>
		void Note(
			const ecs::Store &store,
			std::span<const Entity> live,
			std::vector<Entity> &owners,
			std::vector<Joint> &said
		) {
			owners.assign(live.begin(), live.end());
			said.clear();
			for (const Entity owner : live)
				said.push_back(*store.Get<Joint>(owner));
		}

		// Finds the welds that hold, the parts they join and where each stands from
		// its root.
		//
		// @param changed Filled with the roots whose members are not last step's.
		// @return Whether the answer stands for as long as what it read does. It
		//         does not while a weld is reported, which each step has to repeat.
		bool Search(
			ecs::Store &store,
			const PhysicsScope &scope,
			const std::vector<Entity> &alone,
			std::vector<Entity> &changed
		) {
			PhysicsWorld *world = scope.World;
			std::vector<RigidEdge> &edges = PipelineInternals::RigidEdges(*world);
			std::vector<RigidNode> &nodes = PipelineInternals::RigidNodes(*world);
			std::vector<WeldPose> &poses = PipelineInternals::WeldPoses(*world);
			std::vector<WeldPose> &nextPoses = PipelineInternals::WeldPosesNext(*world);
			AssemblySet &set = PipelineInternals::Solver(*world).Assemblies;
			edges.clear();
			nextPoses.clear();

			// Only this root's joints; see `scene/WorldMembership.hpp`. Workspace's
			// come from the list of those that hold something that can move.
			const LiveWelds &live = PipelineInternals::Solver(*world).Welds;
			bool refused = false;
			EachWeld<scene::JointInstance>(
				store, scope, live.Joints(), [&](Entity owner, const scene::JointInstance &joint) {
					ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
					if (!joint.Enabled || Still(store, joint.Part0, joint.Part1) ||
						!PhysicsJointAdmitted(store, scope, owner) ||
						!ActiveLink(store, scope, owner, joint.Part0, joint.Part1, "joint", refused)) {
						return;
					}
					edges.push_back(
						RigidEdge{owner, joint.Part0, joint.Part1, joint.C0 * joint.C1.Inverse()}
					);
				}
			);

			EachWeld<scene::WeldConstraint>(
				store, scope, live.Constraints(), [&](Entity owner, const scene::WeldConstraint &joint) {
					ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
					if (Still(store, joint.Part0, joint.Part1) ||
						!ActiveLink(store, scope, owner, joint.Part0, joint.Part1, "weld", refused)) {
						return;
					}

					const auto found = std::lower_bound(
						poses.begin(), poses.end(), owner, [](const WeldPose &pose, Entity wanted) {
							return pose.Owner.Id < wanted.Id;
						}
					);
					WeldPose pose;
					if (found != poses.end() && found->Owner == owner && found->Part0 == joint.Part0 &&
						found->Part1 == joint.Part1) {
						pose = *found;
					} else {
						const scene::Transform &first = *store.Get<scene::Transform>(joint.Part0);
						const scene::Transform &second = *store.Get<scene::Transform>(joint.Part1);
						pose = WeldPose{
							owner, joint.Part0, joint.Part1, first.Frame.ToObjectSpace(second.Frame)
						};
					}
					// A weld past the joint cap keeps its pose, as a disabled one does,
					// so it snaps back to the same offset once admitted again.
					nextPoses.push_back(pose);
					if (joint.Enabled && PhysicsJointAdmitted(store, scope, owner)) {
						edges.push_back(RigidEdge{owner, joint.Part0, joint.Part1, pose.Part0ToPart1});
					}
				}
			);

			std::sort(nextPoses.begin(), nextPoses.end(), [](const WeldPose &a, const WeldPose &b) {
				return a.Owner.Id < b.Owner.Id;
			});
			poses.swap(nextPoses);
			std::sort(edges.begin(), edges.end(), [](const RigidEdge &a, const RigidEdge &b) {
				return a.Owner.Id < b.Owner.Id;
			});

			std::vector<RigidNode> before;
			before.swap(nodes);
			std::vector<uint8_t> off(edges.size(), 0);
			std::vector<uint64_t> cycles;
			// What is left after a contradiction is taken out agrees with itself.
			const bool contradicted = Connect(store, scope, edges, alone, off, nodes, set, cycles);
			if (contradicted) (void)Connect(store, scope, edges, alone, off, nodes, set, cycles);
			if (scope.Joints != nullptr) scope.Joints->CyclesReported.swap(cycles);
			RouseChanged(store, *world, before, nodes, changed);
			return !refused && !contradicted;
		}

		// Finds this step's assemblies and weighs them. The search is kept while
		// nothing it read is different; what a part weighs is read every step,
		// since a script may write a size or a density without a mark.
		//
		// @param changed Filled with the roots whose members are not last step's.
		void Gather(ecs::Store &store, const PhysicsScope &scope, std::vector<Entity> &changed) {
			RigidSolverState &state = PipelineInternals::Solver(*scope.World);
			AssemblySet &set = state.Assemblies;
			AssemblySource &kept = state.AssembledFrom;
			const scene::ColliderShapes shapes(store);
			{
				ENGINE_PROFILE_CAT("physics.welds-find", core::ProfileCategory::Physics);
				if (scope.Primary) state.Welds.Sync(store);
				std::vector<Entity> alone = LoneParts(store, scope, shapes);
				const AssemblySource now = SourceNow(store, scope);
				if (Holds(store, kept, now, state.Welds, alone, set)) {
					ChargePhysicsWork(scope, PhysicsWorkStage::Welds, kept.Work);
				} else {
					ENGINE_PROFILE_CAT("physics.welds-search", core::ProfileCategory::Physics);
					ENGINE_DELTA("physics.welds.search");
					// Stays so when the search runs out of budget halfway.
					kept.Valid = false;
					const uint64_t before = scope.Budget == nullptr ? 0 : scope.Budget->Used;
					if (Search(store, scope, alone, changed) && now.Valid) {
						kept.Valid = true;
						kept.Counted = now.Counted;
						kept.Store = now.Store;
						kept.Root = now.Root;
						kept.LastAdmitted = now.LastAdmitted;
						kept.Rows = now.Rows;
						Note(store, state.Welds.Joints(), kept.JointOwners, kept.Joints);
						Note(store, state.Welds.Constraints(), kept.WeldOwners, kept.Welds);
						kept.Alone = std::move(alone);
						kept.Dynamic.clear();
						for (const AssemblyMember &member : set.Members)
							kept.Dynamic.push_back(IsDynamic(store, member.Part) ? 1 : 0);
						kept.Work = scope.Budget == nullptr ? 0 : scope.Budget->Used - before;
					}
				}
			}

			ENGINE_PROFILE_CAT("physics.welds-weigh", core::ProfileCategory::Physics);
			if (!set.List.empty())
				ENGINE_DELTA_ROWS("physics.welds.weigh", set.Members.size(), changed.size());
			for (RigidAssembly &assembly : set.List) {
				ChargePhysicsWork(scope, PhysicsWorkStage::Welds, assembly.MemberCount);
				assembly.Began = store.Get<scene::Transform>(assembly.Root)->Frame;
				assembly.Movable = RootRank(store, assembly.Root) == 2;
				assembly.Turns = false;
				assembly.Mass = 0.0f;
				assembly.Centre = {};
				assembly.Linear = {};
				std::ranges::fill(assembly.Inertia, 0.0f);
				if (!assembly.Movable) continue;
				bool turns = true;
				Vector3 moment;
				for (uint32_t at = 0; at < assembly.MemberCount; at++) {
					AssemblyMember &member = set.Members[assembly.FirstMember + at];
					Weigh(store, shapes, member, turns);
					assembly.Mass += member.Mass;
					moment = moment + member.Centre * member.Mass;
				}
				if (!(assembly.Mass > 0.0f) || !std::isfinite(assembly.Mass)) {
					assembly.Movable = false;
					continue;
				}
				assembly.Centre = moment / assembly.Mass;
				assembly.Turns = turns;
				for (uint32_t at = 0; at < assembly.MemberCount; at++) {
					const AssemblyMember &member = set.Members[assembly.FirstMember + at];
					for (size_t entry = 0; entry < 6; entry++)
						assembly.Inertia[entry] += member.Inertia[entry];
					AddPoint(assembly.Inertia, member.Mass, member.Centre - assembly.Centre);
				}
			}
		}

		// Writes a part's motion. Only `publish` claims it as a change.
		void GiveMotion(ecs::Store &store, Entity part, const scene::Motion &motion, bool publish) {
			scene::Motion *present = publish ? nullptr : store.GetMutable<scene::Motion>(part);
			if (present != nullptr)
				*present = motion;
			else
				store.Set(part, motion);
		}

		// Gives every member the velocity field of `part`'s motion.
		void
		FollowMotion(ecs::Store &store, const AssemblySet &set, const RigidAssembly &assembly, Entity part) {
			const scene::Motion *given = store.Get<scene::Motion>(part);
			const scene::Transform *from = store.Get<scene::Transform>(part);
			if (given == nullptr || from == nullptr) return;
			const scene::Motion motion = *given;
			const Vector3 origin = from->Frame.Position;
			for (uint32_t at = 0; at < assembly.MemberCount; at++) {
				const Entity member = set.Members[assembly.FirstMember + at].Part;
				const scene::Transform *transform = store.Get<scene::Transform>(member);
				if (member == part || transform == nullptr) continue;
				const Vector3 offset = transform->Frame.Position - origin;
				store.Set(member, scene::Motion{At(motion.Linear, motion.Angular, offset), motion.Angular});
			}
		}

		// Gives every member of a moving assembly the motion the whole has. One
		// member that moves wakes the rest.
		void Share(ecs::Store &store, PhysicsWorld &world, const AssemblySet &set, RigidAssembly &assembly) {
			bool moving = false, resting = false;
			for (uint32_t at = 0; at < assembly.MemberCount; at++) {
				const bool has = store.Has<scene::Motion>(set.Members[assembly.FirstMember + at].Part);
				moving = moving || has;
				resting = resting || !has;
			}
			assembly.Linear = {};
			if (!moving) return;
			if (resting) world.Wake(assembly.Root);

			// Momentum about the centre of mass, in the root's axes.
			const CFrame &frame = assembly.Began;
			Vector3 push, spin;
			for (uint32_t at = 0; at < assembly.MemberCount; at++) {
				const AssemblyMember &member = set.Members[assembly.FirstMember + at];
				const scene::Motion *motion = store.Get<scene::Motion>(member.Part);
				if (motion == nullptr) continue;
				const Vector3 turning = frame.VectorToObjectSpace(motion->Angular);
				const Vector3 linear = At(frame.VectorToObjectSpace(motion->Linear),
										  turning,
										  member.Centre - member.Local.Position) *
									   member.Mass;
				push = push + linear;
				spin = spin + (member.Centre - assembly.Centre).Cross(linear) +
					   TimesTensor(member.Inertia, turning);
			}
			float inverse[6] = {};
			if (assembly.Turns) InvertSymmetric(assembly.Inertia, inverse);
			assembly.Linear = frame.VectorToWorldSpace(push / assembly.Mass);
			const Vector3 angular = frame.VectorToWorldSpace(TimesTensor(inverse, spin));
			const Vector3 centre = frame.PointToWorldSpace(assembly.Centre);
			for (uint32_t at = 0; at < assembly.MemberCount; at++) {
				const AssemblyMember &member = set.Members[assembly.FirstMember + at];
				const Vector3 offset = frame.PointToWorldSpace(member.Local.Position) - centre;
				GiveMotion(
					store, member.Part, scene::Motion{At(assembly.Linear, angular, offset), angular}, false
				);
			}
		}

		// Puts the root `seconds` on from where the step began, turning about the
		// centre of mass.
		void Carry(ecs::Store &store, const RigidAssembly &assembly, float seconds) {
			scene::Motion *motion = store.GetMutable<scene::Motion>(assembly.Root);
			if (motion == nullptr) return;
			const CFrame &began = assembly.Began;
			const Vector3 centre = began.PointToWorldSpace(assembly.Centre);
			const CFrame frame = AdvancedAbout(began, centre, assembly.Linear, motion->Angular, seconds);
			store.GetMutable<scene::Transform>(assembly.Root)->Frame = frame;
			const Vector3 offset = frame.Position - (centre + assembly.Linear * seconds);
			motion->Linear = At(assembly.Linear, motion->Angular, offset);
		}
	}

	const RigidAssembly *AssemblySet::Find(ecs::Entity root) const {
		const auto found = std::lower_bound(
			List.begin(), List.end(), root, [](const RigidAssembly &entry, ecs::Entity wanted) {
				return entry.Root.Id < wanted.Id;
			}
		);
		return found != List.end() && found->Root == root ? &*found : nullptr;
	}

	core::CFrame AdvancedAbout(
		const core::CFrame &frame,
		const core::Vector3 &centre,
		const core::Vector3 &linear,
		const core::Vector3 &angular,
		float seconds
	) {
		const core::CFrame turned = Advanced(frame, {}, angular, seconds);
		const core::Vector3 lever = frame.VectorToObjectSpace(frame.Position - centre);
		return core::CFrame{centre + linear * seconds + turned.VectorToWorldSpace(lever), turned.Rotation()};
	}

	void BeginAssemblies(ecs::Store &store, const PhysicsScope &scope) {
		ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 0);
		ENGINE_PROFILE_CAT("physics.welds", core::ProfileCategory::Physics);
		StageRecord observed(store, scope, PhysicsObservationBoundary::Assemblies);
		if (scope.World == nullptr) return;
		std::vector<ecs::Entity> changed;
		welds::Gather(store, scope, changed);
		observed.Set(PhysicsField::ChangedAssemblies, changed.size());
		RigidSolverState &state = PipelineInternals::Solver(*scope.World);
		// A velocity given before these welds were known speaks for the whole
		// assembly, the root's over any other.
		for (const ecs::Entity root : changed) {
			const RigidAssembly *assembly = state.Assemblies.Find(root);
			if (assembly == nullptr || !assembly->Movable) continue;
			for (uint32_t at = 0; at < assembly->MemberCount; at++) {
				const ecs::Entity part = state.Assemblies.Members[assembly->FirstMember + at].Part;
				if (std::find(state.Launched.begin(), state.Launched.end(), part) == state.Launched.end())
					continue;
				welds::FollowMotion(store, state.Assemblies, *assembly, part);
				break;
			}
		}
		state.Launched.clear();
		ENGINE_PROFILE_CAT("physics.welds-share", core::ProfileCategory::Physics);
		for (RigidAssembly &assembly : state.Assemblies.List)
			if (assembly.Movable) welds::Share(store, *scope.World, state.Assemblies, assembly);
	}

	void MoveAssemblies(ecs::Store &store, const PhysicsScope &scope) {
		if (scope.World == nullptr) return;
		ENGINE_PROFILE_CAT("physics.move-welded", core::ProfileCategory::Physics);
		const float delta = PhysicsStepSeconds(store);
		for (const RigidAssembly &assembly : PipelineInternals::Solver(*scope.World).Assemblies.List)
			if (assembly.Movable && !PhysicsBodyParked(scope.Budget, assembly.Root))
				welds::Carry(store, assembly, delta);
		PlaceAssemblies(store, scope, false);
	}

	void HoldAssemblies(ecs::Store &store, const PhysicsScope &scope) {
		if (scope.World == nullptr) return;
		std::vector<StoppedBody> &stopped = PipelineInternals::ContinuousStopped(*scope.World);
		const AssemblySet &set = PipelineInternals::Solver(*scope.World).Assemblies;
		if (stopped.empty() || set.List.empty()) return;
		// The least of its members' fractions, by root.
		std::vector<StoppedBody> held;
		for (const StoppedBody &body : stopped) {
			const ecs::Entity root = scope.World->RigidAssemblyRoot(body.Owner);
			if (root != ecs::NULL_ENTITY) held.push_back(StoppedBody{root, body.Fraction});
		}
		if (held.empty()) return;
		const auto before = [](const StoppedBody &a, const StoppedBody &b) {
			return a.Owner.Id != b.Owner.Id ? a.Owner.Id < b.Owner.Id : a.Fraction < b.Fraction;
		};
		std::sort(held.begin(), held.end(), before);
		held.erase(
			std::unique(
				held.begin(),
				held.end(),
				[](const StoppedBody &a, const StoppedBody &b) { return a.Owner == b.Owner; }
			),
			held.end()
		);
		const float delta = PhysicsStepSeconds(store);
		const std::vector<PlacedBody> &moved = PipelineInternals::ContinuousPlaced(*scope.World);
		for (const StoppedBody &body : held) {
			const RigidAssembly *assembly = set.Find(body.Owner);
			// The continuous step already put this one where its impacts left it.
			const bool placed = std::binary_search(
				moved.begin(),
				moved.end(),
				PlacedBody{.Owner = body.Owner},
				[](const PlacedBody &a, const PlacedBody &b) { return a.Owner.Id < b.Owner.Id; }
			);
			if (assembly != nullptr && assembly->Movable && !placed)
				welds::Carry(store, *assembly, delta * body.Fraction);
		}
		stopped.insert(stopped.end(), held.begin(), held.end());
		std::sort(stopped.begin(), stopped.end(), before);
		stopped.erase(
			std::unique(
				stopped.begin(),
				stopped.end(),
				[](const StoppedBody &a, const StoppedBody &b) { return a.Owner == b.Owner; }
			),
			stopped.end()
		);
		PlaceAssemblies(store, scope, false);
	}

	void PlaceAssemblies(ecs::Store &store, const PhysicsScope &scope, bool publish) {
		PhysicsWorld *world = scope.World;
		if (world == nullptr) return;
		const AssemblySet &set = PipelineInternals::Solver(*world).Assemblies;
		// `Publish` has paid before its first write.
		if (!publish) ChargePhysicsWork(scope, PhysicsWorkStage::Welds, set.Members.size());
		for (const RigidAssembly &assembly : set.List) {
			const scene::Transform *root = store.Get<scene::Transform>(assembly.Root);
			if (root == nullptr) continue;
			const core::CFrame frame = root->Frame;
			const scene::Motion *lead = store.Get<scene::Motion>(assembly.Root);
			const bool leading = lead != nullptr;
			const scene::Motion motion = leading ? *lead : scene::Motion{};
			for (uint32_t at = 1; at < assembly.MemberCount; at++) {
				const AssemblyMember &member = set.Members[assembly.FirstMember + at];
				if (!store.Has<scene::Simulated>(member.Part)) continue;
				const core::CFrame place = frame * member.Local;
				scene::Transform *transform = store.GetMutable<scene::Transform>(member.Part);
				if (transform->Frame.Position != place.Position ||
					transform->Frame.Rotation() != place.Rotation()) {
					transform->Frame = place;
					// A moving row is claimed with every other one at the end of
					// `Publish`; see there.
					if (!leading) store.MarkChanged<scene::Transform>(member.Part);
				}
				if (leading) {
					const core::Vector3 offset = place.Position - frame.Position;
					welds::GiveMotion(
						store,
						member.Part,
						scene::Motion{welds::At(motion.Linear, motion.Angular, offset), motion.Angular},
						publish
					);
				} else if (store.Has<scene::Motion>(member.Part)) {
					store.Remove<scene::Motion>(member.Part);
				}
			}
		}
	}

	void SpreadVelocity(ecs::Store &store, PhysicsWorld &world, ecs::Entity part) {
		RigidSolverState &state = PipelineInternals::Solver(world);
		const auto at = std::lower_bound(
			state.Launched.begin(), state.Launched.end(), part, [](ecs::Entity a, ecs::Entity b) {
				return a.Id < b.Id;
			}
		);
		if (at == state.Launched.end() || *at != part) state.Launched.insert(at, part);
		const ecs::Entity root = world.RigidAssemblyRoot(part);
		if (root == ecs::NULL_ENTITY) return;
		const RigidAssembly *assembly = state.Assemblies.Find(root);
		if (assembly != nullptr && assembly->Movable)
			welds::FollowMotion(store, state.Assemblies, *assembly, part);
	}

	void SolveRigidJoints(ecs::Store &store) {
		const PhysicsScope scope = PrimaryScope(store);
		ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 0);
		if (scope.World == nullptr) return;
		std::vector<ecs::Entity> changed;
		welds::Gather(store, scope, changed);
		ChargePhysicsWork(
			scope, PhysicsWorkStage::Welds, PipelineInternals::Solver(*scope.World).Assemblies.Members.size()
		);
		PlaceAssemblies(store, scope, true);
	}
}
