#include "ObservationInternal.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "RootScope.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Contacts.hpp>
#include <engine/physics/Observation.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>

#include <algorithm>
#include <exception>

namespace engine::physics {

	namespace {
		constexpr std::string_view PHYSICS_OBSERVATION_LOG_COMPONENT = "physics.observation-log";

		using Boundary = PhysicsObservationBoundary;
		using Field = PhysicsField;

		constexpr std::array<std::string_view, PHYSICS_OBSERVATION_BOUNDARY_COUNT> OBSERVATION_HOOKS = {
			PHYSICS_ASSEMBLIES_OBSERVATION,
			PHYSICS_POST_INTEGRATION_OBSERVATION,
			PHYSICS_CONTINUOUS_OBSERVATION,
			PHYSICS_BROAD_PHASE_INDEX_OBSERVATION,
			PHYSICS_BROAD_PHASE_OBSERVATION,
			PHYSICS_PRE_SOLVE_OBSERVATION,
			PHYSICS_COMPLETED_SOLVER_OBSERVATION,
			PHYSICS_JOINTS_OBSERVATION,
			PHYSICS_PUBLISH_OBSERVATION,
			PHYSICS_CONTACT_EVENTS_OBSERVATION,
			PHYSICS_MEMORY_OBSERVATION,
			PHYSICS_QUERIES_OBSERVATION,
		};

