#include "ContactPairs.hpp"
#include "ConvexQuery.hpp"
#include "PipelineInternals.hpp"
#include "QueryInternal.hpp"
#include "ShapeRay.hpp"
#include "ShapeSupport.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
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
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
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
		struct Index {
			const spatial::HashGrid *Grid = nullptr;
			const spatial::DynamicBvh *Tree = nullptr;
			bool TreeActive = false;
			const std::vector<ColliderRecord> *Records = nullptr;
		};

		spatial::QueryResult QueryOverlap(
			const Index &index, const core::AABB &box, spatial::LayerMask mask, std::span<uint64_t> candidates
		) {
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
			ecs::Entity Owner;
			ShapeInstance Shape;
			bool Present = false;
			bool BakedGeometry = false;
			bool Trigger = false;
		};

		QueryCandidate ResolveCandidate(
			const ecs::Store &store, const Index &index, uint64_t id, bool requireQueryable = true
		) {
			const std::vector<ColliderRecord> &records = *index.Records;
			const auto at = static_cast<size_t>(id);
			if (at >= records.size()) {
				return QueryCandidate{};
			}

			const ecs::Entity owner = records[at].Owner;
			if (!store.AdoptOnly() && ecs::IsClientLocalInstance(store, owner)) return QueryCandidate{};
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
			const scene::CollisionShapes *shapes = scene::CollisionShapesOf(store);
			const collision::ConvexHull *hull = nullptr;
			const collision::TriangleMesh *mesh = nullptr;
			if (shapes != nullptr) {
				if (collider->Shape == scene::ShapeKind::Hull) {
					hull = shapes->FindHull(collider->Geometry);
				} else if (collider->Shape == scene::ShapeKind::Mesh) {
					mesh = shapes->FindMesh(collider->Geometry);
				}
			}

			return QueryCandidate{
				owner,
				ShapeInstance{transform->Frame, collider->Extent, collider->Shape, hull, mesh},
				true,
				collider->Shape == scene::ShapeKind::Hull || collider->Shape == scene::ShapeKind::Mesh,
				collider->Trigger,
			};
		}

		bool Append(std::span<ecs::Entity> found, ecs::Entity entity, spatial::QueryResult &result) {
			if (result.Written == found.size()) {
				result.Overflowed = true;
				return false;
			}
			found[result.Written++] = entity;
			return true;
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
				return false;
			}
			if (!std::isfinite(signedDistance) || signedDistance < -std::numeric_limits<float>::max() ||
				signedDistance > std::numeric_limits<float>::max())
				return false;
			distance = static_cast<float>(signedDistance);
			return true;
		}

		// Below this a sweep direction component counts as parallel to a pair
		// of slab planes. `spatial/src/RayBox.hpp` says why the branch has to
		// exist and where the value sits; this is the same number for the same
		// reason, restated here because that header is another module's `src/`.
		constexpr float SWEEP_PARALLEL_EPSILON = 1e-20f;

		// The stretch of a sweep during which the moving bound overlaps `box`.
		struct SweepWindow {
			bool Touched = false;

			// Both along the sweep in metres, already clamped to [0, distance].
			float Entry = 0.0f;
			float Exit = 0.0f;
		};

		// The slab test once more, but keeping the exit as well as the entry.
		//
		// `spatial`'s own slab prunes the same candidates and keeps only the
		// entry; `ShapeCast` needs the whole window, because the envelope of
		// the moving bound over exactly that window is what its exact test
		// runs against.
		SweepWindow WindowAlongSweep(
			const core::Vector3 &origin, const core::Vector3 &direction, float distance, const core::AABB &box
		) {
			const float from[3] = {origin.X, origin.Y, origin.Z};
			const float along[3] = {direction.X, direction.Y, direction.Z};
			const float minimum[3] = {box.Minimum.X, box.Minimum.Y, box.Minimum.Z};
			const float maximum[3] = {box.Maximum.X, box.Maximum.Y, box.Maximum.Z};

			float entry = 0.0f;
			float exit = distance;
			for (int axis = 0; axis < 3; axis++) {
				if (std::abs(along[axis]) < SWEEP_PARALLEL_EPSILON) {
					// Answered without arithmetic: zero times an infinite
					// reciprocal is a NaN that compares false both ways.
					if (from[axis] < minimum[axis] || from[axis] > maximum[axis]) {
						return SweepWindow{};
					}
					continue;
				}

				const float inverse = 1.0f / along[axis];
				float near = (minimum[axis] - from[axis]) * inverse;
				float far = (maximum[axis] - from[axis]) * inverse;
				if (near > far) {
					const float swapped = near;
					near = far;
					far = swapped;
				}

				entry = std::max(entry, near);
				exit = std::min(exit, far);
			}

			if (entry > exit) {
				return SweepWindow{};
			}
			return SweepWindow{true, entry, exit};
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

		Indexes IndexesOf(const ecs::Store &store) {
			// **Through `PreparedWorld`, never `Store::Resource` directly.** A
			// query is the one entry point a caller can reach before
			// `PreparePhysicsWorld` has run, and the typed lookup would
			// register the resource under the compiler's spelling in order to
			// report that it was missing. `WorldResource.hpp` has the whole of
			// it, including what that costs a snapshot.
			const PhysicsWorld *world = PreparedWorld(store);
			if (world == nullptr) {
				return Indexes{};
			}
			return Indexes{
				{
					Index{
						&PipelineInternals::DynamicIndex(*world),
						&PipelineInternals::DynamicTree(*world),
						PipelineInternals::DynamicTreeActive(*world),
						&PipelineInternals::DynamicRecords(*world)
					},
					Index{
						&PipelineInternals::StaticIndex(*world),
						nullptr,
						false,
						&PipelineInternals::StaticRecords(*world)
					},
				},
				true,
			};
		}

		// Every collider whose exact shape meets `volume`, written to `found`.
		//
		// The volume is a `ShapeInstance` rather than an `AABB` so that
		// `OverlapSphere` is a sphere against the real shapes rather than a box
		// against them - the difference this module exists for.
		spatial::QueryResult OverlapExact(
			const ecs::Store &store,
			const ShapeInstance &volume,
			const core::AABB &bound,
			spatial::LayerMask mask,
			std::span<ecs::Entity> found
		) {
			spatial::QueryResult result;
			const Indexes indexes = IndexesOf(store);
			if (!indexes.Valid) {
				return result;
			}

			uint64_t candidates[QUERY_CANDIDATE_LIMIT];
			for (const Index &index : indexes.Entry) {
				const spatial::QueryResult found_ =
					QueryOverlap(index, bound, mask, std::span<uint64_t>{candidates});

				// The grid found more than the stack scratch holds. Saying so
				// beats answering from a prefix: a truncated overlap read as
				// "and nothing more" is a contact that never happens.
				result.Overflowed = result.Overflowed || found_.Overflowed;

				for (size_t at = 0; at < found_.Written; at++) {
					const QueryCandidate candidate = ResolveCandidate(store, index, candidates[at]);
					if (!candidate.Present) {
						continue;
					}
					if (!ContactBetween(volume, candidate.Shape).Touching) {
						continue;
					}
					if (!Append(found, candidate.Owner, result)) {
						return result;
					}
				}
			}
			return result;
		}
	}

	std::optional<ColliderHit>
	Raycast(const ecs::Store &store, const core::Ray &ray, float maxDistance, const RaycastFilter &filter) {
		const Indexes indexes = IndexesOf(store);
		if (!indexes.Valid) {
			return std::nullopt;
		}

		std::optional<ColliderHit> nearest;
		float reach = maxDistance;
		for (const Index &index : indexes.Entry) {
			// The second index starts with the first's answer as its reach, so
			// a wall found among the movers prunes the static walk too.
			QueryCastRay(
				index, ray, reach, filter.Mask, [&](const spatial::Proxy &proxy, float entry, float limit) {
					// The ignore list needs only the record's owner, so it runs
					// before the candidate's components are resolved.
					const std::vector<ColliderRecord> &records = *index.Records;
					const auto at = static_cast<size_t>(proxy.Id);
					if (at < records.size() &&
						std::find(filter.Ignore.begin(), filter.Ignore.end(), records[at].Owner) !=
							filter.Ignore.end()) {
						return limit;
					}
					const QueryCandidate candidate = ResolveCandidate(store, index, proxy.Id);
					if (!candidate.Present) return limit;
					if (!filter.IncludeTriggers && candidate.Trigger) return limit;
					if (filter.Accept != nullptr && !filter.Accept(store, candidate.Owner)) return limit;

					const RebasedRay local = RebaseRay(ray, entry);
					const ShapeHit hit = IntersectRayShape(candidate.Shape, local.Ray, limit - local.Shift);
					if (!hit.Touched) return limit;
					const float distance = local.Shift + hit.Distance;
					if (nearest &&
						(distance > nearest->Distance ||
						 (distance == nearest->Distance && candidate.Owner.Id >= nearest->Owner.Id))) {
						return limit;
					}
					nearest =
						ColliderHit{candidate.Owner, distance, local.Ray.PointAt(hit.Distance), hit.Normal};
					return distance;
				}
			);
			if (nearest) reach = nearest->Distance;
		}
		return nearest;
	}

	void RaycastBatch(
		const ecs::Store &store,
		std::span<const RaycastRequest> rays,
		const RaycastFilter &filter,
		std::span<std::optional<ColliderHit>> hits
	) {
		const size_t count = std::min(rays.size(), hits.size());
		// Each slot is written by the one range that owns it, so the answers are
		// the same bytes whether the pool split the batch or the caller ran it.
		parallel::Jobs::For(count, RAYCAST_GRAIN, [&](size_t begin, size_t end) {
			for (size_t at = begin; at < end; at++) {
				hits[at] = Raycast(store, rays[at].Ray, rays[at].MaxDistance, filter);
			}
		});
	}

	std::optional<ColliderHit> RaycastThroughPortals(
		ecs::Store &store, const core::Ray &ray, float maxDistance, const RaycastFilter &filter
	) {
		std::optional<ColliderHit> blocking = Raycast(store, ray, maxDistance, filter);

		if (maxDistance <= 0.0f) {
			return blocking;
		}

		// Where the whole ray would end, which is the segment `PortalCrossing`
		// tests - the same one a body's tick is tested as.
		const core::Vector3 finish = ray.PointAt(maxDistance);

		scene::PortalHop hop;
		if (!scene::PortalCrossing(store, ray.Origin, finish, hop)) {
			return blocking;
		}

		// **The pane is not a wall to a ray that goes through it**, and it is
		// the nearest thing in front of every hole. `OpenPortals` leaves the
		// collider in place as a trigger so contacts are still reported, so
		// without this line every portal ray stops on the glass and the
		// continuation below never runs once.
		//
		// **Only once a crossing is known**, so a ray that meets the pane
		// outside its rectangle - the frame, the edge, the wall the hole is cut
		// in - still stops on it, which is what a hole with a border means.
		if (blocking && blocking->Owner == hop.Pane) {
			blocking.reset();
		}

		const float reached = hop.Share * maxDistance;

		// **Anything else solid before the glass settles it.** A wall between the
		// caster and the pane is a wall, and continuing past it would let a ray
		// see through geometry - which is the one thing a hole must not make
		// true of everything else in the room.
		if (blocking && blocking->Distance <= reached) {
			return blocking;
		}

		const float remaining = maxDistance - reached;
		if (remaining <= 0.0f) {
			return blocking;
		}

		// **Both ends mapped, and forgetting the direction is the bug that looks
		// like the hole being crooked.** A pane pair that turns a corner sends
		// the remainder off along the axis it came in on, so the ray leaves the
		// far side aimed the way it entered the near one rather than the way the
		// far pane faces - see `CrossPortals`, which is the same two lines about
		// a body's placement and its velocity.
		//
		// **`Rotate` and not `Carry` for the direction**, because `core::Ray`
		// keeps a unit one and every distance it reports is measured along it. A
		// scaled direction would make the far side's hits come back at the wrong
		// range, which is a ground query that says a floor is twice as far away
		// as it is.
		const core::Vector3 at = ray.PointAt(reached);
		const core::Ray beyond(hop.Through.Point(at), hop.Through.Rotate(ray.Direction));

		// **And the reach it has left is a length, so it scales.** A ray with a
		// metre to run that enters the large end of a hole has that metre
		// stretched with everything else about it - anything else would give a
		// character walking into the big room a ground query that stops short of
		// a floor it is standing on.
		const float beyondDistance = hop.Through.Length(remaining);

		// **The far pane is ignored and the caster is not.** `Ignore` is the
		// caster, and the caster is on this side of the glass by construction -
		// carrying it across would name whatever entity happens to share that
		// index over there, which is nothing in particular. What does have to go
		// is the pane the ray comes *out* of: the map takes the near pane's plane
		// onto the far one's, so the continuation starts at zero distance from it
		// and every portal ray would report the destination's own glass as the
		// first thing beyond the hole.
		RaycastFilter farFilter = filter;
		farFilter.Ignore = std::span<const ecs::Entity>{&hop.Far, 1};
		std::optional<ColliderHit> far = Raycast(store, beyond, beyondDistance, farFilter);
		if (!far) {
			return blocking;
		}

		// Measured from the original origin, so a caller comparing against its
		// own reach never has to know a hole was involved - which means the far
		// side's distance comes back through the scale it went out by.
		far->Distance = reached + far->Distance / hop.Through.Scale;
		return far;
	}

	spatial::QueryResult OverlapBox(
		const ecs::Store &store, const core::AABB &box, spatial::LayerMask mask, std::span<ecs::Entity> found
	) {
		const ShapeInstance volume{core::CFrame{box.Centre()}, box.Size() * 0.5f, scene::ShapeKind::Box};
		return OverlapExact(store, volume, box, mask, found);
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
					if (collider->Shape == scene::ShapeKind::Hull ||
						collider->Shape == scene::ShapeKind::Mesh) {
						// Broadphase overlap is enough to make a negative answer unsafe.
						answer.Complete = false;
						if (answer.Why == ColliderOccupancy::Reason::None)
							answer.Why = ColliderOccupancy::Reason::BakedGeometryUncertain;
						continue;
					}
					if (!ContactBetween(volume, candidate.Shape).Touching) continue;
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
					if (candidate.BakedGeometry || candidate.Shape.Shape == scene::ShapeKind::Hull ||
						candidate.Shape.Shape == scene::ShapeKind::Mesh) {
						answer.Complete = false;
						answer.Why = FilledColliderOccupancy::Reason::BakedGeometryUncertain;
						continue;
					}
					if (!PrimitiveContainsBox(candidate.Shape, box) || positiveProof) continue;

					// A complete analytic containment proof cannot be invalidated by a
					// second collider. The query asks whether the cell is filled, not
					// which collider owns every point in it.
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
			if (candidate.BakedGeometry || candidate.Shape.Shape == scene::ShapeKind::Hull ||
				candidate.Shape.Shape == scene::ShapeKind::Mesh) {
				answer.Why = ColliderSignedDistance::Reason::BakedGeometryUncertain;
				continue;
			}
			float distance = 0.0f;
			if (!PrimitiveSignedDistance(candidate.Shape, probe, distance)) {
				answer.Why = ColliderSignedDistance::Reason::UnsupportedGeometry;
				continue;
			}
			answer.Available = true;
			answer.DistanceMetres = distance;
			answer.WitnessAvailable = true;
			answer.Witness = candidate.Owner;
			answer.Why = ColliderSignedDistance::Reason::None;
		}
	}

	spatial::QueryResult OverlapOrientedBox(
		const ecs::Store &store,
		const core::CFrame &frame,
		const core::Vector3 &halfExtent,
		spatial::LayerMask mask,
		std::span<ecs::Entity> found
	) {
		if (!(halfExtent.X >= 0.0f) || !(halfExtent.Y >= 0.0f) || !(halfExtent.Z >= 0.0f)) return {};
		const ShapeInstance volume{frame, halfExtent, scene::ShapeKind::Box};
		return OverlapExact(store, volume, core::OrientedBoxBounds(frame, halfExtent), mask, found);
	}

	spatial::QueryResult OverlapSphere(
		const ecs::Store &store,
		const core::Vector3 &centre,
		float radius,
		spatial::LayerMask mask,
		std::span<ecs::Entity> found
	) {
		// `!(radius >= 0)` also refuses a NaN, which would otherwise build a
		// bound that matches nothing while the exact test matched everything.
		if (!(radius >= 0.0f)) {
			return spatial::QueryResult{};
		}

		const ShapeInstance volume{
			core::CFrame{centre}, core::Vector3{radius, radius, radius}, scene::ShapeKind::Sphere
		};
		return OverlapExact(
			store, volume, core::AABB::FromCentre(centre, core::Vector3{radius, radius, radius}), mask, found
		);
	}

	spatial::QueryResult ShapeCast(
		const ecs::Store &store,
		const scene::Collider &collider,
		const core::CFrame &from,
		const core::Vector3 &motion,
		spatial::LayerMask mask,
		std::span<ecs::Entity> found
	) {
		// Zero motion is an overlap, and answering it as one keeps a caller
		// that happened to pass a still frame from getting a different kind of
		// answer than the one it asked for.
		const core::AABB start = ShapeWorldBounds(collider, from);
		if (motion == core::Vector3::Zero) {
			const ShapeInstance volume{from, collider.Extent, collider.Shape};
			return OverlapExact(store, volume, start, mask, found);
		}

		spatial::QueryResult result;
		const Indexes indexes = IndexesOf(store);
		if (!indexes.Valid) {
			return result;
		}

		// `!(x > 0)` refuses a NaN motion here rather than letting it become a
		// NaN ray the grid walk compares false against everything.
		const float distance = motion.Magnitude();
		if (!(distance > 0.0f)) {
			return result;
		}
		const core::Vector3 direction = motion / distance;
		const core::Vector3 origin = start.Centre();
		const core::Vector3 halfExtent = start.Size() * 0.5f;

		// Candidates come from `spatial::ShapeCast`'s walk along the sweep
		// itself, not from an overlap of the start-to-end union box - over a
		// long sweep that box holds a whole quadrant the shape never enters.
		//
		// **De-duplication is the walk's, and it is enough.** The swept walk
		// reports a proxy once per grid however many cells it spans, and a
		// collider lives in exactly one of the two indexes, so no candidate is
		// seen twice here and no set is needed. The order is the walk's order,
		// dynamic index first - stable for a given world and input, which is
		// what makes the prefix a full span keeps reproducible.
		uint64_t candidates[QUERY_CANDIDATE_LIMIT];
		for (const Index &index : indexes.Entry) {
			const spatial::QueryResult found_ =
				QueryShapeCast(index, start, motion, mask, std::span<uint64_t>{candidates});
			result.Overflowed = result.Overflowed || found_.Overflowed;

			for (size_t at = 0; at < found_.Written; at++) {
				const QueryCandidate candidate = ResolveCandidate(store, index, candidates[at]);
				if (!candidate.Present) {
					continue;
				}

				// The window of the sweep during which the two *bounds* can
				// touch at all: the moving bound against a still bound is the
				// bound's centre line against the still bound grown by the
				// moving half-extent.
				scene::Collider candidateCollider;
				candidateCollider.Shape = candidate.Shape.Shape;
				candidateCollider.Extent = candidate.Shape.Extent;
				const core::AABB bound = ShapeWorldBounds(candidateCollider, candidate.Shape.Frame);
				const core::AABB expanded =
					core::AABB::FromCentre(bound.Centre(), bound.Size() * 0.5f + halfExtent);
				const SweepWindow window = WindowAlongSweep(origin, direction, distance, expanded);
				if (!window.Touched) {
					continue;
				}

				// The exact test is against the moving bound's envelope over
				// just that window, not the whole path: any real contact
				// happens inside the window, and the moving shape never leaves
				// its own bound, so nothing is missed - while a collider the
				// bounds merely pass beside is thrown out here exactly.
				const core::Vector3 nearOffset = direction * window.Entry;
				const core::Vector3 farOffset = direction * window.Exit;
				const core::AABB envelope =
					core::AABB{start.Minimum + nearOffset, start.Maximum + nearOffset}.Union(
						core::AABB{start.Minimum + farOffset, start.Maximum + farOffset}
					);
				const ShapeInstance sweptHere{
					core::CFrame{envelope.Centre()}, envelope.Size() * 0.5f, scene::ShapeKind::Box
				};
				if (!ContactBetween(sweptHere, candidate.Shape).Touching) {
					continue;
				}
				if (!Append(found, candidate.Owner, result)) {
					return result;
				}
			}
		}
		return result;
	}
	static PlacementSweep SweepPlacementInternal(
		const ecs::Store &store,
		const scene::Collider &collider,
		const core::CFrame &from,
		const core::Vector3 &displacement,
		const core::Vector3 &angularDisplacement,
		ecs::Entity ignore,
		bool blockingOnly,
		ecs::Store *workOwner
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
			!std::isfinite(norm) || std::abs(norm - 1) > .001f || collider.Shape >= scene::ShapeKind::Mesh)
			return answer;
		const Indexes indexes = IndexesOf(store);
		if (!indexes.Valid) return answer;
		const auto *baked = scene::CollisionShapesOf(store);
		const auto *hull =
			baked && collider.Shape == scene::ShapeKind::Hull ? baked->FindHull(collider.Geometry) : nullptr;
		const ShapeInstance moving{from, collider.Extent, collider.Shape, hull, nullptr};
		const auto ended = Advanced(from, displacement, angularDisplacement, 1);
		const ShapeInstance arrived{ended, collider.Extent, collider.Shape, hull, nullptr};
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
			auto traversal = workOwner ? PhysicsTraversalBudget(*workOwner) : spatial::TraversalBudget{};
			const size_t initialWork = traversal.Remaining;
			const auto found =
				workOwner
					? (index.TreeActive
						   ? spatial::OverlapBox(*index.Tree, reach, collider.Mask, candidates, traversal)
						   : spatial::OverlapBox(*index.Grid, reach, collider.Mask, candidates, traversal))
					: QueryOverlap(index, reach, collider.Mask, candidates);
			if (workOwner)
				FinishPhysicsTraversal(*workOwner, PhysicsWorkStage::CopiedContacts, traversal, initialWork);
			if (found.Overflowed) answer.Complete = false;
			for (size_t at = 0; at < found.Written; ++at) {
				const auto candidate = ResolveCandidate(store, index, candidates[at], false);
				if (!candidate.Present || candidate.Owner == ignore) continue;
				const auto *other = store.Get<scene::Collider>(candidate.Owner);
				if (other == nullptr || other->Trigger || !other->Mask.Overlaps(collider.Layer)) continue;
				if (workOwner)
					ChargePhysicsPairWork(
						*workOwner, PhysicsWorkStage::CopiedContacts, moving, candidate.Shape
					);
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
		return answer;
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
			.Without<scene::OutsideWorld>()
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
				OverlapBox(store, corridor, spatial::LayerMask::All(), std::span<ecs::Entity>{candidates});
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

	PlacementSweep SweepPlacement(
		const ecs::Store &store,
		const scene::Collider &collider,
		const core::CFrame &from,
		const core::Vector3 &displacement,
		const core::Vector3 &angularDisplacement,
		ecs::Entity ignore,
		bool blockingOnly
	) {
		return SweepPlacementInternal(
			store, collider, from, displacement, angularDisplacement, ignore, blockingOnly, nullptr
		);
	}
	PlacementSweep SweepPlacementBudgeted(
		ecs::Store &store,
		const scene::Collider &collider,
		const core::CFrame &from,
		const core::Vector3 &displacement,
		const core::Vector3 &angularDisplacement,
		ecs::Entity ignore,
		bool blockingOnly
	) {
		ChargePhysicsWork(store, PhysicsWorkStage::CopiedContacts, 0);
		return SweepPlacementInternal(
			store,
			collider,
			from,
			displacement,
			angularDisplacement,
			ignore,
			blockingOnly,
			PhysicsWorkActive(store) ? &store : nullptr
		);
	}

}
