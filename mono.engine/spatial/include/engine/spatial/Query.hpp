#pragma once

// Asking a hash grid, a hierarchy or a plain list of boxes what is where.
//
// **Everything here answers against boxes.** A grid holds a `Proxy`, a proxy
// holds an `AABB`, and that is the whole of what these functions know about a
// shape. So a hit is a *candidate* rather than a contact, and a normal is the
// face of an axis-aligned box rather than the surface of anything. A capsule
// standing in the corner of its own bounding box is reported by
// `OverlapSphere` from a metre away, correctly, and it is the caller's job to
// decide that the exact shapes do not touch.
//
// **There are two functions called `Raycast`.** This one hits proxy boxes in
// an index. `physics::Raycast` hits colliders: it walks the same `CastRay`
// and tests each candidate exactly inside the walk. Reaching for the wrong one
// does not fail to compile and does not obviously fail at runtime - it returns
// a plausible answer that is a box away from the right one.
//
// **The storage is the caller's.** Every list query writes into a span the
// caller owns and returns what it learned about the writing, so a system that
// queries every tick allocates nothing. `CODE_FORMAT.md` bans an output
// parameter "where a return value works", and here it does not work: the
// container has to be the caller's, and `QueryResult` is the struct return that
// carries the rest. `Raycast` and `RaycastBox` are the exceptions because
// there is at most one answer and it fits in the return - the same shape as
// `assets::Grant::Open` - and `CastRay` hands each candidate to the caller's
// visitor instead of storing anything.
//
// @tier L6 · shared

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/spatial/DynamicBvh.hpp>
#include <engine/spatial/HashGrid.hpp>
#include <engine/spatial/LayerMask.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>

namespace engine::spatial {

	// What a query did with the span it was given.
	//
	// **`Overflowed` is reported rather than inferred.** A span filled exactly
	// to its length and a span that ran out look identical from `Written`
	// alone, and a truncated overlap read as "and nothing more" is a contact
	// that never happens.
	//
	// @since v0.4
	struct QueryResult {
		// How many entries were written, from the front of the span.
		size_t Written = 0;

		// Whether there was more to report than the span could hold.
		bool Overflowed = false;

		// The traversal stopped before its next raw work item. Independent of span capacity.
		bool BudgetExhausted = false;
	};

	// The callback a ray walk hands each candidate to.
	//
	// Called with a proxy whose box the ray enters within the current reach,
	// the distance of that entry, and the reach itself. It returns the reach
	// the walk keeps: the same value to carry on, a shorter one once something
	// nearer is known. Proxies whose boxes start beyond the reach are not
	// visited, so a closest-hit caller running an exact test per candidate
	// stops the walk as soon as nothing further along can beat its answer.
	//
	// A non-owning reference to a callable, so the walk is one compiled body
	// for every caller and a closure costs no allocation. The callable must
	// outlive the call it is passed to, which a lambda written in the argument
	// list does.
	class RayVisitor {
	  public:
		template <class Visit>
		RayVisitor(Visit &&visit) // NOLINT(google-explicit-constructor)
			: Context(const_cast<void *>(static_cast<const void *>(&visit))),
			  Call([](void *context, const Proxy &proxy, float entry, float reach) {
				  return (*static_cast<std::remove_reference_t<Visit> *>(context))(proxy, entry, reach);
			  }) {}

		// Hands one candidate to the callable and returns the reach it keeps.
		float operator()(const Proxy &proxy, float entry, float reach) const {
			return Call(Context, proxy, entry, reach);
		}

	  private:
		void *Context;
		float (*Call)(void *, const Proxy &, float, float);
	};

	// Walks the proxies a ray meets, nearest region first, clipped by reach.
	//
	// The one ray walk both indexes share. The grid steps cells along the ray
	// and stops once the reach ends inside the cell just visited; the tree
	// tests the ray against each node, descends the nearer child first and
	// skips nodes that start beyond the reach. Every visited proxy passed the
	// mask and an exact ray-box test against its own tight bounds.
	//
	// Visit order is a function of the index and the ray alone, so a caller
	// that breaks equal distances by proxy id gets the same answer on every
	// run and thread. A ray with no direction, or a reach that is not
	// positive, visits nothing.
	//
	// @threadsafe
	void
	CastRay(const HashGrid &grid, const core::Ray &ray, float maxDistance, LayerMask mask, RayVisitor visit);
	// The same walk over a hierarchy.
	void CastRay(
		const DynamicBvh &tree, const core::Ray &ray, float maxDistance, LayerMask mask, RayVisitor visit
	);