		// Names and metrics of every field, in enum order.
		constexpr PhysicsFieldInfo FIELDS[] = {
			{Field::Assemblies, Boundary::Assemblies, "assemblies", "physics.welds.assemblies"},
			{Field::AssemblyParts, Boundary::Assemblies, "assembly_parts", "physics.welds.parts"},
			{Field::ChangedAssemblies,
			 Boundary::Assemblies,
			 "changed_assemblies",
			 "physics.welds.changed",
			 true},

			{Field::MovingBodies, Boundary::PostIntegration, "moving_bodies", "physics.integrate.bodies"},

			{Field::SweptBodies,
			 Boundary::Continuous,
			 "swept_bodies",
			 "physics.continuous.swept-bodies",
			 true},
			{Field::Resweeps, Boundary::Continuous, "resweeps", "physics.continuous.resweeps", true},
			{Field::AdvanceFallbacks,
			 Boundary::Continuous,
			 "advance_fallbacks",
			 "physics.continuous.advance-fallback",
			 true},
			{Field::DynamicCandidates,
			 Boundary::Continuous,
			 "dynamic_candidates",
			 "physics.continuous.dynamic-candidates",
			 true},
			{Field::InitialEvents,
			 Boundary::Continuous,
			 "initial_events",
			 "physics.continuous.initial-events",
			 true},
			{Field::ImpactSegments,
			 Boundary::Continuous,
			 "impact_segments",
			 "physics.continuous.impact-segments",
			 true},
			{Field::ImpactClamps,
			 Boundary::Continuous,
			 "impact_clamps",
			 "physics.continuous.impact-clamps",
			 true},
			{Field::ImpactFallbacks,
			 Boundary::Continuous,
			 "impact_fallbacks",
			 "physics.continuous.impact-fallbacks",
			 true},

			{Field::DynamicProxies, Boundary::BroadPhaseIndex, "dynamic_proxies", "physics.index.dynamic"},
			{Field::StaticProxies, Boundary::BroadPhaseIndex, "static_proxies", "physics.index.static"},
			{Field::TreeActive, Boundary::BroadPhaseIndex, "tree_active", "physics.dynamic_index.mode"},
			{Field::EscapedLeaves,
			 Boundary::BroadPhaseIndex,
			 "escaped_leaves",
			 "physics.dynamic_bvh.preflight_escaped"},
			{Field::RefittedLeaves,
			 Boundary::BroadPhaseIndex,
			 "refitted_leaves",
			 "physics.dynamic_bvh.refitted"},
			{Field::ReinsertedLeaves,
			 Boundary::BroadPhaseIndex,
			 "reinserted_leaves",
			 "physics.dynamic_bvh.reinserted"},
			{Field::TreeRebuilds,
			 Boundary::BroadPhaseIndex,
			 "tree_rebuilds",
			 "physics.dynamic_bvh.full_rebuilds"},
			{Field::StaticRebuilds,
			 Boundary::BroadPhaseIndex,
			 "static_rebuilds",
			 "physics.index.static-rebuilds",
			 true},
			{Field::StaticPatches,
			 Boundary::BroadPhaseIndex,
			 "static_patches",
			 "physics.index.static-patches",
			 true},
			{Field::KinematicRebuilds,
			 Boundary::BroadPhaseIndex,
			 "kinematic_rebuilds",
			 "physics.index.kinematic-rebuilds",
			 true},
			{Field::DynamicCellMillimetres,
			 Boundary::BroadPhaseIndex,
			 "dynamic_cell_millimetres",
			 "physics.index.dynamic-cell-millimetres"},
			{Field::StaticCellMillimetres,
			 Boundary::BroadPhaseIndex,
			 "static_cell_millimetres",
			 "physics.index.static-cell-millimetres"},

			{Field::Pairs, Boundary::BroadPhase, "pairs", "physics.broadphase.pairs"},

			{Field::CandidatePairs, Boundary::PreSolve, "candidate_pairs", "physics.narrowphase.pairs"},
			{Field::Manifolds, Boundary::PreSolve, "manifolds", "physics.narrowphase.manifolds"},
			{Field::ReusedManifolds,
			 Boundary::PreSolve,
			 "reused_manifolds",
			 "physics.narrowphase.pcm.reused"},
			{Field::RebuiltManifolds,
			 Boundary::PreSolve,
			 "rebuilt_manifolds",
			 "physics.narrowphase.pcm.rebuilt"},
			{Field::RejectedManifolds,
			 Boundary::PreSolve,
			 "rejected_manifolds",
			 "physics.narrowphase.pcm.rejected"},
			{Field::CachedManifolds,
			 Boundary::PreSolve,
			 "cached_manifolds",
			 "physics.narrowphase.pcm.cached"},
			{Field::PendingCandidates,
			 Boundary::PreSolve,
			 "pending_candidates",
			 "physics.narrowphase.pcm.pending"},
			{Field::SpeculativeManifolds,
			 Boundary::PreSolve,
			 "speculative_manifolds",
			 "physics.narrowphase.speculative.generated"},
			{Field::SpeculativeTested,
			 Boundary::PreSolve,
			 "speculative_tested",
			 "physics.narrowphase.speculative.tested"},
			{Field::SpeculativeWithinSkin,
			 Boundary::PreSolve,
			 "speculative_within_skin",
			 "physics.narrowphase.speculative.within-skin"},
			{Field::PassedManifolds,
			 Boundary::PreSolve,
			 "passed_manifolds",
			 "physics.narrowphase.passed",
			 true},

			{Field::SolverBodies, Boundary::CompletedSolver, "solver_bodies", "physics.solve.bodies"},
			{Field::SolverRows, Boundary::CompletedSolver, "solver_rows", "physics.solve.contact-rows"},
			{Field::Islands, Boundary::CompletedSolver, "islands", "physics.solve.islands"},
			{Field::LargestIslandBodies,
			 Boundary::CompletedSolver,
			 "largest_island_bodies",
			 "physics.solve.island-bodies.max"},
			{Field::SerialConstraints,
			 Boundary::CompletedSolver,
			 "serial_constraints",
			 "physics.solve.serial-constraints"},
			{Field::Waves, Boundary::CompletedSolver, "waves", "physics.solve.waves"},
			{Field::SolverSleepingBodies,
			 Boundary::CompletedSolver,
			 "sleeping_bodies",
			 "physics.solve.sleeping"},
			{Field::SleepingIslands,
			 Boundary::CompletedSolver,
			 "sleeping_islands",
			 "physics.solve.sleeping-islands"},
			{Field::RousedBodies, Boundary::CompletedSolver, "roused_bodies", "physics.solve.roused", true},
			{Field::SolvedManifolds,
			 Boundary::CompletedSolver,
			 "solved_manifolds",
			 "physics.solve.manifolds"},
			{Field::WorkerNanoseconds,
			 Boundary::CompletedSolver,
			 "worker_nanoseconds",
			 "physics.solve.worker-nanoseconds"},
			{Field::JoinNanoseconds,
			 Boundary::CompletedSolver,
			 "join_nanoseconds",
			 "physics.solve.join-nanoseconds"},

			{Field::JointRows, Boundary::Joints, "joint_rows", "physics.solve.joint-rows"},
			{Field::CountedJoints, Boundary::Joints, "joints", "physics.joints.counted"},
			{Field::InactiveJoints, Boundary::Joints, "inactive_joints", "physics.joints.inactive"},
			{Field::SolvedJoints, Boundary::Joints, "solved_joints", "physics.joints.solved"},
			{Field::WorkingJoints, Boundary::Joints, "working_joints", "physics.joints.working"},
			{Field::BrokenJoints, Boundary::Joints, "broken_joints", "physics.joints.broken", true},

			{Field::WrittenBodies, Boundary::Publish, "written_bodies", "physics.publish.written"},
			{Field::WokenBodies, Boundary::Publish, "woken_bodies", "physics.publish.woken", true},
			{Field::SleptBodies, Boundary::Publish, "slept_bodies", "physics.publish.slept", true},
			{Field::SleepingBodies, Boundary::Publish, "sleeping_bodies", "physics.publish.sleeping"},

			{Field::BeganContacts, Boundary::ContactEvents, "began", "physics.contacts.began", true},
			{Field::PersistedContacts, Boundary::ContactEvents, "persisted", "physics.contacts.persisted"},
			{Field::EndedContacts, Boundary::ContactEvents, "ended", "physics.contacts.ended", true},
			{Field::ContactReports, Boundary::ContactEvents, "reports", "physics.contact-reports.made", true},
			{Field::DroppedReports,
			 Boundary::ContactEvents,
			 "dropped_reports",
			 "physics.contact-reports.dropped",
			 true},

			{Field::BroadPhaseLiveBytes,
			 Boundary::Memory,
			 "broad_phase_live_bytes",
			 "physics.memory.broadphase.live-bytes"},
			{Field::BroadPhaseRetainedBytes,
			 Boundary::Memory,
			 "broad_phase_retained_bytes",
			 "physics.memory.broadphase.retained-bytes"},
			{Field::DynamicGridLiveBytes,
			 Boundary::Memory,
			 "dynamic_grid_live_bytes",
			 "physics.memory.dynamic-grid.live-bytes"},
			{Field::DynamicGridRetainedBytes,
			 Boundary::Memory,
			 "dynamic_grid_retained_bytes",
			 "physics.memory.dynamic-grid.retained-bytes"},
			{Field::StaticGridLiveBytes,
			 Boundary::Memory,
			 "static_grid_live_bytes",
			 "physics.memory.static-grid.live-bytes"},
			{Field::StaticGridRetainedBytes,
			 Boundary::Memory,
			 "static_grid_retained_bytes",
			 "physics.memory.static-grid.retained-bytes"},
			{Field::DynamicTreeLiveBytes,
			 Boundary::Memory,
			 "dynamic_tree_live_bytes",
			 "physics.memory.dynamic-tree.live-bytes"},
			{Field::DynamicTreeRetainedBytes,
			 Boundary::Memory,
			 "dynamic_tree_retained_bytes",
			 "physics.memory.dynamic-tree.retained-bytes"},
			{Field::SolverLiveBytes,
			 Boundary::Memory,
			 "solver_live_bytes",
			 "physics.memory.solver.live-bytes"},
			{Field::SolverRetainedBytes,
			 Boundary::Memory,
			 "solver_retained_bytes",
			 "physics.memory.solver.retained-bytes"},
			{Field::PersistentLiveBytes,
			 Boundary::Memory,
			 "persistent_live_bytes",
			 "physics.memory.persistent.live-bytes"},
			{Field::PersistentRetainedBytes,
			 Boundary::Memory,
			 "persistent_retained_bytes",
			 "physics.memory.persistent.retained-bytes"},
			{Field::TotalLiveBytes, Boundary::Memory, "total_live_bytes", "physics.memory.total.live-bytes"},
			{Field::TotalRetainedBytes,
			 Boundary::Memory,
			 "total_retained_bytes",
			 "physics.memory.total.retained-bytes"},

			{Field::Queries, Boundary::Queries, "queries", "physics.queries.count", true},
			{Field::QueryHits, Boundary::Queries, "hits", "physics.queries.hits", true},
			{Field::TestedColliders,
			 Boundary::Queries,
			 "tested_colliders",
			 "physics.queries.tested-colliders",
			 true},
		};

