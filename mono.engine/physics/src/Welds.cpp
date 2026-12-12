#include "JointsInternal.hpp"
#include "PipelineInternals.hpp"
#include "RootScope.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Welds.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>

#include <algorithm>
#include <array>
#include <vector>

namespace engine::physics {

	namespace {
		using core::CFrame;
		using ecs::Entity;
		using ecs::NULL_ENTITY;

		// Whether `entity` is an instance in the scope's physics root, read
		// from the membership markers rather than an ancestor walk.
		bool InRoot(ecs::Store &store, const PhysicsScope &scope, Entity entity) {
			ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
			return store.Has<ecs::Hierarchy>(entity) && InScope(store, entity, scope);
		}

		// Whether a link joins two parts of the scope's root. A link whose
		// parts another root simulates is refused and reported once. The
		// primary root of a world with no Workspace links nothing.
		bool ActiveLink(
			ecs::Store &store,
			const PhysicsScope &scope,
			Entity owner,
			Entity part0,
			Entity part1,
			const char *kind
		) {
			if (scope.Root == NULL_ENTITY || part0 == NULL_ENTITY || part1 == NULL_ENTITY || part0 == part1 ||
				store.Get<scene::Transform>(part0) == nullptr ||
				store.Get<scene::Transform>(part1) == nullptr || !InRoot(store, scope, owner))
				return false;
			if (InRoot(store, scope, part0) && InRoot(store, scope, part1)) return true;
			const bool simulated = store.Has<ecs::Hierarchy>(part0) && store.Has<ecs::Hierarchy>(part1) &&
								   !scene::PhysicsInert(store, part0) && !scene::PhysicsInert(store, part1);
			if (simulated) ReportCrossRootJoint(scope.Joints, owner, kind);
			return false;
		}

		RigidNode *NodeOf(std::vector<RigidNode> &nodes, Entity part) {
			const auto found =
				std::lower_bound(nodes.begin(), nodes.end(), part, [](const RigidNode &node, Entity wanted) {
					return node.Part.Id < wanted.Id;
				});
			return found != nodes.end() && found->Part == part ? &*found : nullptr;
		}
	}

	void SolveRigidJoints(ecs::Store &store) {
		SolveRigidJoints(store, PrimaryScope(store));
	}

	void SolveRigidJoints(ecs::Store &store, const PhysicsScope &scope) {
		ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 0);
		ENGINE_PROFILE_CAT("physics.welds", core::ProfileCategory::Physics);

		PhysicsWorld *world = scope.World;
		if (world == nullptr) {
			return;
		}

		std::vector<RigidEdge> &edges = PipelineInternals::RigidEdges(*world);
		std::vector<RigidNode> &nodes = PipelineInternals::RigidNodes(*world);
		std::vector<WeldPose> &poses = PipelineInternals::WeldPoses(*world);
		std::vector<WeldPose> &nextPoses = PipelineInternals::WeldPosesNext(*world);
		edges.clear();
		nodes.clear();
		nextPoses.clear();

		// Only this root's joints; see `scene/WorldMembership.hpp`.
		Scoped(store.Query<const scene::JointInstance>(), scope)
			.Each([&](Entity owner, const scene::JointInstance &joint) {
				if (!InScopeRow(store, owner, scope)) return;
				ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
				if (!joint.Enabled || !PhysicsJointAdmitted(store, scope, owner) ||
					!ActiveLink(store, scope, owner, joint.Part0, joint.Part1, "joint")) {
					return;
				}
				edges.push_back(RigidEdge{owner, joint.Part0, joint.Part1, joint.C0 * joint.C1.Inverse()});
			});

		Scoped(store.Query<const scene::WeldConstraint>(), scope)
			.Each([&](Entity owner, const scene::WeldConstraint &joint) {
				if (!InScopeRow(store, owner, scope)) return;
				ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
				if (!ActiveLink(store, scope, owner, joint.Part0, joint.Part1, "weld")) {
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
					pose = WeldPose{owner, joint.Part0, joint.Part1, first.Frame.ToObjectSpace(second.Frame)};
				}
				// A weld past the joint cap keeps its pose, as a disabled one does,
				// so it snaps back to the same offset once admitted again.
				nextPoses.push_back(pose);
				if (joint.Enabled && PhysicsJointAdmitted(store, scope, owner)) {
					edges.push_back(RigidEdge{owner, joint.Part0, joint.Part1, pose.Part0ToPart1});
				}
			});

		std::sort(nextPoses.begin(), nextPoses.end(), [](const WeldPose &a, const WeldPose &b) {
			return a.Owner.Id < b.Owner.Id;
		});
		poses.swap(nextPoses);
		std::sort(edges.begin(), edges.end(), [](const RigidEdge &a, const RigidEdge &b) {
			return a.Owner.Id < b.Owner.Id;
		});

		for (const RigidEdge &edge : edges) {
			ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
			nodes.push_back(RigidNode{edge.Part0, NULL_ENTITY, CFrame{}, false});
			nodes.push_back(RigidNode{edge.Part1, NULL_ENTITY, CFrame{}, false});
		}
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

