#pragma once

// The questions asked of a tree of boxes, written once for `DynamicBvh` and
// `ProxyTree`. Private to this module.

#include <engine/core/math/Raycast.hpp>
#include <engine/spatial/Query.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace engine::spatial {
	namespace raycast = core::math::raycast;

	// The walks over a binary tree of boxes, shared by the two trees of this
	// module. A `Tree` has `Nodes` with `Bounds`, `Parent`, `Left`, `Right` and
	// `ProxyIndex`, the `Proxies` its leaves name, a `Root`, and a `CachedHeight`
	// no smaller than its height.
	struct TreeInternals {
		// Every proxy whose box `reaches`, skipping the subtrees whose box `nears`
		// refuses. `nears` must accept any box that holds one `reaches` accepts.
		template <bool Bounded = false, class Tree, class Nears, class Reaches, class Visit>
		static bool ForEachReached(
			const Tree &tree,
			Nears &&nears,
			Reaches &&reaches,
			LayerMask mask,
			Visit &&visit,
			TraversalBudget *budget = nullptr
		) {
			if (tree.Root == Tree::INVALID_NODE) {
				return true;
			}

			// Parent links make this a stackless depth-first walk. A const query
			// therefore owns no visited state and does not allocate in proportion
			// to a malformed or deliberately skewed hierarchy.
			uint32_t at = tree.Root;
			uint32_t previous = Tree::INVALID_NODE;
			while (at != Tree::INVALID_NODE) {
				if constexpr (Bounded) {
					if (!budget->Consume()) return false;
				}
				const typename Tree::Node &node = tree.Nodes[at];
				uint32_t next = node.Parent;
				if (previous == node.Parent && nears(node.Bounds)) {
					if (node.ProxyIndex == Tree::INVALID_NODE) {
						next = node.Left;
					} else {
						const Proxy &proxy = tree.Proxies[node.ProxyIndex];
						if (proxy.Layers.Overlaps(mask) && reaches(proxy.Bounds) && !visit(proxy)) {
							return false;
						}
					}
				} else if (previous == node.Left) {
					next = node.Right;
				}
				previous = at;
				at = next;
			}
			return true;
		}

		// Every proxy whose box overlaps `volume`.
		template <bool Bounded = false, class Tree, class Visit>
		static bool ForEachCandidate(
			const Tree &tree,
			const core::AABB &volume,
			LayerMask mask,
			Visit &&visit,
			TraversalBudget *budget = nullptr
		) {
			const auto overlaps = [&](const core::AABB &box) { return box.Overlaps(volume); };
			return ForEachReached<Bounded>(tree, overlaps, overlaps, mask, visit, budget);
		}

		// Where a ray enters a node's box, or infinity when it misses within
		// `reach`. Clamped at zero for an origin inside.
		static float NodeEntry(
			const core::Ray &ray, const raycast::Reciprocal &reciprocal, const core::AABB &box, float reach
		) {
			constexpr float MISS = std::numeric_limits<float>::infinity();
			const raycast::Window window = raycast::BoxWindow(ray, reciprocal, box, reach);
			return window.Touched ? window.Entry : MISS;
		}

		// Nodes held by the ordered ray walk, which holds at most one pending
		// sibling per level. `DynamicBvh` is rebuilt once its height passes
		// `2 * ceil(log2(n)) + 1`, which is 65 for four billion leaves, and
		// `ProxyTree` rotates away any side more than a little taller than its other.
		static constexpr size_t RAY_STACK = 96;

		// The ordered closest-hit walk behind `spatial::CastRay`.
		//
		// Each node is tested against the ray itself, not the segment's
		// bounding box: a diagonal ray's box covers the whole scene, and walking
		// by it visited every node. The nearer child is descended first and a
		// pending node is dropped once the reach ends before it, so a hit
		// prunes everything behind it. Equal entries descend the left child
		// first, which keeps the visit order a function of the tree and ray.
		template <class Tree>
		static void
		CastRay(const Tree &tree, const core::Ray &ray, float maxDistance, LayerMask mask, RayVisitor visit) {
			if (tree.Root == Tree::INVALID_NODE) {
				return;
			}
			const raycast::Reciprocal reciprocal{ray.Direction};
			float reach = maxDistance;
			const auto visitLeaf = [&](const Proxy &proxy) {
				if (!proxy.Layers.Overlaps(mask)) return;
				const raycast::Hit hit = raycast::Box(ray, reciprocal, proxy.Bounds, reach);
				if (hit.Touched) reach = visit(proxy, hit.Distance, reach);
			};
			if (tree.CachedHeight + 1 >= RAY_STACK) {
				// Out of reach of the trees above; answered by the
				// unordered segment walk rather than by overrunning the stack.
				const core::Vector3 end = ray.PointAt(maxDistance);
				const core::AABB segment = core::AABB{ray.Origin, ray.Origin}.Union(core::AABB{end, end});
				ForEachCandidate(tree, segment, mask, [&](const Proxy &proxy) {
					visitLeaf(proxy);
					return true;
				});
				return;
			}

			struct Pending {
				uint32_t Node;
				float Entry;
			};
			std::array<Pending, RAY_STACK> stack;
			size_t count = 0;
			const float rootEntry = NodeEntry(ray, reciprocal, tree.Nodes[tree.Root].Bounds, reach);
			if (rootEntry <= reach) stack[count++] = {tree.Root, rootEntry};
			while (count != 0) {
				const Pending pending = stack[--count];
				if (pending.Entry > reach) continue;
				const typename Tree::Node &node = tree.Nodes[pending.Node];
				if (node.ProxyIndex != Tree::INVALID_NODE) {
					visitLeaf(tree.Proxies[node.ProxyIndex]);
					continue;
				}
				const float left = NodeEntry(ray, reciprocal, tree.Nodes[node.Left].Bounds, reach);
				const float right = NodeEntry(ray, reciprocal, tree.Nodes[node.Right].Bounds, reach);
				const bool leftFirst = left <= right;
				const Pending nearer = leftFirst ? Pending{node.Left, left} : Pending{node.Right, right};
				const Pending further = leftFirst ? Pending{node.Right, right} : Pending{node.Left, left};
				if (further.Entry <= reach) stack[count++] = further;
				if (nearer.Entry <= reach) stack[count++] = nearer;
			}
		}
	};

	inline float SurfaceArea(const core::AABB &bounds) {
		const core::Vector3 extent = bounds.Size();
		return 2.0f * (extent.X * extent.Y + extent.Y * extent.Z + extent.Z * extent.X);
	}

	inline bool Finite(const core::AABB &bounds) {
		return std::isfinite(bounds.Minimum.X) && std::isfinite(bounds.Minimum.Y) &&
			   std::isfinite(bounds.Minimum.Z) && std::isfinite(bounds.Maximum.X) &&
			   std::isfinite(bounds.Maximum.Y) && std::isfinite(bounds.Maximum.Z);
	}

	inline bool TreeCanTravel(const core::Ray &ray, float maxDistance) {
		return !(ray.Direction == core::Vector3::Zero) && maxDistance > 0.0f;
	}

	inline bool InsertId(std::span<uint64_t> found, uint64_t id, QueryResult &result) {
		if (result.Written == found.size()) {
			if (found.empty() || id >= found.back()) {
				result.Overflowed = true;
				return true;
			}
			result.Overflowed = true;
			result.Written--;
		}
		size_t slot = result.Written;
		while (slot > 0 && found[slot - 1] > id) {
			found[slot] = found[slot - 1];
			slot--;
		}
		found[slot] = id;
		result.Written++;
		return true;
	}

	// Whether a box moved along `motion` meets another: a moving box against a
	// still one is a moving point against the still one grown by the mover.
	struct SweptBox {
		// What a box over several others is grown by, in metres and as a part of
		// its size, so rounding cannot refuse it while one inside it is met.
		static constexpr float PRUNING_ROOM = 1.0f / 4096.0f;

		core::AABB Swept;
		core::Vector3 HalfExtent;
		core::Ray Path;
		raycast::Reciprocal Slopes;
		float Distance;

		SweptBox(const core::AABB &box, const core::Vector3 &motion, float distance)
			: Swept(box.Union(core::AABB{box.Minimum + motion, box.Maximum + motion})),
			  HalfExtent(box.Size() * 0.5f), Path{box.Centre(), motion / distance}, Slopes{Path.Direction},
			  Distance(distance) {}

		// Whether the mover meets `other`, given `room` more on every side.
		bool Meets(const core::AABB &other, float room) const {
			if (!other.Overlaps(Swept)) return false;
			const core::Vector3 half = other.Size() * 0.5f + HalfExtent;
			const core::AABB grown = core::AABB::FromCentre(
				other.Centre(), half * (1.0f + room) + core::Vector3{room, room, room}
			);
			return raycast::Box(Path, Slopes, grown, Distance).Touched;
		}
	};

	template <class Tree>
	void
	TreeCastRay(const Tree &tree, const core::Ray &ray, float maxDistance, LayerMask mask, RayVisitor visit) {
		if (!TreeCanTravel(ray, maxDistance)) {
			return;
		}
		TreeInternals::CastRay(tree, ray, maxDistance, mask, visit);
	}

	template <class Tree>
	QueryResult
	TreeOverlapBox(const Tree &tree, const core::AABB &box, LayerMask mask, std::span<uint64_t> found) {
		QueryResult result;
		TreeInternals::ForEachCandidate(tree, box, mask, [&](const Proxy &proxy) {
			return InsertId(found, proxy.Id, result);
		});
		return result;
	}

	template <class Tree>
	QueryResult TreeOverlapSphere(
		const Tree &tree, const core::Vector3 &centre, float radius, LayerMask mask, std::span<uint64_t> found
	) {
		QueryResult result;
		if (!(radius >= 0.0f)) {
			return result;
		}
		const core::AABB volume = core::AABB::FromCentre(centre, core::Vector3{radius, radius, radius});
		const float radiusSquared = radius * radius;
		TreeInternals::ForEachCandidate(tree, volume, mask, [&](const Proxy &proxy) {
			const core::Vector3 offset = proxy.Bounds.ClosestPoint(centre) - centre;
			return offset.MagnitudeSquared() > radiusSquared || InsertId(found, proxy.Id, result);
		});
		return result;
	}

	template <class Tree>
	QueryResult TreeShapeCast(
		const Tree &tree,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		std::span<uint64_t> found
	) {
		if (motion == core::Vector3::Zero) {
			return TreeOverlapBox(tree, box, mask, found);
		}
		QueryResult result;
		const float distance = motion.Magnitude();
		if (!(distance > 0.0f)) {
			return result;
		}
		const SweptBox sweep(box, motion, distance);
		TreeInternals::ForEachReached(
			tree,
			[&](const core::AABB &other) { return sweep.Meets(other, SweptBox::PRUNING_ROOM); },
			[&](const core::AABB &other) { return sweep.Meets(other, 0.0f); },
			mask,
			[&](const Proxy &proxy) { return InsertId(found, proxy.Id, result); }
		);
		return result;
	}
	template <class Tree>
	QueryResult TreeOverlapBox(
		const Tree &tree,
		const core::AABB &box,
		LayerMask mask,
		std::span<uint64_t> found,
		TraversalBudget &budget
	) {
		QueryResult result;
		TreeInternals::ForEachCandidate<true>(
			tree,
			box,
			mask,
			[&](const Proxy &proxy) {
				return budget.Consume(result.Written + 1) && InsertId(found, proxy.Id, result);
			},
			&budget
		);
		result.BudgetExhausted = budget.Exhausted;
		return result;
	}

	template <class Tree>
	QueryResult TreeShapeCast(
		const Tree &tree,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		std::span<uint64_t> found,
		TraversalBudget &budget
	) {
		if (motion == core::Vector3::Zero) return TreeOverlapBox(tree, box, mask, found, budget);
		QueryResult result;
		const float distance = motion.Magnitude();
		if (!(distance > 0.0f)) return result;
		const SweptBox sweep(box, motion, distance);
		TreeInternals::ForEachReached<true>(
			tree,
			[&](const core::AABB &other) { return sweep.Meets(other, SweptBox::PRUNING_ROOM); },
			[&](const core::AABB &other) { return sweep.Meets(other, 0.0f); },
			mask,
			[&](const Proxy &proxy) {
				return budget.Consume(result.Written + 1) && InsertId(found, proxy.Id, result);
			},
			&budget
		);
		result.BudgetExhausted = budget.Exhausted;
		return result;
	}
}
