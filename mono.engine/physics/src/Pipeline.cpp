#include "Assemblies.hpp"
#include "BodyTargets.hpp"
#include "BreakReports.hpp"
#include "Islands.hpp"
#include "JointsInternal.hpp"
#include "ObservationInternal.hpp"
#include "PairFilterInternal.hpp"
#include "PipelineInternals.hpp"
#include "RootScope.hpp"
#include "StaticColliders.hpp"
#include "StepUndo.hpp"
#include "VehiclesInternal.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldOriginShift.hpp"
#include "WorldResource.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/BodyRates.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Continuous.hpp>
#include <engine/physics/Integrate.hpp>
#include <engine/physics/NarrowPhase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Ragdolls.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/content/ShapedColliders.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <unordered_set>
#include <vector>

namespace engine::physics {

	namespace {
		// `PhysicsWorld` holds vectors and two grids, so the raw object
		// representation is not a serialisation and `TypeDescriptor` correctly
		// refuses to invent one. What crosses is the **cell size and nothing
		// else**: every other member is derived from `Transform` and
		// `Collider`, which the same snapshot already carries, and writing a
		// derived fact is writing a second copy of it that can disagree with
		// the first. It would also make the format depend on a grid's internal
		// layout, which `spatial` is explicit about keeping private.

		void WritePhysicsWorlds(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *worlds = static_cast<const PhysicsWorld *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteFloat(PipelineInternals::CellSize(worlds[index]));

				// **Whether the size was chosen or measured, because the number
				// alone no longer says.** A measured world's cell size is
				// derived from its colliders exactly as the grids are, so
				// restoring it as though an author had named it would pin a
				// world to the scale it happened to have when it was saved -
				// and it would never measure again.
				writer.WriteBool(worlds[index].CellSizeMeasured());
			}
		}

		constexpr uint8_t PHYSICS_CLOCK_SERIALIZER_VERSION = 1;