		// Where one boundary's fields start in `FIELDS`, and how many it has.
		struct FieldRange {
			size_t First = 0;
			size_t Count = 0;
		};

		constexpr std::array<FieldRange, PHYSICS_OBSERVATION_BOUNDARY_COUNT> FIELD_RANGES = [] {
			std::array<FieldRange, PHYSICS_OBSERVATION_BOUNDARY_COUNT> ranges{};
			for (size_t at = 0; at < std::size(FIELDS); at++) {
				FieldRange &range = ranges[static_cast<size_t>(FIELDS[at].Boundary)];
				if (range.Count++ == 0) range.First = at;
			}
			return ranges;
		}();

		// The rows are read by index, so each has to sit at its field's place and a
		// boundary's rows have to be together and fit one record.
		constexpr bool FieldsAreOrdered() {
			if (std::size(FIELDS) != PHYSICS_FIELD_COUNT) return false;
			for (size_t at = 0; at < std::size(FIELDS); at++) {
				if (static_cast<size_t>(FIELDS[at].Field) != at) return false;
				if (at > 0 && FIELDS[at].Boundary < FIELDS[at - 1].Boundary) return false;
			}
			for (const FieldRange &range : FIELD_RANGES)
				if (range.Count == 0 || range.Count > PhysicsObservationRecord::MAXIMUM_FIELDS) return false;
			return true;
		}
		static_assert(FieldsAreOrdered());