	// Finds the nearest proxy box a ray meets.
	//
	// A `CastRay` visitor that tests each candidate box and keeps the
	// closest. Two candidates at the same distance resolve to the smaller
	// proxy id, so the grid and the tree agree.
	//
	// @param grid        The index to ask.
	// @param ray         Origin and **unit** direction. A ray with no direction
	//                    finds nothing.
	// @param maxDistance How far to travel, in metres. Zero or less finds
	//                    nothing.
	// @param mask        Which layers to consider. A proxy is a candidate when
	//                    it shares any layer with this.
	// @return The nearest hit, or nothing. There is no "invalid hit".
	// @threadsafe
	std::optional<core::RayHit>
	Raycast(const HashGrid &grid, const core::Ray &ray, float maxDistance, LayerMask mask = LayerMask::All());

	// The same walk over a plain list of boxes, testing every proxy once.
	//
	// For a cast over boxes gathered just for it, where building an index
	// would cost far more than the cast: a grid over a large map spends
	// millions of cell entries to answer one ray. Visits in list order.
	void CastRay(
		std::span<const Proxy> proxies,
		const core::Ray &ray,
		float maxDistance,
		LayerMask mask,
		RayVisitor visit
	);

	// Where a ray enters one axis-aligned box, with the face it entered
	// through, or nothing. `Id` is zero. For a caller testing a shape of its
	// own in the shape's local frame, such as an oriented box.
	// @threadsafe
	std::optional<core::RayHit> RaycastBox(const core::Ray &ray, const core::AABB &box, float maxDistance);

	// Finds the nearest matching DynamicBvh proxy hit by the ray.
	std::optional<core::RayHit> Raycast(
		const DynamicBvh &tree, const core::Ray &ray, float maxDistance, LayerMask mask = LayerMask::All()
	);

	// Finds every proxy box a ray meets, nearest first.
	//
	// When the span cannot hold them all it keeps the **nearest**, which is the
	// half a caller almost always wants, and says that it dropped the rest.
	//
	// @param grid        The index to ask.
	// @param ray         Origin and unit direction.
	// @param maxDistance How far to travel, in metres.
	// @param mask        Which layers to consider.
	// @param hits        Where to write, owned by the caller. Written from the
	//                    front, in increasing distance.
	// @threadsafe
	QueryResult RaycastAll(
		const HashGrid &grid,
		const core::Ray &ray,
		float maxDistance,
		LayerMask mask,
		std::span<core::RayHit> hits
	);
	// Writes nearest-first DynamicBvh ray hits into the caller-owned span.
	QueryResult RaycastAll(
		const DynamicBvh &tree,
		const core::Ray &ray,
		float maxDistance,
		LayerMask mask,
		std::span<core::RayHit> hits
	);

	// Finds every proxy whose box overlaps `box`, touching included.
	//
	// @param grid  The index to ask.
	// @param box   The volume to test, in world space.
	// @param mask  Which layers to consider.
	// @param found Where to write the ids, owned by the caller.
	// @threadsafe
	QueryResult
	OverlapBox(const HashGrid &grid, const core::AABB &box, LayerMask mask, std::span<uint64_t> found);
	QueryResult
	// Writes DynamicBvh proxy IDs whose bounds overlap the world-space box.
	OverlapBox(const DynamicBvh &tree, const core::AABB &box, LayerMask mask, std::span<uint64_t> found);

	// Finds overlapping proxy boxes whose opaque id is greater than a cutoff.
	//
	// This is the allocation-free half of an unordered pair walk. A caller whose
	// proxy ids are dense row indices queries row N with cutoff N, so each pair
	// is written once instead of gathered once from each endpoint. Filtering is
	// done before the output span is filled, so skipped ids cannot cause a false
	// overflow.
	//
	// @param grid             The index to ask.
	// @param box              The volume to test, in world space.
	// @param mask             Which layers to consider.
	// @param minimumExclusive Only ids greater than this are written.
	// @param found            Where to write the ids, owned by the caller.
	// @threadsafe
	// @since v0.22
	QueryResult OverlapBoxAfterId(
		const HashGrid &grid,
		const core::AABB &box,
		LayerMask mask,
		uint64_t minimumExclusive,
		std::span<uint64_t> found
	);

	// Finds every proxy whose box comes within `radius` of `centre`.
	//
	// The test is against the box, so this is the distance to the nearest point
	// of a proxy's bounds and not to whatever shape is inside them.
	//
	// @param grid   The index to ask.
	// @param centre The middle of the sphere, in world space.
	// @param radius Its radius in metres. A negative radius finds nothing.
	// @param mask   Which layers to consider.
	// @param found  Where to write the ids, owned by the caller.
	// @threadsafe
	QueryResult OverlapSphere(
		const HashGrid &grid,
		const core::Vector3 &centre,
		float radius,
		LayerMask mask,
		std::span<uint64_t> found
	);
	// Writes DynamicBvh proxy IDs whose bounds come within the sphere radius.
	QueryResult OverlapSphere(
		const DynamicBvh &tree,
		const core::Vector3 &centre,
		float radius,
		LayerMask mask,
		std::span<uint64_t> found
	);

