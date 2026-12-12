#include "GridInternals.hpp"
#include "RayBox.hpp"

#include <engine/spatial/Query.hpp>

#include <cstdint>

namespace engine::spatial {

	namespace {
		// Whether a ray can find anything at all before a grid is consulted.
		bool CanTravel(const core::Ray &ray, float maxDistance) {
			// `!(x > 0)` rather than `x <= 0`, so a NaN distance is refused
			// rather than being carried into the slab test where it compares
			// false against everything.
			return !(ray.Direction == core::Vector3::Zero) && maxDistance > 0.0f;
		}

		// Appends one id, or reports that there was nowhere to put it.
		//
		// @return False when the span is full, which stops the walk - there is
		//         nothing further to learn once the answer cannot be recorded.
		bool Append(std::span<uint64_t> found, uint64_t id, QueryResult &result) {
			if (result.Written == found.size()) {
				result.Overflowed = true;
				return false;
			}
			found[result.Written++] = id;
			return true;
		}

		// Runs the common swept-box walk after the caller decides which proxy ids
		// may enter the result.
		template <bool Bounded = false, class Accept>
		QueryResult ShapeCastAccepted(
			const HashGrid &grid,
			const core::AABB &box,
			const core::Vector3 &motion,
			LayerMask mask,
			std::span<uint64_t> found,
			Accept &&accept,
			TraversalBudget *budget = nullptr
		) {
			QueryResult result;
			const core::Vector3 halfExtent = box.Size() * 0.5f;
			const float distance = motion.Magnitude();
			if (!(distance > 0.0f)) {
				// Zero motion is routed to an overlap before this runs, so only a
				// non-finite motion lands here. Fall back to the start volume
				// rather than carrying NaN into the slab test, keeping the
				// caller's id filter through the shared accept predicate.
				GridInternals::ForEachCandidateAccepted<Bounded>(
					grid,
					box,
					mask,
					[](const Proxy &) { return true; },
					[&](const Proxy &proxy) {
						if (!accept(proxy)) {
							return true;
						}
						return Append(found, proxy.Id, result);
					},
					budget
				);
				if constexpr (Bounded) result.BudgetExhausted = budget->Exhausted;
				return result;
			}
			const core::Ray ray{box.Centre(), motion / distance};
			const RayReciprocal reciprocal{ray.Direction};
			const core::AABB swept = box.Union(core::AABB{box.Minimum + motion, box.Maximum + motion});

			GridInternals::ForEachCandidateAlongSweptBox<Bounded>(
				grid,
				ray,
				reciprocal,
				distance,
				halfExtent,
				swept,
				mask,
				[&](const Proxy &proxy) {
					if (!accept(proxy)) {
						return true;
					}
					// A moving box against a still box is a moving point against the
					// still box grown by the moving half-extent.
					const core::AABB expanded = core::AABB::FromCentre(
						proxy.Bounds.Centre(), proxy.Bounds.Size() * 0.5f + halfExtent
					);
					if (!IntersectRayBox(ray, reciprocal, expanded, distance).Touched) {
						return true;
					}
					return Append(found, proxy.Id, result);
				},
				budget
			);
			if constexpr (Bounded) result.BudgetExhausted = budget->Exhausted;
			return result;
		}

		// Runs a ray walk with the closest-box visitor `Raycast` answers with.
		// Equal entries keep the smaller id, so the grid and the tree agree.
		template <class Walk> std::optional<core::RayHit> NearestBox(const core::Ray &ray, Walk &&walk) {
			const RayReciprocal reciprocal{ray.Direction};
			std::optional<core::RayHit> nearest;
			walk([&](const Proxy &proxy, float entry, float reach) {
				if (nearest &&
					(entry > nearest->Distance || (entry == nearest->Distance && proxy.Id >= nearest->Id))) {
					return reach;
				}
				const BoxHit box = IntersectRayBox(ray, reciprocal, proxy.Bounds, reach);
				nearest = core::RayHit{proxy.Id, entry, ray.PointAt(entry), box.Normal};
				return entry;
			});
			return nearest;
		}

		// Inserts a hit into a span held in increasing distance, then id,
		// dropping the furthest when there is no room.
		//
		// Linear in the span's length, which is the right shape here: the spans
		// a caller passes are small, and the alternative - collect everything
		// then sort - needs storage the caller did not give us.
		void InsertNearest(std::span<core::RayHit> hits, const core::RayHit &hit, QueryResult &result) {
			const auto before = [](const core::RayHit &first, const core::RayHit &second) {
				return first.Distance < second.Distance ||
					   (first.Distance == second.Distance && first.Id < second.Id);
			};
			if (result.Written == hits.size()) {
				result.Overflowed = true;
				if (hits.empty() || !before(hit, hits.back())) {
					return;
				}
				// Room is made by discarding the furthest, so a full span keeps
				// the nearest rather than the first found.
				result.Written--;
			}

			size_t slot = result.Written;
			while (slot > 0 && before(hit, hits[slot - 1])) {
				hits[slot] = hits[slot - 1];
				slot--;
			}
			hits[slot] = hit;
			result.Written++;
		}