		// The clock is execution state, not just authored rate. Paused worlds
		// must restore without catching up, so this versioned format carries every
		// field the clock owns. Older rate-only snapshots are deliberately refused
		// rather than restored as complete state.
		void WritePhysicsClocks(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *clocks = static_cast<const PhysicsClock *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteUInt8(PHYSICS_CLOCK_SERIALIZER_VERSION);
				writer.WriteDouble(clocks[index].Rate);
				writer.WriteBool(clocks[index].Paused);
				writer.WriteDouble(clocks[index].Accumulator);
				writer.WriteFloat(clocks[index].Delta);
				writer.WriteInt32(clocks[index].Owed);
				writer.WriteInt32(clocks[index].StepInTick);
				writer.WriteBool(clocks[index].Stepping);
				writer.WriteUInt64(clocks[index].Steps);
				writer.WriteUInt64(clocks[index].DroppedSteps);
			}
		}

		void ReadPhysicsClocks(core::ByteReader &reader, void *destination, size_t count) {
			auto *clocks = static_cast<PhysicsClock *>(destination);
			for (size_t index = 0; index < count; index++) {
				if (reader.ReadUInt8() != PHYSICS_CLOCK_SERIALIZER_VERSION) {
					reader.Fail();
					return;
				}
				PhysicsClock clock;
				clock.Rate = SanePhysicsRate(reader.ReadDouble());
				clock.Paused = reader.ReadBool();
				clock.Accumulator = reader.ReadDouble();
				clock.Delta = reader.ReadFloat();
				clock.Owed = reader.ReadInt32();
				clock.StepInTick = reader.ReadInt32();
				clock.Stepping = reader.ReadBool();
				clock.Steps = reader.ReadUInt64();
				clock.DroppedSteps = reader.ReadUInt64();
				if (reader.Failed() || !std::isfinite(clock.Accumulator) || !std::isfinite(clock.Delta) ||
					!(clock.Accumulator >= 0.0) || !(clock.Delta >= 0.0f) || clock.Owed < 0 ||
					clock.Owed > PhysicsClock::MAXIMUM_STEPS_PER_TICK || clock.StepInTick < 0 ||
					clock.StepInTick > PhysicsClock::MAXIMUM_STEPS_PER_TICK ||
					clock.Owed > PhysicsClock::MAXIMUM_STEPS_PER_TICK - clock.StepInTick) {
					reader.Fail();
					return;
				}
				clocks[index] = clock;
			}
		}

		void ReadPhysicsWorlds(core::ByteReader &reader, void *destination, size_t count) {
			auto *worlds = static_cast<PhysicsWorld *>(destination);
			for (size_t index = 0; index < count; index++) {
				const float cellSize = reader.ReadFloat();
				const bool measured = reader.ReadBool();

				// A fresh world, which leaves the static index marked stale - so
				// the first `SyncBroadphase` after a load rebuilds it rather than
				// querying a grid that describes the world the snapshot was
				// taken from.
				//
				// **A measured world is reconstructed with no size at all**, so
				// it measures again on that first sync. Passing the saved number
				// back would make it configured, which is the one reading it
				// must not have.
				worlds[index] = PhysicsWorld{measured ? 0.0f : cellSize};
			}
		}
	}

	namespace {
		// Opens a tick for each ViewportFrame root: its work count starts at
		// zero under the primary root's limits, and its scheduled-tick flag
		// follows the primary root's, so a direct stage call stays unlimited.
		void BeginRootTicks(ecs::Store &store, PhysicsRootWorlds &worlds) {
			const PhysicsWorkBudget *primary = PhysicsWorkBudgetOf(store);
			for (auto &[id, state] : worlds.Roots) {
				PhysicsWorkBudget &budget = state.Budget;
				budget.Limits = primary != nullptr ? primary->Limits : PhysicsWorkLimits{};
				budget.Tick = store.Time().Tick;
				budget.Used = 0;
				budget.GridEntriesUsed = 0;
				budget.Windowed = false;
				budget.Active.clear();
				budget.ActiveBits.clear();
				budget.InProgress = primary != nullptr && primary->InProgress;
			}
		}

		void FinishRootTicks(PhysicsRootWorlds *worlds) {
			if (worlds == nullptr) return;
			for (auto &[id, state] : worlds->Roots)
				state.Budget.InProgress = false;
		}

		// Runs `half` against each ViewportFrame root in id order. A root that
		// runs out of budget stops stepping and Workspace goes on; its frame
		// starts fresh when PhysicsEnabled is set again.
		template <class Half> void EachRoot(ecs::Store &store, PhysicsRootWorlds *worlds, Half &&half) {
			if (worlds == nullptr) return;
			for (auto &[id, state] : worlds->Roots) {
				if (state.Failed) continue;
				PhysicsScope scope = RootScope(ecs::Entity(id), state);
				scope.Changed = &worlds->Changed;
				try {
					half(scope);
				} catch (const std::runtime_error &error) {
					(void)UndoStep(store, scope);
					state.Failed = true;
					state.Budget.InProgress = false;
					ENGINE_ERROR("physics root {} stopped: {}", id, error.what());
				}
			}
		}

		// The integration half of one step, up to the index rebuild.
		void StepIntegration(ecs::Store &store, const PhysicsScope &scope) {
			OpenStep(store, scope);
			AimKinematics(store, scope);
			ApplyPersistentLoads(store, scope);
			BeginAssemblies(store, scope);
			DriveVehicles(store, scope);
			RefreshJointedPairs(store, scope);
			RouseIslands(store, scope);
			NoteWoken(store, scope);
			IntegrateMotion(store, scope);
			MoveAssemblies(store, scope);

			// **After the positions have been stepped, so there is a motion to
			// sweep; before the index is rebuilt**, so the index the sync
			// produces describes where the bodies actually ended up rather than
			// where the integrator would have put them. See `Continuous.hpp`.
			SweepFastBodies(store, scope);
			HoldAssemblies(store, scope);
			SyncBroadphase(store, scope);
		}

		// The contact half of one step, from the pair list to the published poses.
		void StepContacts(ecs::Store &store, const PhysicsScope &scope) {
			BroadPhase(store, scope);
			NarrowPhase(store, scope);
			Solve(store, scope);
			Publish(store, scope);
			CloseStep(scope);
			ApplyJointBreaks(store, scope);
			ReportBreaks(store, scope);
			ReportWheels(store, scope);
		}

		// Runs part of a scheduled tick's physics. Out of work, what it left
		// unfinished is undone and physics sits out the rest of the tick.
		//
		// @return Whether it ran to its end.
		template <class Work> bool WithinBudget(ecs::Store &store, Work &&work) {
			try {
				work();
				return true;
			} catch (const PhysicsWorkExhausted &failure) {
				LeaveTick(store, failure.what());
				return false;
			}
		}
	}

	bool StepOnly(ecs::Store &store, std::span<const ecs::Entity> bodies) {
		if (bodies.empty() || PreparedWorld(store) == nullptr || PhysicsClockOf(store) == nullptr ||
			IsPhysicsPaused(store))
			return false;
		const PhysicsWorkBudget *found = PhysicsWorkBudgetOf(store);
		if (found == nullptr || found->InProgress || found->Blocked || PhysicsHeld(store)) return false;
		std::vector<uint64_t> only;
		only.reserve(bodies.size());
		for (const ecs::Entity body : bodies)
			only.push_back(body.Id);
		std::sort(only.begin(), only.end());
		only.erase(std::unique(only.begin(), only.end()), only.end());
		store.ResourceMutable<PhysicsWorkBudget>()->Only = std::move(only);
		bool stepped = false;
		const bool finished = WithinBudget(store, [&] {
			BeginPhysicsWorkTick(store);
			BeginPhysicsTick(store);
			while (BeginPhysicsStep(store)) {
				StepIntegration(store, PrimaryScope(store));
				StepContacts(store, PrimaryScope(store));
				stepped = true;
			}
			FinishPhysicsWorkTick(store);
			TickSolved(store);
		});
		store.ResourceMutable<PhysicsWorkBudget>()->Only.clear();
		return finished && stepped;
	}

	// What each component is for, shown on hover in Studio and written into
	// `docs/engine/ECS_COMPONENTS.md` by `just components`. Hidden rows are
	// bookkeeping the Components panel leaves out unless asked.
	constexpr ecs::ComponentDoc PHYSICS_COMPONENT_DOCS[] = {
		{"physics.PhysicsClock",
		 "Per-world singleton physics clock: the step rate, simulated time owed but not yet spent, the "
		 "running step's length, and which step of the tick it is.",
		 true},
		{"physics.JointState",
		 "Per-world joint solver state: the world frame each joint with no `Attachment1` is pinned to, "
		 "captured on the first step it is seen. Only these anchors outlive a step.",
		 true},
		{"physics.BreakReports",
		 "Per-world: this tick's parts that were pushed past their `BreakLimits`, and the force and time "
		 "each "
		 "stressed part has behind it.",
		 true},
		{"physics.PhysicsWorkBudget",
		 "Per-world deterministic scheduled physics work limits and shared tick accounting. After "
		 "a tick that needed more, when physics tries again.",
		 true},
		{"physics.PhysicsRootWorlds",
		 "Per-world physics state of each ViewportFrame whose PhysicsEnabled is true: its own broadphase, "
		 "contacts, solver arrays, joint anchors and work budget, apart from Workspace's.",
		 true},
		{"physics.PhysicsWorld",
		 "Per-world singleton holding the broadphase grids, collider proxies, contact manifolds and solver "
		 "arrays that one physics step builds and walks.",
		 true},
		{"physics.observation-log",
		 "Per-world bounded log of what each physics stage did, one record per stage, root and step. Empty "
		 "until a host turns the physics hook family on.",
		 true},
	};

	void RegisterPhysicsComponents() {
		ecs::Components::Document(PHYSICS_COMPONENT_DOCS);

		// The components this module iterates belong to `scene` and have to
		// carry `scene`'s explicit names. Registering them here first is
		// idempotent, and it is what keeps a caller that only prepared physics
		// from minting `engine::scene::Transform` under the compiler's spelling
		// of it - a snapshot that loads, and is wrong.
		scene::RegisterSceneComponents();

		// The name comes from `WorldResource.hpp` rather than from a literal
		// here, because the lookup that asks whether a world is prepared has to
		// spell it the same way. Two copies would disagree exactly once, and
		// the symptom would be a module convinced no world is ever prepared.
		ecs::Components::Register<PhysicsWorld>(
			PHYSICS_WORLD_COMPONENT, WritePhysicsWorlds, ReadPhysicsWorlds
		);

		RegisterJointComponents();
		RegisterBreakReportState();
		RegisterPhysicsRootWorlds();
		RegisterPhysicsObservations();
		RegisterPhysicsWorkBudget();
		RegisterPairFilterComponents();
		RegisterReportedPoses();
		RegisterPhysicsOriginShift();

		ecs::Components::Register<PhysicsClock>(
			PHYSICS_CLOCK_COMPONENT, WritePhysicsClocks, ReadPhysicsClocks
		);
	}

	void PreparePhysicsWorld(ecs::Store &store, float cellSize) {
		RegisterPhysicsComponents();

		// Preparing again cannot clear a partial-tick failure.
		if (PhysicsWorkBudgetOf(store) == nullptr) store.SetResource(PhysicsWorkBudget{});
		store.SetResource(PhysicsWorld{cellSize});

		// At zero, which follows the world's tick rate. A host with a rate to
		// apply calls `SetPhysicsTickRate` after this; a host with nothing to
		// say gets what physics did before the clock existed.
		store.SetResource(PhysicsClock{});
		PreparePhysicsObservations(store);
		(void)PreparedJointStateMutable(store);
		store.SetResource(BreakReportState{});

		// Declared when the world is built, per `Store::Observe`: observing
		// later moves every row already carrying the component into an
		// archetype that has somewhere to put the bits.
		//
		// Without the first two, `Store::Changed` is always false and
		// `SyncBroadphase` would decide the static geometry never moved - an
		// index describing where the world used to be, and no diagnostic.
		// `ApplyPersistentLoads` reads the third, for a force put on a sleeper, and
		// `LiveWelds` the last two. `scene::CapturePreviousTransforms` lists what moved
		// from the first and `PreviousTransform`.
		store.Observe<scene::Transform>();
		store.Observe<scene::PreviousTransform>();
		store.Observe<scene::Collider>();
		store.Observe<scene::RigidBody>();
		store.Observe<scene::PhysicsProperties>();
		store.Observe<scene::Surface>();
		store.Observe<scene::JointInstance>();
		store.Observe<scene::WeldConstraint>();
		// `scene::FittedShapes` places the baked shapes again from these.
		store.Observe<scene::Visual>();
		store.Observe<scene::Bounds>();
		store.Observe<scene::EditableMesh>();
		store.Observe<scene::EditableMeshFit>();
	}

	namespace {
		// Has every static index look again at these colliders, whose shape is another though
		// nobody wrote them.
		void ListReshaped(ecs::Store &store, std::span<const ecs::Entity> owners) {
			if (owners.empty()) return;
			const auto list = [&](PhysicsWorld &world) {
				std::vector<ecs::Entity> &reshaped = PipelineInternals::Reshaped(world);
				reshaped.insert(reshaped.end(), owners.begin(), owners.end());
			};
			if (PhysicsWorld *world = PreparedWorldMutable(store)) list(*world);
			// The kept roots share the shapes.
			if (!ecs::Components::Find(core::Name{PHYSICS_ROOT_WORLDS_COMPONENT}).IsValid()) return;
			if (PhysicsRootWorlds *roots = store.ResourceMutable<PhysicsRootWorlds>())
				for (auto &[id, state] : roots->Roots)
					list(state.World);
		}

		// What `ListReshaped` does, for the shapes set or forgotten since the table had this
		// edition. A shape stays where it is in memory when others come and go, so ground that
		// streams in is no reason to look at everything that stands.
		void ListReshapedSince(ecs::Store &store, uint64_t edition) {
			const scene::CollisionShapes *shapes = scene::CollisionShapesOf(store);
			std::vector<core::Name> names;
			if (shapes == nullptr || !shapes->ChangedSince(edition, names))
				return MarkCollisionShapesChanged(store);
			std::vector<ecs::Entity> owners;
			scene::ShapedCollidersOf(store).OwnersOf(names, owners);
			ListReshaped(store, owners);
		}
	}

	void SyncMeshCollision(ecs::Store &store) {
		// Big static mesh colliders collide through cells cut here.
		const bool split = scene::SyncSplitCollision(store);
		const std::vector<uint64_t> deferred = ReserveEditableMeshWork(store);
		const scene::CollisionShapes *const shapes = scene::CollisionShapesOf(store);
		const uint64_t edition = shapes != nullptr ? shapes->Edition() : 0;
		// Static colliders hold pointers to the shapes, so the static index asks again for
		// those that were baked. Dynamic shapes are asked for again every tick.
		const size_t baked = scene::RefreshEditableMeshCollision(store, deferred) +
							 scene::RefreshCompoundShapes(store, deferred);
		if (split)
			MarkCollisionShapesChanged(store);
		else if (baked != 0)
			ListReshapedSince(store, edition);
		// Outside a tick everything is fitted at once. In one, what the bakes left
		// of their share, and never none.
		uint64_t left = std::numeric_limits<uint64_t>::max();
		const PhysicsWorkBudget *budget = PhysicsWorkBudgetOf(store);
		const bool counted = budget != nullptr && budget->InProgress;
		if (counted) {
			const uint64_t share = budget->Limits.WorkPerTick / 2;
			left = share - std::min(share, budget->Used);
		}
		const uint64_t placed = SyncFittedCollision(store, left);
		// The first shape is placed whatever it costs, so the charge is capped: a
		// mesh from content may be larger than any script could bake.
		if (counted) ChargePhysicsWork(store, PhysicsWorkStage::EditableMesh, std::min(placed, left));
	}

	namespace {
		// Lets go of the shapes that were replaced or forgotten, once no static index
		// points to them: each is marked stale by the change, and until it was built again
		// a ray reads the old shape. One without colliders, as in a world that never
		// stepped, points to none.
		void ReleaseReplacedShapes(ecs::Store &store) {
			const scene::CollisionShapes *shapes = scene::CollisionShapesOf(store);
			if (shapes == nullptr || !shapes->HoldsReplaced()) return;
			const auto points = [](const PhysicsWorld &world) {
				return world.StaticDirty() && world.StaticColliders() != 0;
			};
			if (HasPhysicsWorld(store) && points(*PreparedWorldMutable(store))) return;
			if (ecs::Components::Find(core::Name{PHYSICS_ROOT_WORLDS_COMPONENT}).IsValid())
				if (const PhysicsRootWorlds *roots = store.Resource<PhysicsRootWorlds>())
					for (const auto &[id, state] : roots->Roots)
						if (points(state.World)) return;
			store.ResourceMutable<scene::CollisionShapes>()->ReleaseReplaced();
		}
	}

	uint64_t SyncFittedCollision(ecs::Store &store, uint64_t limit) {
		ReleaseReplacedShapes(store);
		const scene::FittedShapes &fitted = scene::RefreshFittedShapes(store, limit);
		const std::span<const ecs::Entity> moved = fitted.Moved();
		const uint64_t placed = fitted.Placed();
		ListReshaped(store, moved);
		return placed;
	}

	void MarkCollisionShapesChanged(ecs::Store &store) {
		// Content reaches worlds that never step, which is no fault to report.
		if (HasPhysicsWorld(store)) PreparedWorldMutable(store)->MarkStaticDirty();
		// Each kept root has a static index of its own over the same table.
		if (!ecs::Components::Find(core::Name{PHYSICS_ROOT_WORLDS_COMPONENT}).IsValid()) return;
		if (PhysicsRootWorlds *roots = store.ResourceMutable<PhysicsRootWorlds>())
			for (auto &[id, state] : roots->Roots)
				state.World.MarkStaticDirty();
	}

	void MarkCollisionShapesChanged(ecs::Store &store, uint64_t edition) {
		if (!HasPhysicsWorld(store)) return;
		const scene::CollisionShapes *shapes = scene::CollisionShapesOf(store);
		std::vector<core::Name> names;
		if (shapes == nullptr || !shapes->ChangedSince(edition, names))
			return MarkCollisionShapesChanged(store);
		if (names.empty()) return;
		const std::unordered_set<core::Name> asked(names.begin(), names.end());
		std::vector<ecs::Entity> owners;
		store.Query<const scene::Collider>().Each([&](ecs::Entity entity, const scene::Collider &collider) {
			if (collider.Geometry.IsValid() && asked.contains(collider.Geometry)) owners.push_back(entity);
		});
		ListReshaped(store, owners);
	}

	void RegisterPhysicsSystems(ecs::Scheduler &scheduler) {
		// **Storage is not simulated.** Instances outside Workspace carry
		// `scene::OutsideWorld`, and every physics walk skips them; see
		// `scene/WorldMembership.hpp`. Synced before anything here reads it,
		// and again at the end of the tick so a reparent made after physics is
		// read from the change records instead of costing a full walk.
		scheduler.Add(
			"scene.world-membership",
			ecs::Phase::PreSimulation,
			[](ecs::Store &store) { (void)scene::SyncWorldMembership(store); },
			ecs::SystemOrder{{"physics.editable-mesh"}, {}}
		);
		scheduler.Add("scene.world-membership.late", ecs::Phase::Replication, [](ecs::Store &store) {
			(void)scene::SyncWorldMembership(store);
		});

		// Late in the tick, so one record covers the queries every system and
		// script of the tick asked.
		scheduler.Add("physics.query-record", ecs::Phase::Replication, RecordPhysicsQueries);
		scheduler.SetCategory("physics.query-record", core::ProfileCategory::Physics);

		// **A mesh a script built this tick has no collision shape until
		// something bakes one**, and this is where that happens for every host
		// that solves. `engine::render::EditableMeshUploader` hands a run-time mesh to
		// the renderer and registers nothing with `scene::CollisionShapes`, so
		// a `MeshPart` naming one fell back to colliding as its own bound - a
		// box the size of the whole thing, which a character standing on a
		// script-built heightfield is *inside*.
		//
		// **Registered here rather than beside the uploader**, because the
		// consumer is the solver: a dedicated server has no uploader at all and
		// is the machine that decides where anybody is standing. Anything that
		// calls `RegisterPhysicsSystems` gets it with nothing else edited.
		//
		// `PreSimulation`, so the shape exists before the broad phase indexes
		// the collider that names it. Only the meshes that were written are looked
		// at, which is what makes this affordable in a world that streams a
		// chunk a frame and keeps hundreds.
		scheduler.Add("physics.editable-mesh", ecs::Phase::PreSimulation, [](ecs::Store &store) {
			ChargePhysicsWork(store, PhysicsWorkStage::EditableMesh, 0);
			if (IsPhysicsPaused(store)) return;
			if (PhysicsHeld(store)) return ParkEveryBody(store);
			(void)WithinBudget(store, [&] {
				BeginPhysicsWorkTick(store);
				SyncMeshCollision(store);
			});
		});
		scheduler.SetCategory("physics.editable-mesh", core::ProfileCategory::Physics);

		// After the marks are known and before anything is weighed by them.
		scheduler.Add(
			"physics.turned-gravity",
			ecs::Phase::PreSimulation,
			[](ecs::Store &store) {
				if (!store.AdoptOnly() && !IsPhysicsPaused(store)) (void)WakeTurnedGravity(store);
			},
			ecs::SystemOrder{{}, {}, {"scene.gravity"}, {"scene.gravity-controllers"}}
		);
		scheduler.SetCategory("physics.turned-gravity", core::ProfileCategory::Physics);

		// Once the volumes are where they are this tick, and before anything is pushed.
		scheduler.Add(
			"physics.body-rates",
			ecs::Phase::PreSimulation,
			[](ecs::Store &store) { SyncBodyRates(store); },
			ecs::SystemOrder{
				{},
				{},
				{"scene.gravity", "character.tier", "character.step"},
				{"scene.time-field", "physics.turned-gravity"}
			}
		);
		scheduler.SetCategory("physics.body-rates", core::ProfileCategory::Physics);

		// One system per phase rather than one per step. `SyncBroadphase`
		// reading what integration and the rigid assemblies wrote is a tight dependency, so
		// this pipeline remains one indivisible scheduled operation. Each step opens its own
		// profiler span, so the overlay still separates them.
		scheduler.Add("physics.simulation", ecs::Phase::Simulation, [](ecs::Store &store) {
			ChargePhysicsWork(store, PhysicsWorkStage::Integration, 0);
			if (PhysicsHeld(store)) return;
			(void)WithinBudget(store, [&] {
				if (!IsPhysicsPaused(store)) BeginPhysicsWorkTick(store);
				// **The tick is charged here and spent across both systems.** A
				// world at the default rate owes exactly one step and this reads as
				// it always did; a world with a rate of its own may owe none, in
				// which case both systems are a branch and nothing else.
				//
				// **A world with no clock at all steps once**, which is a world
				// somebody registered the systems on without preparing. Every
				// other step in the pipeline already refuses that world loudly
				// through `PreparedWorld`; making this one silently integrate
				// nothing would turn a noisy misconfiguration into a still one.
				if (PhysicsClockOf(store) != nullptr) {
					BeginPhysicsTick(store);
					if (!BeginPhysicsStep(store)) {
						return;
					}
				}

				StepIntegration(store, PrimaryScope(store));

				// **Each ViewportFrame root steps after Workspace, on its own
				// state.** Nothing a root's stages touch belongs to another root,
				// so the order between roots changes no answer.
				if (PreparedWorld(store) == nullptr) return;
				PhysicsRootWorlds *roots = SyncPhysicsRoots(store);
				if (roots == nullptr) return;
				BeginRootTicks(store, *roots);
				TakeRootStatics(store, *roots);
				EachRoot(store, roots, [&](const PhysicsScope &scope) { StepIntegration(store, scope); });
			});
		});
		scheduler.SetCategory("physics.simulation", core::ProfileCategory::Physics);

		// The four `PostSimulation` steps are one system for the same reason,
		// and here it is not a preference at all: the narrow phase reads the
		// pair list the broad phase just wrote, the solver reads the manifolds
		// the narrow phase just wrote, and `Publish` writes back what the
		// solver left in the body array. Registered separately they would run
		// in whatever order the scheduler chose, and three of the four would
		// read last tick's answer.
		//
		// **The second and later steps of a fast world run here too**, after
		// the first one's contacts. A world stepping physics twice per tick
		// integrates once in `Phase::Simulation` - so everything else in that
		// phase still sees exactly one integration, as it did before rates
		// existed - and finishes the rest of its steps whole inside this one.
		// Splitting them across the two phases instead would run a bare
		// integration with no solver behind it, which is a body passing through
		// a wall on every other step.
		scheduler.Add("physics.contacts", ecs::Phase::PostSimulation, [](ecs::Store &store) {
			ChargePhysicsWork(store, PhysicsWorkStage::Admission, 0);
			if (PhysicsHeld(store)) return;
			(void)WithinBudget(store, [&] {
				const PhysicsClock *clock = PhysicsClockOf(store);
				if (clock != nullptr && !clock->Stepping) {
					// `physics.simulation` owed no step this tick, so there is
					// nothing integrated for a contact to be against. A world with
					// no clock is the unprepared one above, and it falls through
					// to the same four steps it always ran.
					FinishPhysicsWorkTick(store);
					return;
				}

				StepContacts(store, PrimaryScope(store));

				// The roots `physics.simulation` opened this tick.
				PhysicsRootWorlds *roots =
					PreparedWorld(store) != nullptr && store.HasResource<PhysicsRootWorlds>()
						? store.ResourceMutable<PhysicsRootWorlds>()
						: nullptr;
				if (roots != nullptr && roots->Roots.empty()) roots = nullptr;
				EachRoot(store, roots, [&](const PhysicsScope &scope) { StepContacts(store, scope); });

				while (BeginPhysicsStep(store)) {
					StepIntegration(store, PrimaryScope(store));
					StepContacts(store, PrimaryScope(store));
					if (roots != nullptr) TakeRootStatics(store, *roots);
					EachRoot(store, roots, [&](const PhysicsScope &scope) {
						StepIntegration(store, scope);
						StepContacts(store, scope);
					});
				}
				FinishRootTicks(roots);
				FinishPhysicsWorkTick(store);
				TickSolved(store);
			});
		});
		scheduler.SetCategory("physics.contacts", core::ProfileCategory::Physics);

		// Pieces come off once every step of the tick has been solved, and before
		// `Phase::Replication` sends the tick.
		scheduler.Add(
			"physics.destruction",
			ecs::Phase::PostSimulation,
			ApplyDestruction,
			ecs::SystemOrder{{}, {"physics.contacts"}}
		);
		scheduler.SetCategory("physics.destruction", core::ProfileCategory::Physics);
	}
}
