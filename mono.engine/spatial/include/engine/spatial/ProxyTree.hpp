#pragma once

// A box tree whose members come and go one at a time.
//
// `HashGrid` is built whole, and `DynamicBvh` mirrors a list of proxies that keeps
// its order. This is for a set that changes by a few members out of many: each
// insert, move and removal walks one path from the root and leaves the rest of
// the tree alone. `physics` keeps the still colliders that changed since its
// static grid was built in one.
//
// Each change rotates the path it walked: for less surface in the inner boxes, which
// is what a query pays for, and against one side growing far taller than the other,
// so no order of arrival makes the tree a list. Two trees that
// hold the same proxies answer every question with the same set, however each was
// put together; the order of an answer is by id for the box questions, and by
// the tree for a ray.
//
// @tier L6 · shared

#include <engine/core/types/AABB.hpp>
#include <engine/spatial/HashGrid.hpp>
#include <engine/spatial/Query.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::spatial {

	// A box tree that takes inserts, moves and removals one at a time.
	class ProxyTree {
	  public:
		// The room left around a box that has moved out of its place, in metres,
		// so one that keeps moving does not change the tree every time.
		static constexpr float FAT_MARGIN = 0.25f;

		// Adds a proxy.
		//
		// @return The leaf to move and remove it by, valid until it is removed.
		uint32_t Insert(const Proxy &proxy);

		// Replaces the proxy a leaf holds.
		void Move(uint32_t leaf, const Proxy &proxy);

		// Takes a proxy out. Its leaf may be handed out again.
		void Remove(uint32_t leaf);

		// Empties the tree and keeps its storage.
		void Clear();

		// What a leaf holds.
		const Proxy &At(uint32_t leaf) const {
			return Proxies[leaf];
		}

		size_t ProxyCount() const {
			return Proxies.size() - FreeLeaves.size();
		}

		size_t Height() const {
			return CachedHeight;
		}

		// Bytes this tree owns, used or not.
		size_t RetainedBytes() const;

	  private:
		static constexpr uint32_t INVALID_NODE = UINT32_MAX;
		// How much taller one side of a node may be than the other.
		static constexpr uint32_t HEIGHT_SLACK = 2;

		struct Node {
			core::AABB Bounds;
			uint32_t Parent = INVALID_NODE;
			uint32_t Left = INVALID_NODE;
			uint32_t Right = INVALID_NODE;
			uint32_t ProxyIndex = INVALID_NODE;
			uint32_t Height = 1;
		};

		uint32_t TakeNode();
		void Link(uint32_t node);
		void Unlink(uint32_t node);
		void Replace(uint32_t parent, uint32_t child, uint32_t with);
		void Refit(uint32_t node);
		uint32_t Balance(uint32_t node);
		void Tighten(uint32_t node);
		void Measure(uint32_t node);

		// By leaf, with the holes `FreeLeaves` names.
		std::vector<Proxy> Proxies;
		std::vector<uint32_t> LeafNodes;
		std::vector<uint32_t> FreeLeaves;
		std::vector<Node> Nodes;
		std::vector<uint32_t> FreeNodes;
		uint32_t Root = INVALID_NODE;
		size_t CachedHeight = 0;

		friend struct TreeInternals;
	};

	// The questions of `Query.hpp`, with the same meaning.
	//@{
	void
	CastRay(const ProxyTree &tree, const core::Ray &ray, float maxDistance, LayerMask mask, RayVisitor visit);
	QueryResult
	OverlapBox(const ProxyTree &tree, const core::AABB &box, LayerMask mask, std::span<uint64_t> found);
	QueryResult OverlapBox(
		const ProxyTree &tree,
		const core::AABB &box,
		LayerMask mask,
		std::span<uint64_t> found,
		TraversalBudget &budget
	);
	QueryResult ShapeCast(
		const ProxyTree &tree,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		std::span<uint64_t> found
	);
	QueryResult ShapeCast(
		const ProxyTree &tree,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		std::span<uint64_t> found,
		TraversalBudget &budget
	);
	//@}
}