		const FieldRange &RangeOf(Boundary boundary) {
			return FIELD_RANGES[static_cast<size_t>(boundary)];
		}

		void ResetObservationLogs(core::ByteReader &, void *destination, size_t count) {
			auto *logs = static_cast<PhysicsObservationLog *>(destination);
			for (size_t index = 0; index < count; index++) {
				logs[index] = PhysicsObservationLog{};
			}
		}

		void WriteObservationLogs(core::ByteWriter &, const void *, size_t) {}

		PhysicsObservationRecord RecordOf(const ecs::Store &store, Boundary boundary, uint64_t root) {
			PhysicsObservationRecord record;
			record.Boundary = boundary;
			record.Root = root;
			record.Tick = store.Time().Tick;
			record.StepSeconds = PhysicsStepSeconds(store);
			if (const PhysicsClock *clock = PhysicsClockOf(store); clock != nullptr) {
				record.Stepped = true;
				record.PhysicsStep = clock->Steps;
				record.StepInTick = static_cast<uint32_t>(clock->StepInTick);
			}
			return record;
		}

		void Append(ecs::Store &store, PhysicsObservationRecord record) {
			auto *log = store.ResourceMutable<PhysicsObservationLog>();
			if (log == nullptr) return;
			if (log->World.Text() != store.Name()) log->World = core::Name(store.Name());
			record.World = log->World;
			record.Sequence = ++log->Appended;
			const FieldRange &range = RangeOf(record.Boundary);
			for (size_t slot = 0; slot < range.Count; slot++) {
				if ((record.Available >> slot & 1) == 0) continue;
				const PhysicsFieldInfo &field = FIELDS[range.First + slot];
				const auto value = static_cast<double>(record.Values[slot]);
				if (field.Counter)
					core::Metrics::Count(field.Metric, value);
				else
					core::Metrics::SetGauge(field.Metric, value);
			}
			if (record.Timed()) core::Metrics::CountTime(record.Hook(), record.StageNanoseconds);
			log->Records.Append(record);
		}

