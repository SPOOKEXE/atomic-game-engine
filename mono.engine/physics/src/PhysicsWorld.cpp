#include "RigidSolverState.hpp"

#include <engine/ecs/Entity.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/spatial/HashGrid.hpp>

#include <algorithm>
#include <cstddef>

namespace engine::physics {
	namespace {
		float InitialGridCellSize(float requested) {
			return requested > 0.0f ? requested : spatial::HashGrid::DEFAULT_CELL_SIZE;
		}

		template <class Value>
		PhysicsMemoryBytes VectorBytes(const std::vector<Value> &values, size_t liveCount) {
			return {liveCount * sizeof(Value), values.capacity() * sizeof(Value)};
		}

		template <class Value> PhysicsMemoryBytes VectorBytes(const std::vector<Value> &values) {
			return VectorBytes(values, values.size());
		}

		template <class Value>
		PhysicsMemoryBytes NestedVectorBytes(const std::vector<std::vector<Value>> &values) {
			PhysicsMemoryBytes bytes = VectorBytes(values);
			for (const std::vector<Value> &value : values) {
				const PhysicsMemoryBytes nested = VectorBytes(value);
				bytes.LiveBytes += nested.LiveBytes;
				bytes.RetainedBytes += nested.RetainedBytes;
			}
			return bytes;
		}

		template <class Key, class Value>
		PhysicsMemoryBytes UnorderedMapBytes(const std::unordered_map<Key, Value> &values) {
			// `clear()` releases nodes but keeps buckets. Live bytes name only the
			// current key-value payload; retained bytes also name the bucket table.
			// Allocator node overhead is not exposed by the standard container and
			// is deliberately not guessed.
			const size_t live = values.size() * sizeof(std::pair<const Key, Value>);
			const size_t retained = values.bucket_count() * sizeof(void *) + live;
			return {live, retained};
		}

		// Cuts a buffer that holds under half of what it has room for to what it
		// holds. Small ones are left alone.
		//@{
		template <class Value> void CutSpare(std::vector<Value> &values) {
			constexpr size_t WORTH_CUTTING = size_t{1} << 16;
			if (values.capacity() / 2 > values.size() && values.capacity() * sizeof(Value) > WORTH_CUTTING)
				values.shrink_to_fit();
		}
		template <class Value> void CutSpare(std::vector<std::vector<Value>> &values) {
			for (std::vector<Value> &value : values)
				CutSpare(value);
		}
		//@}

		void Add(PhysicsMemoryBytes &total, PhysicsMemoryBytes part) {
			total.LiveBytes += part.LiveBytes;
			total.RetainedBytes += part.RetainedBytes;
		}
	}

	PhysicsWorld::PhysicsWorld(float cellSize)
		: DynamicIndex(InitialGridCellSize(cellSize)), StaticIndex(InitialGridCellSize(cellSize)),
		  ContinuousIndex(InitialGridCellSize(cellSize)),
		  // **A size at or below zero means "measure it"**, which is what
		  // `PreparePhysicsWorld`'s default already passed. Resolve that sentinel
		  // before the grids, where zero is invalid and correctly diagnostic. An
		  // unconfigured world starts at the default and sizes itself on its first
		  // sync; a configured one keeps what the author named.
		  MeasureCells(!(cellSize > 0.0f)) {}

	RigidSolverStorage::RigidSolverStorage() : State(std::make_unique<RigidSolverState>()) {}
	RigidSolverStorage::RigidSolverStorage(const RigidSolverStorage &other)
		: State(std::make_unique<RigidSolverState>(*other.State)) {}
	RigidSolverStorage::RigidSolverStorage(RigidSolverStorage &&other) noexcept = default;
	RigidSolverStorage &RigidSolverStorage::operator=(const RigidSolverStorage &other) {
		if (this != &other) State = std::make_unique<RigidSolverState>(*other.State);
		return *this;
	}
	RigidSolverStorage &RigidSolverStorage::operator=(RigidSolverStorage &&other) noexcept = default;
	RigidSolverStorage::~RigidSolverStorage() = default;

