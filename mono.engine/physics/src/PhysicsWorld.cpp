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

	PhysicsMemoryStats PhysicsWorld::MemoryStats() const {
		PhysicsMemoryStats stats{};

		const spatial::HashGridStats dynamicGrid = DynamicIndex.Stats();
		stats.DynamicGrid = {dynamicGrid.LiveBytes, dynamicGrid.RetainedBytes};
		const spatial::HashGridStats staticGrid = StaticIndex.Stats();
		stats.StaticGrid = {staticGrid.LiveBytes, staticGrid.RetainedBytes};
		const spatial::HashGridStats continuousGrid = ContinuousIndex.Stats();
		Add(stats.DynamicGrid, {continuousGrid.LiveBytes, continuousGrid.RetainedBytes});
		const spatial::DynamicBvhStats dynamicTree = DynamicTree.Stats();
		stats.DynamicTree = {dynamicTree.LiveBytes, dynamicTree.RetainedBytes};

		Add(stats.BroadphaseBuffers, VectorBytes(DynamicBounds));
		Add(stats.BroadphaseBuffers, VectorBytes(SpeculativeBounds));
		Add(stats.BroadphaseBuffers, VectorBytes(PreviousDynamicBounds));
		Add(stats.BroadphaseBuffers, VectorBytes(PreviousDynamicOwners));
		Add(stats.BroadphaseBuffers, VectorBytes(DynamicProxies));
		Add(stats.BroadphaseBuffers, VectorBytes(DynamicRecords));
		Add(stats.BroadphaseBuffers, VectorBytes(StaticRecords));
		Add(stats.BroadphaseBuffers, VectorBytes(DynamicShapes));
		Add(stats.BroadphaseBuffers, VectorBytes(StaticShapes));
		Add(stats.BroadphaseBuffers, VectorBytes(StaticPlaces));
		Add(stats.BroadphaseBuffers, VectorBytes(VacantStatics));
		Add(stats.BroadphaseBuffers, {StaticSlots.RetainedBytes(), StaticSlots.RetainedBytes()});
		Add(stats.BroadphaseBuffers, {LooseStatics.RetainedBytes(), LooseStatics.RetainedBytes()});
		Add(stats.BroadphaseBuffers, VectorBytes(PairList));
		Add(stats.BroadphaseBuffers, VectorBytes(PairSourceList));
		Add(stats.BroadphaseBuffers, VectorBytes(SourcedPairList));
		Add(stats.BroadphaseBuffers, VectorBytes(SourcedPairSortScratch));
		Add(stats.BroadphaseBuffers, NestedVectorBytes(SourcedPairBatches));
		Add(stats.BroadphaseBuffers, VectorBytes(SourcedPairOverflow));
		Add(stats.BroadphaseBuffers, VectorBytes(CandidateBuffer));
		Add(stats.BroadphaseBuffers, VectorBytes(ContinuousProxies));
		Add(stats.BroadphaseBuffers, VectorBytes(ContinuousRecords));
		Add(stats.BroadphaseBuffers, VectorBytes(ContinuousShapes));
		Add(stats.BroadphaseBuffers, VectorBytes(ContinuousFractions));
		Add(stats.BroadphaseBuffers, VectorBytes(ContinuousStopNormals));
		Add(stats.BroadphaseBuffers, VectorBytes(ContinuousThresholds));
		Add(stats.BroadphaseBuffers, VectorBytes(ContinuousReaches));
		Add(stats.BroadphaseBuffers, VectorBytes(ContinuousAngularLinearSpeeds));
		Add(stats.BroadphaseBuffers, VectorBytes(ContinuousEvents));
		Add(stats.BroadphaseBuffers, VectorBytes(ContinuousPlaced));
		Add(stats.BroadphaseBuffers, VectorBytes(ContinuousContacts));
		Add(stats.BroadphaseBuffers, VectorBytes(Turns));

		Add(stats.Solver, VectorBytes(ManifoldList));
		Add(stats.Solver, NestedVectorBytes(ManifoldBatches));
		Add(stats.Solver, VectorBytes(ManifoldBatchOffsets));
		Add(stats.Solver, VectorBytes(SpeculativeManifolds));
		Add(stats.Solver, NestedVectorBytes(SpeculativeManifoldBatches));
		Add(stats.Solver, VectorBytes(SolverManifoldOrder));
		Add(stats.Solver, VectorBytes(BodyList));
		Add(stats.Solver, UnorderedMapBytes(BodyIndexByOwner));
		Add(stats.Solver, VectorBytes(SolverBodyLoaded));
		Add(stats.Solver, VectorBytes(BodyOwners));
		Add(stats.Solver, VectorBytes(BodyOwnerSortScratch));
		Add(stats.Solver, VectorBytes(ManifoldBodies));
		(*Solver).EachArray([&](const auto &array) { Add(stats.Solver, VectorBytes(array)); });

		Add(stats.Persistent, VectorBytes(EventList));
		Add(stats.Persistent, VectorBytes(PersistentManifolds));
		Add(stats.Persistent, VectorBytes(PersistentNext));
		Add(stats.Persistent, NestedVectorBytes(PersistentManifoldBatches));
		Add(stats.Persistent, VectorBytes(PersistentCandidates));
		Add(stats.Persistent, VectorBytes(PersistentCandidateNext));
		Add(stats.Persistent, NestedVectorBytes(PersistentCandidateBatches));
		Add(stats.Persistent, VectorBytes(PersistentManifoldBatchStats));
		Add(stats.Persistent, VectorBytes(ImpulseCache));
		Add(stats.Persistent, VectorBytes(ImpulseNext));
		Add(stats.Persistent, VectorBytes(RestingList));
		Add(stats.Persistent, VectorBytes(RestingNext));
		Add(stats.Persistent, VectorBytes(WeldPoses));
		Add(stats.Persistent, VectorBytes(WeldPosesNext));
		Add(stats.Persistent, VectorBytes(RigidEdges));
		Add(stats.Persistent, VectorBytes(RigidNodes));
		Add(stats.Persistent, VectorBytes(TouchingLast));
		Add(stats.Persistent, VectorBytes(TouchingNow));
		const RestingTouches &rest = (*Solver).Rest;
		Add(stats.Persistent, {rest.Pairs.LiveBytes(), rest.Pairs.RetainedBytes()});
		Add(stats.Persistent, VectorBytes(rest.Touches));
		Add(stats.Persistent, VectorBytes(rest.Released));
		Add(stats.Persistent, VectorBytes(Exclusions));
		Add(stats.Persistent, VectorBytes(JointedPairs));
		Add(stats.Persistent, VectorBytes(Disturbed));
		Add(stats.Persistent, VectorBytes(Woken));
		return stats;
	}

	ecs::Entity PhysicsWorld::RestingOwner(ecs::Entity entity) const {
		const ecs::Entity root = RigidAssemblyRoot(entity);
		return root == ecs::NULL_ENTITY ? entity : root;
	}

	bool PhysicsWorld::Sleeping(ecs::Entity part) const {
		const ecs::Entity entity = RestingOwner(part);
		// The list is kept sorted by entity so this is a binary search rather
		// than a walk, and so that carrying it from one tick to the next is a
		// merge. A hash map would answer the same question and would also make
		// the tick's iteration order the allocator's, which §2.4 refuses.
		const RestingBody probe{entity, 0.0f, false};
		const auto found = std::lower_bound(RestingList.begin(), RestingList.end(), probe);
		return found != RestingList.end() && found->Owner == entity && found->Asleep;
	}

	bool PhysicsWorld::Wake(ecs::Entity part) {
		const ecs::Entity entity = RestingOwner(part);
		const RestingBody probe{entity, 0.0f, false};
		const auto found = std::lower_bound(RestingList.begin(), RestingList.end(), probe);
		if (found == RestingList.end() || found->Owner != entity) {
			return false;
		}

		const bool was = found->Asleep;
		// The bodies it slept with wake when the next step begins.
		if (was) {
			(*Solver).Sleep.Disturb(found->Island);
			(*Solver).Rest.Released.push_back(part);
			Woken.push_back(entity);
		}

		// **Erased rather than reset in place**, which keeps the list's
		// invariant trivially: it is sorted by owner and holds only bodies with
		// rest accumulated, so a body with none has no row. The next tick that
		// finds it still puts it back.
		RestingList.erase(found);
		return was;
	}

	bool PhysicsWorld::Sleep(ecs::Entity part) {
		const ecs::Entity entity = RestingOwner(part);
		const RestingBody probe{entity, 0.0f, false};
		const auto found = std::lower_bound(RestingList.begin(), RestingList.end(), probe);
		if (found != RestingList.end() && found->Owner == entity) {
			const bool wasAwake = !found->Asleep;
			if (wasAwake) found->Island = 0;
			found->Asleep = true;
			found->RestingSeconds = 0.0f;
			return wasAwake;
		}
		RestingList.insert(found, RestingBody{entity, 0.0f, true});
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
		size_t count = 0;
		for (const RestingBody &body : RestingList) {
			count += body.Asleep ? 1 : 0;
		}
		return count;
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