		// Disconnected assemblies must not rescan one another. Scratch is bounded
		// by the admitted joint rows and never changes the public world layout.
		ChargePhysicsWork(scope, PhysicsWorkStage::Welds, nodes.size());
		ChargePhysicsWork(scope, PhysicsWorkStage::Welds, nodes.size());
		ChargePhysicsWork(scope, PhysicsWorkStage::Welds, nodes.size());
		std::vector<size_t> parents(nodes.size());
		std::vector<std::vector<size_t>> componentNodes(nodes.size());
		std::vector<std::vector<size_t>> componentEdges(nodes.size());
		for (size_t node = 0; node < nodes.size(); ++node)
			parents[node] = node;
		const auto findComponent = [&](size_t node) {
			size_t root = node;
			while (parents[root] != root) {
				ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
				root = parents[root];
			}
			while (parents[node] != node) {
				ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
				const size_t parent = parents[node];
				parents[node] = root;
				node = parent;
			}
			return root;
		};
		const auto nodeIndex = [&](Entity part) {
			return static_cast<size_t>(NodeOf(nodes, part) - nodes.data());
		};
		// Each edge's two node indices, found once.
		std::vector<std::array<size_t, 2>> edgeNodes(edges.size());
		for (size_t edge = 0; edge < edges.size(); ++edge) {
			edgeNodes[edge] = {nodeIndex(edges[edge].Part0), nodeIndex(edges[edge].Part1)};
		}
		for (size_t edge = 0; edge < edges.size(); ++edge) {
			ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
			const size_t first = findComponent(edgeNodes[edge][0]);
			const size_t second = findComponent(edgeNodes[edge][1]);
			if (first != second) parents[std::max(first, second)] = std::min(first, second);
		}
		for (size_t node = 0; node < nodes.size(); ++node) {
			ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
			componentNodes[findComponent(node)].push_back(node);
		}
		for (size_t edge = 0; edge < edges.size(); ++edge) {
			ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
			componentEdges[findComponent(edgeNodes[edge][0])].push_back(edge);
		}

		// Minimum node index orders components as the original sorted-node walk.
		// Appending sorted node and edge indices retains their order inside each
		// assembly, including first-reach pose selection in inconsistent cycles.
		for (size_t component = 0; component < componentNodes.size(); ++component) {
			ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
			const auto &members = componentNodes[component];
			if (members.empty()) continue;
			const auto &links = componentEdges[component];
			Entity root = NULL_ENTITY;
			for (size_t member : members) {
				ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
				const RigidNode &node = nodes[member];
				const bool anchored = !store.Has<scene::Simulated>(node.Part);
				const bool rootAnchored = root != NULL_ENTITY && !store.Has<scene::Simulated>(root);
				if (root == NULL_ENTITY || (anchored && !rootAnchored) ||
					(anchored == rootAnchored && node.Part.Id < root.Id)) {
					root = node.Part;
				}
			}

			for (size_t member : members) {
				ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
				RigidNode &node = nodes[member];
				node.Root = root;
				node.Placed = false;
			}

			RigidNode *rootNode = NodeOf(nodes, root);
			rootNode->Frame = store.Get<scene::Transform>(root)->Frame;
			rootNode->Placed = true;
			bool expanded = true;
			while (expanded) {
				expanded = false;
				for (size_t link : links) {
					ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
					const RigidEdge &edge = edges[link];
					RigidNode *first = &nodes[edgeNodes[link][0]];
					RigidNode *second = &nodes[edgeNodes[link][1]];
					if (first->Placed && !second->Placed) {
						second->Frame = first->Frame * edge.Part0ToPart1;
						second->Placed = true;
						expanded = true;
					} else if (second->Placed && !first->Placed) {
						first->Frame = second->Frame * edge.Part0ToPart1.Inverse();
						first->Placed = true;
						expanded = true;
					}
				}
			}

			const scene::Motion *rootMotionRow = store.Get<scene::Motion>(root);
			const bool rootMoving = rootMotionRow != nullptr;
			const scene::Motion rootMotion = rootMotionRow == nullptr ? scene::Motion{} : *rootMotionRow;
			for (size_t member : members) {
				ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
				RigidNode &node = nodes[member];
				if (!store.Has<scene::Simulated>(node.Part)) continue;
				scene::Transform *transform = store.GetMutable<scene::Transform>(node.Part);
				if (!transform->Frame.FuzzyEq(node.Frame, 1e-6f)) {
					transform->Frame = node.Frame;
					store.MarkChanged<scene::Transform>(node.Part);
					world->Wake(node.Part);
				}

				if (store.Has<scene::Motion>(node.Part) || rootMoving) {
					const core::Vector3 offset = node.Frame.Position - rootNode->Frame.Position;
					store.Set(
						node.Part,
						scene::Motion{
							rootMotion.Linear + rootMotion.Angular.Cross(offset), rootMotion.Angular
						}
					);
				}
			}
		}
	}
}