	template <class World, class Visit> void PhysicsWorld::EachBuffer(World &world, Visit &&visit) {
		constexpr auto BUFFERS = &PhysicsMemoryStats::BroadphaseBuffers;
		visit(BUFFERS, world.DynamicBounds);
		visit(BUFFERS, world.SpeculativeBounds);
		visit(BUFFERS, world.PreviousDynamicBounds);
		visit(BUFFERS, world.PreviousDynamicOwners);
		visit(BUFFERS, world.DynamicProxies);
		visit(BUFFERS, world.DynamicRecords);
		visit(BUFFERS, world.StaticRecords);
		visit(BUFFERS, world.DynamicShapes);
		visit(BUFFERS, world.StaticShapes);
		visit(BUFFERS, world.StaticPlaces);
		visit(BUFFERS, world.VacantStatics);
		visit(BUFFERS, world.PairList);
		visit(BUFFERS, world.PairSourceList);
		visit(BUFFERS, world.SourcedPairList);
		visit(BUFFERS, world.SourcedPairSortScratch);
		visit(BUFFERS, world.SourcedPairBatches);
		visit(BUFFERS, world.SourcedPairOverflow);
		visit(BUFFERS, world.CandidateBuffer);
		visit(BUFFERS, world.ContinuousProxies);
		visit(BUFFERS, world.ContinuousRecords);
		visit(BUFFERS, world.ContinuousShapes);
		visit(BUFFERS, world.ContinuousFractions);
		visit(BUFFERS, world.ContinuousStopNormals);
		visit(BUFFERS, world.ContinuousThresholds);
		visit(BUFFERS, world.ContinuousReaches);
		visit(BUFFERS, world.ContinuousAngularLinearSpeeds);
		visit(BUFFERS, world.ContinuousEvents);
		visit(BUFFERS, world.ContinuousPlaced);
		visit(BUFFERS, world.ContinuousContacts);
		visit(BUFFERS, world.Turns);

		constexpr auto SOLVER = &PhysicsMemoryStats::Solver;
		visit(SOLVER, world.ManifoldList);
		visit(SOLVER, world.ManifoldBatches);
		visit(SOLVER, world.ManifoldBatchOffsets);
		visit(SOLVER, world.SpeculativeManifolds);
		visit(SOLVER, world.SpeculativeManifoldBatches);
		visit(SOLVER, world.SolverManifoldOrder);
		visit(SOLVER, world.BodyList);
		visit(SOLVER, world.SolverBodyLoaded);
		visit(SOLVER, world.BodyOwners);
		visit(SOLVER, world.BodyOwnerSortScratch);
		visit(SOLVER, world.ManifoldBodies);

		constexpr auto PERSISTENT = &PhysicsMemoryStats::Persistent;
		visit(PERSISTENT, world.EventList);
		visit(PERSISTENT, world.PersistentManifolds);
		visit(PERSISTENT, world.PersistentNext);
		visit(PERSISTENT, world.PersistentManifoldBatches);
		visit(PERSISTENT, world.PersistentCandidates);
		visit(PERSISTENT, world.PersistentCandidateNext);
		visit(PERSISTENT, world.PersistentCandidateBatches);
		visit(PERSISTENT, world.PersistentManifoldBatchStats);
		visit(PERSISTENT, world.ImpulseCache);
		visit(PERSISTENT, world.ImpulseNext);
		visit(PERSISTENT, world.RestingList);
		visit(PERSISTENT, world.RestingNext);
		visit(PERSISTENT, world.WeldPoses);
		visit(PERSISTENT, world.WeldPosesNext);
		visit(PERSISTENT, world.RigidEdges);
		visit(PERSISTENT, world.RigidNodes);
		visit(PERSISTENT, world.TouchingLast);
		visit(PERSISTENT, world.TouchingNow);
		visit(PERSISTENT, world.Exclusions);
		visit(PERSISTENT, world.JointedPairs);
		visit(PERSISTENT, world.Disturbed);
		visit(PERSISTENT, world.Woken);
	}