		// Runs a ray walk keeping every box it meets, nearest first.
		//
		// **The reach never shrinks.** A full span could stop once the
		// furthest hit it kept is nearer than the walk, and the count it
		// reports would then be wrong: `Overflowed` says "there were more than
		// fit", and every hit past the stop is one more that did not.
		template <class Walk>
		QueryResult AllBoxes(const core::Ray &ray, std::span<core::RayHit> hits, Walk &&walk) {
			const RayReciprocal reciprocal{ray.Direction};
			QueryResult result;
			walk([&](const Proxy &proxy, float entry, float reach) {
				const BoxHit box = IntersectRayBox(ray, reciprocal, proxy.Bounds, reach);
				InsertNearest(hits, core::RayHit{proxy.Id, entry, ray.PointAt(entry), box.Normal}, result);
				return reach;
			});
			return result;
		}
	}

	void CastRay(
		std::span<const Proxy> proxies,
		const core::Ray &ray,
		float maxDistance,
		LayerMask mask,
		RayVisitor visit
	) {
		if (!CanTravel(ray, maxDistance)) {
			return;
		}
		const RayReciprocal reciprocal{ray.Direction};
		float reach = maxDistance;
		for (const Proxy &proxy : proxies) {
			if (!proxy.Layers.Overlaps(mask)) continue;
			const BoxHit box = IntersectRayBox(ray, reciprocal, proxy.Bounds, reach);
			if (box.Touched) reach = visit(proxy, box.Distance, reach);
		}
	}

	std::optional<core::RayHit> RaycastBox(const core::Ray &ray, const core::AABB &box, float maxDistance) {
		if (!CanTravel(ray, maxDistance)) {
			return std::nullopt;
		}
		const BoxHit hit = IntersectRayBox(ray, RayReciprocal{ray.Direction}, box, maxDistance);
		if (!hit.Touched) return std::nullopt;
		return core::RayHit{0, hit.Distance, ray.PointAt(hit.Distance), hit.Normal};
	}

	void
	CastRay(const HashGrid &grid, const core::Ray &ray, float maxDistance, LayerMask mask, RayVisitor visit) {
		if (!CanTravel(ray, maxDistance)) {
			return;
		}
		const RayReciprocal reciprocal{ray.Direction};
		float reach = maxDistance;
		GridInternals::ForEachCandidateAlongRay(
			grid,
			ray,
			reciprocal,
			maxDistance,
			mask,
			[&](const Proxy &proxy) {
				const BoxHit box = IntersectRayBox(ray, reciprocal, proxy.Bounds, reach);
				if (box.Touched) {
					reach = visit(proxy, box.Distance, reach);
				}
				return true;
			},
			// **The stop that makes the walk worth having.** A proxy is reported
			// from the first cell of the run the ray makes through its cell
			// range, so nothing found later can start before this cell ends.
			// Once the reach is inside this cell nothing further along can be
			// nearer; equal is still walked so a tie can resolve by id.
			[&](float exit) { return reach >= exit; }
		);
	}

	std::optional<core::RayHit>
	Raycast(const HashGrid &grid, const core::Ray &ray, float maxDistance, LayerMask mask) {
		return NearestBox(ray, [&](RayVisitor visit) { CastRay(grid, ray, maxDistance, mask, visit); });
	}

	QueryResult RaycastAll(
		const HashGrid &grid,
		const core::Ray &ray,
		float maxDistance,
		LayerMask mask,
		std::span<core::RayHit> hits
	) {
		return AllBoxes(ray, hits, [&](RayVisitor visit) { CastRay(grid, ray, maxDistance, mask, visit); });
	}

	std::optional<core::RayHit>
	Raycast(const DynamicBvh &tree, const core::Ray &ray, float maxDistance, LayerMask mask) {
		return NearestBox(ray, [&](RayVisitor visit) { CastRay(tree, ray, maxDistance, mask, visit); });
	}

	QueryResult RaycastAll(
		const DynamicBvh &tree,
		const core::Ray &ray,
		float maxDistance,
		LayerMask mask,
		std::span<core::RayHit> hits
	) {
		return AllBoxes(ray, hits, [&](RayVisitor visit) { CastRay(tree, ray, maxDistance, mask, visit); });
	}

