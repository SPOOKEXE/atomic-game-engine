#pragma once

// Asking a world what is where, against the real collider shapes.
//
// **These are the second `Raycast`, and the difference is the whole point.**
// `spatial::Raycast` answers against the proxy boxes in an index; this one
// answers against the sphere, the cylinder or the rotated box inside them, and
// calls `spatial`'s to find the candidates it then tests exactly. Both header
// comments say which they are, because reaching for the wrong one does not fail
// to compile and does not obviously fail at runtime - it returns an answer that
// is a box away from the right one.
//
// **The storage is the caller's**, exactly as it is in `spatial::Query.hpp`,
// and `spatial::QueryResult` is reused rather than reinvented. A system that
// queries every tick allocates nothing, and a second convention for saying "how
// many, and was there more" would be a second thing to get right.
//
// **Every query here is a read and safe from several threads at once.** That is
// not incidental: the design note expects a system that raycasts per entity,
// which means several workers holding one world's index. Nothing here writes to
// the world, and the scratch a grid walk needs is on the stack rather than on
// the resource for exactly that reason.
//
// @tier L8 · shared

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/physics/ContactResponse.hpp>
#include <engine/physics/QueryParams.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/spatial/LayerMask.hpp>
#include <engine/spatial/Query.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// The smallest run of rows worth handing to another worker, for a system
	// whose body is a query.
	//
	// **Thirty-two, and the default of 4096 would be wrong by two orders of
	// magnitude.** `parallel::Jobs::DEFAULT_GRAIN` is a guess about a body that
	// does almost nothing; a raycast walks a grid, resolves candidates and runs
	// an exact test per candidate, so one row here is thousands of times the
	// work one row of `IntegrateMotion` is. `Jobs::MINIMUM_GRAINS` is 8, so
	// this also sets the count below which the whole span runs inline: 32 times
	// 8 is 256 rays, which is well under where a raycasting system repays a
	// dispatch.
	//
	// Measured on `RaycastBatch` over 10,000 rays into a 16,000-body world in
	// `bench` (`engine.physics.bench.stepping`, a loaded 24-thread machine):
	// 8 gave 187 ns a ray, 32 gave 150 ns and 128 gave 169 ns.
	inline constexpr size_t RAYCAST_GRAIN = 32;

	// How many broad-phase candidates the occupancy, signed-distance and
	// placement queries consider per index, in a stack buffer this size. One that
	// finds more says its answer is incomplete. Rays, overlaps, casts and nearest
	// points have no such limit.
	inline constexpr size_t QUERY_CANDIDATE_LIMIT = 256;

	// A conservative collider occupancy answer for one finite AABB. It is
	// deliberately separate from `OverlapBox`: an empty overlap list cannot say
	// that space is free when physics was never prepared or its candidate walk
	// overflowed.
	struct ColliderOccupancy {
		// Valid Reason values.
		enum class Reason : uint8_t {
			None,
			PhysicsUnprepared,
			CandidateOverflow,
			BakedGeometryUncertain,
			PhysicsStale,
			InvalidProbe,
		};

		// Whether the requested query result is available.
		bool Available = false;
		// Whether overlap found.
		bool OverlapFound = false;
		// Whether witness available.
		bool WitnessAvailable = false;
		// Point witnessing the reported query result.
		ecs::Entity Witness;
		// Whether the result covers all requested data.
		bool Complete = false;
		// Reason this query result is unavailable or incomplete.
		Reason Why = Reason::PhysicsUnprepared;
	};

	// A conservative filled-volume answer for one finite AABB. `Filled` means
	// one queryable analytic primitive contains every corner of the probe, hence
	// the complete probe because the supported primitives are convex. It does
	// not infer coverage from a union of colliders. One supported analytic proof
	// is decisive, even if another candidate is baked or only touches the cell.
	// Without that proof, candidate evidence is unknown rather than empty.
	struct FilledColliderOccupancy {
		// Valid Reason values.
		enum class Reason : uint8_t {
			None,
			PhysicsUnprepared,
			CandidateOverflow,
			BakedGeometryUncertain,
			UnprovenCoverage,
			PhysicsStale,
			InvalidProbe,
		};

		// Whether the requested query result is available.
		bool Available = false;
		// Whether filled.
		bool Filled = false;
		// Whether witness available.
		bool WitnessAvailable = false;
		// Point witnessing the reported query result.
		ecs::Entity Witness;
		// Whether the result covers all requested data.
		bool Complete = false;
		// Reason this query result is unavailable or incomplete.
		Reason Why = Reason::PhysicsUnprepared;
	};

	// One conservative signed-distance answer at a world-space point. Distance is
	// in metres: negative is strictly inside, zero is on the authored surface,
	// and positive is outside. Exact values are intentionally limited to one
	// supported analytic primitive, because a union changes the nearest boundary
	// and a baked shape has no analytic distance contract here.
	struct ColliderSignedDistance {
		// Valid Reason values.
		enum class Reason : uint8_t {
			None,
			PhysicsUnprepared,
			CandidateOverflow,
			BakedGeometryUncertain,
			UnionUncertain,
			UnsupportedGeometry,
			PhysicsStale,
			InvalidProbe,
		};

		// Whether the requested query result is available.
		bool Available = false;
		// Signed distance in metres.
		float DistanceMetres = 0.0f;
		// Whether witness available.
		bool WitnessAvailable = false;
		// Point witnessing the reported query result.
		ecs::Entity Witness;
		// Reason this query result is unavailable or incomplete.
		Reason Why = Reason::PhysicsUnprepared;
	};

	// One collider a query found.
	//
	// An `ecs::Entity` rather than the `uint64_t` a `core::RayHit` carries.
	// `spatial` cannot name an entity - it is L6 and the ECS is L3 above it -
	// so its hits carry whatever number the caller put into the index, which
	// for these two grids is an array subscript and not an entity at all.
	// Handing that number back as an id would be plausible and wrong.
	//
	// @since v0.4
	struct ColliderHit {
		// Which entity was hit.
		ecs::Entity Owner;

		// How far along the ray the entry is, in metres. Zero for a ray that
		// started inside the shape, matching `spatial`'s convention.
		float Distance = 0.0f;

		// Where the ray entered, in world space.
		core::Vector3 Position;

		// The outward surface normal at the entry, pointing away from the
		// collider that was hit.
		core::Vector3 Normal;

		// A shape cast whose volume already touched this collider before it
		// moved. `Distance` is zero and `Normal` is the way out.
		bool StartsInside = false;

		// A shape cast spent its advance budget on a grazing approach, so
		// `Distance` is safe to travel and may be short of the surface.
		bool Approximate = false;
	};

	// One slice of a caller's results, as a batch answered it.
	struct QueryRange {
		// Where the slice starts in the caller's span.
		size_t Begin = 0;

		// How many results it holds.
		size_t Count = 0;

		// Whether there was more than the slice had room for.
		bool Overflowed = false;
	};

	// Finds the nearest collider a ray meets.
	//
	// Candidates come from both indexes through `spatial::CastRay`, nearest
	// first, and each is tested against its exact shape inside the walk: a
	// rotated box through its own inverse transform, a sphere, cylinder and
	// capsule analytically, a hull by its faces and a mesh through its triangle
	// hierarchy. A hit shortens the walk, so nothing behind it is tested, and
	// there is no candidate limit. **That inverse is the thing this function
	// exists for** - every axis-aligned test in the engine passes whether or
	// not it is right, so the rotated-box raycast is the case worth testing.
	//
	// Each exact test starts from the ray's entry into the candidate's bounds,
	// not from the ray's origin, so a ray thousands of kilometres long keeps
	// the precision of a short one at the surface it reports.
	//
	// Equal distances resolve to the smaller entity id.
	//
	// @param store       The world to ask. Must hold a `PhysicsWorld`.
	// @param ray         Origin and **unit** direction. A ray with no direction
	//                    finds nothing.
	// @param maxDistance How far to travel, in metres. Zero or less finds
	//                    nothing.
	// @param params      Which colliders may stop the ray.
	// @return The nearest hit, or nothing. There is no "invalid hit".
	// @threadsafe
	std::optional<ColliderHit> Raycast(
		const ecs::Store &store,
		const core::Ray &ray,
		float maxDistance,
		const PhysicsQueryParams &params = {}
	);

	// Finds every collider a ray meets, nearest first and by entity id at equal
	// distances.
	//
	// @param hits Where to write, owned by the caller. A span too small keeps
	//             the nearest and says there were more.
	// @threadsafe
	spatial::QueryResult RaycastAll(
		const ecs::Store &store,
		const core::Ray &ray,
		float maxDistance,
		const PhysicsQueryParams &params,
		std::span<ColliderHit> hits
	);

	// One ray of a batch: where it starts, which way, and how far.
	struct RaycastRequest {
		// Origin and unit direction.
		core::Ray Ray;
		// How far to travel, in metres.
		float MaxDistance = 0.0f;
	};

	// Casts many rays against one world, one answer per ray.
	//
	// `hits[i]` answers `rays[i]` exactly as `Raycast` would, so the result is
	// a function of the input whatever thread ran each ray. Past
	// `RAYCAST_GRAIN * Jobs::MINIMUM_GRAINS` rays the batch is split across
	// the job pool and blocks until every ray is answered, which keeps it
	// inside the tick that asked (rule 5).
	//
	// @param store  The world to ask.
	// @param rays   The rays.
	// @param params Which colliders may stop any of them.
	// @param hits   One slot per ray, owned by the caller. Only the first
	//               `min(rays.size(), hits.size())` rays are cast.
	// @threadsafe
	void RaycastBatch(
		const ecs::Store &store,
		std::span<const RaycastRequest> rays,
		const PhysicsQueryParams &params,
		std::span<std::optional<ColliderHit>> hits
	);

	// `RaycastAll` for many rays. `ranges[i]` says where ray `i`'s hits are:
	// each ray owns an equal slice of `hits`.
	// @threadsafe
	void RaycastAllBatch(
		const ecs::Store &store,
		std::span<const RaycastRequest> rays,
		const PhysicsQueryParams &params,
		std::span<ColliderHit> hits,
		std::span<QueryRange> ranges
	);

	// Finds every collider whose exact shape overlaps an axis-aligned box, by
	// ascending entity id.
	//
	// @param store  The world to ask.
	// @param box    The volume to test, in world space.
	// @param params Which colliders to consider.
	// @param found  Where to write the entities, owned by the caller.
	// @return How many were written, and whether there were more.
	// @threadsafe
	spatial::QueryResult OverlapBox(
		const ecs::Store &store,
		const core::AABB &box,
		const PhysicsQueryParams &params,
		std::span<ecs::Entity> found
	);

	// Finds the collider rows of Workspace whose indexed bounds meet a box, by
	// ascending entity id: the still ones that meet `still`, and the moving
	// ones (with a `scene::Motion`) that meet `moving`, which may be larger
	// for a caller that also wants what may arrive. Every row the index holds
	// counts, triggers and colliders queries may not report among them, and
	// no shape is tested: for a caller that reads and tests each row itself,
	// as cloth does. The bounds are those of the last `SyncBroadphase`, so a
	// collider moved or made since is not where it is now.
	//
	// @param store  The world to ask.
	// @param still  Where to look for still colliders, in world space.
	// @param moving Where to look for moving ones.
	// @param found  Where to write the rows, owned by the caller.
	// @return How many were written, and whether there were more.
	// @threadsafe
	spatial::QueryResult CollidersInBox(
		const ecs::Store &store,
		const core::AABB &still,
		const core::AABB &moving,
		std::span<ecs::Entity> found
	);

	// Tests up to a caller-bounded batch of world-space AABBs. Contact includes
	// boundary contact, as the physics narrow phase does. This reports collider
	// contact only, not whether an AABB is filled volume. A mesh or hull candidate
	// makes a negative answer incomplete so missing baked geometry cannot turn
	// into a false free-space claim.
	void ColliderOccupancyBatch(
		const ecs::Store &store, std::span<const core::AABB> probes, std::span<ColliderOccupancy> results
	);

	// Tests whether one analytic collider completely fills each probe AABB.
	// Baked hull and mesh candidates, candidate overflow, an unprepared world,
	// and a stale physics index make a negative answer unavailable. A positive
	// answer is settled even if another candidate is uncertain because one solid
	// primitive already proves the whole cell filled.
	void FilledColliderOccupancyBatch(
		const ecs::Store &store,
		std::span<const core::AABB> probes,
		std::span<FilledColliderOccupancy> results
	);

	// Computes exact signed distances only where one authored box, sphere, or
	// cylinder is the complete geometry evidence. Capsule, hull and mesh shapes,
	// collider unions, more than QUERY_CANDIDATE_LIMIT colliders, stale indexes,
	// and unprepared physics report an unavailable reason instead of an estimate.
	void ColliderSignedDistanceBatch(
		const ecs::Store &store,
		std::span<const core::Vector3> probes,
		std::span<ColliderSignedDistance> results
	);

	// The same against a turned box. `halfExtent` is half the size on each axis.
	spatial::QueryResult OverlapOrientedBox(
		const ecs::Store &store,
		const core::CFrame &frame,
		const core::Vector3 &halfExtent,
		const PhysicsQueryParams &params,
		std::span<ecs::Entity> found
	);

	// The same against a sphere. A zero radius is a point and a negative one
	// finds nothing.
	//
	// Against the shape and not its bound, which is the difference from
	// `spatial::OverlapSphere`: a cylinder standing in the corner of its own
	// box is reported by that one from a metre away, correctly, and by this one
	// only when the sphere really reaches it.
	spatial::QueryResult OverlapSphere(
		const ecs::Store &store,
		const core::Vector3 &centre,
		float radius,
		const PhysicsQueryParams &params,
		std::span<ecs::Entity> found
	);

	// The same against any solid shape: a capsule, a cylinder, or the baked hull
	// or compound `collider` names. Only its shape is read. A triangle mesh has
	// no inside and finds nothing.
	//
	// @param part Whose collider it is, when it is a part's: baked geometry is
	//             then placed as that part draws it, and as authored otherwise.
	spatial::QueryResult OverlapShape(
		const ecs::Store &store,
		const scene::Collider &collider,
		const core::CFrame &frame,
		const PhysicsQueryParams &params,
		std::span<ecs::Entity> found,
		ecs::Entity part = {}
	);

	// Finds the first collider a moving shape meets.
	//
	// The shape keeps its rotation. The distance is where the two surfaces meet,
	// well within a millimetre for anything but a grazing pass. Equal distances
	// resolve to the smaller entity id. No candidate is dropped, however long
	// the path.
	//
	// @param store    The world to ask.
	// @param collider What is moving. Only its shape is read: a box, sphere,
	//                 cylinder, capsule, baked hull or compound. A triangle mesh
	//                 finds nothing.
	// @param from     Where it starts, in world space.
	// @param motion   How far and which way it travels, in metres. None at all
	//                 reports what it already touches, at distance zero.
	// @param params   Which colliders may stop it.
	// @param part     Whose collider it is, per `OverlapShape`.
	// @threadsafe
	std::optional<ColliderHit> ShapeCast(
		const ecs::Store &store,
		const scene::Collider &collider,
		const core::CFrame &from,
		const core::Vector3 &motion,
		const PhysicsQueryParams &params = {},
		ecs::Entity part = {}
	);

	// Finds every collider a moving shape passes through, nearest first and by
	// entity id at equal distances. See `RaycastAll` for `hits`.
	// @threadsafe
	spatial::QueryResult ShapeCastAll(
		const ecs::Store &store,
		const scene::Collider &collider,
		const core::CFrame &from,
		const core::Vector3 &motion,
		const PhysicsQueryParams &params,
		std::span<ColliderHit> hits,
		ecs::Entity part = {}
	);

	// One shape cast of a batch.
	struct ShapeCastRequest {
		scene::Collider Shape;
		core::CFrame From;
		core::Vector3 Motion;
		// Whose collider it is, per `OverlapShape`.
		ecs::Entity Part{};
	};

	// `ShapeCast` for many shapes, one answer each, split across the job pool as
	// `RaycastBatch` is.
	// @threadsafe
	void ShapeCastBatch(
		const ecs::Store &store,
		std::span<const ShapeCastRequest> casts,
		const PhysicsQueryParams &params,
		std::span<std::optional<ColliderHit>> hits
	);

	// One overlap of a batch.
	struct OverlapRequest {
		scene::Collider Shape;
		core::CFrame Frame;
		// Whose collider it is, per `OverlapShape`.
		ecs::Entity Part{};
	};

	// `OverlapShape` for many volumes. Each owns an equal slice of `found`.
	// @threadsafe
	void OverlapBatch(
		const ecs::Store &store,
		std::span<const OverlapRequest> volumes,
		const PhysicsQueryParams &params,
		std::span<ecs::Entity> found,
		std::span<QueryRange> ranges
	);

	// The nearest point of a collider's surface to somewhere else.
	struct SurfacePoint {
		ecs::Entity Owner;

		// On the surface, in world space.
		core::Vector3 Position;

		// The way out of the collider there. For a point outside, toward it.
		core::Vector3 Normal;

		// In metres, negative inside. Never negative for a triangle mesh, which
		// has no inside.
		float SignedDistance = 0.0f;

		// False inside a compound, where the true surface may lie past a seam
		// between two of its hulls and the depth is the least it can be.
		bool Exact = true;
	};

	// Finds the collider surface nearest a point and no farther than `radius`.
	// A point inside something answers the collider it is deepest in. Equal
	// distances resolve to the smaller entity id.
	// @threadsafe
	std::optional<SurfacePoint> ClosestSurface(
		const ecs::Store &store,
		const core::Vector3 &point,
		float radius,
		const PhysicsQueryParams &params = {}
	);

	// The same for one part, wherever it is and whatever queries may find it.
	// Nothing for an entity with no collider.
	// @threadsafe
	std::optional<SurfacePoint>
	ClosestPointOn(const ecs::Store &store, ecs::Entity collider, const core::Vector3 &point);

	// What a collider is made of, as a contact against it would read it.
	struct ColliderSurface {
		ecs::Entity Owner;
		ContactSurface Surface;
	};

	// The surface a point rests on or lies in, within a centimetre.
	// @threadsafe
	std::optional<ColliderSurface>
	SurfaceAt(const ecs::Store &store, const core::Vector3 &point, const PhysicsQueryParams &params = {});

	// Placement Sweep declaration.
	struct PlacementSweep {
		// Whether the result covers all requested data.
		bool Complete = false;
		// Whether the sweep encountered a blocking collider.
		bool Hit = false;
		// Whether conservative fallback.
		bool ConservativeFallback = false;
		// First impact fraction along the requested sweep.
		float Fraction = 1;
		// Entity associated with owner.
		ecs::Entity Owner;
		// Contact or sweep surface normal.
		core::Vector3 Normal;
	};

	// A bounded path over authored horizontal box-top polygons. The query never
	// promotes collider geometry to navigation: every retained polygon comes from
	// an enabled `Walkable` affordance on the same BasePart.
	inline constexpr size_t MAX_AUTHORED_NAVMESH_SURFACES = 32;
	// Maxauthorednavmeshpoints used by this object.
	inline constexpr size_t MAX_AUTHORED_NAVMESH_POINTS = MAX_AUTHORED_NAVMESH_SURFACES + 2;
	// Authored Navmesh Path declaration.
	struct AuthoredNavmeshPath {
		// Valid Reason values.
		enum class Reason : uint8_t {
			None,
			PhysicsUnprepared,
			PhysicsStale,
			InvalidProbe,
			UnsupportedWalkableGeometry,
			SurfaceLimit,
			EndpointUnavailable,
			CorridorObstructed,
			NoPath,
		};

		// Whether the requested query result is available.
		bool Available = false;
		// Whether the requested path was found.
		bool Found = false;
		// Reason this query result is unavailable or incomplete.
		Reason Why = Reason::PhysicsUnprepared;
		// Number of point count.
		size_t PointCount = 0;
		// Points kept in their declared order.
		std::array<core::Vector3, MAX_AUTHORED_NAVMESH_POINTS> Points{};
	};

	// Finds a path over the connected authored walkable surfaces in the completed
	// physics snapshot. Only horizontal analytic box tops are currently admitted;
	// slopes, meshes, and rotated boxes answer unknown rather than being flattened.
	AuthoredNavmeshPath FindAuthoredNavmeshPath(
		ecs::Store &store,
		const core::Vector3 &start,
		const core::Vector3 &goal,
		float verticalToleranceMetres = 0.25f
	);

	// Sweeps one collider against the destination's current indexed poses.
	// Uses collision masks and triggers, including solid non-queryable colliders.
	// A missing index or exhausted candidate bound is incomplete, never a clear path.
	// blockingOnly skips separating/tangent translation contacts when sliding.
	//
	// @param geometry The baked shape the collider names, placed for its part:
	//                 `scene::ColliderShapes`, or one fitted by hand for a part
	//                 that is not in this world yet.
	PlacementSweep SweepPlacement(
		const ecs::Store &store,
		const scene::Collider &collider,
		const scene::ColliderGeometry &geometry,
		const core::CFrame &from,
		const core::Vector3 &displacement,
		const core::Vector3 &angularDisplacement,
		ecs::Entity ignore = ecs::NULL_ENTITY,
		bool blockingOnly = false
	);

}