	PhysicsMemoryStats PhysicsWorld::MemoryStats() const {
		PhysicsMemoryStats stats{};

		EachBuffer(
			*this, [&]<class Value>(PhysicsMemoryBytes PhysicsMemoryStats::*group, const Value &buffer) {
				if constexpr (requires { buffer.front().front(); })
					Add(stats.*group, NestedVectorBytes(buffer));
				else
					Add(stats.*group, VectorBytes(buffer));
			}
		);

		const spatial::HashGridStats dynamicGrid = DynamicIndex.Stats();
		stats.DynamicGrid = {dynamicGrid.LiveBytes, dynamicGrid.RetainedBytes};
		const spatial::HashGridStats staticGrid = StaticIndex.Stats();
		stats.StaticGrid = {staticGrid.LiveBytes, staticGrid.RetainedBytes};
		const spatial::HashGridStats continuousGrid = ContinuousIndex.Stats();
		Add(stats.DynamicGrid, {continuousGrid.LiveBytes, continuousGrid.RetainedBytes});
		const spatial::DynamicBvhStats dynamicTree = DynamicTree.Stats();
		stats.DynamicTree = {dynamicTree.LiveBytes, dynamicTree.RetainedBytes};

		Add(stats.BroadphaseBuffers, {StaticSlots.RetainedBytes(), StaticSlots.RetainedBytes()});
		Add(stats.BroadphaseBuffers, {LooseStatics.RetainedBytes(), LooseStatics.RetainedBytes()});

		Add(stats.Solver, UnorderedMapBytes(BodyIndexByOwner));
		RigidSolverState::EachArray(*Solver, [&](const auto &array) {
			Add(stats.Solver, VectorBytes(array));
		});

		Add(stats.Persistent, {(*Solver).Welds.RetainedBytes(), (*Solver).Welds.RetainedBytes()});
		const SleepGroups &sleep = (*Solver).Sleep;
		Add(stats.Persistent,
			{sleep.Slots.Size() * (sizeof(uint64_t) + sizeof(uint32_t)), sleep.Slots.RetainedBytes()});
		Add(stats.Persistent, {sleep.Pairs.LiveBytes(), sleep.Pairs.RetainedBytes()});
		for (const std::vector<uint32_t> &runs : sleep.VacantPoints)
			Add(stats.Persistent, VectorBytes(runs));
		const RestingTouches &rest = (*Solver).Rest;
		Add(stats.Persistent, {rest.Pairs.LiveBytes(), rest.Pairs.RetainedBytes()});
		Add(stats.Persistent, VectorBytes(rest.Touches));
		Add(stats.Persistent, VectorBytes(rest.Released));
		return stats;
	}

	void PhysicsWorld::ReleaseSpare() {
		constexpr uint32_t STEPS_COMPARED = 120;
		constexpr size_t SMALL_WORLD = 4096;
		RigidSolverState &solver = *Solver;
		solver.BusyLately = std::max({solver.BusyLately, DynamicRecords.size(), ManifoldList.size()});
		solver.GrownFor = std::max(solver.GrownFor, solver.BusyLately);
		if (++solver.SinceCompared < STEPS_COMPARED) return;
		const bool idle = solver.GrownFor > SMALL_WORLD && solver.BusyLately < solver.GrownFor / 2;
		if (idle) {
			EachBuffer(*this, [](auto, auto &buffer) { CutSpare(buffer); });
			RigidSolverState::EachArray(solver, [](auto &array) { CutSpare(array); });
			DynamicIndex.ReleaseSpare();
			ContinuousIndex.ReleaseSpare();
			DynamicTree.ReleaseSpare();
			BodyIndexByOwner.rehash(0);
			solver.GrownFor = solver.BusyLately;
		}
		solver.BusyLately = 0;
		solver.SinceCompared = 0;
	}

	ecs::Entity PhysicsWorld::RestingOwner(ecs::Entity entity) const {
		const ecs::Entity root = RigidAssemblyRoot(entity);
		return root == ecs::NULL_ENTITY ? entity : root;
	}