	// Sweeps an axis-aligned box along `motion` and finds what it would meet.
	//
	// **An axis-aligned box and only that.** A shape-typed sweep needs
	// `scene::ShapeKind`, which is L7, and this module is L6 - so the sweep
	// that knows about spheres and cylinders belongs to `physics`, layered on
	// top of this one. Nothing here holds a rotation either, so there is no
	// oriented sweep to be had at this layer even in principle.
	//
	// Zero motion is `OverlapBox`, and is answered by calling it.
	//
	// @param grid   The index to ask.
	// @param box    Where the swept box starts, in world space.
	// @param motion How far and which way it travels, in metres.
	// @param mask   Which layers to consider.
	// @param found  Where to write the ids, owned by the caller.
	// @threadsafe
	QueryResult ShapeCast(
		const HashGrid &grid,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		std::span<uint64_t> found
	);

	// Sweeps an axis-aligned box and reports only proxy ids above a cutoff.
	//
	// This is the allocation-free half of an ordered swept-pair walk. It has
	// the same exact swept-box filter as `ShapeCast`, while ensuring each dense
	// id pair is emitted from its lower id only. Zero motion is
	// `OverlapBoxAfterId`.
	//
	// @param grid             The index to ask.
	// @param box              Where the swept box starts, in world space.
	// @param motion           How far and which way it travels, in metres.
	// @param mask             Which layers to consider.
	// @param minimumExclusive Only ids greater than this are written.
	// @param found            Where to write the ids, owned by the caller.
	// @threadsafe
	QueryResult ShapeCastAfterId(
		const HashGrid &grid,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		uint64_t minimumExclusive,
		std::span<uint64_t> found
	);
	// Writes DynamicBvh proxy IDs met by the swept axis-aligned box.
	QueryResult ShapeCast(
		const DynamicBvh &tree,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		std::span<uint64_t> found
	);
	// Bounded forms charge rejected cells, bucket entries, and tree nodes too.
	// Query state and the allowance belong to the caller, keeping reads thread safe.
	QueryResult OverlapBox(
		const HashGrid &index,
		const core::AABB &box,
		LayerMask mask,
		std::span<uint64_t> found,
		TraversalBudget &budget
	);
	// Sweeps the box with caller-owned fuel, including rejected traversal work.
	// Zero motion uses bounded overlap. Exhaustion leaves a valid partial span and
	// sets BudgetExhausted independently of output-capacity Overflowed.
	QueryResult ShapeCast(
		const HashGrid &index,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		std::span<uint64_t> found,
		TraversalBudget &budget
	);
	// Finds tree boxes overlapping the volume, charging rejected nodes and result insertion.
	// Exhaustion returns valid partial ids in increasing order and sets BudgetExhausted
	// independently of Overflowed. Unvisited nodes may contain smaller ids.
	QueryResult OverlapBox(
		const DynamicBvh &index,
		const core::AABB &box,
		LayerMask mask,
		std::span<uint64_t> found,
		TraversalBudget &budget
	);
	// Sweeps the box through the tree with caller-owned fuel; zero motion uses overlap.
	// Exhaustion returns valid partial ids in increasing order and sets BudgetExhausted
	// independently of Overflowed. Unvisited nodes may contain smaller ids.
	QueryResult ShapeCast(
		const DynamicBvh &index,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		std::span<uint64_t> found,
		TraversalBudget &budget
	);
	// Finds overlapping grid boxes with ids strictly greater than minimumExclusive.
	// Rejected traversal work consumes fuel too. Exhaustion leaves a valid partial
	// span and sets BudgetExhausted independently of output-capacity Overflowed.
	QueryResult OverlapBoxAfterId(
		const HashGrid &grid,
		const core::AABB &box,
		LayerMask mask,
		uint64_t minimumExclusive,
		std::span<uint64_t> found,
		TraversalBudget &budget
	);
	// Sweeps the box for ids strictly greater than minimumExclusive, charging rejected work.
	// Zero motion uses the matching bounded overlap. Exhaustion leaves a valid partial
	// span and sets BudgetExhausted independently of output-capacity Overflowed.
	QueryResult ShapeCastAfterId(
		const HashGrid &grid,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		uint64_t minimumExclusive,
		std::span<uint64_t> found,
		TraversalBudget &budget
	);

}
