#include "TreeInternals.hpp"

#include <engine/spatial/ProxyTree.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace engine::spatial {

	namespace {
		// The box a node keeps for a proxy. One with a coordinate that is not a
		// number overlaps nothing, and is held at the origin so that it does not
		// spread to the boxes above it.
		core::AABB NodeBounds(const core::AABB &bounds, float margin) {
			const core::Vector3 sum = bounds.Minimum + bounds.Maximum;
			if (std::isnan(sum.X) || std::isnan(sum.Y) || std::isnan(sum.Z)) return {};
			const core::Vector3 room{margin, margin, margin};
			return core::AABB{bounds.Minimum - room, bounds.Maximum + room};
		}

		bool Holds(const core::AABB &outer, const core::AABB &inner) {
			return outer.Contains(inner.Minimum) && outer.Contains(inner.Maximum);
		}
	}

	uint32_t ProxyTree::TakeNode() {
		if (FreeNodes.empty()) {
			Nodes.emplace_back();
			return static_cast<uint32_t>(Nodes.size() - 1);
		}
		const uint32_t node = FreeNodes.back();
		FreeNodes.pop_back();
		Nodes[node] = Node{};
		return node;
	}

	uint32_t ProxyTree::Insert(const Proxy &proxy) {
		uint32_t leaf = 0;
		if (FreeLeaves.empty()) {
			leaf = static_cast<uint32_t>(Proxies.size());
			Proxies.push_back(proxy);
			LeafNodes.push_back(INVALID_NODE);
		} else {
			leaf = FreeLeaves.back();
			FreeLeaves.pop_back();
			Proxies[leaf] = proxy;
		}
		const uint32_t node = TakeNode();
		Nodes[node].ProxyIndex = leaf;
		Nodes[node].Bounds = NodeBounds(proxy.Bounds, 0.0f);
		LeafNodes[leaf] = node;
		Link(node);
		return leaf;
	}

	void ProxyTree::Move(uint32_t leaf, const Proxy &proxy) {
		Proxies[leaf] = proxy;
		const uint32_t node = LeafNodes[leaf];
		if (Holds(Nodes[node].Bounds, proxy.Bounds)) return;
		Unlink(node);
		Nodes[node].Bounds = NodeBounds(proxy.Bounds, FAT_MARGIN);
		Link(node);
	}

	void ProxyTree::Remove(uint32_t leaf) {
		const uint32_t node = LeafNodes[leaf];
		Unlink(node);
		FreeNodes.push_back(node);
		LeafNodes[leaf] = INVALID_NODE;
		Proxies[leaf] = Proxy{};
		FreeLeaves.push_back(leaf);
	}

	void ProxyTree::Clear() {
		Proxies.clear();
		LeafNodes.clear();
		FreeLeaves.clear();
		Nodes.clear();
		FreeNodes.clear();
		Root = INVALID_NODE;
		CachedHeight = 0;
	}

	size_t ProxyTree::RetainedBytes() const {
		return Proxies.capacity() * sizeof(Proxy) + Nodes.capacity() * sizeof(Node) +
			   (LeafNodes.capacity() + FreeLeaves.capacity() + FreeNodes.capacity()) * sizeof(uint32_t);
	}

	void ProxyTree::Replace(uint32_t parent, uint32_t child, uint32_t with) {
		if (parent == INVALID_NODE)
			Root = with;
		else if (Nodes[parent].Left == child)
			Nodes[parent].Left = with;
		else
			Nodes[parent].Right = with;
	}

	void ProxyTree::Link(uint32_t node) {
		if (Root == INVALID_NODE) {
			Root = node;
			Nodes[node].Parent = INVALID_NODE;
			CachedHeight = 1;
			return;
		}

		// Down the side that grows least, stopping where a new pair here costs
		// less surface than carrying the box further down would.
		const core::AABB bounds = Nodes[node].Bounds;
		uint32_t sibling = Root;
		float joined = SurfaceArea(Nodes[Root].Bounds.Union(bounds));
		while (Nodes[sibling].ProxyIndex == INVALID_NODE) {
			const Node &at = Nodes[sibling];
			const Node &left = Nodes[at.Left];
			const Node &right = Nodes[at.Right];
			const float carried = joined - SurfaceArea(at.Bounds);
			const float leftJoined = SurfaceArea(left.Bounds.Union(bounds));
			const float rightJoined = SurfaceArea(right.Bounds.Union(bounds));
			const auto cost = [](const Node &below, float grown) {
				return below.ProxyIndex == INVALID_NODE ? grown - SurfaceArea(below.Bounds) : grown;
			};
			const float leftCost = cost(left, leftJoined);
			const float rightCost = cost(right, rightJoined);
			if (joined < carried + std::min(leftCost, rightCost)) break;
			const bool goesRight = rightCost < leftCost;
			sibling = goesRight ? at.Right : at.Left;
			joined = goesRight ? rightJoined : leftJoined;
		}

		const uint32_t pair = TakeNode();
		const uint32_t parent = Nodes[sibling].Parent;
		Nodes[pair].Parent = parent;
		Replace(parent, sibling, pair);
		Nodes[pair].Left = sibling;
		Nodes[pair].Right = node;
		Nodes[sibling].Parent = pair;
		Nodes[node].Parent = pair;
		Refit(pair);
	}

	void ProxyTree::Unlink(uint32_t node) {
		const uint32_t parent = Nodes[node].Parent;
		Nodes[node].Parent = INVALID_NODE;
		if (parent == INVALID_NODE) {
			Root = INVALID_NODE;
			CachedHeight = 0;
			return;
		}
		const uint32_t sibling = Nodes[parent].Left == node ? Nodes[parent].Right : Nodes[parent].Left;
		const uint32_t above = Nodes[parent].Parent;
		Replace(above, parent, sibling);
		Nodes[sibling].Parent = above;
		FreeNodes.push_back(parent);
		Refit(above);
		CachedHeight = Nodes[Root].Height;
	}

	void ProxyTree::Measure(uint32_t node) {
		Node &at = Nodes[node];
		const Node &left = Nodes[at.Left];
		const Node &right = Nodes[at.Right];
		at.Bounds = left.Bounds.Union(right.Bounds);
		at.Height = 1 + std::max(left.Height, right.Height);
	}

	void ProxyTree::Refit(uint32_t node) {
		while (node != INVALID_NODE) {
			node = Balance(node);
			Tighten(node);
			Measure(node);
			node = Nodes[node].Parent;
		}
		CachedHeight = Nodes[Root].Height;
	}

	// Rotates a node whose sides differ in height by more than the slack, and
	// answers with the node that stands in its place. The slack leaves room for
	// the swaps of `Tighten`, which answer to surface and not to height.
	uint32_t ProxyTree::Balance(uint32_t node) {
		const uint32_t left = Nodes[node].Left;
		const uint32_t right = Nodes[node].Right;
		const uint32_t leftHeight = Nodes[left].Height;
		const uint32_t rightHeight = Nodes[right].Height;
		if (leftHeight <= rightHeight + HEIGHT_SLACK && rightHeight <= leftHeight + HEIGHT_SLACK) return node;

		// The taller child goes up. Its taller child stays with it, and the other
		// takes the place it left.
		const uint32_t tall = leftHeight > rightHeight ? left : right;
		uint32_t keep = Nodes[tall].Left;
		uint32_t give = Nodes[tall].Right;
		if (Nodes[give].Height > Nodes[keep].Height) std::swap(keep, give);

		const uint32_t parent = Nodes[node].Parent;
		Replace(parent, node, tall);
		Nodes[tall].Parent = parent;
		Nodes[tall].Left = node;
		Nodes[tall].Right = keep;
		Nodes[node].Parent = tall;
		Nodes[keep].Parent = tall;
		(tall == left ? Nodes[node].Left : Nodes[node].Right) = give;
		Nodes[give].Parent = node;
		Measure(node);
		return tall;
	}

	// Trades one node below `node` for one on its other side, when that leaves the
	// two sides with less surface. A query walks the boxes it overlaps, so the
	// surface of the inner boxes is what it pays for.
	void ProxyTree::Tighten(uint32_t node) {
		const uint32_t left = Nodes[node].Left;
		const uint32_t right = Nodes[node].Right;
		const Node &one = Nodes[left];
		const Node &other = Nodes[right];
		const bool oneInner = one.ProxyIndex == INVALID_NODE;
		const bool otherInner = other.ProxyIndex == INVALID_NODE;
		const float oneSurface = SurfaceArea(one.Bounds);
		const float otherSurface = SurfaceArea(other.Bounds);
		const auto joined = [this](uint32_t a, uint32_t b) {
			return SurfaceArea(Nodes[a].Bounds.Union(Nodes[b].Bounds));
		};

		float best = 0.0f;
		uint32_t first = INVALID_NODE;
		uint32_t second = INVALID_NODE;
		const auto offer = [&](float saved, uint32_t from, uint32_t to) {
			if (saved <= best) return;
			best = saved;
			first = from;
			second = to;
		};
		// Joined with the child, a side has at least the child's surface, so only the
		// larger of the two sides can save any.
		const auto childForGrandchild = [&](uint32_t child, const Node &side, float now) {
			offer(now - joined(child, side.Right), child, side.Left);
			offer(now - joined(child, side.Left), child, side.Right);
		};
		if (otherInner && !(otherSurface <= oneSurface)) childForGrandchild(left, other, otherSurface);
		if (oneInner && !(oneSurface <= otherSurface)) childForGrandchild(right, one, oneSurface);
		if (oneInner && otherInner) {
			const float now = oneSurface + otherSurface;
			offer(now - joined(one.Left, other.Left) - joined(one.Right, other.Right), one.Right, other.Left);
			offer(
				now - joined(one.Left, other.Right) - joined(one.Right, other.Left), one.Right, other.Right
			);
		}
		if (first == INVALID_NODE) return;

		const uint32_t firstParent = Nodes[first].Parent;
		const uint32_t secondParent = Nodes[second].Parent;
		Replace(firstParent, first, second);
		Replace(secondParent, second, first);
		Nodes[first].Parent = secondParent;
		Nodes[second].Parent = firstParent;
		if (firstParent != node) Measure(firstParent);
		if (secondParent != node) Measure(secondParent);
	}

	void CastRay(
		const ProxyTree &tree, const core::Ray &ray, float maxDistance, LayerMask mask, RayVisitor visit
	) {
		TreeCastRay(tree, ray, maxDistance, mask, visit);
	}

	QueryResult
	OverlapBox(const ProxyTree &tree, const core::AABB &box, LayerMask mask, std::span<uint64_t> found) {
		return TreeOverlapBox(tree, box, mask, found);
	}

	QueryResult ShapeCast(
		const ProxyTree &tree,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		std::span<uint64_t> found
	) {
		return TreeShapeCast(tree, box, motion, mask, found);
	}

	QueryResult OverlapBox(
		const ProxyTree &tree,
		const core::AABB &box,
		LayerMask mask,
		std::span<uint64_t> found,
		TraversalBudget &budget
	) {
		return TreeOverlapBox(tree, box, mask, found, budget);
	}

	QueryResult ShapeCast(
		const ProxyTree &tree,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		std::span<uint64_t> found,
		TraversalBudget &budget
	) {
		return TreeShapeCast(tree, box, motion, mask, found, budget);
	}
}