	bool PhysicsWorld::Sleeping(ecs::Entity part) const {
		return (*Solver).Sleep.Sleeper(RestingOwner(part)) != nullptr;
	}

	bool PhysicsWorld::Wake(ecs::Entity part) {
		const ecs::Entity entity = RestingOwner(part);
		RigidSolverState &solver = *Solver;
		if (const RestingBody *row = solver.Sleep.Sleeper(entity)) {
			// The bodies it slept with wake when the next step begins.
			solver.Sleep.Disturb(row->Island);
			solver.Sleep.Lift(entity);
			solver.Rest.Released.push_back(part);
			Woken.push_back(entity);
			return true;
		}
		// **Erased rather than reset in place**: the list holds only bodies with
		// rest accumulated, so a body with none has no row. The next tick that
		// finds it still puts it back.
		const auto found = std::lower_bound(RestingList.begin(), RestingList.end(), RestingBody{entity});
		if (found != RestingList.end() && found->Owner == entity) RestingList.erase(found);
		return false;
	}

	bool PhysicsWorld::Sleep(ecs::Entity part) {
		const ecs::Entity entity = RestingOwner(part);
		SleepGroups &sleep = (*Solver).Sleep;
		if (sleep.Sleeper(entity) != nullptr) return false;
		RestingBody body{entity};
		const auto found = std::lower_bound(RestingList.begin(), RestingList.end(), body);
		if (found != RestingList.end() && found->Owner == entity) {
			body = *found;
			body.Island = 0;
			body.RestingSeconds = 0.0f;
			RestingList.erase(found);
		}
		sleep.Lay(body);
		return true;
	}

	size_t PhysicsWorld::RestingPairs() const {
		return (*Solver).Rest.Pairs.Size();
	}

	std::vector<CandidatePair> PhysicsWorld::PairsAtRest() const {
		const PairLinks &pairs = (*Solver).Rest.Pairs;
		std::vector<CandidatePair> found;
		found.reserve(pairs.Size());
		for (uint32_t slot = 0; slot < pairs.Slots(); slot++)
			if (pairs.A(slot) != ecs::NULL_ENTITY)
				found.push_back(CandidatePair{pairs.A(slot), pairs.B(slot)});
		std::sort(found.begin(), found.end());
		return found;
	}

	bool PhysicsWorld::RestsAgainst(ecs::Entity a, ecs::Entity b) const {
		const PairLinks &pairs = (*Solver).Rest.Pairs;
		bool found = false;
		pairs.Each(a, [&](uint32_t slot) { found = found || (pairs.A(slot) == b) || (pairs.B(slot) == b); });
		return found && a != b;
	}

	size_t PhysicsWorld::SleepingBodies() const {
		return (*Solver).Sleep.Slots.Size();
	}

	std::span<const RestingBody> PhysicsWorld::Sleepers() const {
		return (*Solver).Sleep.Bodies;
	}

	bool PhysicsWorld::RigidlyConnected(ecs::Entity first, ecs::Entity second) const {
		const auto node = [this](ecs::Entity part) {
			return std::lower_bound(
				RigidNodes.begin(), RigidNodes.end(), part, [](const RigidNode &entry, ecs::Entity wanted) {
					return entry.Part.Id < wanted.Id;
				}
			);
		};
		const auto a = node(first);
		const auto b = node(second);
		return a != RigidNodes.end() && b != RigidNodes.end() && a->Part == first && b->Part == second &&
			   a->Root != ecs::NULL_ENTITY && a->Root == b->Root;
	}

	ecs::Entity PhysicsWorld::RigidAssemblyRoot(ecs::Entity entity) const {
		const auto found = std::lower_bound(
			RigidNodes.begin(), RigidNodes.end(), entity, [](const RigidNode &entry, ecs::Entity wanted) {
				return entry.Part.Id < wanted.Id;
			}
		);
		if (found == RigidNodes.end() || found->Part != entity) return ecs::NULL_ENTITY;
		return found->Root;
	}
}