		uint64_t Millimetres(float metres) {
			return metres > 0.0f ? static_cast<uint64_t>(static_cast<double>(metres) * 1000.0 + 0.5) : 0;
		}

		uint64_t Nanoseconds(double seconds) {
			return seconds > 0.0 ? static_cast<uint64_t>(seconds * 1e9) : 0;
		}

		uint64_t CountMoving(ecs::Store &store, const PhysicsScope &scope) {
			if (scope.Primary)
				return Scoped(store.Query<const scene::Transform, const scene::Motion>(), scope).Count();
			uint64_t moving = 0;
			Scoped(store.Query<const scene::Transform, const scene::Motion>(), scope)
				.Each([&](ecs::Entity row, const scene::Transform &, const scene::Motion &) {
					moving += InScopeRow(store, row, scope) ? 1 : 0;
				});
			return moving;
		}

		// What `Publish` is about to do with the solver's bodies.
		// How many contact reports the world has made so far.
		uint64_t ReportsMade(PhysicsWorld &world) {
			const ContactReportState &reports = PipelineInternals::ReportState(world);
			return reports.First + reports.Reports.size();
		}

		void
		CountPublished(const ecs::Store &store, const PhysicsWorld &world, PhysicsObservationRecord &record) {
			uint64_t written = 0;
			uint64_t woken = 0;
			uint64_t slept = 0;
			for (const SolverBody &body : world.Bodies()) {
				if (body.Asleep) {
					slept += store.Has<scene::Motion>(body.Owner) ? 1 : 0;
					continue;
				}
				if (!body.Movable) continue;
				written++;
				woken += store.Has<scene::Motion>(body.Owner) ? 0 : 1;
			}
			record.Set(Field::WrittenBodies, written);
			record.Set(Field::WokenBodies, woken);
			record.Set(Field::SleptBodies, slept);
		}

		void FillMemory(const PhysicsWorld &world, PhysicsObservationRecord &record) {
			const PhysicsMemoryStats stats = world.MemoryStats();
			const auto set = [&](Field live, Field retained, const PhysicsMemoryBytes &bytes) {
				record.Set(live, bytes.LiveBytes);
				record.Set(retained, bytes.RetainedBytes);
			};
			set(Field::BroadPhaseLiveBytes, Field::BroadPhaseRetainedBytes, stats.Broadphase());
			set(Field::DynamicGridLiveBytes, Field::DynamicGridRetainedBytes, stats.DynamicGrid);
			set(Field::StaticGridLiveBytes, Field::StaticGridRetainedBytes, stats.StaticGrid);
			set(Field::DynamicTreeLiveBytes, Field::DynamicTreeRetainedBytes, stats.DynamicTree);
			set(Field::SolverLiveBytes, Field::SolverRetainedBytes, stats.Solver);
			set(Field::PersistentLiveBytes, Field::PersistentRetainedBytes, stats.Persistent);
			set(Field::TotalLiveBytes, Field::TotalRetainedBytes, stats.Total());
		}

		void FillContactEvents(const PhysicsWorld &world, PhysicsObservationRecord &record) {
			uint64_t phases[3] = {};
			for (const ContactEvent &event : world.Events()) {
				switch (event.Phase) {
				case ContactPhase::Began:
					phases[0]++;
					break;
				case ContactPhase::Persisted:
					phases[1]++;
					break;
				case ContactPhase::Ended:
					phases[2]++;
					break;
				}
			}
			record.Set(Field::BeganContacts, phases[0]);
			record.Set(Field::PersistedContacts, phases[1]);
			record.Set(Field::EndedContacts, phases[2]);
		}
	}

