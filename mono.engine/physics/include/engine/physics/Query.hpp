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
#include <engine/scene/Components.hpp>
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
	// Chosen rather than measured, and the distinction is worth keeping: the
	// number a benchmark would refine is which side of a hundred it sits, and
	// `parallel/AGENTS.md` already says a query body wants a grain in the tens.
	inline constexpr size_t RAYCAST_GRAIN = 32;

	// How many broad-phase candidates one volume query may consider per index.
	// Rays have no such limit: they test each candidate inside the index walk.
	//
	// The grid walk writes into a stack buffer this size, which is what keeps
	// these queries allocation-free and safe to run from several threads. A
	// query that finds more says so through `QueryResult::Overflowed` rather
	// than quietly answering from a prefix - a truncated overlap read as "and
	// nothing more" is a contact that never happens.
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
	};

	// Which colliders a ray may stop on. Applied during the index walk, so a
	// collider the filter passes over never shortens the ray and whatever is
	// behind it is still found in the same cast.
	//
	// @since v0.26
	struct RaycastFilter {
		// Which layers to consider. A collider is a candidate when it shares
		// any layer with this.
		spatial::LayerMask Mask = spatial::LayerMask::All();

		// Colliders the ray goes straight through. **Usually the caster**: a
		// character asking what is under its feet starts the ray inside its own
		// capsule, and a ray that begins exactly on a face is a coin flip about
		// whether it hits it, so its own body is always the nearest hit unless
		// it is skipped here. Comparing the *result* against the caster cannot
		// fix that: the answer has already been thrown away. Searched linearly,
		// so keep it to a handful.
		std::span<const ecs::Entity> Ignore{};

		// False for solid obstruction queries such as camera arms and ground probes.
		bool IncludeTriggers = true;

		// Optional per-collider test, called before the exact shape test. False
		// passes the ray through that collider. For rules a mask cannot say,
		// such as "not a simulated body" or "not tagged camera-transparent".
		bool (*Accept)(const ecs::Store &store, ecs::Entity collider) = nullptr;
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
	// @param filter      Which colliders may stop the ray.
	// @return The nearest hit, or nothing. There is no "invalid hit".
	// @threadsafe
	std::optional<ColliderHit> Raycast(
		const ecs::Store &store, const core::Ray &ray, float maxDistance, const RaycastFilter &filter = {}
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
	// @param filter Which colliders may stop any of them.
	// @param hits   One slot per ray, owned by the caller. Only the first
	//               `min(rays.size(), hits.size())` rays are cast.
	// @threadsafe
	void RaycastBatch(
		const ecs::Store &store,
		std::span<const RaycastRequest> rays,
		const RaycastFilter &filter,
		std::span<std::optional<ColliderHit>> hits
	);

	// The same, carrying on out of the far side of any portal in the way.
	//
	// **A body standing in a seam is standing on two floors, and one ray only
	// ever found one of them.** A pane is a hole - `scene::OpenPortals` takes
	// its collider out of the solver so a body can be inside it - so a character
	// halfway through has its feet over the near room's floor for as long as its
	// centre is on the near side, and over nothing at all the moment the near
	// room's floor stops at the doorway. `GroundCharacters` then reports "not
	// grounded" for a character visibly standing on something, which is a
	// character that falls out of the world in the one metre where it should not.
	//
	// So the ray goes through: what it has left when it reaches the glass is
	// cast again from the far pane, through the same map a crossing body and the
	// camera go through. The hit comes back with its distance measured from the
	// *original* origin, so a caller comparing against its own reach needs to
	// know nothing about the hole.
	//
	// **`Position` and `Normal` are on the far side, in the far side's space**,
	// which is the honest answer and the useful one: a floor's normal is what a
	// character stands on, and mapping it back would describe a surface that is
	// not there.
	//
	// **One hop, for `scene::PortalCrossing`'s reason.** A second pane close
	// enough behind the first to be reached by the remainder is a pane the
	// caster is already inside.
	//
	// **Cross-world panes are not followed.** Their far side is another store,
	// which this query may not reach - rule 3 - so a ray meeting one stops as it
	// always did.
	//
	// @param store       The world to ask.
	// @param ray         Origin and unit direction.
	// @param maxDistance How far to travel in total, near side and far side
	//                    together.
	// @param filter      Which colliders may stop the ray. The mask, triggers
	//                    and `Accept` apply on both sides; `Ignore` is the
	//                    caster and applies on the near side only, because
	//                    whatever it is, it is not on the far side of the hole.
	// @return The nearest hit either side, or nothing.
	// @threadsafe
	// @since v0.15
	std::optional<ColliderHit> RaycastThroughPortals(
		ecs::Store &store, const core::Ray &ray, float maxDistance, const RaycastFilter &filter = {}
	);

	// Finds every collider whose exact shape overlaps an axis-aligned box.
	//
	// @param store The world to ask.
	// @param box   The volume to test, in world space.
	// @param mask  Which layers to consider.
	// @param found Where to write the entities, owned by the caller.
	// @return How many were written, and whether there were more.
	// @threadsafe
	spatial::QueryResult OverlapBox(
		const ecs::Store &store, const core::AABB &box, spatial::LayerMask mask, std::span<ecs::Entity> found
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

	// Finds colliders whose exact shape overlaps an oriented box. The broad phase
	// uses its conservative world bound; the final admission is narrow phase.
	spatial::QueryResult OverlapOrientedBox(
		const ecs::Store &store,
		const core::CFrame &frame,
		const core::Vector3 &halfExtent,
		spatial::LayerMask mask,
		std::span<ecs::Entity> found
	);

	// Finds every collider whose exact shape overlaps a sphere.
	//
	// Against the shape and not its bound, which is the difference from
	// `spatial::OverlapSphere`: a cylinder standing in the corner of its own
	// box is reported by that one from a metre away, correctly, and by this one
	// only when the sphere really reaches it.
	//
	// @param store  The world to ask.
	// @param centre The middle of the sphere, in world space.
	// @param radius Its radius in metres. A negative radius finds nothing.
	// @param mask   Which layers to consider.
	// @param found  Where to write the entities, owned by the caller.
	// @return How many were written, and whether there were more.
	// @threadsafe
	spatial::QueryResult OverlapSphere(
		const ecs::Store &store,
		const core::Vector3 &centre,
		float radius,
		spatial::LayerMask mask,
		std::span<ecs::Entity> found
	);

	// Finds every collider a moving shape could meet on its way.
	//
	// **Conservative, and it says so rather than pretending to a time of
	// impact.** The volume tested is the moving shape's own world bound, swept:
	// candidates come from a grid walk along the sweep itself rather than the
	// start-to-end union box, a candidate is kept only while that bound really
	// meets its bound somewhere along the motion, and its exact shape is then
	// intersected with the bound's envelope over just that stretch. So nothing
	// on the path is ever missed; what can still be over-reported is a collider
	// the bound covers and the shape does not - a thin cylinder lying
	// diagonally, for instance, whose bound is much larger than itself - and,
	// on a diagonal sweep, one tucked into a corner of a candidate's own
	// envelope window. A collider inside the old union box but away from the
	// sweep is no longer returned.
	//
	// A first-time-of-impact sweep needs a distance function between two convex
	// shapes, which this module does not have and which `AGENTS.md` records as
	// deliberately absent rather than approximated. A caller needing the moment
	// of contact steps the shape and uses this to bound the search.
	//
	// @param store    The world to ask.
	// @param collider What is moving, read exactly as `scene::Collider` is.
	// @param from     Where it starts, in world space.
	// @param motion   How far and which way it travels, in metres. Zero motion
	//                 is an overlap and is answered as one.
	// @param mask     Which layers to consider.
	// @param found    Where to write the entities, owned by the caller.
	// @return How many were written, and whether there were more.
	// @threadsafe
	spatial::QueryResult ShapeCast(
		const ecs::Store &store,
		const scene::Collider &collider,
		const core::CFrame &from,
		const core::Vector3 &motion,
		spatial::LayerMask mask,
		std::span<ecs::Entity> found
	);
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
	PlacementSweep SweepPlacement(
		const ecs::Store &store,
		const scene::Collider &collider,
		const core::CFrame &from,
		const core::Vector3 &displacement,
		const core::Vector3 &angularDisplacement,
		ecs::Entity ignore = ecs::NULL_ENTITY,
		bool blockingOnly = false
	);

}
