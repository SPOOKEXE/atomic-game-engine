#pragma once

// Read-only records of the physics pipeline, one per stage that ran.
//
// These are records rather than callbacks. A callback would run arbitrary host
// code in the solver's tick and could retain or mutate world state. A stage
// instead copies a small summary into a bounded world resource when it ends, and
// consumers take value copies after the tick.
//
// A world records while `Store::Hooks` has `core::HookFamily::Physics`, which a
// host turns on with `Store::AskHooks` for the consumer that asked. Every physics
// root records: Workspace, and each ViewportFrame whose `PhysicsEnabled` is true.
// Stages called directly, outside the scheduled pipeline, record the same way.
//
// @tier L8 · shared

#include <engine/core/HookRing.hpp>
#include <engine/core/Name.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// Stable discovery names, in pipeline order. These strings, rather than the
	// enum values, identify records outside this process.
	//@{
	inline constexpr std::string_view PHYSICS_ASSEMBLIES_OBSERVATION = "physics.assemblies";
	inline constexpr std::string_view PHYSICS_POST_INTEGRATION_OBSERVATION = "physics.post-integration";
	inline constexpr std::string_view PHYSICS_CONTINUOUS_OBSERVATION = "physics.continuous";
	inline constexpr std::string_view PHYSICS_BROAD_PHASE_INDEX_OBSERVATION = "physics.broad-phase-index";
	inline constexpr std::string_view PHYSICS_BROAD_PHASE_OBSERVATION = "physics.broad-phase";
	inline constexpr std::string_view PHYSICS_PRE_SOLVE_OBSERVATION = "physics.pre-solve";
	inline constexpr std::string_view PHYSICS_COMPLETED_SOLVER_OBSERVATION = "physics.completed-solver";
	inline constexpr std::string_view PHYSICS_JOINTS_OBSERVATION = "physics.joints";
	inline constexpr std::string_view PHYSICS_PUBLISH_OBSERVATION = "physics.publish";
	inline constexpr std::string_view PHYSICS_CONTACT_EVENTS_OBSERVATION = "physics.contact-events";
	inline constexpr std::string_view PHYSICS_MEMORY_OBSERVATION = "physics.memory";
	inline constexpr std::string_view PHYSICS_QUERIES_OBSERVATION = "physics.queries";
	//@}

	// The point in the pipeline a record describes.
	enum class PhysicsObservationBoundary : uint8_t {
		// After the welded assemblies were found, before anything moved.
		Assemblies,
		// After `IntegrateMotion` moved the awake bodies.
		PostIntegration,
		// After `SweepFastBodies`.
		Continuous,
		// After `SyncBroadphase` updated the dynamic and static indexes.
		BroadPhaseIndex,
		// After `BroadPhase` wrote the candidate pairs.
		BroadPhase,
		// After `NarrowPhase`, before `Solve`.
		PreSolve,
		// After `Solve`, before `Publish` changes a row.
		CompletedSolver,
		// The joints the same solve held.
		Joints,
		// After `Publish` wrote the solver's answer back.
		Publish,
		// The touches `Publish` reported.
		ContactEvents,
		// What the root's storage holds after `Publish`.
		Memory,
		// The world's queries since the previous record, once per tick. Every root's
		// queries count together, under the Workspace root.
		Queries,
	};

	// How many boundaries there are.
	inline constexpr size_t PHYSICS_OBSERVATION_BOUNDARY_COUNT = 12;

	// Every measured number. The comment above a group names its boundary.
	enum class PhysicsField : uint8_t {
		// Assemblies: the welded wholes, the parts in them, and the roots whose
		// parts are not last step's.
		Assemblies,
		AssemblyParts,
		ChangedAssemblies,

		// PostIntegration
		MovingBodies,

		// Continuous. `SweptBodies` were stopped at an impact. `AdvanceFallbacks` are
		// impacts placed by the conservative step because the exact sweep did not
		// settle. `ImpactSegments` are the impacts of `Continuous` bodies,
		// `ImpactClamps` the bodies held at their last one because the step ran out
		// of segments, and `ImpactFallbacks` the pairs left to the plain sweep.
		SweptBodies,
		Resweeps,
		AdvanceFallbacks,
		DynamicCandidates,
		InitialEvents,
		ImpactSegments,
		ImpactClamps,
		ImpactFallbacks,

		// BroadPhaseIndex. `TreeActive` is 1 when the dynamic half is a tree and 0
		// when it is a grid. `EscapedLeaves` is measured only on a tree sync.
		DynamicProxies,
		StaticProxies,
		TreeActive,
		EscapedLeaves,
		RefittedLeaves,
		ReinsertedLeaves,
		TreeRebuilds,
		StaticRebuilds,
		StaticPatches,
		KinematicRebuilds,
		DynamicCellMillimetres,
		StaticCellMillimetres,

		// BroadPhase
		Pairs,

		// PreSolve
		CandidatePairs,
		Manifolds,
		ReusedManifolds,
		RebuiltManifolds,
		RejectedManifolds,
		CachedManifolds,
		PendingCandidates,
		SpeculativeManifolds,
		SpeculativeTested,
		SpeculativeWithinSkin,
		// Dropped by a contact rule: one way, or switched off.
		PassedManifolds,

		// CompletedSolver. The two times are nanoseconds: solving summed over every
		// worker, and the calling thread waiting for it.
		SolverBodies,
		SolverRows,
		Islands,
		LargestIslandBodies,
		SerialConstraints,
		Waves,
		SolverSleepingBodies,
		SleepingIslands,
		// Sleepers this solve found disturbed and woke before it ran.
		RousedBodies,
		// Manifolds that push, without triggers and immovable pairs.
		SolvedManifolds,
		WorkerNanoseconds,
		JoinNanoseconds,

		// Joints. `CountedJoints` and `InactiveJoints` cover the whole world, so only
		// the Workspace root has them. A working joint is driving its parts, and a
		// broken one was loaded past its limit this step.
		JointRows,
		CountedJoints,
		InactiveJoints,
		SolvedJoints,
		WorkingJoints,
		BrokenJoints,

		// Publish
		WrittenBodies,
		WokenBodies,
		SleptBodies,
		SleepingBodies,

		// ContactEvents. Reports are what `PhysicsWorld::Reports` gained, and the
		// dropped ones did not fit the tick.
		BeganContacts,
		PersistedContacts,
		EndedContacts,
		ContactReports,
		DroppedReports,

		// Memory
		BroadPhaseLiveBytes,
		BroadPhaseRetainedBytes,
		DynamicGridLiveBytes,
		DynamicGridRetainedBytes,
		StaticGridLiveBytes,
		StaticGridRetainedBytes,
		DynamicTreeLiveBytes,
		DynamicTreeRetainedBytes,
		SolverLiveBytes,
		SolverRetainedBytes,
		PersistentLiveBytes,
		PersistentRetainedBytes,
		TotalLiveBytes,
		TotalRetainedBytes,

		// Queries. `TestedColliders` are the candidates the indexes handed to the
		// exact shape test.
		Queries,
		QueryHits,
		TestedColliders,
	};

	// How many fields there are.
	inline constexpr size_t PHYSICS_FIELD_COUNT = 80;

	// One measured number as a reader outside this process sees it.
	struct PhysicsFieldInfo {
		// The field this row describes.
		PhysicsField Field;
		// The boundary whose records carry it.
		PhysicsObservationBoundary Boundary;
		// Its stable name in MCP replies, logs and benchmark output.
		std::string_view Name;
		// The gauge or counter that mirrors it into `core::Metrics`.
		std::string_view Metric;
		// Whether the mirror adds up over records instead of holding the last one.
		bool Counter = false;
	};

	// The complete discovery surface in pipeline order.
	std::span<const std::string_view> PhysicsObservationHooks();

	// The hook name of one boundary.
	std::string_view PhysicsHookOf(PhysicsObservationBoundary boundary);

	// Every field in enum order.
	std::span<const PhysicsFieldInfo> PhysicsFields();

	// The fields one boundary's records carry, in enum order.
	std::span<const PhysicsFieldInfo> PhysicsFieldsOf(PhysicsObservationBoundary boundary);

	// A completed copy from one boundary. Counts and times only: manifold, body and
	// ECS storage stay private to the physics world.
	struct PhysicsObservationRecord {
		// The most fields one boundary has.
		static constexpr size_t MAXIMUM_FIELDS = 14;

		// Pipeline boundary described by this record.
		PhysicsObservationBoundary Boundary = PhysicsObservationBoundary::PostIntegration;
		// Whether the world had a physics clock, which is what numbers steps.
		bool Stepped = false;
		// Which of `Values` were measured. `Value` reads it; zero is never "not
		// measured".
		uint16_t Available = 0;
		// Name of the observed world.
		core::Name World;
		// The physics root's instance id, or 0 for Workspace.
		uint64_t Root = 0;
		// This record's place in the world's log, counted from 1.
		uint64_t Sequence = 0;
		// World tick containing the boundary.
		uint64_t Tick = 0;
		// Physics step number, when `Stepped`.
		uint64_t PhysicsStep = 0;
		// Step ordinal within `Tick`, when `Stepped`.
		uint32_t StepInTick = 0;
		// Physics step duration in seconds.
		float StepSeconds = 0.0f;
		// How long the stage ran on the calling thread. Zero for `Joints`,
		// `ContactEvents`, `Memory` and `Queries`, which are parts of other work.
		uint64_t StageNanoseconds = 0;
		// Measured numbers, by place in `PhysicsFieldsOf(Boundary)`.
		std::array<uint64_t, MAXIMUM_FIELDS> Values = {};

		// Returns this boundary's stable hook name.
		std::string_view Hook() const {
			return PhysicsHookOf(Boundary);
		}

		// Returns a measured number, or nothing when this record does not have it.
		std::optional<uint64_t> Value(PhysicsField field) const;

		// Writes a measured number. A field of another boundary is ignored.
		void Set(PhysicsField field, uint64_t value);

		// Whether the boundary is a stage with a time of its own.
		bool Timed() const;
	};

	// Work of the world's queries since the last `physics.queries` record. Queries
	// take a const store and may run on several threads, so the counts are atomic.
	// A copy starts empty.
	struct PhysicsQueryTally {
		mutable std::atomic<uint64_t> Queries{0};
		mutable std::atomic<uint64_t> Hits{0};
		mutable std::atomic<uint64_t> Tested{0};

		PhysicsQueryTally() = default;
		PhysicsQueryTally(const PhysicsQueryTally &) {}
		PhysicsQueryTally &operator=(const PhysicsQueryTally &) {
			Queries = 0;
			Hits = 0;
			Tested = 0;
			return *this;
		}
	};

	// One world's completed records, without storage until the physics family
	// records there. See `ecs::Store::AskHooks`.
	struct PhysicsObservationLog {
		// The most records kept: about ten steps of a Workspace and two frames.
		static constexpr size_t CAPACITY = 384;

		core::HookRing<PhysicsObservationRecord, CAPACITY> Records;
		PhysicsQueryTally Tally;
		// How many records were ever appended.
		uint64_t Appended = 0;
		// The world's name, interned once.
		core::Name World;
	};

	// Returns completed records in production order as values. The caller owns
	// them and receives no access to physics state.
	std::vector<PhysicsObservationRecord> CopyPhysicsObservationRecords(const ecs::Store &store);

	// The newest record of one boundary and root, or nothing.
	//
	// @param store    The world.
	// @param boundary The boundary.
	// @param root     The physics root's instance id, or 0 for Workspace.
	std::optional<PhysicsObservationRecord>
	LastPhysicsObservation(const ecs::Store &store, PhysicsObservationBoundary boundary, uint64_t root = 0);

	// One number of the newest record of the boundary that carries it, or nothing
	// when that boundary has no record or did not measure it.
	std::optional<uint64_t> LastPhysicsValue(const ecs::Store &store, PhysicsField field, uint64_t root = 0);

	// Drops a world's records. What a benchmark calls before the run it measures.
	void ClearPhysicsObservations(ecs::Store &store);

	// Number of completed records overwritten because this world's fixed ring
	// was full. Counted until the world is prepared again or cleared.
	uint64_t OverwrittenPhysicsObservationRecords(const ecs::Store &store);
}