	std::string_view PhysicsHookOf(PhysicsObservationBoundary boundary) {
		return OBSERVATION_HOOKS[static_cast<size_t>(boundary)];
	}

	std::span<const std::string_view> PhysicsObservationHooks() {
		return OBSERVATION_HOOKS;
	}

	std::span<const PhysicsFieldInfo> PhysicsFields() {
		return FIELDS;
	}

	std::span<const PhysicsFieldInfo> PhysicsFieldsOf(PhysicsObservationBoundary boundary) {
		const FieldRange &range = RangeOf(boundary);
		return std::span<const PhysicsFieldInfo>(FIELDS).subspan(range.First, range.Count);
	}

	std::optional<uint64_t> PhysicsObservationRecord::Value(PhysicsField field) const {
		const auto at = static_cast<size_t>(field);
		if (FIELDS[at].Boundary != Boundary) return std::nullopt;
		const size_t slot = at - RangeOf(Boundary).First;
		if ((Available >> slot & 1) == 0) return std::nullopt;
		return Values[slot];
	}

	void PhysicsObservationRecord::Set(PhysicsField field, uint64_t value) {
		const auto at = static_cast<size_t>(field);
		if (FIELDS[at].Boundary != Boundary) return;
		const size_t slot = at - RangeOf(Boundary).First;
		Available = static_cast<uint16_t>(Available | 1u << slot);
		Values[slot] = value;
	}

	bool PhysicsObservationRecord::Timed() const {
		switch (Boundary) {
		case PhysicsObservationBoundary::Joints:
		case PhysicsObservationBoundary::ContactEvents:
		case PhysicsObservationBoundary::Memory:
		case PhysicsObservationBoundary::Queries:
			return false;
		default:
			return true;
		}
	}

	std::vector<PhysicsObservationRecord> CopyPhysicsObservationRecords(const ecs::Store &store) {
		const auto *log = store.Resource<PhysicsObservationLog>();
		return log == nullptr ? std::vector<PhysicsObservationRecord>{} : log->Records.Copy();
	}

	std::optional<PhysicsObservationRecord>
	LastPhysicsObservation(const ecs::Store &store, PhysicsObservationBoundary boundary, uint64_t root) {
		const auto *log = store.Resource<PhysicsObservationLog>();
		if (log == nullptr) return std::nullopt;
		for (size_t left = log->Records.Size(); left > 0; left--) {
			const PhysicsObservationRecord &record = log->Records.At(left - 1);
			if (record.Boundary == boundary && record.Root == root) return record;
		}
		return std::nullopt;
	}

	std::optional<uint64_t> LastPhysicsValue(const ecs::Store &store, PhysicsField field, uint64_t root) {
		const auto record = LastPhysicsObservation(store, FIELDS[static_cast<size_t>(field)].Boundary, root);
		return record ? record->Value(field) : std::nullopt;
	}

	void ClearPhysicsObservations(ecs::Store &store) {
		if (auto *log = store.ResourceMutable<PhysicsObservationLog>(); log != nullptr) {
			log->Records.Clear();
			log->Tally = PhysicsQueryTally{};
		}
	}

	uint64_t OverwrittenPhysicsObservationRecords(const ecs::Store &store) {
		const auto *log = store.Resource<PhysicsObservationLog>();
		return log == nullptr ? 0 : log->Records.Overwritten();
	}

