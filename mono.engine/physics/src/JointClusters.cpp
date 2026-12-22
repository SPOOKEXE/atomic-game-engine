#include "JointClusters.hpp"

#include <engine/physics/Solver.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace engine::physics {

	namespace clusters {
		// A neighbour still to be eliminated, or already so, and the block that
		// couples the two.
		struct Edge {
			uint32_t Node = 0;
			uint32_t Block = 0;
		};

		struct Workspace {
			// The bodies of the set in hand, and per body its place among them.
			std::vector<uint32_t> Bodies;
			std::vector<uint32_t> Node;
			std::vector<std::vector<Edge>> Edges;
			// Neighbours not yet eliminated.
			std::vector<uint32_t> Degree;
			// When each was eliminated.
			std::vector<uint32_t> Turn;
			// Nodes by the degree they had when they were put there.
			std::array<std::vector<uint32_t>, SOLVER_CLUSTER_FRONT + 1> Waiting;
			std::array<size_t, SOLVER_CLUSTER_FRONT + 1> Next{};
			uint32_t Blocks = 0;
			// Couplings of the clusters already found.
			uint32_t FirstBlock = 0;
			std::vector<uint32_t> Colour;
			std::vector<uint32_t> Taken;
			std::vector<uint32_t> Sizes;
			std::vector<JointCluster> Sorted;
		};

		constexpr uint32_t WAITING = UINT32_MAX;

		const Edge *Find(const Workspace &work, uint32_t a, uint32_t b) {
			const bool shorter = work.Edges[a].size() <= work.Edges[b].size();
			const uint32_t other = shorter ? b : a;
			for (const Edge &edge : work.Edges[shorter ? a : b])
				if (edge.Node == other) return &edge;
			return nullptr;
		}

		// Couples two nodes if nothing has yet.
		void Join(Workspace &work, uint32_t a, uint32_t b) {
			if (Find(work, a, b) != nullptr) return;
			work.Edges[a].push_back({b, work.Blocks});
			work.Edges[b].push_back({a, work.Blocks});
			work.Blocks++;
			work.Degree[a]++;
			work.Degree[b]++;
		}

		void Queue(Workspace &work, uint32_t node) {
			if (work.Degree[node] <= SOLVER_CLUSTER_FRONT) work.Waiting[work.Degree[node]].push_back(node);
		}

		// Finds the bodies joints connect to `root`, and their couplings.
		void Collect(const RigidBlocks &p, uint32_t root, Workspace &work) {
			const uint32_t movable = static_cast<uint32_t>(p.Inertias.size());
			work.Bodies.assign(1, root);
			work.Node[root] = 0;
			work.Blocks = 0;
			for (uint32_t at = 0; at < work.Bodies.size(); at++) {
				if (work.Edges.size() <= at) work.Edges.emplace_back();
				work.Edges[at].clear();
				const uint32_t body = work.Bodies[at];
				for (uint32_t link = p.TouchStart[body]; link < p.TouchStart[body + 1]; link++) {
					const BlockTouch touch = p.Touching[link];
					if ((touch.Code & BlockTouch::JOINT) == 0) continue;
					const JointBlock &joint = p.Joints[touch.Index()];
					const uint32_t other = joint.A == body ? joint.B : joint.A;
					if (other >= movable || work.Node[other] != WAITING) continue;
					work.Node[other] = static_cast<uint32_t>(work.Bodies.size());
					work.Bodies.push_back(other);
				}
			}
			const size_t count = work.Bodies.size();
			work.Degree.assign(count, 0);
			work.Turn.assign(count, WAITING);
			for (uint32_t at = 0; at < count; at++) {
				const uint32_t body = work.Bodies[at];
				for (uint32_t link = p.TouchStart[body]; link < p.TouchStart[body + 1]; link++) {
					const BlockTouch touch = p.Touching[link];
					if ((touch.Code & BlockTouch::JOINT) == 0) continue;
					const JointBlock &joint = p.Joints[touch.Index()];
					if (joint.A == body && joint.B < movable) Join(work, at, work.Node[joint.B]);
				}
			}
		}

		// Eliminates the body with the fewest neighbours left until none are, each
		// coupling those it had with one another. False, with nothing written, if
		// one would couple too many.
		bool Eliminate(RigidBlocks &p, Workspace &work) {
			const size_t firstBody = p.ClusterBodies.size(), firstLink = p.ClusterLinks.size();
			const uint32_t count = static_cast<uint32_t>(work.Bodies.size());
			for (size_t degree = 0; degree <= SOLVER_CLUSTER_FRONT; degree++) {
				work.Waiting[degree].clear();
				work.Next[degree] = 0;
			}
			for (uint32_t node = 0; node < count; node++)
				Queue(work, node);
			for (uint32_t turn = 0; turn < count; turn++) {
				uint32_t node = WAITING;
				for (size_t degree = 0; degree <= SOLVER_CLUSTER_FRONT && node == WAITING; degree++)
					while (work.Next[degree] < work.Waiting[degree].size() && node == WAITING) {
						const uint32_t next = work.Waiting[degree][work.Next[degree]++];
						if (work.Turn[next] == WAITING && work.Degree[next] == degree) node = next;
					}
				if (node == WAITING) {
					p.ClusterBodies.resize(firstBody);
					p.ClusterLinks.resize(firstLink);
					return false;
				}
				work.Turn[node] = turn;
				const uint32_t first = static_cast<uint32_t>(p.ClusterLinks.size());
				for (const Edge &edge : work.Edges[node])
					if (work.Turn[edge.Node] == WAITING) p.ClusterLinks.push_back({edge.Node, edge.Block});
				const uint32_t links = static_cast<uint32_t>(p.ClusterLinks.size()) - first;
				p.ClusterBodies.push_back({work.Bodies[node], first, links, 0});
				for (uint32_t a = first; a < first + links; a++)
					for (uint32_t b = a + 1; b < first + links; b++)
						Join(work, p.ClusterLinks[a].Place, p.ClusterLinks[b].Place);
				for (uint32_t at = first; at < first + links; at++) {
					work.Degree[p.ClusterLinks[at].Place]--;
					Queue(work, p.ClusterLinks[at].Place);
				}
			}

			// Nodes become places, in order, and every pair finds its block.
			for (size_t at = firstBody; at < p.ClusterBodies.size(); at++) {
				ClusterBody &body = p.ClusterBodies[at];
				const auto begin = p.ClusterLinks.begin() + body.FirstLink, end = begin + body.LinkCount;
				std::sort(begin, end, [&work](const ClusterLink &a, const ClusterLink &b) {
					return work.Turn[a.Place] < work.Turn[b.Place];
				});
				body.FirstFill = static_cast<uint32_t>(p.ClusterFills.size());
				for (auto a = begin; a != end; ++a)
					for (auto b = a + 1; b != end; ++b)
						p.ClusterFills.push_back(Find(work, a->Place, b->Place)->Block);
				for (auto link = begin; link != end; ++link)
					link->Place = work.Turn[link->Place];
				p.Clustered[body.Body] = {
					static_cast<uint32_t>(p.Clusters.size()) + 1, static_cast<uint32_t>(at - firstBody)
				};
			}
			p.Clusters.push_back({static_cast<uint32_t>(firstBody), count, work.FirstBlock, work.Blocks});
			work.FirstBlock += work.Blocks;
			return true;
		}

		// Parts an island's clusters into waves no two of one touch, each into the
		// earliest that will have it.
		void Colour(RigidBlocks &p, BlockIsland &island, uint32_t firstCluster, Workspace &work) {
			const uint32_t count = static_cast<uint32_t>(p.Clusters.size()) - firstCluster;
			island.FirstClusterWave = static_cast<uint32_t>(p.ClusterWaves.size());
			if (count == 0) return;
			const uint32_t movable = static_cast<uint32_t>(p.Inertias.size());
			work.Colour.assign(count, WAITING);
			// By colour, the last cluster that could not have it.
			work.Taken.clear();
			work.Sizes.clear();
			for (uint32_t at = 0; at < count; at++) {
				const JointCluster &cluster = p.Clusters[firstCluster + at];
				for (uint32_t place = cluster.First; place < cluster.First + cluster.Count; place++) {
					const uint32_t body = p.ClusterBodies[place].Body;
					for (uint32_t link = p.TouchStart[body]; link < p.TouchStart[body + 1]; link++) {
						const BlockTouch touch = p.Touching[link];
						if ((touch.Code & BlockTouch::JOINT) != 0) continue;
						const ContactBlock &contact = p.Contacts[touch.Index()];
						const uint32_t other = contact.A == body ? contact.B : contact.A;
						if (other >= movable || p.Clustered[other].Cluster == 0) continue;
						const uint32_t near = work.Colour[p.Clustered[other].Cluster - 1 - firstCluster];
						if (near != WAITING) work.Taken[near] = at + 1;
					}
				}
				uint32_t free = 0;
				while (free < work.Taken.size() && work.Taken[free] == at + 1)
					free++;
				if (free == work.Taken.size()) {
					work.Taken.push_back(0);
					work.Sizes.push_back(0);
				}
				work.Colour[at] = free;
				work.Sizes[free]++;
			}
			uint32_t next = firstCluster;
			for (uint32_t &size : work.Sizes) {
				p.ClusterWaves.push_back({next, size});
				next += std::exchange(size, next);
			}
			island.ClusterWaveCount = static_cast<uint32_t>(work.Sizes.size());
			work.Sorted.assign(p.Clusters.begin() + firstCluster, p.Clusters.end());
			for (uint32_t at = 0; at < count; at++)
				p.Clusters[work.Sizes[work.Colour[at]]++] = work.Sorted[at];
		}
	}

	bool FirmRow(const JointBlock &joint, size_t lane) {
		return std::isinf(joint.Lower[lane]) && std::isinf(joint.Upper[lane]);
	}

	void ClusterJoints(RigidBlocks &p) {
		static thread_local clusters::Workspace owned;
		clusters::Workspace &work = owned;
		const uint32_t movable = static_cast<uint32_t>(p.Inertias.size());
		p.ClusterBodies.clear();
		p.ClusterLinks.clear();
		p.ClusterFills.clear();
		p.Clusters.clear();
		p.ClusterWaves.clear();
		p.Clustered.assign(movable, {});
		if (p.Joints.empty()) return;
		work.FirstBlock = 0;
		work.Node.assign(movable, clusters::WAITING);
		for (BlockIsland &island : p.Islands) {
			if (island.JointCount == 0) continue;
			const uint32_t firstCluster = static_cast<uint32_t>(p.Clusters.size());
			const uint32_t end = island.FirstJoint + island.JointCount;
			island.Direct = island.ContactCount == 0;
			for (uint32_t at = island.FirstJoint; at < end; at++) {
				JointBlock &joint = p.Joints[at];
				const uint32_t root = joint.A < movable ? joint.A : joint.B;
				if (work.Node[root] == clusters::WAITING) {
					clusters::Collect(p, root, work);
					clusters::Eliminate(p, work);
				}
				joint.Direct = p.Clustered[root].Cluster != 0;
				island.Direct = island.Direct && joint.Direct;
				for (size_t lane = 0; lane < joint.Rows; lane++)
					island.Direct = island.Direct && FirmRow(joint, lane);
			}
			clusters::Colour(p, island, firstCluster, work);
		}
		p.Factored.assign(p.Clusters.size(), 0);
		p.Owns.resize(p.ClusterBodies.size());
		p.Holds.resize(p.ClusterBodies.size());
		p.Couplings.resize(work.FirstBlock);
		p.Rows.resize(p.Clusters.empty() ? 0 : p.Joints.size());
	}
}