	QueryResult
	OverlapBox(const HashGrid &grid, const core::AABB &box, LayerMask mask, std::span<uint64_t> found) {
		QueryResult result;
		GridInternals::ForEachCandidate(grid, box, mask, [&](const Proxy &proxy) {
			return Append(found, proxy.Id, result);
		});
		return result;
	}

	QueryResult OverlapBoxAfterId(
		const HashGrid &grid,
		const core::AABB &box,
		LayerMask mask,
		uint64_t minimumExclusive,
		std::span<uint64_t> found
	) {
		QueryResult result;
		GridInternals::ForEachCandidateAfterId(grid, box, mask, minimumExclusive, [&](const Proxy &proxy) {
			return Append(found, proxy.Id, result);
		});
		return result;
	}

	QueryResult OverlapSphere(
		const HashGrid &grid,
		const core::Vector3 &centre,
		float radius,
		LayerMask mask,
		std::span<uint64_t> found
	) {
		QueryResult result;

		// `!(radius >= 0)` also refuses a NaN, which would otherwise build a
		// volume that matches nothing while the distance test matched
		// everything.
		if (!(radius >= 0.0f)) {
			return result;
		}

		const core::AABB volume = core::AABB::FromCentre(centre, core::Vector3{radius, radius, radius});
		const float radiusSquared = radius * radius;

		GridInternals::ForEachCandidate(grid, volume, mask, [&](const Proxy &proxy) {
			// Squared throughout, so the test costs no square root. The nearest
			// point of the box, not its centre - a large box beside a small
			// sphere is in contact long before their centres are close.
			const core::Vector3 offset = proxy.Bounds.ClosestPoint(centre) - centre;
			if (offset.MagnitudeSquared() > radiusSquared) {
				return true;
			}
			return Append(found, proxy.Id, result);
		});

		return result;
	}

	QueryResult ShapeCast(
		const HashGrid &grid,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		std::span<uint64_t> found
	) {
		if (motion == core::Vector3::Zero) {
			return OverlapBox(grid, box, mask, found);
		}
		return ShapeCastAccepted(grid, box, motion, mask, found, [](const Proxy &) { return true; });
	}

	QueryResult ShapeCastAfterId(
		const HashGrid &grid,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		uint64_t minimumExclusive,
		std::span<uint64_t> found
	) {
		if (motion == core::Vector3::Zero) {
			return OverlapBoxAfterId(grid, box, mask, minimumExclusive, found);
		}
		return ShapeCastAccepted(grid, box, motion, mask, found, [minimumExclusive](const Proxy &proxy) {
			return proxy.Id > minimumExclusive;
		});
	}
	QueryResult OverlapBox(
		const HashGrid &grid,
		const core::AABB &box,
		LayerMask mask,
		std::span<uint64_t> found,
		TraversalBudget &budget
	) {
		QueryResult result;
		GridInternals::ForEachCandidateAccepted<true>(
			grid,
			box,
			mask,
			[](const Proxy &) { return true; },
			[&](const Proxy &proxy) { return Append(found, proxy.Id, result); },
			&budget
		);
		result.BudgetExhausted = budget.Exhausted;
		return result;
	}

	QueryResult OverlapBoxAfterId(
		const HashGrid &grid,
		const core::AABB &box,
		LayerMask mask,
		uint64_t minimumExclusive,
		std::span<uint64_t> found,
		TraversalBudget &budget
	) {
		QueryResult result;
		GridInternals::ForEachCandidateAccepted<true>(
			grid,
			box,
			mask,
			[minimumExclusive](const Proxy &proxy) { return proxy.Id > minimumExclusive; },
			[&](const Proxy &proxy) { return Append(found, proxy.Id, result); },
			&budget
		);
		result.BudgetExhausted = budget.Exhausted;
		return result;
	}

	QueryResult ShapeCast(
		const HashGrid &grid,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		std::span<uint64_t> found,
		TraversalBudget &budget
	) {
		if (motion == core::Vector3::Zero) return OverlapBox(grid, box, mask, found, budget);
		return ShapeCastAccepted<true>(
			grid, box, motion, mask, found, [](const Proxy &) { return true; }, &budget
		);
	}

	QueryResult ShapeCastAfterId(
		const HashGrid &grid,
		const core::AABB &box,
		const core::Vector3 &motion,
		LayerMask mask,
		uint64_t minimumExclusive,
		std::span<uint64_t> found,
		TraversalBudget &budget
	) {
		if (motion == core::Vector3::Zero)
			return OverlapBoxAfterId(grid, box, mask, minimumExclusive, found, budget);
		return ShapeCastAccepted<true>(
			grid,
			box,
			motion,
			mask,
			found,
			[minimumExclusive](const Proxy &proxy) { return proxy.Id > minimumExclusive; },
			&budget
		);
	}

}