	void
	StageRecord::Open(ecs::Store &store, const PhysicsScope &scope, PhysicsObservationBoundary boundary) {
		if (scope.World == nullptr) return;
		World = &store;
		Scope = &scope;
		Unwinding = std::uncaught_exceptions();
		Record = RecordOf(store, boundary, scope.Primary ? 0 : scope.Root.Id);
		const PhysicsWorld &world = *scope.World;
		// Zeros here are measurements: a stage that returns early did none of this.
		switch (boundary) {
		case Boundary::Continuous:
			for (const PhysicsFieldInfo &field : PhysicsFieldsOf(boundary))
				Record->Set(field.Field, 0);
			break;
		case Boundary::BroadPhaseIndex:
			Record->Set(Field::RefittedLeaves, 0);
			Record->Set(Field::ReinsertedLeaves, 0);
			Before[0] = world.StaticRebuilds();
			Before[1] = world.StaticPatches();
			Before[2] = world.KinematicRebuilds();
			break;
		case Boundary::PreSolve:
			Record->Set(Field::ReusedManifolds, 0);
			Record->Set(Field::RebuiltManifolds, 0);
			Record->Set(Field::RejectedManifolds, 0);
			Record->Set(Field::SpeculativeTested, 0);
			Record->Set(Field::SpeculativeWithinSkin, 0);
			Record->Set(Field::PassedManifolds, 0);
			break;
		case Boundary::Publish:
			CountPublished(store, world, *Record);
			Before[0] = world.SleepingBodies();
			Before[1] = ReportsMade(*scope.World);
			Before[2] = PipelineInternals::ReportState(*scope.World).Dropped;
			break;
		default:
			break;
		}
		Started = core::Clock::Nanoseconds();
	}

