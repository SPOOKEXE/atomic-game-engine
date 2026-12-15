#pragma once

// Reaching `PhysicsWorld`'s storage. Private to this module.
//
// The two indexes, the proxy and record arrays and the pair list are written by
// the systems in this directory and read by the suites and benchmarks beside
// them - and not one of those is another module. A set of public setters would
// turn the layout into an API somebody outside could depend on, so this is a
// friend instead. `spatial/src/GridInternals.hpp` does the same for the same
// reason, and the symmetry is deliberate.

#include <engine/ecs/Entity.hpp>
#include <engine/physics/Contacts.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/spatial/HashGrid.hpp>
#include <engine/spatial/Query.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::physics {

	// Reaches the resource's storage, and nothing else.
	struct PipelineInternals {
		using ContactBatchOffsets = PhysicsWorld::ContactBatchOffsets;

		static std::vector<ContactBatchOffsets> &ManifoldBatchOffsets(PhysicsWorld &world) {
			return world.ManifoldBatchOffsets;
		}

		// The index over colliders that can move, rebuilt every tick.
		static spatial::HashGrid &DynamicIndex(PhysicsWorld &world) {
			return world.DynamicIndex;
		}

		static spatial::DynamicBvh &DynamicTree(PhysicsWorld &world) {
			return world.DynamicTree;
		}

		static const spatial::DynamicBvh &DynamicTree(const PhysicsWorld &world) {
			return world.DynamicTree;
		}

		static bool &DynamicTreeActive(PhysicsWorld &world) {
			return world.DynamicTreeActive;
		}

		static bool DynamicTreeActive(const PhysicsWorld &world) {
			return world.DynamicTreeActive;
		}

		static size_t &DynamicTreeSettledFrames(PhysicsWorld &world) {
			return world.DynamicTreeSettledFrames;
		}

		// The index over colliders that cannot, rebuilt when the set changes.
		static spatial::HashGrid &StaticIndex(PhysicsWorld &world) {
			return world.StaticIndex;
		}

		// The same four, for a reader. The collider queries take a `const
		// Store &` because several workers may run one each at the same time,
		// and a mutable accessor would be the one line that quietly ended that.
		static const spatial::HashGrid &DynamicIndex(const PhysicsWorld &world) {
			return world.DynamicIndex;
		}

		static const spatial::HashGrid &StaticIndex(const PhysicsWorld &world) {
			return world.StaticIndex;
		}

		static spatial::HashGrid &ContinuousIndex(PhysicsWorld &world) {
			return world.ContinuousIndex;
		}

		static const std::vector<ColliderRecord> &DynamicRecords(const PhysicsWorld &world) {
			return world.DynamicRecords;
		}

		static const std::vector<ColliderRecord> &StaticRecords(const PhysicsWorld &world) {
			return world.StaticRecords;
		}

		// The dynamic bounds, parallel to `DynamicRecords` by index. The grid
		// owns its proxy rows, so this keeps only the data the pair walk needs.
		static std::vector<core::AABB> &DynamicBounds(PhysicsWorld &world) {
			return world.DynamicBounds;
		}

		static std::vector<core::AABB> &SpeculativeBounds(PhysicsWorld &world) {
			return world.SpeculativeBounds;
		}

		static std::vector<core::AABB> &PreviousDynamicBounds(PhysicsWorld &world) {
			return world.PreviousDynamicBounds;
		}

		static std::vector<ecs::Entity> &PreviousDynamicOwners(PhysicsWorld &world) {
			return world.PreviousDynamicOwners;
		}

		static std::vector<spatial::Proxy> &DynamicProxies(PhysicsWorld &world) {
			return world.DynamicProxies;
		}

		// What the broad phase knows about each dynamic collider.
		static std::vector<ColliderRecord> &DynamicRecords(PhysicsWorld &world) {
			return world.DynamicRecords;
		}

		// What the broad phase knows about each static collider.
		static std::vector<ColliderRecord> &StaticRecords(PhysicsWorld &world) {
			return world.StaticRecords;
		}

		// The pair list, cleared and refilled by `BroadPhase`.
		static std::vector<CandidatePair> &Pairs(PhysicsWorld &world) {
			return world.PairList;
		}

		// Which proxy each pair came from, parallel to the pair list.
		static std::vector<CandidateSource> &PairSources(PhysicsWorld &world) {
			return world.PairSourceList;
		}

		// Where the broad phase sorts the two together before splitting them.
		static std::vector<SourcedPair> &SourcedPairs(PhysicsWorld &world) {
			return world.SourcedPairList;
		}

		// The second array used while ordering pairs by their entity ids.
		static std::vector<SourcedPair> &SourcedPairSortScratch(PhysicsWorld &world) {
			return world.SourcedPairSortScratch;
		}

		// Per-batch pair output and the batches that need a full-size retry.
		static std::vector<std::vector<SourcedPair>> &SourcedPairBatches(PhysicsWorld &world) {
			return world.SourcedPairBatches;
		}

		static std::vector<uint8_t> &SourcedPairOverflow(PhysicsWorld &world) {
			return world.SourcedPairOverflow;
		}

		// The placed shape of every collider, parallel to the records.
		//@{
		static std::vector<PlacedCollider> &DynamicShapes(PhysicsWorld &world) {
			return world.DynamicShapes;
		}

		static std::vector<PlacedCollider> &StaticShapes(PhysicsWorld &world) {
			return world.StaticShapes;
		}

		static const std::vector<PlacedCollider> &StaticShapes(const PhysicsWorld &world) {
			return world.StaticShapes;
		}

		static std::vector<spatial::Proxy> &ContinuousProxies(PhysicsWorld &world) {
			return world.ContinuousProxies;
		}

		static std::vector<ColliderRecord> &ContinuousRecords(PhysicsWorld &world) {
			return world.ContinuousRecords;
		}

		static std::vector<PlacedCollider> &ContinuousShapes(PhysicsWorld &world) {
			return world.ContinuousShapes;
		}

		static std::vector<float> &ContinuousFractions(PhysicsWorld &world) {
			return world.ContinuousFractions;
		}

		static std::vector<core::Vector3> &ContinuousStopNormals(PhysicsWorld &world) {
			return world.ContinuousStopNormals;
		}

		static std::vector<StoppedBody> &ContinuousStopped(PhysicsWorld &world) {
			return world.ContinuousStopped;
		}

		static std::vector<PlacedBody> &ContinuousPlaced(PhysicsWorld &world) {
			return world.ContinuousPlaced;
		}

		static std::vector<SweptContact> &ContinuousContacts(PhysicsWorld &world) {
			return world.ContinuousContacts;
		}

		static std::vector<PathTurn> &PathTurns(PhysicsWorld &world) {
			return world.Turns;
		}

		static uint64_t &PathTurnTick(PhysicsWorld &world) {
			return world.TurnTick;
		}

		static std::vector<float> &ContinuousThresholds(PhysicsWorld &world) {
			return world.ContinuousThresholds;
		}

		static std::vector<float> &ContinuousReaches(PhysicsWorld &world) {
			return world.ContinuousReaches;
		}

		static std::vector<float> &ContinuousAngularLinearSpeeds(PhysicsWorld &world) {
			return world.ContinuousAngularLinearSpeeds;
		}

		static std::vector<ContinuousImpactEvent> &ContinuousEvents(PhysicsWorld &world) {
			return world.ContinuousEvents;
		}

		//@}

		// The manifold list, cleared and refilled by `NarrowPhase`.
		static std::vector<ContactManifold> &Manifolds(PhysicsWorld &world) {
			return world.ManifoldList;
		}

		// One retained output list per fixed narrow-phase range.
		static std::vector<std::vector<ContactManifold>> &ManifoldBatches(PhysicsWorld &world) {
			return world.ManifoldBatches;
		}

		static std::vector<ContactManifold> &SpeculativeManifolds(PhysicsWorld &world) {
			return world.SpeculativeManifolds;
		}

		static std::vector<std::vector<ContactManifold>> &SpeculativeManifoldBatches(PhysicsWorld &world) {
			return world.SpeculativeManifoldBatches;
		}

		static std::vector<SolverManifoldIndex> &SolverManifoldOrder(PhysicsWorld &world) {
			return world.SolverManifoldOrder;
		}

		static std::vector<PersistentContactManifold> &PersistentManifolds(PhysicsWorld &world) {
			return world.PersistentManifolds;
		}

		static std::vector<PersistentContactManifold> &PersistentNext(PhysicsWorld &world) {
			return world.PersistentNext;
		}

		static std::vector<std::vector<PersistentContactManifold>> &
		PersistentManifoldBatches(PhysicsWorld &world) {
			return world.PersistentManifoldBatches;
		}

		static std::vector<PersistentContactCandidate> &PersistentCandidates(PhysicsWorld &world) {
			return world.PersistentCandidates;
		}

		static std::vector<PersistentContactCandidate> &PersistentCandidateNext(PhysicsWorld &world) {
			return world.PersistentCandidateNext;
		}

		static std::vector<std::vector<PersistentContactCandidate>> &
		PersistentCandidateBatches(PhysicsWorld &world) {
			return world.PersistentCandidateBatches;
		}

		static std::vector<PersistentContactBatchStats> &PersistentManifoldBatchStatsOf(PhysicsWorld &world) {
			return world.PersistentManifoldBatchStats;
		}

		// The event list, cleared by `NarrowPhase` and filled by `Publish`.
		static std::vector<ContactEvent> &Events(PhysicsWorld &world) {
			return world.EventList;
		}

		// The solver's compact body array, refilled by `Solve`.
		static std::vector<SolverBody> &Bodies(PhysicsWorld &world) {
			return world.BodyList;
		}

		// Which compact bodies the dense BasePart walk has already loaded.
		static std::vector<uint8_t> &BodyLoaded(PhysicsWorld &world) {
			return world.SolverBodyLoaded;
		}

		// The solver's private arrays, defined in `RigidSolverState.hpp`.
		static RigidSolverState &Solver(PhysicsWorld &world) {
			return *world.Solver;
		}

		static const RigidSolverState &Solver(const PhysicsWorld &world) {
			return *world.Solver;
		}

		static SolverCounters &Counters(PhysicsWorld &world) {
			return world.SolveCounters;
		}

		// The gather's sort buffer, and the body indices it resolves.
		static std::vector<ecs::Entity> &BodyOwners(PhysicsWorld &world) {
			return world.BodyOwners;
		}

		static std::vector<ecs::Entity> &BodyOwnerSortScratch(PhysicsWorld &world) {
			return world.BodyOwnerSortScratch;
		}

		// Lookup only. Iteration stays on `Bodies`, whose entity order is explicit.
		static std::unordered_map<uint64_t, size_t> &BodyIndexByOwner(PhysicsWorld &world) {
			return world.BodyIndexByOwner;
		}

		static std::vector<std::pair<uint32_t, uint32_t>> &ManifoldBodies(PhysicsWorld &world) {
			return world.ManifoldBodies;
		}

		// Last tick's accumulated impulses, which this tick warm-starts from.
		static std::vector<ContactImpulse> &ImpulseCache(PhysicsWorld &world) {
			return world.ImpulseCache;
		}

		// This tick's accumulated impulses, for the tick after it.
		static std::vector<ContactImpulse> &ImpulseNext(PhysicsWorld &world) {
			return world.ImpulseNext;
		}

		// How long each body has been still, carried across ticks.
		static std::vector<RestingBody> &Resting(PhysicsWorld &world) {
			return world.RestingList;
		}

		// Where the next tick's resting list is merged before the two swap.
		static std::vector<RestingBody> &RestingNext(PhysicsWorld &world) {
			return world.RestingNext;
		}

		static std::vector<WeldPose> &WeldPoses(PhysicsWorld &world) {
			return world.WeldPoses;
		}

		static std::vector<WeldPose> &WeldPosesNext(PhysicsWorld &world) {
			return world.WeldPosesNext;
		}

		static std::vector<RigidEdge> &RigidEdges(PhysicsWorld &world) {
			return world.RigidEdges;
		}

		static std::vector<RigidNode> &RigidNodes(PhysicsWorld &world) {
			return world.RigidNodes;
		}

		// The pairs that were touching at the end of the previous tick.
		static std::vector<CandidatePair> &TouchingLast(PhysicsWorld &world) {
			return world.TouchingLast;
		}

		// The pairs touching at the end of this one.
		static std::vector<CandidatePair> &TouchingNow(PhysicsWorld &world) {
			return world.TouchingNow;
		}

		// The report stream, and what it keeps beside `TouchingLast`.
		static ContactReportState &ReportState(PhysicsWorld &world) {
			return world.ReportStream;
		}

		// The compiled contact rules and this step's resolved surfaces.
		static ContactSurfaceState &SurfaceState(PhysicsWorld &world) {
			return world.Surfaces;
		}

		static const ContactSurfaceState &SurfaceState(const PhysicsWorld &world) {
			return world.Surfaces;
		}

		static std::vector<PairExclusion> &Exclusions(PhysicsWorld &world) {
			return world.Exclusions;
		}

		static const std::vector<PairExclusion> &Exclusions(const PhysicsWorld &world) {
			return world.Exclusions;
		}

		static std::vector<PairExclusion> &JointedPairs(PhysicsWorld &world) {
			return world.JointedPairs;
		}

		static const std::vector<PairExclusion> &JointedPairs(const PhysicsWorld &world) {
			return world.JointedPairs;
		}

		// Colliders at rest that were written since the last step.
		static std::vector<ecs::Entity> &Woken(PhysicsWorld &world) {
			return world.Woken;
		}

		static std::vector<ecs::Entity> &Disturbed(PhysicsWorld &world) {
			return world.Disturbed;
		}

		static bool &RecheckTouching(PhysicsWorld &world) {
			return world.RecheckTouching;
		}

		// The body whose rest speaks for a part; see `PhysicsWorld::RestingOwner`.
		static ecs::Entity RestingOwner(const PhysicsWorld &world, ecs::Entity part) {
			return world.RestingOwner(part);
		}

		// Scratch for an overlap query's answer, reused across every query in a
		// tick.
		static std::vector<uint64_t> &CandidateBuffer(PhysicsWorld &world) {
			return world.CandidateBuffer;
		}

		// Whether the static index is known to be out of date.
		static bool &StaticStale(PhysicsWorld &world) {
			return world.StaticStale;
		}

		// Static record positions by entity id; see `PhysicsWorld::StaticSlots`.
		static std::unordered_map<uint64_t, uint32_t> &StaticSlots(PhysicsWorld &world) {
			return world.StaticSlots;
		}

		static const std::unordered_map<uint64_t, uint32_t> &StaticSlots(const PhysicsWorld &world) {
			return world.StaticSlots;
		}

		// The kinematic grid and its bookkeeping; see `PhysicsWorld::KinematicIndex`.
		//@{
		static spatial::HashGrid &KinematicIndex(PhysicsWorld &world) {
			return world.KinematicIndex;
		}
		static const spatial::HashGrid &KinematicIndex(const PhysicsWorld &world) {
			return world.KinematicIndex;
		}
		static std::vector<uint8_t> &StaticMoving(PhysicsWorld &world) {
			return world.StaticMoving;
		}
		static const std::vector<uint8_t> &StaticMoving(const PhysicsWorld &world) {
			return world.StaticMoving;
		}
		static std::vector<spatial::Proxy> &KinematicProxies(PhysicsWorld &world) {
			return world.KinematicProxies;
		}
		static std::vector<uint32_t> &KinematicAt(PhysicsWorld &world) {
			return world.KinematicAt;
		}
		static std::vector<uint64_t> &StaticMovedAt(PhysicsWorld &world) {
			return world.StaticMovedAt;
		}
		static uint64_t &StaticSyncs(PhysicsWorld &world) {
			return world.StaticSyncs;
		}
		static uint64_t &KinematicRebuildCount(PhysicsWorld &world) {
			return world.KinematicRebuildCount;
		}
		//@}

		// How many times the static index was patched in place.
		static uint64_t &StaticPatchCount(PhysicsWorld &world) {
			return world.StaticPatchCount;
		}

		// The store change counter as of the last time the static set was
		// examined. Equal to `Store::ChangeVersion()` means nothing has been
		// written through `Set` since, so there is nothing to re-examine.
		static uint64_t &StaticChangeVersion(PhysicsWorld &world) {
			return world.StaticChangeVersion;
		}

		// How many times the dynamic index has been rebuilt.
		static uint64_t &DynamicRebuildCount(PhysicsWorld &world) {
			return world.DynamicRebuildCount;
		}

		// How many times the static index has been rebuilt.
		static uint64_t &StaticRebuildCount(PhysicsWorld &world) {
			return world.StaticRebuildCount;
		}

		// How many bodies the continuous step has clamped.
		static uint64_t &SweptBodyCount(PhysicsWorld &world) {
			return world.SweptBodyCount;
		}

		static uint64_t &SegmentCount(PhysicsWorld &world) {
			return world.SegmentCount;
		}

		static uint64_t &SegmentClampCount(PhysicsWorld &world) {
			return world.SegmentClampCount;
		}

		static uint64_t &SegmentFallbackCount(PhysicsWorld &world) {
			return world.SegmentFallbackCount;
		}

		// The cell size the world was constructed with, for a reader that has
		// to reconstruct the grids - a snapshot, above all.
		static float CellSize(const PhysicsWorld &world) {
			return world.DynamicIndex.CellSize();
		}
	};

	// Static colliders found by `query`, across the static grid and the
	// kinematic grid. `query(grid, found)` runs one spatial query into `found`.
	// Static-grid hits on slots that moved to the kinematic grid are dropped,
	// then the kinematic grid writes after what is left.
	template <class Query>
	spatial::QueryResult QueryStatic(const PhysicsWorld &world, std::span<uint64_t> found, Query &&query) {
		spatial::QueryResult result = query(PipelineInternals::StaticIndex(world), found);
		if (PipelineInternals::KinematicIndex(world).ProxyCount() == 0 || result.BudgetExhausted)
			return result;
		const std::vector<uint8_t> &moving = PipelineInternals::StaticMoving(world);
		size_t kept = 0;
		for (size_t at = 0; at < result.Written; at++)
			if (found[at] >= moving.size() || moving[found[at]] == 0) found[kept++] = found[at];
		const spatial::QueryResult more =
			query(PipelineInternals::KinematicIndex(world), found.subspan(kept));
		result.Written = kept + more.Written;
		result.Overflowed = result.Overflowed || more.Overflowed;
		result.BudgetExhausted = more.BudgetExhausted;
		return result;
	}

	// Whether a static-grid proxy stands for a slot that moved to the
	// kinematic grid, so a ray walk over the static grid skips it.
	inline bool StaleStatic(const PhysicsWorld &world, uint64_t slot) {
		const std::vector<uint8_t> &moving = PipelineInternals::StaticMoving(world);
		return slot < moving.size() && moving[slot] != 0;
	}
}
