#include "ContactPairs.hpp"
#include "ConvexQuery.hpp"
#include "ObservationInternal.hpp"
#include "PipelineInternals.hpp"
#include "QueryInternal.hpp"
#include "RootScope.hpp"
#include "ShapeRay.hpp"
#include "ShapeSupport.hpp"
#include "SolidShapes.hpp"
#include "WorldResource.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/math/Raycast.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Integrate.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Query.hpp>
#include <engine/physics/Shapes.hpp>
#include <engine/scene/AuthoredAffordance.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/QueryPassThrough.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/spatial/DynamicBvh.hpp>
#include <engine/spatial/HashGrid.hpp>
#include <engine/spatial/LayerMask.hpp>
#include <engine/spatial/Query.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace engine::physics {

	namespace {
		// One index and the records beside it, so the two halves of a world
		// are one loop rather than two copies of it.
		// `Statics` is set on the static half only, which is indexed twice: see
		// `QueryStatic`.
		struct Index {
			const spatial::HashGrid *Grid = nullptr;
			const spatial::DynamicBvh *Tree = nullptr;
			bool TreeActive = false;
			const std::vector<ColliderRecord> *Records = nullptr;
			const PhysicsWorld *Statics = nullptr;
			// Where the query's work is counted, or null while nobody reads it.
			const PhysicsQueryTally *Tally = nullptr;
		};

		// Counts one answered row.
		void CountHit(const Index &index) {
			if (index.Tally != nullptr) index.Tally->Hits.fetch_add(1, std::memory_order_relaxed);
		}

		spatial::QueryResult QueryOverlap(
			const Index &index, const core::AABB &box, spatial::LayerMask mask, std::span<uint64_t> candidates
		) {
			if (index.Statics != nullptr)
				return QueryStatic(
					*index.Statics, candidates, [&](const auto &grid, std::span<uint64_t> into) {
						return spatial::OverlapBox(grid, box, mask, into);
					}
				);
			return index.TreeActive ? spatial::OverlapBox(*index.Tree, box, mask, candidates)
									: spatial::OverlapBox(*index.Grid, box, mask, candidates);
		}

		void QueryCastRay(
			const Index &index,
			const core::Ray &ray,
			float maxDistance,
			spatial::LayerMask mask,
			spatial::RayVisitor visit
		) {
			if (index.TreeActive) {
				spatial::CastRay(*index.Tree, ray, maxDistance, mask, visit);
			} else if (index.Statics != nullptr) {
				const PhysicsWorld &world = *index.Statics;
				spatial::CastRay(
					*index.Grid,
					ray,
					maxDistance,
					mask,
					[&](const spatial::Proxy &proxy, float entry, float reach) {
						return StaleStatic(world, proxy.Id) ? reach : visit(proxy, entry, reach);
					}
				);
				spatial::CastRay(PipelineInternals::LooseStatics(world), ray, maxDistance, mask, visit);
			} else {
				spatial::CastRay(*index.Grid, ray, maxDistance, mask, visit);
			}
		}

		spatial::QueryResult QueryShapeCast(
			const Index &index,
			const core::AABB &box,
			const core::Vector3 &motion,
			spatial::LayerMask mask,
			std::span<uint64_t> candidates
		) {
			if (index.Statics != nullptr)
				return QueryStatic(
					*index.Statics, candidates, [&](const auto &grid, std::span<uint64_t> into) {
						return spatial::ShapeCast(grid, box, motion, mask, into);
					}
				);
			return index.TreeActive ? spatial::ShapeCast(*index.Tree, box, motion, mask, candidates)
									: spatial::ShapeCast(*index.Grid, box, motion, mask, candidates);
		}

		// A ray moved along itself to just short of a candidate's bounds.
		struct RebasedRay {
			core::Ray Ray;
			// How far along the original ray the new origin is, in metres.
			float Shift = 0.0f;
		};

		// Rebases a ray to just before its entry into a candidate's bounds.
		//
		// **Precision, not speed.** An exact shape test run from a far origin
		// does its slab and quadratic arithmetic at the scale of the whole ray,
		// so a 1,000 km weather ray reports a surface centimetres off. Run from
		// beside the shape, the same arithmetic is at the scale of the shape.
		// The new origin is computed in double so the move itself adds no
		// sideways error, and it stops short of the entry by a margin larger
		// than the entry's own rounding, so it is never already inside the
		// surface it is about to report. An origin inside the bounds is not
		// moved, so a ray starting inside a shape still reports zero.
		RebasedRay RebaseRay(const core::Ray &ray, float entry) {
			constexpr float ENTRY_ROUNDING_MARGIN = 1.0f / 65536.0f;
			const float shift = entry - entry * ENTRY_ROUNDING_MARGIN;
			if (!(shift > 0.0f)) return RebasedRay{ray, 0.0f};
			const double along = shift;
			const core::Vector3 origin{
				static_cast<float>(ray.Origin.X + static_cast<double>(ray.Direction.X) * along),
				static_cast<float>(ray.Origin.Y + static_cast<double>(ray.Direction.Y) * along),
				static_cast<float>(ray.Origin.Z + static_cast<double>(ray.Direction.Z) * along),
			};
			return RebasedRay{core::Ray{origin, ray.Direction}, shift};
		}

		// One collider, resolved from a candidate id.
		struct QueryCandidate {
			// The part it stands for, and the row it is.
			ecs::Entity Owner;
			ecs::Entity Row;
			ShapeInstance Shape;
			bool Present = false;
			bool BakedGeometry = false;
			bool Trigger = false;
		};

		QueryCandidate ResolveCandidate(
			const ecs::Store &store, const Index &index, uint64_t id, bool requireQueryable = true
		) {
			if (index.Tally != nullptr) index.Tally->Tested.fetch_add(1, std::memory_order_relaxed);
			const std::vector<ColliderRecord> &records = *index.Records;
			const auto at = static_cast<size_t>(id);
			if (at >= records.size()) {
				return QueryCandidate{};
			}

			const ecs::Entity owner = records[at].Owner;
			// Generated ground and trunks are local rows every host derives alike.
			if (!store.AdoptOnly() && !store.Has<scene::HostDerived>(owner) &&
				ecs::IsClientLocalInstance(store, owner))
				return QueryCandidate{};
			const scene::Transform *transform = store.Get<scene::Transform>(owner);
			const scene::Collider *collider = store.Get<scene::Collider>(owner);
			if (transform == nullptr || collider == nullptr) {
				return QueryCandidate{};
			}
			if (requireQueryable && !collider->CanQuery) {
				return QueryCandidate{};
			}

			// **The baked geometry, resolved here as well as in the narrow
			// phase.** A query and a contact are two different switches on
			// `ShapeKind`, so they are two different ways to have forgotten the
			// kinds that carry their shape by name - and the failure is silent
			// and asymmetric: a raycast would report the *part's* bound where a
			// contact reported the hull, so a ray and a body would disagree
			// about where a rock is.
			//
			// **The table is fetched per candidate rather than once**, unlike
			// the narrow phase's, because a query has no per-step scope to hang
			// it on and takes a `const ecs::Store &` by design - see the header,
			// which explains why that is what lets several workers raycast one
			// world at a time. A resource lookup is a subscript, and a query
			// examines a handful of candidates where the narrow phase examines
			// every pair.
			const scene::ColliderGeometry geometry = scene::ColliderShapes(store).Of(owner, *collider);

			return QueryCandidate{
				scene::CollisionPartOf(store, owner),
				owner,
				ShapeInstance{
					transform->Frame,
					collider->Extent,
					collider->Shape,
					geometry.Hull,
					geometry.Mesh,
					geometry.Compound,
				},
				true,
				scene::NamesBakedShape(collider->Shape),
				collider->Trigger,
			};
		}

		bool PrimitiveContainsPoint(const ShapeInstance &shape, const core::Vector3 &point) {
			const core::Vector3 local = shape.Frame.PointToObjectSpace(point);
			const double x = local.X;
			const double y = local.Y;
			const double z = local.Z;
			const double radius = shape.Extent.X;
			switch (shape.Shape) {
			case scene::ShapeKind::Box:
				return std::abs(x) <= static_cast<double>(shape.Extent.X) &&
					   std::abs(y) <= static_cast<double>(shape.Extent.Y) &&
					   std::abs(z) <= static_cast<double>(shape.Extent.Z);
			case scene::ShapeKind::Sphere:
				return x * x + y * y + z * z <= radius * radius;
			case scene::ShapeKind::Cylinder:
				return std::abs(y) <= static_cast<double>(shape.Extent.Y) && x * x + z * z <= radius * radius;
			case scene::ShapeKind::Capsule: {
				const double axis =
					std::clamp(y, -static_cast<double>(shape.Extent.Y), static_cast<double>(shape.Extent.Y));
				const double offsetY = y - axis;
				return x * x + offsetY * offsetY + z * z <= radius * radius;
			}
			case scene::ShapeKind::Hull:
			case scene::ShapeKind::Mesh:
			case scene::ShapeKind::Compound:
				return false;
			}
			return false;
		}

		bool PrimitiveContainsBox(const ShapeInstance &shape, const core::AABB &box) {
			for (uint8_t corner = 0; corner < 8; ++corner) {
				const core::Vector3 point{
					(corner & 1) == 0 ? box.Minimum.X : box.Maximum.X,
					(corner & 2) == 0 ? box.Minimum.Y : box.Maximum.Y,
					(corner & 4) == 0 ? box.Minimum.Z : box.Maximum.Z,
				};
				if (!PrimitiveContainsPoint(shape, point)) return false;
			}
			return true;
		}

		bool
		PrimitiveSignedDistance(const ShapeInstance &shape, const core::Vector3 &point, float &distance) {
			const core::Vector3 local = shape.Frame.PointToObjectSpace(point);
			const double x = local.X;
			const double y = local.Y;
			const double z = local.Z;
			const auto length = [](double first, double second, double third = 0.0) {
				return std::sqrt(first * first + second * second + third * third);
			};
			double signedDistance = 0.0;
			switch (shape.Shape) {
			case scene::ShapeKind::Box: {
				const double qx = std::abs(x) - shape.Extent.X;
				const double qy = std::abs(y) - shape.Extent.Y;
				const double qz = std::abs(z) - shape.Extent.Z;
				if (!(shape.Extent.X >= 0.0f) || !(shape.Extent.Y >= 0.0f) || !(shape.Extent.Z >= 0.0f))
					return false;
				signedDistance = length(std::max(qx, 0.0), std::max(qy, 0.0), std::max(qz, 0.0)) +
								 std::min(std::max({qx, qy, qz}), 0.0);
				break;
			}
			case scene::ShapeKind::Sphere:
				if (!(shape.Extent.X >= 0.0f)) return false;
				signedDistance = length(x, y, z) - shape.Extent.X;
				break;
			case scene::ShapeKind::Cylinder: {
				if (!(shape.Extent.X >= 0.0f) || !(shape.Extent.Y >= 0.0f)) return false;
				const double radial = length(x, z) - shape.Extent.X;
				const double axial = std::abs(y) - shape.Extent.Y;
				signedDistance = length(std::max(radial, 0.0), std::max(axial, 0.0)) +
								 std::min(std::max(radial, axial), 0.0);
				break;
			}
			case scene::ShapeKind::Capsule:
			case scene::ShapeKind::Hull:
			case scene::ShapeKind::Mesh:
			case scene::ShapeKind::Compound:
				return false;
			}
			if (!std::isfinite(signedDistance) || signedDistance < -std::numeric_limits<float>::max() ||
				signedDistance > std::numeric_limits<float>::max())
				return false;
			distance = static_cast<float>(signedDistance);
			return true;
		}

		// The two indexes of a world, in a fixed order.
		//
		// Dynamic first and static second, always. A query's answer is a set,
		// but the *order* it is written into the caller's span is part of what
		// a recorded run reproduces - and a caller whose span overflows keeps a
		// prefix, so the order decides which colliders that prefix holds.
		struct Indexes {
			Index Entry[2];
			bool Valid = false;
		};

		// The indexes of one physics root: a null `root`, or Workspace, is the
		// primary root; a physics-enabled ViewportFrame is its own.
		Indexes IndexesOf(const ecs::Store &store, ecs::Entity root = ecs::NULL_ENTITY) {
			// **Through `PreparedWorld`, never `Store::Resource` directly.** A
			// query is the one entry point a caller can reach before
			// `PreparePhysicsWorld` has run, and the typed lookup would
			// register the resource under the compiler's spelling in order to
			// report that it was missing. `WorldResource.hpp` has the whole of
			// it, including what that costs a snapshot.
			const PhysicsWorld *world =
				root == ecs::NULL_ENTITY ? PreparedWorld(store) : WorldOfRoot(store, root);
			if (world == nullptr) {
				return Indexes{};
			}
			const PhysicsQueryTally *tally = QueryTallyOf(store);
			if (tally != nullptr) tally->Queries.fetch_add(1, std::memory_order_relaxed);
			return Indexes{
				{
					Index{
						&PipelineInternals::DynamicIndex(*world),
						&PipelineInternals::DynamicTree(*world),
						PipelineInternals::DynamicTreeActive(*world),
						&PipelineInternals::DynamicRecords(*world),
						nullptr,
						tally
					},
					Index{
						&PipelineInternals::StaticIndex(*world),
						nullptr,
						false,
						&PipelineInternals::StaticRecords(*world),
						world,
						tally
					},
				},
				true,
			};
		}

		// Whether a filter admits a collider, given what the index already
		// answered about its layer.
		bool
		Admits(const ecs::Store &store, const PhysicsQueryParams &params, ecs::Entity owner, bool trigger) {
			if (trigger && params.Triggers == QueryTriggers::Exclude) return false;
			if (!trigger && params.Triggers == QueryTriggers::Only) return false;
			if (params.Purpose != QueryPurpose::Any) {
				if (trigger) return false;
				const scene::QueryPassThrough *lets = params.Purpose == QueryPurpose::Movement
														  ? nullptr
														  : store.Get<scene::QueryPassThrough>(owner);
				if (lets != nullptr && (params.Purpose == QueryPurpose::Camera ? lets->Camera : lets->Aim))
					return false;
			}
			return params.Accept == nullptr || params.Accept(store, owner);
		}

		// The tests that need only the record, so they run before a
		// candidate's components are read.
		bool ListsAdmit(
			const ecs::Store &store, const Index &index, uint64_t id, const PhysicsQueryParams &params
		) {
			if (params.Ignore.empty() && !params.Only.has_value()) return true;
			const std::vector<ColliderRecord> &records = *index.Records;
			const auto at = static_cast<size_t>(id);
			if (at >= records.size()) return false;
			const ecs::Entity owner = scene::CollisionPartOf(store, records[at].Owner);
			return !QuerySetHolds(params.Ignore, owner) &&
				   (!params.Only.has_value() || QuerySetHolds(*params.Only, owner));
		}
	}

	std::string_view Describe(QueryParamsStatus status) {
		switch (status) {
		case QueryParamsStatus::Ok:
			return "ok";
		case QueryParamsStatus::UnknownGroup:
			return "no collision group has that name";
		case QueryParamsStatus::BadMaximum:
			return "the maximum results must be at least 1";
		case QueryParamsStatus::TooManyEntities:
			return "a query filter names at most 4096 parts";
		case QueryParamsStatus::Unsorted:
			return "a query filter's parts must be sorted by entity id";
		}
		return "unknown status";
	}

	QueryParamsStatus ResolveQueryParams(const ecs::Store &store, PhysicsQueryParams &params) {
		if (params.MaximumResults == 0) return QueryParamsStatus::BadMaximum;
		params.MaximumResults = std::min(params.MaximumResults, MAXIMUM_QUERY_RESULTS);
		const auto less = [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; };
		for (const std::span<const ecs::Entity> set : {params.Ignore, params.Only.value_or(params.Ignore)}) {
			if (set.size() > MAXIMUM_QUERY_SET) return QueryParamsStatus::TooManyEntities;
			if (!std::is_sorted(set.begin(), set.end(), less)) return QueryParamsStatus::Unsorted;
		}
		if (params.Group.IsValid()) {
			const spatial::CollisionGroups &groups = scene::CollisionGroupsOf(store);
			const uint32_t group = groups.IndexOf(params.Group);
			if (group == spatial::NO_GROUP) return QueryParamsStatus::UnknownGroup;
			params.Mask = groups.MaskFor(group);
		}
		return QueryParamsStatus::Ok;
	}

	void KeepNearestPerPart(std::vector<ColliderHit> &hits) {
		std::sort(hits.begin(), hits.end(), [](const ColliderHit &a, const ColliderHit &b) {
			return a.Owner.Id != b.Owner.Id ? a.Owner.Id < b.Owner.Id : a.Distance < b.Distance;
		});
		const auto same = [](const ColliderHit &a, const ColliderHit &b) { return a.Owner == b.Owner; };
		hits.erase(std::unique(hits.begin(), hits.end(), same), hits.end());
	}

	bool QuerySetHolds(std::span<const ecs::Entity> set, ecs::Entity entity) {
		constexpr size_t SEARCHED_LINEARLY = 8;
		if (set.size() <= SEARCHED_LINEARLY) return std::find(set.begin(), set.end(), entity) != set.end();
		return std::binary_search(set.begin(), set.end(), entity, [](ecs::Entity a, ecs::Entity b) {
			return a.Id < b.Id;
		});
	}

	bool GatherQueried(
		const ecs::Store &store,
		const core::AABB &box,
		const core::Vector3 &motion,
		const PhysicsQueryParams &params,
		std::vector<QueriedCollider> &into
	) {
		into.clear();
		const Indexes indexes = IndexesOf(store, params.Root);
		if (!indexes.Valid) return false;

		// Kept between calls, so a thread that queries every tick stops
		// allocating once it has met its largest crowd.
		static thread_local std::vector<uint64_t> candidates(QUERY_CANDIDATE_LIMIT);
		for (const Index &index : indexes.Entry) {
			spatial::QueryResult found;
			for (;;) {
				found = motion == core::Vector3::Zero
							? QueryOverlap(index, box, params.Mask, candidates)
							: QueryShapeCast(index, box, motion, params.Mask, candidates);
				if (!found.Overflowed) break;
				candidates.resize(candidates.size() * 2);
			}
			for (size_t at = 0; at < found.Written; at++) {
				if (!ListsAdmit(store, index, candidates[at], params)) continue;
				const QueryCandidate candidate = ResolveCandidate(store, index, candidates[at]);
				if (!candidate.Present || !Admits(store, params, candidate.Owner, candidate.Trigger))
					continue;
				into.push_back(QueriedCollider{candidate.Owner, candidate.Shape, candidate.Row});
			}
		}
		std::sort(into.begin(), into.end(), [](const QueriedCollider &a, const QueriedCollider &b) {
			return a.Owner.Id != b.Owner.Id ? a.Owner.Id < b.Owner.Id : a.Row.Id < b.Row.Id;
		});
		return true;
	}

	void CountQueryHits(const ecs::Store &store, size_t hits) {
		if (const PhysicsQueryTally *tally = QueryTallyOf(store); tally != nullptr && hits != 0)
			tally->Hits.fetch_add(hits, std::memory_order_relaxed);
	}

	namespace {
		// Walks every collider a ray meets, nearest bounds first. `hit` answers
		// the reach to keep, so a nearest-hit caller shortens the walk and a
		// caller collecting them all does not.
		template <class OnHit>
		void WalkRay(
			const ecs::Store &store,
			const Indexes &indexes,
			const core::Ray &ray,
			float maxDistance,
			const PhysicsQueryParams &params,
			OnHit &&onHit
		) {
			float reach = maxDistance;
			for (const Index &index : indexes.Entry) {
				// The second index starts with the first's answer as its reach,
				// so a wall found among the movers prunes the static walk too.
				QueryCastRay(
					index,
					ray,
					reach,
					params.Mask,
					[&](const spatial::Proxy &proxy, float entry, float limit) {
						if (!ListsAdmit(store, index, proxy.Id, params)) return limit;
						const QueryCandidate candidate = ResolveCandidate(store, index, proxy.Id);
						if (!candidate.Present || !Admits(store, params, candidate.Owner, candidate.Trigger))
							return limit;

						const RebasedRay local = RebaseRay(ray, entry);
						const ShapeHit hit =
							IntersectRayShape(candidate.Shape, local.Ray, limit - local.Shift);
						if (!hit.Touched) return limit;
						reach = onHit(
							ColliderHit{
								candidate.Owner,
								local.Shift + hit.Distance,
								local.Ray.PointAt(hit.Distance),
								hit.Normal
							},
							limit
						);
						return reach;
					}
				);
			}
		}
	}

	std::optional<ColliderHit> Raycast(
		const ecs::Store &store, const core::Ray &ray, float maxDistance, const PhysicsQueryParams &params
	) {
		const Indexes indexes = IndexesOf(store, params.Root);
		if (!indexes.Valid) return std::nullopt;

		std::optional<ColliderHit> nearest;
		WalkRay(store, indexes, ray, maxDistance, params, [&](const ColliderHit &hit, float limit) {
			if (nearest && (hit.Distance > nearest->Distance ||
							(hit.Distance == nearest->Distance && hit.Owner.Id >= nearest->Owner.Id)))
				return limit;
			nearest = hit;
			return hit.Distance;
		});
		if (nearest) CountHit(indexes.Entry[0]);
		return nearest;
	}

	spatial::QueryResult RaycastAll(
		const ecs::Store &store,
		const core::Ray &ray,
		float maxDistance,
		const PhysicsQueryParams &params,
		std::span<ColliderHit> hits
	) {
		spatial::QueryResult result;
		const Indexes indexes = IndexesOf(store, params.Root);
		if (!indexes.Valid) return result;

		static thread_local std::vector<ColliderHit> all;
		all.clear();
		WalkRay(store, indexes, ray, maxDistance, params, [](const ColliderHit &hit, float limit) {
			all.push_back(hit);
			return limit;
		});
		KeepNearestPerPart(all);
		const size_t room = std::min<size_t>(hits.size(), params.MaximumResults);
		result.Written = std::min(all.size(), room);
		result.Overflowed = all.size() > room;
		std::partial_sort_copy(
			all.begin(),
			all.end(),
			hits.begin(),
			hits.begin() + static_cast<std::ptrdiff_t>(result.Written),
			[](const ColliderHit &a, const ColliderHit &b) {
				return a.Distance != b.Distance ? a.Distance < b.Distance : a.Owner.Id < b.Owner.Id;
			}
		);
		CountQueryHits(store, result.Written);
		return result;
	}

	void ColliderOccupancyBatch(
		const ecs::Store &store, std::span<const core::AABB> probes, std::span<ColliderOccupancy> results
	) {
		const Indexes indexes = IndexesOf(store);
		const PhysicsWorld *prepared = PreparedWorld(store);
		const bool stale =
			prepared != nullptr &&
			(prepared->StaticDirty() || store.ChangeVersion() != prepared->BroadphaseChangeVersion());
		const size_t count = std::min(probes.size(), results.size());
		for (size_t probeIndex = 0; probeIndex < count; ++probeIndex) {
			ColliderOccupancy &answer = results[probeIndex];
			answer = {};
			if (!indexes.Valid || stale) {
				if (stale) answer.Why = ColliderOccupancy::Reason::PhysicsStale;
				continue;
			}

			answer.Available = true;
			answer.Complete = true;
			answer.Why = ColliderOccupancy::Reason::None;
			const core::AABB &box = probes[probeIndex];
			const auto resolveAxis = [](float minimum, float maximum, float &centre, float &extent) {
				const double resolvedCentre =
					(static_cast<double>(minimum) + static_cast<double>(maximum)) * 0.5;
				const double resolvedExtent =
					(static_cast<double>(maximum) - static_cast<double>(minimum)) * 0.5;
				if (!std::isfinite(minimum) || !std::isfinite(maximum) || minimum >= maximum ||
					!std::isfinite(resolvedCentre) || !std::isfinite(resolvedExtent) ||
					resolvedCentre < -std::numeric_limits<float>::max() ||
					resolvedCentre > std::numeric_limits<float>::max() ||
					resolvedExtent > std::numeric_limits<float>::max()) {
					return false;
				}
				centre = static_cast<float>(resolvedCentre);
				extent = static_cast<float>(resolvedExtent);
				return true;
			};
			core::Vector3 centre;
			core::Vector3 extent;
			if (!resolveAxis(box.Minimum.X, box.Maximum.X, centre.X, extent.X) ||
				!resolveAxis(box.Minimum.Y, box.Maximum.Y, centre.Y, extent.Y) ||
				!resolveAxis(box.Minimum.Z, box.Maximum.Z, centre.Z, extent.Z)) {
				answer.Available = false;
				answer.Complete = false;
				answer.Why = ColliderOccupancy::Reason::InvalidProbe;
				continue;
			}
			const ShapeInstance volume{core::CFrame{centre}, extent, scene::ShapeKind::Box};
			uint64_t candidates[QUERY_CANDIDATE_LIMIT];
			for (const Index &index : indexes.Entry) {
				const spatial::QueryResult found =
					QueryOverlap(index, box, spatial::LayerMask::All(), std::span<uint64_t>{candidates});
				if (found.Overflowed) {
					answer.Complete = false;
					answer.Why = ColliderOccupancy::Reason::CandidateOverflow;
				}
				for (size_t candidateIndex = 0; candidateIndex < found.Written; ++candidateIndex) {
					const QueryCandidate candidate =
						ResolveCandidate(store, index, candidates[candidateIndex]);
					if (!candidate.Present) continue;
					const scene::Collider *collider = store.Get<scene::Collider>(candidate.Owner);
					if (collider == nullptr) continue;
					if (scene::NamesBakedShape(collider->Shape)) {
						// Broadphase overlap is enough to make a negative answer unsafe.
						answer.Complete = false;
						if (answer.Why == ColliderOccupancy::Reason::None)
							answer.Why = ColliderOccupancy::Reason::BakedGeometryUncertain;
						continue;
					}
					if (!ContactBetween(volume, candidate.Shape).Touching) continue;
					CountHit(index);
					answer.OverlapFound = true;
					if (!answer.WitnessAvailable) {
						answer.WitnessAvailable = true;
						answer.Witness = candidate.Owner;
					}
				}
			}
		}
	}

	void FilledColliderOccupancyBatch(
		const ecs::Store &store,
		std::span<const core::AABB> probes,
		std::span<FilledColliderOccupancy> results
	) {
		const Indexes indexes = IndexesOf(store);
		const PhysicsWorld *prepared = PreparedWorld(store);
		const bool stale =
			prepared != nullptr &&
			(prepared->StaticDirty() || store.ChangeVersion() != prepared->BroadphaseChangeVersion());
		const size_t count = std::min(probes.size(), results.size());
		for (size_t probeIndex = 0; probeIndex < count; ++probeIndex) {
			FilledColliderOccupancy &answer = results[probeIndex];
			answer = {};
			if (!indexes.Valid || stale) {
				if (stale) answer.Why = FilledColliderOccupancy::Reason::PhysicsStale;
				continue;
			}

			const core::AABB &box = probes[probeIndex];
			if (!std::isfinite(box.Minimum.X) || !std::isfinite(box.Minimum.Y) ||
				!std::isfinite(box.Minimum.Z) || !std::isfinite(box.Maximum.X) ||
				!std::isfinite(box.Maximum.Y) || !std::isfinite(box.Maximum.Z) ||
				box.Minimum.X >= box.Maximum.X || box.Minimum.Y >= box.Maximum.Y ||
				box.Minimum.Z >= box.Maximum.Z) {
				answer.Why = FilledColliderOccupancy::Reason::InvalidProbe;
				continue;
			}

			answer.Available = true;
			answer.Complete = true;
			answer.Why = FilledColliderOccupancy::Reason::None;
			uint64_t candidates[QUERY_CANDIDATE_LIMIT];
			bool candidateEvidence = false;
			bool positiveProof = false;
			for (const Index &index : indexes.Entry) {
				const spatial::QueryResult found =
					QueryOverlap(index, box, spatial::LayerMask::All(), std::span<uint64_t>{candidates});
				if (found.Overflowed) {
					candidateEvidence = true;
					answer.Complete = false;
					answer.Why = FilledColliderOccupancy::Reason::CandidateOverflow;
				}
				for (size_t candidateIndex = 0; candidateIndex < found.Written; ++candidateIndex) {
					candidateEvidence = true;
					const QueryCandidate candidate =
						ResolveCandidate(store, index, candidates[candidateIndex]);
					if (!candidate.Present) continue;
					if (candidate.BakedGeometry || scene::NamesBakedShape(candidate.Shape.Shape)) {
						answer.Complete = false;
						answer.Why = FilledColliderOccupancy::Reason::BakedGeometryUncertain;
						continue;
					}
					if (!PrimitiveContainsBox(candidate.Shape, box) || positiveProof) continue;

					// A complete analytic containment proof cannot be invalidated by a
					// second collider. The query asks whether the cell is filled, not
					// which collider owns every point in it.
					CountHit(index);
					positiveProof = true;
					answer.WitnessAvailable = true;
					answer.Witness = candidate.Owner;
				}
			}
			if (positiveProof) {
				answer.Filled = true;
				answer.Complete = true;
				answer.Why = FilledColliderOccupancy::Reason::None;
			} else if (candidateEvidence) {
				answer.Complete = false;
				if (answer.Why == FilledColliderOccupancy::Reason::None)
					answer.Why = FilledColliderOccupancy::Reason::UnprovenCoverage;
			} else {
				answer.Filled = false;
				answer.WitnessAvailable = false;
			}
		}
	}

	void ColliderSignedDistanceBatch(
		const ecs::Store &store,
		std::span<const core::Vector3> probes,
		std::span<ColliderSignedDistance> results
	) {
		const Indexes indexes = IndexesOf(store);
		const PhysicsWorld *prepared = PreparedWorld(store);
		const bool stale =
			prepared != nullptr &&
			(prepared->StaticDirty() || store.ChangeVersion() != prepared->BroadphaseChangeVersion());
		const size_t count = std::min(probes.size(), results.size());
		if (!indexes.Valid || stale) {
			for (size_t index = 0; index < count; ++index) {
				results[index] = {};
				if (stale) results[index].Why = ColliderSignedDistance::Reason::PhysicsStale;
			}
			return;
		}

		std::array<QueryCandidate, QUERY_CANDIDATE_LIMIT> candidates;
		size_t candidateCount = 0;
		bool overflowed = false;
		for (const Index &index : indexes.Entry) {
			for (size_t record = 0; record < index.Records->size(); ++record) {
				const QueryCandidate candidate = ResolveCandidate(store, index, record);
				if (!candidate.Present) continue;
				if (candidateCount == candidates.size()) {
					overflowed = true;
					continue;
				}
				candidates[candidateCount++] = candidate;
			}
		}

		for (size_t probeIndex = 0; probeIndex < count; ++probeIndex) {
			ColliderSignedDistance &answer = results[probeIndex];
			answer = {};
			const core::Vector3 &probe = probes[probeIndex];
			if (!std::isfinite(probe.X) || !std::isfinite(probe.Y) || !std::isfinite(probe.Z)) {
				answer.Why = ColliderSignedDistance::Reason::InvalidProbe;
				continue;
			}
			if (overflowed) {
				answer.Why = ColliderSignedDistance::Reason::CandidateOverflow;
				continue;
			}
			if (candidateCount != 1) {
				answer.Why = candidateCount == 0 ? ColliderSignedDistance::Reason::UnsupportedGeometry
												 : ColliderSignedDistance::Reason::UnionUncertain;
				continue;
			}
			const QueryCandidate &candidate = candidates.front();
			if (candidate.BakedGeometry || scene::NamesBakedShape(candidate.Shape.Shape)) {
				answer.Why = ColliderSignedDistance::Reason::BakedGeometryUncertain;
				continue;
			}
			float distance = 0.0f;
			if (!PrimitiveSignedDistance(candidate.Shape, probe, distance)) {
				answer.Why = ColliderSignedDistance::Reason::UnsupportedGeometry;
				continue;
			}
			answer.Available = true;
			CountHit(indexes.Entry[0]);
			answer.DistanceMetres = distance;
			answer.WitnessAvailable = true;
			answer.Witness = candidate.Owner;
			answer.Why = ColliderSignedDistance::Reason::None;
		}
	}

	PlacementSweep SweepPlacement(
		const ecs::Store &store,
		const scene::Collider &collider,
		const scene::ColliderGeometry &geometry,
		const core::CFrame &from,
		const core::Vector3 &displacement,
		const core::Vector3 &angularDisplacement,
		ecs::Entity ignore,
		bool blockingOnly
	) {
		ENGINE_PROFILE_CAT("physics.placement-sweep", core::ProfileCategory::Physics);
		PlacementSweep answer;
		const auto finite = [](const core::Vector3 &v) {
			return std::isfinite(v.X) && std::isfinite(v.Y) && std::isfinite(v.Z);
		};
		const auto rotation = from.Rotation();
		const float norm = rotation.x * rotation.x + rotation.y * rotation.y + rotation.z * rotation.z +
						   rotation.w * rotation.w;
		if (!finite(from.Position) || !finite(displacement) || !finite(angularDisplacement) ||
			!std::isfinite(norm) || std::abs(norm - 1) > .001f || collider.Shape == scene::ShapeKind::Mesh)
			return answer;
		const Indexes indexes = IndexesOf(store);
		if (!indexes.Valid) return answer;
		const auto *hull = geometry.Hull;
		const auto *compound = geometry.Compound;
		const ShapeInstance moving{from, collider.Extent, collider.Shape, hull, nullptr, compound};
		const auto ended = Advanced(from, displacement, angularDisplacement, 1);
		const ShapeInstance arrived{ended, collider.Extent, collider.Shape, hull, nullptr, compound};
		const auto initial = ShapeReach(moving);
		const auto extent = initial.Size();
		if (!finite(initial.Minimum) || !finite(initial.Maximum) || extent.X < 0 || extent.Y < 0 ||
			extent.Z < 0 || extent.MagnitudeSquared() == 0)
			return answer;
		const auto final = ShapeReach(arrived);
		const float radius = std::max(
			(initial.Minimum - from.Position).Magnitude(), (initial.Maximum - from.Position).Magnitude()
		);
		const float turn = angularDisplacement.Magnitude() * radius;
		const core::Vector3 margin{turn, turn, turn};
		const auto envelope = initial.Union(final);
		const core::AABB reach{envelope.Minimum - margin, envelope.Maximum + margin};
		uint64_t candidates[QUERY_CANDIDATE_LIMIT];
		answer.Complete = true;
		for (const auto &index : indexes.Entry) {
			const auto found = QueryOverlap(index, reach, collider.Mask, candidates);
			if (found.Overflowed) answer.Complete = false;
			for (size_t at = 0; at < found.Written; ++at) {
				const auto candidate = ResolveCandidate(store, index, candidates[at], false);
				if (!candidate.Present || candidate.Owner == ignore) continue;
				const auto *other = store.Get<scene::Collider>(candidate.Owner);
				if (other == nullptr || other->Trigger || !other->Mask.Overlaps(collider.Layer)) continue;
				const auto hit = SweepConvexMotion(
					moving, displacement, angularDisplacement, candidate.Shape, {}, {}, 1, true
				);
				if (blockingOnly && !hit.ConservativeFallback &&
					angularDisplacement.MagnitudeSquared() < 1e-12f && displacement.Dot(hit.Normal) >= -1e-6f)
					continue;
				if (!hit.Hit || (answer.Hit &&
								 (hit.Fraction > answer.Fraction || (hit.Fraction == answer.Fraction &&
																	 candidate.Owner.Id >= answer.Owner.Id))))
					continue;
				answer.Hit = true;
				answer.Fraction = hit.Fraction;
				answer.Owner = candidate.Owner;
				answer.Normal = hit.Normal;
				answer.ConservativeFallback = hit.ConservativeFallback;
			}
		}
		if (answer.Hit) CountHit(indexes.Entry[0]);
		return answer;
	}

	namespace {
		// Which bake of the geometry `row` names a shape has, zero for a shape without.
		uint64_t BakeOf(const ecs::Store &store, ecs::Entity row, const ShapeInstance &shape) {
			if (!scene::NamesBakedShape(shape.Shape)) return 0;
			const scene::CollisionShapes *shapes = scene::CollisionShapesOf(store);
			const scene::Collider *collider = store.Get<scene::Collider>(row);
			if (shapes == nullptr || collider == nullptr) return 0;
			if (shape.Hull != nullptr) {
				const auto *held = shapes->HullRowOf(collider->Geometry);
				return held != nullptr ? held->Edition : 0;
			}
			if (shape.Mesh != nullptr) {
				const auto *held = shapes->MeshRowOf(collider->Geometry);
				return held != nullptr ? held->Edition : 0;
			}
			const auto *held = shapes->CompoundRowOf(collider->Geometry);
			return held != nullptr ? held->Edition : 0;
		}

		// Whether `part` is worn by the character whose root is `root`: one of its
		// limbs, or anything under its model. The root sweeps for them all, so what
		// it carries must never stop it.
		bool WornBy(const ecs::Store &store, ecs::Entity part, ecs::Entity root) {
			const auto *limb = store.Get<scene::CharacterLimb>(part);
			if (limb != nullptr && limb->Root == root) return true;
			const ecs::Entity model = store.ParentOf(root);
			const auto *character = store.Get<scene::Character>(model);
			return character != nullptr && character->Root == root && store.IsDescendantOf(part, model);
		}
	}

	SolidGather GatherSolidShapes(
		const ecs::Store &store,
		const core::AABB &box,
		const scene::Collider &self,
		ecs::Entity ignore,
		std::span<SolidShape> out
	) {
		SolidGather gathered;
		const Indexes indexes = IndexesOf(store);
		if (!indexes.Valid) return gathered;
		gathered.Complete = true;
		uint64_t candidates[QUERY_CANDIDATE_LIMIT];
		for (const Index &index : indexes.Entry) {
			const spatial::QueryResult found = QueryOverlap(index, box, self.Mask, candidates);
			if (found.Overflowed) gathered.Complete = false;
			for (size_t at = 0; at < found.Written; ++at) {
				const QueryCandidate candidate = ResolveCandidate(store, index, candidates[at], false);
				if (!candidate.Present || candidate.Trigger || candidate.Owner == ignore) continue;
				const scene::Collider *other = store.Get<scene::Collider>(candidate.Owner);
				if (other == nullptr || !other->Mask.Overlaps(self.Layer)) continue;
				if (WornBy(store, candidate.Owner, ignore)) continue;
				if (gathered.Count == out.size()) {
					gathered.Complete = false;
					break;
				}
				CountHit(index);
				out[gathered.Count++] = SolidShape{
					candidate.Owner, candidate.Shape, BakeOf(store, candidate.Row, candidate.Shape)
				};
			}
		}
		std::sort(out.begin(), out.begin() + gathered.Count, [](const SolidShape &a, const SolidShape &b) {
			return a.Owner.Id < b.Owner.Id;
		});
		return gathered;
	}

	spatial::QueryResult CollidersInBox(
		const ecs::Store &store,
		const core::AABB &still,
		const core::AABB &moving,
		std::span<ecs::Entity> found
	) {
		static thread_local std::vector<uint64_t> candidates(QUERY_CANDIDATE_LIMIT);
		static thread_local std::vector<ecs::Entity> rows;
		rows.clear();
		const Indexes indexes = IndexesOf(store);
		if (!indexes.Valid) return {};
		for (const Index &index : indexes.Entry) {
			const core::AABB &box = index.Statics != nullptr ? still : moving;
			spatial::QueryResult reached;
			for (;;) {
				reached = QueryOverlap(index, box, spatial::LayerMask::All(), candidates);
				if (!reached.Overflowed) break;
				candidates.resize(candidates.size() * 2);
			}
			const std::vector<ColliderRecord> &records = *index.Records;
			for (size_t at = 0; at < reached.Written; at++)
				if (const auto record = static_cast<size_t>(candidates[at]); record < records.size())
					rows.push_back(records[record].Owner);
		}
		std::sort(rows.begin(), rows.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });
		rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
		spatial::QueryResult result;
		result.Written = std::min(rows.size(), found.size());
		result.Overflowed = rows.size() > found.size();
		std::copy_n(rows.begin(), result.Written, found.begin());
		return result;
	}

	AuthoredNavmeshPath FindAuthoredNavmeshPath(
		ecs::Store &store,
		const core::Vector3 &start,
		const core::Vector3 &goal,
		float verticalToleranceMetres
	) {
		ENGINE_PROFILE_CAT("physics.authored-navmesh", core::ProfileCategory::Physics);
		AuthoredNavmeshPath answer;
		const auto finite = [](const core::Vector3 &point) {
			return std::isfinite(point.X) && std::isfinite(point.Y) && std::isfinite(point.Z);
		};
		if (!finite(start) || !finite(goal) || !std::isfinite(verticalToleranceMetres) ||
			verticalToleranceMetres < 0.0f) {
			answer.Why = AuthoredNavmeshPath::Reason::InvalidProbe;
			return answer;
		}
		const PhysicsWorld *prepared = PreparedWorld(store);
		if (prepared == nullptr) return answer;
		if (prepared->StaticDirty() || store.ChangeVersion() != prepared->BroadphaseChangeVersion()) {
			answer.Why = AuthoredNavmeshPath::Reason::PhysicsStale;
			return answer;
		}

		struct Surface {
			ecs::Entity Owner;
			float MinimumX;
			float MaximumX;
			float MinimumZ;
			float MaximumZ;
			float Height;
		};
		const ecs::ClassId basePart = ecs::Classes::Find(core::Name("BasePart"));
		if (!basePart.IsValid()) {
			answer.Available = true;
			answer.Why = AuthoredNavmeshPath::Reason::UnsupportedWalkableGeometry;
			return answer;
		}
		std::array<Surface, MAX_AUTHORED_NAVMESH_SURFACES> surfaces;
		size_t count = 0;
		bool unsupported = false;
		store.Query<const scene::Transform, const scene::Collider, const scene::AuthoredAffordance>()
			.Without<scene::OutsideWorld, scene::PhysicsRootMember>()
			.Each([&](ecs::Entity entity,
					  const scene::Transform &transform,
					  const scene::Collider &collider,
					  const scene::AuthoredAffordance &affordance) {
				if (!affordance.Enabled || affordance.Kind != scene::AuthoredAffordanceKind::Walkable) return;
				if (!store.IsA(entity, basePart)) {
					unsupported = true;
					return;
				}
				const core::CFrame &frame = transform.Frame;
				const bool horizontal = std::abs(frame.QuaternionX) <= 0.0001f &&
										std::abs(frame.QuaternionY) <= 0.0001f &&
										std::abs(frame.QuaternionZ) <= 0.0001f &&
										std::abs(std::abs(frame.QuaternionW) - 1.0f) <= 0.0001f;
				if (collider.Shape != scene::ShapeKind::Box || !horizontal || !finite(frame.Position) ||
					!std::isfinite(collider.Extent.X) || !std::isfinite(collider.Extent.Y) ||
					!std::isfinite(collider.Extent.Z) || collider.Extent.X <= 0.0f ||
					collider.Extent.Y < 0.0f || collider.Extent.Z <= 0.0f) {
					unsupported = true;
					return;
				}
				if (count == surfaces.size()) {
					unsupported = true;
					return;
				}
				surfaces[count++] = {
					entity,
					frame.Position.X - collider.Extent.X,
					frame.Position.X + collider.Extent.X,
					frame.Position.Z - collider.Extent.Z,
					frame.Position.Z + collider.Extent.Z,
					frame.Position.Y + collider.Extent.Y
				};
			});
		if (unsupported) {
			answer.Available = true;
			answer.Why = count == surfaces.size() ? AuthoredNavmeshPath::Reason::SurfaceLimit
												  : AuthoredNavmeshPath::Reason::UnsupportedWalkableGeometry;
			return answer;
		}
		answer.Available = true;
		const auto contains = [&](const Surface &surface, const core::Vector3 &point) {
			return point.X >= surface.MinimumX && point.X <= surface.MaximumX &&
				   point.Z >= surface.MinimumZ && point.Z <= surface.MaximumZ &&
				   std::abs(point.Y - surface.Height) <= verticalToleranceMetres;
		};
		auto locate = [&](const core::Vector3 &point) -> size_t {
			for (size_t index = 0; index < count; ++index)
				if (contains(surfaces[index], point)) return index;
			return count;
		};
		const size_t source = locate(start);
		const size_t destination = locate(goal);
		if (source == count || destination == count) {
			answer.Why = AuthoredNavmeshPath::Reason::EndpointUnavailable;
			return answer;
		}
		std::array<int8_t, MAX_AUTHORED_NAVMESH_SURFACES> parent;
		parent.fill(-1);
		std::array<size_t, MAX_AUTHORED_NAVMESH_SURFACES> queue;
		size_t head = 0;
		size_t tail = 0;
		queue[tail++] = source;
		parent[source] = static_cast<int8_t>(source);
		const auto adjacent = [](const Surface &left, const Surface &right) {
			constexpr float epsilon = 0.0001f;
			if (std::abs(left.Height - right.Height) > epsilon) return false;
			const bool xEdge = std::abs(left.MaximumX - right.MinimumX) <= epsilon ||
							   std::abs(right.MaximumX - left.MinimumX) <= epsilon;
			const bool zEdge = std::abs(left.MaximumZ - right.MinimumZ) <= epsilon ||
							   std::abs(right.MaximumZ - left.MinimumZ) <= epsilon;
			return (xEdge &&
					std::min(left.MaximumZ, right.MaximumZ) > std::max(left.MinimumZ, right.MinimumZ)) ||
				   (zEdge &&
					std::min(left.MaximumX, right.MaximumX) > std::max(left.MinimumX, right.MinimumX));
		};
		while (head < tail && parent[destination] < 0) {
			const size_t current = queue[head++];
			for (size_t next = 0; next < count; ++next) {
				if (parent[next] >= 0 || !adjacent(surfaces[current], surfaces[next])) continue;
				parent[next] = static_cast<int8_t>(current);
				queue[tail++] = next;
			}
		}
		if (parent[destination] < 0) {
			answer.Why = AuthoredNavmeshPath::Reason::NoPath;
			return answer;
		}
		std::array<size_t, MAX_AUTHORED_NAVMESH_SURFACES> route;
		size_t routeCount = 0;
		for (size_t node = destination;; node = static_cast<size_t>(parent[node])) {
			route[routeCount++] = node;
			if (node == source) break;
		}
		std::reverse(route.begin(), route.begin() + routeCount);
		std::array<ecs::Entity, MAX_AUTHORED_NAVMESH_SURFACES> routeOwners;
		for (size_t index = 0; index < routeCount; ++index)
			routeOwners[index] = surfaces[route[index]].Owner;
		answer.Points[answer.PointCount++] = {start.X, surfaces[source].Height, start.Z};
		for (size_t index = 0; index + 1 < routeCount; ++index) {
			const Surface &left = surfaces[route[index]];
			const Surface &right = surfaces[route[index + 1]];
			answer.Points[answer.PointCount++] = {
				(std::max(left.MinimumX, right.MinimumX) + std::min(left.MaximumX, right.MaximumX)) * 0.5f,
				left.Height,
				(std::max(left.MinimumZ, right.MinimumZ) + std::min(left.MaximumZ, right.MinimumZ)) * 0.5f
			};
		}
		answer.Points[answer.PointCount++] = {goal.X, surfaces[destination].Height, goal.Z};
		// The polygons establish authored surface topology. A route becomes a
		// traversable answer only after every straight corridor is clear in this
		// same completed collider snapshot. This is a zero-radius surface route;
		// an agent clearance policy has not been authored for this API. Every
		// collider touching the corridor tube must be one of the route's own
		// supports at the route height. A separate elevated `Walkable` box is still
		// an obstruction, not permission to pass through it.
		for (size_t index = 1; index < answer.PointCount; ++index) {
			const core::Vector3 from = answer.Points[index - 1];
			const core::Vector3 to = answer.Points[index];
			const core::AABB corridor{
				{std::min(from.X, to.X), from.Y, std::min(from.Z, to.Z)},
				{std::max(from.X, to.X), from.Y + 0.05f, std::max(from.Z, to.Z)}
			};
			std::array<ecs::Entity, QUERY_CANDIDATE_LIMIT> candidates;
			const spatial::QueryResult found =
				OverlapBox(store, corridor, {}, std::span<ecs::Entity>{candidates});
			if (found.Overflowed) {
				answer.Found = false;
				answer.PointCount = 0;
				answer.Why = AuthoredNavmeshPath::Reason::CorridorObstructed;
				return answer;
			}
			for (size_t candidate = 0; candidate < found.Written; ++candidate) {
				const bool routeSupport =
					std::find(routeOwners.begin(), routeOwners.begin() + routeCount, candidates[candidate]) !=
					routeOwners.begin() + routeCount;
				if (!routeSupport) {
					answer.Found = false;
					answer.PointCount = 0;
					answer.Why = AuthoredNavmeshPath::Reason::CorridorObstructed;
					return answer;
				}
			}
		}
		answer.Found = true;
		answer.Why = AuthoredNavmeshPath::Reason::None;
		return answer;
	}
}