	void StageRecord::Close() {
		if (std::uncaught_exceptions() > Unwinding) return;
		PhysicsObservationRecord &record = *Record;
		record.StageNanoseconds = core::Clock::Nanoseconds() - Started;
		ecs::Store &store = *World;
		PhysicsWorld &world = *Scope->World;
		switch (record.Boundary) {
		case Boundary::Assemblies: {
			const AssemblySet &set = PipelineInternals::Solver(world).Assemblies;
			record.Set(Field::Assemblies, set.List.size());
			record.Set(Field::AssemblyParts, set.Members.size());
			break;
		}
		case Boundary::PostIntegration:
			record.Set(Field::MovingBodies, CountMoving(store, *Scope));
			break;
		case Boundary::BroadPhaseIndex:
			record.Set(Field::DynamicProxies, PipelineInternals::DynamicRecords(world).size());
			record.Set(Field::StaticProxies, PipelineInternals::StaticRecords(world).size());
			record.Set(Field::TreeActive, PipelineInternals::DynamicTreeActive(world) ? 1 : 0);
			record.Set(Field::TreeRebuilds, PipelineInternals::DynamicTree(world).Stats().Rebuilds);
			record.Set(Field::StaticRebuilds, world.StaticRebuilds() - Before[0]);
			record.Set(Field::StaticPatches, world.StaticPatches() - Before[1]);
			record.Set(Field::KinematicRebuilds, world.KinematicRebuilds() - Before[2]);
			record.Set(
				Field::DynamicCellMillimetres, Millimetres(PipelineInternals::DynamicIndex(world).CellSize())
			);
			record.Set(
				Field::StaticCellMillimetres, Millimetres(PipelineInternals::StaticIndex(world).CellSize())
			);
			break;
		case Boundary::BroadPhase:
			record.Set(Field::Pairs, world.Pairs().size());
			break;
		case Boundary::PreSolve:
			record.Set(Field::CandidatePairs, world.Pairs().size());
			record.Set(Field::Manifolds, world.Manifolds().size());
			record.Set(Field::CachedManifolds, PipelineInternals::PersistentManifolds(world).size());
			record.Set(Field::PendingCandidates, PipelineInternals::PersistentCandidates(world).size());
			record.Set(Field::SpeculativeManifolds, PipelineInternals::SpeculativeManifolds(world).size());
			break;
		case Boundary::CompletedSolver: {
			const SolverCounters &counters = world.Counters();
			record.Set(Field::SolverBodies, world.Bodies().size());
			record.Set(Field::SolverRows, counters.ContactRows);
			record.Set(Field::Islands, counters.Islands);
			record.Set(Field::LargestIslandBodies, counters.LargestIslandBodies);
			record.Set(Field::SerialConstraints, counters.SerialConstraints);
			record.Set(Field::Waves, counters.Waves);
			record.Set(Field::SolverSleepingBodies, world.SleepingBodies());
			const RigidSolverState &state = PipelineInternals::Solver(world);
			record.Set(Field::SleepingIslands, counters.SleepingIslands);
			record.Set(Field::RousedBodies, state.Roused.size());
			record.Set(Field::SolvedManifolds, state.Solid.size());
			record.Set(Field::WorkerNanoseconds, Nanoseconds(counters.WorkerSeconds));
			record.Set(Field::JoinNanoseconds, Nanoseconds(counters.JoinSeconds));
			Append(store, record);
			PhysicsObservationRecord joints = RecordOf(store, Boundary::Joints, record.Root);
			joints.Set(Field::JointRows, counters.JointRows);
			// A joint's blocks are next to each other in `PackJoint`.
			uint64_t solved = 0;
			uint64_t working = 0;
			for (size_t at = 0; at < state.PackJoint.size(); at++) {
				if (at > 0 && state.PackJoint[at] == state.PackJoint[at - 1]) continue;
				solved++;
				working += state.Blocks.Shapes[state.PackJoint[at]].Working ? 1 : 0;
			}
			joints.Set(Field::SolvedJoints, solved);
			joints.Set(Field::WorkingJoints, working);
			// `ApplyJointBreaks` has not taken this step's breaks yet.
			joints.Set(Field::BrokenJoints, state.Breaks.size() - state.BreaksApplied);
			if (const auto *admission = store.Resource<scene::JointAdmission>();
				Scope->Primary && admission != nullptr) {
				joints.Set(Field::CountedJoints, admission->Joints);
				joints.Set(Field::InactiveJoints, admission->Inactive);
			}
			Append(store, joints);
			return;
		}
		case Boundary::Publish: {
			// A disturbed sleeper is woken after the solver's bodies were written.
			const size_t sleeping = world.SleepingBodies();
			record.Set(
				Field::WokenBodies,
				*record.Value(Field::WokenBodies) + (Before[0] > sleeping ? Before[0] - sleeping : 0)
			);
			record.Set(Field::SleepingBodies, sleeping);
			Append(store, record);
			PhysicsObservationRecord events = RecordOf(store, Boundary::ContactEvents, record.Root);
			FillContactEvents(world, events);
			events.Set(Field::ContactReports, ReportsMade(world) - Before[1]);
			events.Set(Field::DroppedReports, PipelineInternals::ReportState(world).Dropped - Before[2]);
			Append(store, events);
			PhysicsObservationRecord memory = RecordOf(store, Boundary::Memory, record.Root);
			FillMemory(world, memory);
			Append(store, memory);
			return;
		}
		default:
			break;
		}
		Append(store, record);
	}

	const PhysicsQueryTally *QueryTallyOf(const ecs::Store &store) {
		if (!store.Hooks().Has(core::HookFamily::Physics)) [[likely]]
			return nullptr;
		const auto *log = store.Resource<PhysicsObservationLog>();
		return log == nullptr ? nullptr : &log->Tally;
	}

	void RecordPhysicsQueries(ecs::Store &store) {
		const PhysicsQueryTally *tally = QueryTallyOf(store);
		if (tally == nullptr) return;
		PhysicsObservationRecord record = RecordOf(store, Boundary::Queries, 0);
		record.Set(Field::Queries, tally->Queries.exchange(0, std::memory_order_relaxed));
		record.Set(Field::QueryHits, tally->Hits.exchange(0, std::memory_order_relaxed));
		record.Set(Field::TestedColliders, tally->Tested.exchange(0, std::memory_order_relaxed));
		Append(store, record);
	}

	void RegisterPhysicsObservations() {
		ecs::Components::Register<PhysicsObservationLog>(
			PHYSICS_OBSERVATION_LOG_COMPONENT, WriteObservationLogs, ResetObservationLogs
		);
	}

	void PreparePhysicsObservations(ecs::Store &store) {
		store.SetResource(PhysicsObservationLog{});
	}
}
