#pragma once

// arch-waiver public-header: forward physics API. World hosts own this complete
// simulation contract at their public integration boundary.

// One world's physics state: the two indexes, the pair list, and the buffers
// the pipeline reuses instead of reallocating.
//
// **A resource, because rule 2 of the root `AGENTS.md` leaves no alternative.**
// A module does not keep private vectors for data another module also reads, and
// every one of these buffers is read outside the function that filled it - the
// pair list by the narrow phase, the events by game code. Held in the store, it
// is covered by the affinity check, visible to a snapshot, and there is exactly
// one of it per world.
//
// **Everything here is cleared and never freed**, a standing rule for exactly
// these lists: a steady scene stops allocating after its first tick.
//
// **Two indexes, not one.** `spatial::HashGrid` is rebuild-only by design, so
// "only re-insert what moved" is not a call this module can make - it is a
// decision about *what to hand to `Rebuild`*. Static geometry gets its own grid
// and its own rebuild, which happens when the static set changes and not once
// per tick. That second grid is what saves re-measuring the
// world every tick.
//
// @tier L8 · shared

#include <engine/core/IdMap.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/physics/ContactReport.hpp>
#include <engine/physics/ContactResponse.hpp>
#include <engine/physics/Contacts.hpp>
#include <engine/physics/PairFilter.hpp>
#include <engine/physics/Shapes.hpp>
#include <engine/spatial/DynamicBvh.hpp>
#include <engine/spatial/HashGrid.hpp>
#include <engine/spatial/LayerMask.hpp>
#include <engine/spatial/ProxyTree.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// A direct WeldConstraint's captured relative frame.
	struct WeldPose {
		// Entity associated with owner.
		ecs::Entity Owner;
		// Entity associated with part0.
		ecs::Entity Part0;
		// Entity associated with part1.
		ecs::Entity Part1;
		// Coordinate frame for part0 to part1.
		core::CFrame Part0ToPart1;
	};

	// One active rigid edge and one part in the resolved assembly graph.
	struct RigidEdge {
		// Entity associated with owner.
		ecs::Entity Owner;
		// Entity associated with part0.
		ecs::Entity Part0;
		// Entity associated with part1.
		ecs::Entity Part1;
		// Coordinate frame for part0 to part1.
		core::CFrame Part0ToPart1;
	};

	// One body the continuous sweep stopped short, and the share of the step it
	// had travelled by then.
	struct StoppedBody {
		ecs::Entity Owner;
		float Fraction = 1.0f;
		// The way the fixed thing that stopped it pushes it, or zero when a
		// movable body or what it is held to stopped it.
		core::Vector3 Normal{};
	};

	// Where the continuous step left one body, or the root of one assembly,
	// that met something.
	// @since v0.27
	struct PlacedBody {
		ecs::Entity Owner;
		core::CFrame Frame{};
		core::Vector3 Linear{};
		core::Vector3 Angular{};
		// The share of the step its last velocity carried it for; zero for one
		// that stopped where it stands.
		float Carried = 0.0f;
		// The line every impact of the step pushed it along, or zero when they
		// did not share one. Across it the body kept its speed the whole step.
		core::Vector3 Bend{};
	};

	// One impact that stopped or turned a body inside the step. Its end points and
	// its last velocity say nothing about how it came there, so whatever follows
	// its path (`StepWormholeRiders`) goes by these.
	// @since v0.27
	struct PathTurn {
		// The body, or the root of its assembly.
		ecs::Entity Owner;
		core::Vector3 At;
		// How fast it came in.
		core::Vector3 Linear;
		// Since the first step of the tick began.
		float Seconds = 0.0f;
	};

	// One pair the continuous step solved inside the step, as `Publish` reports
	// it: the first impact's place, and what every impact of the step gave.
	// @since v0.27
	struct SweptContact {
		ecs::Entity A;
		ecs::Entity B;
		// From `A` toward `B`.
		core::Vector3 Normal;
		core::Vector3 Point;
		core::Vector3 RelativeVelocity;
		float NormalImpulse = 0.0f;
		float TangentImpulse = 0.0f;
		core::Name MaterialA;
		core::Name MaterialB;
	};

	// One part of a rigid assembly.
	struct RigidNode {
		// Entity associated with part.
		ecs::Entity Part;
		// The part that leads its assembly.
		ecs::Entity Root;
		// The part in the root's frame.
		core::CFrame Frame{};
	};

	// What the broad phase remembers about one collider, beside its box.
	//
	// **The masks are here rather than looked up per candidate.** A pair needs
	// both colliders' `Layer` and `Mask`, and `spatial::HashGrid` filters with
	// one mask only - so the reverse half of the rule needs the other side's
	// mask in hand. Resolving it through the store per candidate would be one
	// random access per candidate, which is the cost an index exists to remove.
	//
	// It holds nothing else on purpose. `ShapeKind`, `Extent` and `Trigger` are
	// what the *narrow* phase needs, and it reads them off the entity's
	// `scene::Collider` in one go rather than paying to copy three fields per
	// collider per tick for a step that visits a fraction of them.
	//
	// @since v0.4
	struct ColliderRecord {
		// Which entity this collider belongs to.
		ecs::Entity Owner;

		// Which layers the collider is on.
		spatial::LayerMask Layer;

		// Which layers it is tested against.
		spatial::LayerMask Mask;
	};

	// One continuous-collision candidate ordered by its absolute tick fraction.
	// @since v0.23
	struct ContinuousImpactEvent {
		// First impact fraction along the requested sweep.
		float Fraction = 1.0f;
		// Bite fraction used by this object.
		float BiteFraction = 0.0f;
		// First triangle or child index for this node.
		uint32_t First = 0;
		// Second used by this object.
		uint32_t Second = 0;
		// Whether dynamic.
		bool Dynamic = false;
		// Whether reswept.
		bool Reswept = false;
		// The way the hit pushes `First`, from `Second` toward it.
		core::Vector3 Normal;
	};

	// Two colliders whose world boxes overlap, and which the layer masks admit.
	//
	// A *candidate*, not a contact. The boxes touch; the shapes inside them very
	// often do not, and deciding that is the narrow phase's job.
	//
	// @since v0.4
	struct CandidatePair {
		// The collider with the smaller entity id.
		ecs::Entity A;

		// The collider with the larger entity id.
		ecs::Entity B;

		// Reports whether both sides name the same two entities.
		//
		// @param other The pair to compare.
		// @return `true` when both entities match.
		constexpr bool operator==(const CandidatePair &other) const {
			return A == other.A && B == other.B;
		}

		// Orders by the smaller entity id, then the larger.
		//
		// **This ordering is a determinism requirement and not tidiness.** The
		// solver gathers contacts in pair order, its answer is
		// order-dependent, and a list assembled in whatever sequence a grid walk
		// produced would put two runs of one scene on different trajectories -
		// which `just determinism` reports a long way from here.
		//
		// @param other The pair to compare.
		// @return `true` when this pair sorts first.
		constexpr bool operator<(const CandidatePair &other) const {
			if (A.Id != other.A.Id) {
				return A.Id < other.A.Id;
			}
			return B.Id < other.B.Id;
		}
	};

	// Which proxy each half of a candidate pair came from.
	//
	// **The broad phase already knows this and used to throw it away.** It
	// generates a pair from two *record indices* and then names the pair by
	// entity, because an entity is what a manifold and a contact event carry.
	// The narrow phase then resolved those entities back into shapes through the
	// store - twenty-five thousand `Store::Get` calls for ten thousand
	// colliders, every one of them re-reading a `Transform` the sync had already
	// read. Carrying the indices forward makes that step two array subscripts.
	//
	// **Private, and it must stay so.** These are indices into `PhysicsWorld`'s
	// own arrays, exactly as `spatial::Proxy::Id` is - `AGENTS.md` explains why
	// publishing one hands a caller a number that is plausible and wrong.
	//
	// **The high bit says which array.** A world has two indexes, and a pair may
	// name one collider in each; a separate flag byte would be two more bytes on
	// a row that is sorted, and a second parallel array would be a third thing
	// to keep in step through that sort.
	//
	// @since v0.17
	struct CandidateSource {
		// The first collider's proxy index, with `STATIC` set when it is in the
		// static index.
		uint32_t First = 0;

		// The second's, the same way.
		uint32_t Second = 0;

		// Set on an index that refers to the static arrays.
		static constexpr uint32_t STATIC = 0x80000000u;

		// Whether each collider is in the static index rather than the moving
		// one, which decides which array `FirstIndex` and `SecondIndex` are
		// positions into.
		//@{
		constexpr bool FirstIsStatic() const {
			return (First & STATIC) != 0;
		}

		constexpr bool SecondIsStatic() const {
			return (Second & STATIC) != 0;
		}
		//@}

		// Each collider's position in whichever array it belongs to, with the
		// static flag masked off.
		//@{
		constexpr size_t FirstIndex() const {
			return static_cast<size_t>(First & ~STATIC);
		}

		constexpr size_t SecondIndex() const {
			return static_cast<size_t>(Second & ~STATIC);
		}
		//@}
	};

	// A candidate pair with the proxies it came from, as the broad phase sorts
	// it.
	//
	// **One row rather than two parallel arrays, and only while sorting.** The
	// pair list has to come out in entity order and the indices have to stay
	// with the pair they belong to; two arrays sorted separately is two chances
	// for them to disagree, and the disagreement is silent - the narrow phase
	// would test two real shapes that are not the ones the pair names.
	//
	// Split into `PairList` and `PairSourceList` once the sort is done, because
	// the first of those is what every consumer outside this module reads and
	// the second is nobody else's business.
	//
	// @since v0.17
	struct SourcedPair {
		// The pair itself, which is what everything outside this module reads.
		CandidatePair Pair;

		// Where it came from, which is nobody else's business once the sort is
		// done.
		CandidateSource Source;

		// Ordered and compared by the pair alone. Two rows naming one pair are
		// one candidate however they were found.
		//@{
		constexpr bool operator<(const SourcedPair &other) const {
			return Pair < other.Pair;
		}

		constexpr bool operator==(const SourcedPair &other) const {
			return Pair == other.Pair;
		}
		//@}
	};

	// One body the solver may push, gathered once per step.
	//
	// A compact array and not the components themselves: the solve visits a body
	// once per contact per iteration, and `Publish` is the single pass that puts
	// the answers back.
	struct SolverBody {
		// Metres per second at `Centre`, in world space.
		core::Vector3 LinearVelocity;

		// Radians per second about each world axis.
		core::Vector3 AngularVelocity;

		// Velocities that move the body and nothing else, on top of the motion it
		// was integrated with. `Publish` applies them to the transform for one
		// step and drops them: the constraint forces of this step reach the pose
		// this way, and overlap taken up this way never becomes speed.
		//@{
		core::Vector3 CorrectionLinear;
		core::Vector3 CorrectionAngular;
		//@}

		// Which entity this is.
		ecs::Entity Owner;

		// Where the body turns about, in world space.
		core::Vector3 Centre;

		// Whether the owner is the root of several welded parts, and the mass,
		// inertia, centre and velocities are the whole assembly's. The other
		// parts have bodies for their surfaces alone, and none is `Movable`.
		bool Assembly = false;

		// Kilograms, and zero for anything immovable.
		float Mass = 0.0f;

		// The world inertia tensor about `Centre`: xx, yy, zz, xy, xz, yz.
		float Inertia[6] = {};

		// Whether the solver is allowed to change its velocity at all.
		bool Movable = false;

		// Whether it may turn. False for a movable body with no inertia.
		bool Turns = false;

		// Whether the body is at rest and out of the dynamic archetype. Immovable
		// for the step.
		bool Asleep = false;

		// Whether the body sits outside this tick's rotating window (see
		// `PhysicsWorkBudget::WindowTurn`). Immovable like a sleeper, but it
		// keeps its `scene::Motion` and its resting time.
		bool Parked = false;
	};

	// One contact point's accumulated impulse, kept for the next tick.
	//
	// **The warm start, and it is a reuse structure rather than an
	// optimisation bolted on.** A resting stack converges to the same impulses
	// every tick, so
	// starting from last tick's answer instead of from zero costs a lookup and
	// saves most of the iterations it would otherwise take to find them again.
	//
	// @since v0.4
	struct ContactImpulse {
		// The collider with the smaller entity id.
		ecs::Entity A;

		// The collider with the larger entity id.
		ecs::Entity B;

		// Which contact of that pair, per `ContactPoint::Feature`. The third
		// part of the key the allocation table names.
		uint32_t Feature = 0;

		// The accumulated impulse along the manifold normal, in newton
		// seconds.
		float Normal = 0.0f;

		// The accumulated impulses along the two friction directions.
		float Tangent[2] = {0.0f, 0.0f};

		// Closing speed captured before a speculative impulse slowed the pair.
		// Consumed by restitution on the first real contact, then cleared.
		float SpeculativeClosingSpeed = 0.0f;

		// Where the contact was, in world space, on the second body's surface.
		// The warm start matches next tick's points to these by distance
		// rather than by `Feature`, because a face clip renumbers its points
		// whenever a resting box rocks by a fraction of a degree.
		core::Vector3 Position;

		// Orders by the two entities and then the feature, so the cache is a
		// sorted array a binary search answers rather than a hash map whose
		// walk order is the allocator's.
		//
		// @param other The row to compare.
		// @return `true` when this row sorts first.
		constexpr bool operator<(const ContactImpulse &other) const {
			if (A.Id != other.A.Id) {
				return A.Id < other.A.Id;
			}
			if (B.Id != other.B.Id) {
				return B.Id < other.B.Id;
			}
			return Feature < other.Feature;
		}
	};

	// One entry in the pair-sorted merge the solver consumes.
	struct SolverManifoldIndex {
		// Index used by this object.
		size_t Index = 0;
		// Whether speculative.
		bool Speculative = false;
	};

	// What the last solve was made of. Diagnostics: nothing in a step reads them.
	struct SolverCounters {
		// Connected sets of movable bodies.
		size_t Islands = 0;
		size_t LargestIslandBodies = 0;
		// Contact points.
		size_t ContactRows = 0;
		// Joint axes.
		size_t JointRows = 0;
		// Contacts and joint blocks solved without handing work to another
		// thread.
		size_t SerialConstraints = 0;
		// Sets of bodies asleep together.
		size_t SleepingIslands = 0;
		// Waves the largest island was coloured with.
		size_t Waves = 0;
		// Seconds of solving summed over every worker, and seconds the calling
		// thread waited for it.
		//@{
		double WorkerSeconds = 0.0;
		double JoinSeconds = 0.0;
		//@}
	};

	struct RigidSolverState;

	// Owns the solver's retained arrays, whose layout is private to this module.
	class RigidSolverStorage {
	  public:
		RigidSolverStorage();
		RigidSolverStorage(const RigidSolverStorage &other);
		RigidSolverStorage(RigidSolverStorage &&other) noexcept;
		RigidSolverStorage &operator=(const RigidSolverStorage &other);
		RigidSolverStorage &operator=(RigidSolverStorage &&other) noexcept;
		~RigidSolverStorage();

		RigidSolverState &operator*() const {
			return *State;
		}

	  private:
		std::unique_ptr<RigidSolverState> State;
	};

	// One contact point retained in both colliders' local spaces.
	//
	// The two anchors move with their own bodies. Reconstructing them next tick
	// exposes separation and sideways drift without rerunning the pair's exact
	// geometry algorithm.
	//
	// @since v0.22
	struct PersistentContactPoint {
		// The same surface point expressed in each collider's frame.
		//@{
		core::Vector3 LocalFirst;
		core::Vector3 LocalSecond;
		//@}

		// The exact manifold's stable solver key.
		uint32_t Feature = 0;
	};

	// The geometry identity and local-space contact data retained for one pair.
	//
	// Full entity ids prevent a recycled ECS slot inheriting the old body's
	// contacts. Shape and extent are part of the key so authored collider edits
	// take the exact path immediately.
	//
	// @since v0.22
	struct PersistentContactManifold {
		// The generation-bearing canonical pair.
		//@{
		ecs::Entity A;
		ecs::Entity B;
		//@}

		// The exact normal expressed in both collider frames.
		//@{
		core::Vector3 LocalNormalFirst;
		core::Vector3 LocalNormalSecond;
		//@}

		// Geometry values which invalidate local anchors when authored again.
		//@{
		core::Vector3 FirstExtent;
		core::Vector3 SecondExtent;
		scene::ShapeKind FirstShape = scene::ShapeKind::Box;
		scene::ShapeKind SecondShape = scene::ShapeKind::Box;
		//@}

		// Retained anchors, of which the first `PointCount` are live.
		PersistentContactPoint Points[ContactManifold::MAXIMUM_POINTS];
		// Number of point count.
		uint8_t PointCount = 0;
	};

	// Compact first-hit admission record for a possible persistent manifold.
	// A pair must repeat with the same geometry signature before the narrow
	// phase pays for local anchors and their much larger retained row.
	//
	// @since v0.22
	struct PersistentContactCandidate {
		// The generation-bearing canonical pair.
		//@{
		ecs::Entity A;
		ecs::Entity B;
		//@}

		// Hash of the pair's relative frames, extents, and shape kinds.
		uint64_t Signature = 0;
	};

	// Per-range counters written by one narrow-phase worker and reduced after
	// the join. Keeping these outside metrics avoids a shared lock per pair.
	//
	// @since v0.22
	struct PersistentContactBatchStats {
		// Accepted caches, exact replacements, and rejected cached geometry.
		//@{
		size_t Reused = 0;
		size_t Rebuilt = 0;
		size_t Rejected = 0;
		//@}

		// Separated pairs measured and pairs found inside the speculative skin.
		//@{
		size_t SpeculativeTested = 0;
		size_t SpeculativeWithinSkin = 0;
		//@}
	};

	// Logical container payload for one independently-owned physics subsystem.
	// Live bytes are current useful rows; retained bytes are reusable capacity.
	// @since v0.22
	struct PhysicsMemoryBytes {
		// Bytes currently owned by this structure.
		size_t LiveBytes = 0;
		// Bytes retained by this structure for reuse.
		size_t RetainedBytes = 0;
	};

	// Logical storage retained by a physics world, grouped by ownership.
	//
	// Grid and hierarchy values are separate so their buffers cannot be counted
	// again in broad-phase support storage. `BroadphaseBuffers` owns only the
	// records, pair workspaces, and query scratch around those indexes.
	// @since v0.22
	struct PhysicsMemoryStats {
		// Broadphase buffers used by this object.
		PhysicsMemoryBytes BroadphaseBuffers;
		// Dynamic grid used by this object.
		PhysicsMemoryBytes DynamicGrid;
		// Static grid used by this object.
		PhysicsMemoryBytes StaticGrid;
		// Dynamic tree used by this object.
		PhysicsMemoryBytes DynamicTree;
		// Solver used by this object.
		PhysicsMemoryBytes Solver;
		// Persistent used by this object.
		PhysicsMemoryBytes Persistent;

		// Returns bytes held by broadphase proxy and pair-cache allocations.
		PhysicsMemoryBytes Broadphase() const {
			return {
				BroadphaseBuffers.LiveBytes + DynamicGrid.LiveBytes + StaticGrid.LiveBytes +
					DynamicTree.LiveBytes,
				BroadphaseBuffers.RetainedBytes + DynamicGrid.RetainedBytes + StaticGrid.RetainedBytes +
					DynamicTree.RetainedBytes,
			};
		}

		// Sums all tracked physics allocation categories.
		PhysicsMemoryBytes Total() const {
			const PhysicsMemoryBytes broadphase = Broadphase();
			return {
				broadphase.LiveBytes + Solver.LiveBytes + Persistent.LiveBytes,
				broadphase.RetainedBytes + Solver.RetainedBytes + Persistent.RetainedBytes,
			};
		}
	};

	// How long one body has been still, and whether it has been put to sleep.
	//
	// Kept per world rather than per row, because the alternative is the field
	// `scene::RigidBody` used to carry - the same state in two places, and only
	// readable by visiting the row it was meant to let the query skip. See
	// `AGENTS.md` in this directory for the whole of that decision.
	//
	// @since v0.4
	struct RestingBody {
		// Which entity this is.
		ecs::Entity Owner;

		// How long its velocity has stayed under the sleep thresholds, in
		// seconds. Reset to zero by any motion above them.
		float RestingSeconds = 0.0f;

		// Whether it is asleep, which is also whether `Publish` has taken its
		// `scene::Motion` away.
		bool Asleep = false;

		// Which of the solver's sleeping sets it wakes with, or zero for one that
		// wakes alone.
		uint32_t Island = 0;

		// Its linear velocity at the end of the last solve that named it, and
		// how much of it that solve's constraints made. They choose where the
		// next solve starts, see `SOLVER_STEADY_FRACTION`.
		//@{
		core::Vector3 LastLinear{};
		core::Vector3 LastChange{};
		//@}

		// Orders by entity, so the list is a sorted array and carrying it from
		// one tick to the next is a merge rather than a map lookup.
		//
		// @param other The row to compare.
		// @return `true` when this row sorts first.
		constexpr bool operator<(const RestingBody &other) const {
			return Owner.Id < other.Owner.Id;
		}
	};

	// The per-world index, pair list and contact buffers.
	//
	// Constructed once per world by `PreparePhysicsWorld` and written only by
	// this module's systems. Everything a caller may read is a `const` accessor;
	// the storage is private because its layout is the pipeline's business and
	// publishing it would make the layout an API.
	//
	// @since v0.4
	class PhysicsWorld {
	  public:
		// Constructs the buffers empty, with the static index marked stale so
		// that the first `SyncBroadphase` builds it.
		//
		// @param cellSize Grid cell edge in metres. Passed straight to
		//                 `spatial::HashGrid`, which refuses a value at or below
		//                 zero in favour of its own default.
		explicit PhysicsWorld(float cellSize = spatial::HashGrid::DEFAULT_CELL_SIZE);

		// Cell edge length of the dynamic index, in metres.
		//
		// **The two indexes may differ, and since v0.12 they usually do.** A
		// scene's static geometry is walls and floors and its dynamic set is
		// crates and characters; one spacing chosen for the union of them is
		// chosen for neither. This reports the dynamic one because that is the
		// index rebuilt every tick and therefore the one a profile is asking
		// about.
		//
		// @return The cell size in metres.
		float CellSize() const {
			return DynamicIndex.CellSize();
		}

		// Whether the grids size themselves from what they hold.
		//
		// **True unless the caller named a size**, which is the whole of the
		// rule: `PreparePhysicsWorld` with no cell size means "measure it" and
		// with one means "the author decided". A world that overrode a chosen
		// size every tick would make the parameter a suggestion, and a parameter
		// that is silently ignored is worse than one that is not there.
		//
		// @return `true` when `SyncBroadphase` calls `spatial::SuggestCellSize`.
		// @since v0.12
		bool CellSizeMeasured() const {
			return MeasureCells;
		}

		// The candidate pairs the last `BroadPhase` produced, sorted.
		//
		// Sorted by `(min id, max id)` and free of duplicates. Valid until the
		// next `BroadPhase`.
		//
		// @return The pairs, in solver visit order.
		std::span<const CandidatePair> Pairs() const {
			return PairList;
		}

		// The contact manifolds for this tick.
		//
		// Written by `NarrowPhase` and in the same order as `Pairs`, so a
		// consumer walking both walks them together. Valid until the next
		// `NarrowPhase`.
		//
		// **Empty now means nothing touched.** It did not always: before the
		// narrow phase existed it meant nobody had looked, and this accessor
		// carried a warning saying so. The warning is gone because the gap is.
		//
		// @return The manifolds, in solver visit order.
		std::span<const ContactManifold> Manifolds() const {
			return ManifoldList;
		}

		// The contact transitions for this tick.
		//
		// Written by `Publish` - one entry per pair that started touching,
		// kept touching, or stopped. In the same `(min id, max id)` order the
		// pairs are in, so two runs of a scene deliver them identically. A pair
		// of which neither part moves has no entry, or a settled world would
		// list itself every tick.
		//
		// @return The events for this tick.
		std::span<const ContactEvent> Events() const {
			return EventList;
		}

		// This world tick's contact news, oldest first: every step's, in pair
		// order within a step. Filtered by `scene::ContactReporting` and bounded
		// by `MAXIMUM_CONTACT_REPORTS`.
		std::span<const ContactReport> Reports() const {
			return ReportStream.Reports;
		}

		// The sequence number of the first of `Reports`. They are consecutive.
		uint64_t FirstReport() const {
			return ReportStream.First;
		}

		// How many reports did not fit their tick, over the world's life.
		uint64_t DroppedReports() const {
			return ReportStream.Dropped;
		}

		// The bodies the solver gathered this tick.
		//
		// Only the ones a manifold names: a body nothing touches has no
		// constraint to solve and no velocity to write back. Sorted by entity
		// id.
		//
		// @return The solver's compact body array, valid until the next
		//         `Solve`.
		std::span<const SolverBody> Bodies() const {
			return BodyList;
		}

		// The accumulated contact impulses from the most recent completed solve.
		//
		// The cache is retained for warm starting, so this is the solver's last
		// answer rather than an authored force. It includes speculative rows only
		// as zero contact impulses with their captured closing speed. Manifolds
		// skipped because neither body can move do not appear. It is valid until
		// the next solve and is empty when no contact solve has completed.
		//
		// @return Contact impulses sorted by body pair and feature.
		std::span<const ContactImpulse> Impulses() const {
			return ImpulseCache;
		}

		// Logical storage owned by this world's physics pipeline.
		//
		// Standard containers do not expose allocation overhead, so heap profiling
		// remains the source for that.
		// @since v0.22
		PhysicsMemoryStats MemoryStats() const;

		// Gives back the memory a busier time needed. Called after every step: when
		// the bodies and contacts of the last few seconds are under half of what
		// the buffers grew for, each one is cut to what it holds. No answer of a
		// step or a query depends on it.
		void ReleaseSpare();

		// Whether a body is asleep, and therefore out of the dynamic set. Parts
		// welded together sleep and wake as one, so any of them answers for all.
		//
		// **The one reader of the sleeping state**, and the reason it is a
		// query rather than a field on `scene::RigidBody`: the state belongs to
		// the solver, and a debug view asking about one body should not make
		// every physics query load a byte it never reads.
		//
		// @param entity The body to ask about.
		// @return `true` when the solver has put it to sleep.
		bool Sleeping(ecs::Entity entity) const;

		// How many bodies are asleep.
		//
		// @return The count, which a settling scene drives up and a disturbance
		//         drives down.
		size_t SleepingBodies() const;

		// The awake bodies that have begun to rest, by entity id, and the bodies
		// asleep with the set each wakes with, in no order and with gaps whose
		// owner is null. For debug views.
		//@{
		std::span<const RestingBody> RestingBodies() const {
			return RestingList;
		}
		std::span<const RestingBody> Sleepers() const;
		//@}

		// How many pairs touch and have no event, because neither part moves.
		size_t RestingPairs() const;

		// Those pairs, in pair order, for a capture that lists everything that
		// touches. It walks all of them.
		std::vector<CandidatePair> PairsAtRest() const;

		// Whether two parts are such a pair.
		bool RestsAgainst(ecs::Entity a, ecs::Entity b) const;

		// Takes a body out of the resting set, so the next tick simulates it.
		//
		// **The verb that was missing, and a character controller is what
		// noticed.** Everything that woke a body until now was a *contact* - the
		// solver's wake pass gives a sleeping body back to the dynamic set when
		// an awake neighbour touches it. That is the whole of the mechanism, and
		// it cannot express "this body has been told to move": a character
		// standing still settles, loses its `scene::Motion` to the archetype
		// move in `Publish`, and from then on has no velocity for anything to
		// write into. It stands there for ever with a perfectly good move
		// direction on it.
		//
		// **It clears the whole resting record rather than only the flag**, so
		// the body starts accumulating rest again from zero. Clearing the flag
		// alone would leave the timer at its threshold, and the body would sleep
		// again on the very next tick it was not being pushed - which is a
		// character that walks in single frames.
		//
		// Costs a binary search and is a no-op for a body that was already
		// awake, so calling it every tick for every character is fine.
		//
		// @param entity The body to wake.
		// @return `true` when it was asleep and is not any more.
		bool Wake(ecs::Entity entity);

		// Marks a body asleep without waiting for the settling heuristic. Portal
		// admission uses this to preserve an already-resting body's state across
		// its local entity replacement.
		//
		// @param entity The body to put into the resting set.
		// @return `true` when the body was awake before this call.
		bool Sleep(ecs::Entity entity);

		// Records that the static geometry changed and its index must be rebuilt.
		//
		// `SyncBroadphase` detects the ordinary cases itself - a static collider
		// created, destroyed, or written through `Store::Set`. This is for the
		// case it cannot see: a transform written through a raw column pointer
		// in the batch path, which advances no per-row stamp. Calling it when
		// nothing moved costs one rebuild and is always safe; not calling it
		// when something did means a collider that collides where it used to be.
		void MarkStaticDirty() {
			StaticStale = true;
		}

		// Whether the static index will be rebuilt on the next `SyncBroadphase`.
		//
		// @return `true` when the static set is known to be out of date.
		bool StaticDirty() const {
			return StaticStale || !Reshaped.empty();
		}

		// The store version observed by the last broadphase sync. A read query
		// uses this to refuse stale index data instead of reporting free space.
		uint64_t BroadphaseChangeVersion() const {
			return StaticChangeVersion;
		}

		// Whether two parts belong to the same active rigid assembly.
		bool RigidlyConnected(ecs::Entity first, ecs::Entity second) const;

		// The root of an active rigid assembly, or a null entity when the body is
		// not in an active joint graph.
		//
		// @param entity Body to inspect.
		// @return Active assembly root, or `ecs::NULL_ENTITY` when none exists.
		ecs::Entity RigidAssemblyRoot(ecs::Entity entity) const;

		// How many colliders the dynamic index held after the last sync.
		//
		// @return The dynamic collider count.
		size_t DynamicColliders() const {
			return DynamicRecords.size();
		}

		// How many static colliders there were after the last sync.
		//
		// @return The static collider count.
		size_t StaticColliders() const {
			return StaticRecords.size() - VacantStatics.size();
		}

		// How many times the dynamic index has been rebuilt.
		//
		// Once per tick with anything moving in the world, which is what makes
		// the static counter beside it worth reading.
		//
		// @return A counter that only increases.
		uint64_t DynamicRebuilds() const {
			return DynamicRebuildCount;
		}

		// How many times the static index has been rebuilt.
		//
		// **The number the second-grid design exists to keep small.** A world
		// whose static rebuild count climbs with its tick count has static
		// geometry being re-measured every tick, which is the cost the second
		// grid removes - and it is what the
		// suite for this module asserts against.
		//
		// @return A counter that only increases.
		uint64_t StaticRebuilds() const {
			return StaticRebuildCount;
		}

		// How many syncs edited static colliders one at a time.
		//
		// @return A counter that only increases.
		uint64_t StaticPatches() const {
			return StaticPatchCount;
		}

		// How many static colliders came or moved since the static grid was last
		// built, and are found through a tree of their own.
		size_t LooseColliders() const {
			return LooseStatics.ProxyCount();
		}

		// What the last solve was made of, and where its time went.
		const SolverCounters &Counters() const {
			return SolveCounters;
		}

		// How many bodies have been stopped at a surface they would otherwise
		// have passed through.
		//
		// **The number that says whether continuous collision is doing anything
		// in a given scene**, and the one to read when a world is suspiciously
		// slow: a sweep is a distance query per candidate per fast body, so a
		// scene where this climbs every tick is a scene whose bodies are moving
		// further than their own thickness every tick.
		//
		// @return A counter that only increases.
		uint64_t SweptBodies() const {
			return SweptBodyCount;
		}

		// How many impacts were solved inside a step since the world was built,
		// for bodies whose `CollisionDetection` is `Continuous`.
		//
		// @return A counter that only increases.
		// @since v0.27
		uint64_t ImpactSegments() const {
			return SegmentCount;
		}

		// How many times such a body still had way to go and was held where it
		// was: its segments were spent, or it left the space it was searched in.
		//
		// @return A counter that only increases.
		// @since v0.27
		uint64_t ImpactClamps() const {
			return SegmentClampCount;
		}

		// How many times such a body was stopped by the sweep instead: it has a
		// joint, its pair has no impact search, or the search ran out of
		// advances.
		//
		// @return A counter that only increases.
		// @since v0.27
		uint64_t ImpactFallbacks() const {
			return SegmentFallbackCount;
		}

		// The pairs the last step solved inside the step, in pair order.
		// @since v0.27
		std::span<const SweptContact> SweptContacts() const {
			return ContinuousContacts;
		}

		// Where the bodies the continuous step stopped or turned in one tick were,
		// by body and then in order.
		//
		// @param tick `Store::Time().Tick` of the tick asked about.
		// @return The turns, or nothing when the last step was another tick's.
		// @since v0.27
		std::span<const PathTurn> PathTurns(uint64_t tick) const {
			return tick == TurnTick ? std::span<const PathTurn>(Turns) : std::span<const PathTurn>();
		}

	  private:
		// Prefix offsets give each narrow-phase batch four disjoint output ranges.
		struct ContactBatchOffsets {
			size_t Touching = 0;
			size_t Speculative = 0;
			size_t Persistent = 0;
			size_t Candidate = 0;
		};

		// The two indexes and their parallel records.
		//
		// `Proxy::Id` in these grids is the **index into the matching record
		// arrays**, not an `ecs::Entity`. That is what makes resolving a
		// candidate's masks an array subscript rather than a store lookup; the
		// entity is on the record. A caller reaching one of these grids and
		// reading `Proxy::Id` as an entity gets a number that is plausible and
		// wrong, which is why neither grid is reachable from outside.
		spatial::HashGrid DynamicIndex;
		spatial::DynamicBvh DynamicTree;
		spatial::HashGrid StaticIndex;
		spatial::HashGrid ContinuousIndex;

		// The static colliders that came or moved since `StaticIndex` was built,
		// in a tree that takes one at a time. `StaticPlaces` says for each slot
		// where it is indexed: in the grid, nowhere because it is vacant, or at a
		// leaf of this tree. The grid's entry for a slot that is not in the grid is
		// old, and `QueryStatic` drops it. See `src/StaticColliders.hpp`.
		spatial::ProxyTree LooseStatics;
		std::vector<uint32_t> StaticPlaces;
		std::vector<uint32_t> VacantStatics;
		// How many of the root's colliders were a viewer's own at the last sync.
		size_t StaticLocals = 0;
		bool DynamicTreeActive = false;
		size_t DynamicTreeSettledFrames = 0;

		// The pair walk needs each moving collider's tight and speculative boxes
		// after the grid has consumed its proxy. The index remains tight, while
		// `SpeculativeBounds` adds only the contact skin used by its queries.
		std::vector<core::AABB> DynamicBounds;
		std::vector<core::AABB> SpeculativeBounds;
		std::vector<core::AABB> PreviousDynamicBounds;
		std::vector<ecs::Entity> PreviousDynamicOwners;
		std::vector<spatial::Proxy> DynamicProxies;
		std::vector<ColliderRecord> DynamicRecords;
		std::vector<ColliderRecord> StaticRecords;

		// The placed shape of every collider, parallel to the records.
		//
		// **Filled by `SyncBroadphase`, which is already holding the two
		// components it needs.** See `PlacedCollider`: this exists so the narrow
		// phase never touches the store, which is what lets it be dispatched.
		//
		// **Rebuilt on the same schedule as the index beside it**, so a stale
		// static index and a stale static shape go stale together. That is the
		// stronger of the two arrangements: the alternative was a stale index
		// and a *fresh* transform read per pair, which is two descriptions of
		// where a wall is disagreeing inside one step.
		std::vector<PlacedCollider> DynamicShapes;
		std::vector<PlacedCollider> StaticShapes;
		std::vector<spatial::Proxy> ContinuousProxies;
		std::vector<ColliderRecord> ContinuousRecords;
		std::vector<PlacedCollider> ContinuousShapes;
		std::vector<float> ContinuousFractions;
		// Per swept body, `StoppedBody::Normal`.
		std::vector<core::Vector3> ContinuousStopNormals;
		// Bodies the sweep stopped short this step, sorted. The solver reads
		// their pose as the point of impact rather than the end of the step.
		std::vector<StoppedBody> ContinuousStopped;
		// Bodies the continuous step moved itself, and the pairs it solved, both
		// sorted.
		std::vector<PlacedBody> ContinuousPlaced;
		std::vector<SweptContact> ContinuousContacts;
		// Every turn of the tick `TurnTick`, sorted by body.
		std::vector<PathTurn> Turns;
		uint64_t TurnTick = 0;
		std::vector<float> ContinuousThresholds;
		std::vector<float> ContinuousReaches;
		std::vector<float> ContinuousAngularLinearSpeeds;
		std::vector<ContinuousImpactEvent> ContinuousEvents;

		std::vector<CandidatePair> PairList;

		// Which proxy each pair came from, parallel to `PairList` and sorted
		// with it. See `CandidateSource`.
		std::vector<CandidateSource> PairSourceList;

		// Where the two are sorted together before being split. Cleared and
		// refilled, never freed, like every other list here.
		std::vector<SourcedPair> SourcedPairList;

		// The broad phase's retained radix-sort scratch. The pair order is a
		// solver invariant, so sorting cannot be skipped on a moving world; this
		// avoids making the required ordering pass also allocate every tick.
		std::vector<SourcedPair> SourcedPairSortScratch;

		// One retained output list per broad-phase batch, plus the batches whose
		// fixed candidate scratch overflowed and must be replayed on the caller.
		// Separate lists let workers append without a shared cursor; concatenating
		// them in batch order before the required sort makes scheduling invisible.
		std::vector<std::vector<SourcedPair>> SourcedPairBatches;
		std::vector<uint8_t> SourcedPairOverflow;
		std::vector<ContactManifold> ManifoldList;
		std::vector<ContactEvent> EventList;

		// One retained output list per fixed narrow-phase range. Workers append
		// only to their own list, then fixed prefix offsets compact the lists in input
		// range order. That keeps the manifold list a function of the pair list
		// without a shared cursor or a serial scan of every candidate pair.
		std::vector<std::vector<ContactManifold>> ManifoldBatches;
		std::vector<ContactBatchOffsets> ManifoldBatchOffsets;

		// Separated, approaching pairs for the solver only. They stay apart from
		// `ManifoldList` so game code never receives a touch before one occurs.
		std::vector<ContactManifold> SpeculativeManifolds;
		std::vector<std::vector<ContactManifold>> SpeculativeManifoldBatches;

		// Pair-sorted merge of real and speculative manifolds.
		std::vector<SolverManifoldIndex> SolverManifoldOrder;

		// Exact manifolds converted to local anchors and double-buffered between
		// ticks. Workers read `PersistentManifolds` and write only their own batch;
		// the owner compacts those batches in pair order into `PersistentNext`.
		std::vector<PersistentContactManifold> PersistentManifolds;
		std::vector<PersistentContactManifold> PersistentNext;
		std::vector<std::vector<PersistentContactManifold>> PersistentManifoldBatches;
		std::vector<PersistentContactCandidate> PersistentCandidates;
		std::vector<PersistentContactCandidate> PersistentCandidateNext;
		std::vector<std::vector<PersistentContactCandidate>> PersistentCandidateBatches;
		std::vector<PersistentContactBatchStats> PersistentManifoldBatchStats;

		// What the solver works on, refilled every step from the manifolds.
		std::vector<SolverBody> BodyList;
		// A retained membership list for Solve's dense BasePart load pass.
		std::vector<uint8_t> SolverBodyLoaded;
		RigidSolverStorage Solver;
		SolverCounters SolveCounters;

		// The scratch the solver's gather sorts, and where it puts the body
		// indices it resolves per manifold.
		//
		// **Entity ids rather than bodies**, because the gather's sort is over
		// two entries per manifold and a `SolverBody` is fifteen times the size
		// of the id the sort is keyed on. Sorting the bodies moved megabytes to
		// order kilobytes of information.
		//
		// Cleared and refilled, never freed, like every other list here.
		std::vector<ecs::Entity> BodyOwners;

		// Stable radix passes order the owners before their compact bodies exist.
		// Keeping this beside the source avoids an allocation on a steady tick.
		std::vector<ecs::Entity> BodyOwnerSortScratch;
		std::vector<std::pair<uint32_t, uint32_t>> ManifoldBodies;

		// The impulses, double-buffered: `ImpulseCache` is what this tick's
		// warm start reads and `ImpulseNext` is what it writes for the tick
		// after. Two buffers rather than one, because a tick both reads last
		// tick's answer and records this one, and a single array would have to
		// be searched while it was being rewritten.
		std::vector<ContactImpulse> ImpulseCache;
		std::vector<ContactImpulse> ImpulseNext;

		// The body whose rest speaks for `entity`: its assembly's root, or itself.
		ecs::Entity RestingOwner(ecs::Entity entity) const;

		// Which awake bodies have been still, and for how long, sorted by owner.
		// One that stopped touching anything leaves, because a body in mid-air is
		// not resting. One that falls asleep goes to `SleepGroups`, where no step
		// visits it.
		std::vector<RestingBody> RestingList;
		std::vector<RestingBody> RestingNext;

		// Rigid-link state and scratch, all retained so a steady assembly stops
		// allocating. Weld poses outlive a tick; edges and nodes are rebuilt.
		std::vector<WeldPose> WeldPoses;
		std::vector<WeldPose> WeldPosesNext;
		std::vector<RigidEdge> RigidEdges;
		std::vector<RigidNode> RigidNodes;

		// The pairs that were touching last tick and of which a part moves,
		// sorted, so `Publish` can say which began, which persisted and which
		// ended without holding a set.
		std::vector<CandidatePair> TouchingLast;
		std::vector<CandidatePair> TouchingNow;
		ContactReportState ReportStream;

		// What this step's contacts are made of.
		ContactSurfaceState Surfaces;

		// This step's copy of the store's `PairExclusions`, sorted.
		std::vector<PairExclusion> Exclusions;

		// The parts joined by a constraint with `DisableCollisions`, sorted.
		std::vector<PairExclusion> JointedPairs;

		// Colliders with no `Motion` whose pose, shape or filter was written
		// since the last step, sorted. `Publish` wakes the sleepers among them
		// and the ones resting on them.
		std::vector<ecs::Entity> Disturbed;

		// The sleepers woken since the static index was last looked at.
		std::vector<ecs::Entity> Woken;

		// Colliders whose geometry was fitted anew since then. The index still
		// points at what they had.
		std::vector<ecs::Entity> Reshaped;

		// How many colliders are somebody's own and stay out of the shared world,
		// and what the walk that counted them was charged, for as long as `Key`
		// repeats. Smooth ground makes hundreds of such roots.
		struct LocalColliderCounts {
			std::array<uint64_t, 5> Key{};
			size_t Total = 0;
			size_t Dynamic = 0;
			uint64_t Work = 0;
		};
		LocalColliderCounts LocalColliders;

		// Set when the static set or the exclusions changed, so `Publish` asks
		// again whether each pair with a sleeper may still touch. Pairs at rest
		// are asked by name; see `RestingTouches`.
		bool RecheckTouching = false;

		// Where an overlap query writes its candidate ids. One buffer reused by
		// every query in a tick, grown to the largest answer any of them needed.
		std::vector<uint64_t> CandidateBuffer;

		bool StaticStale = true;

		// Each static collider's slot in the static records, by entity id.
		core::IdMap StaticSlots;

		// Whether the grids size themselves. See `CellSizeMeasured`.
		//
		// **Snapshotted with the cell size**, because it decides what the
		// restored size means: a measured world re-derives one on its first sync
		// and a configured world keeps the author's.
		bool MeasureCells = true;

		// `Store::ChangeVersion()` as of the last time the static set was
		// examined. The counter only moves for a write through `Set` to an
		// observed component, so an unchanged one means nothing authored has
		// happened and the changed-row walk can be skipped entirely - which is
		// what keeps the static index from being rebuilt every tick in a store
		// whose dirty bits nobody clears.
		uint64_t StaticChangeVersion = 0;
		// The writes of `PhysicsProperties` and `Surface` seen by the last static sync.
		uint64_t StaticSurfaceVersion = 0;

		uint64_t DynamicRebuildCount = 0;
		uint64_t StaticRebuildCount = 0;
		uint64_t StaticPatchCount = 0;

		// How many bodies the continuous step has clamped short of a surface.
		uint64_t SweptBodyCount = 0;

		uint64_t SegmentCount = 0;
		uint64_t SegmentClampCount = 0;
		uint64_t SegmentFallbackCount = 0;

		// The systems, the suites and the benchmarks all read the arrays above,
		// and not one of them is another module. Publishing the storage to reach
		// it would turn the layout into an API somebody outside could depend on;
		// this keeps it inside `src/`, which is what the private include
		// directory is for. `spatial::HashGrid` does the same with
		// `GridInternals` and for the same reason.
		friend struct PipelineInternals;

		// Calls `visit` with every buffer of this world and which total of
		// `PhysicsMemoryStats` it belongs to.
		template <class World, class Visit> static void EachBuffer(World &world, Visit &&visit);
	};

	// The physics world of one physics root (`scene::PhysicsRoot`).
	//
	// Workspace's world is the `PhysicsWorld` resource; each ViewportFrame
	// whose `PhysicsEnabled` is true has one of its own, created fresh when the
	// frame becomes a root and dropped when it stops being one.
	//
	// @param store The world.
	// @param root  Workspace, a physics-enabled ViewportFrame, or
	//              `ecs::NULL_ENTITY` for Workspace's world.
	// @return The world, or `nullptr` for an unprepared store or an instance
	//         that is not a physics root.
	// @since v0.26
	const PhysicsWorld *PhysicsWorldOfRoot(const ecs::Store &store, ecs::Entity root);

	// Whether `PreparePhysicsWorld` was called. Never logs, where asking for the
	// world of a store that has none is reported as a mistake.
	bool HasPhysicsWorld(const ecs::Store &store);
}
