#pragma once

// Pipeline-only writers for the read-only observation resource.

#include <engine/core/Hooks.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Observation.hpp>

#include <cstdint>
#include <optional>

namespace engine::physics {
	struct PhysicsScope;

	// Records one stage over the lifetime of this object: its time, what the
	// stage passes to `Set`, and what the root's `PhysicsWorld` holds when it ends.
	//
	// Declare one at the top of a stage. While the physics family is off it is one
	// branch in and one out. A stage that returns early records what it did, and
	// one that throws records nothing.
	class StageRecord {
	  public:
		StageRecord(ecs::Store &store, const PhysicsScope &scope, PhysicsObservationBoundary boundary) {
			if (store.Hooks().Has(core::HookFamily::Physics)) [[unlikely]]
				Open(store, scope, boundary);
		}

		~StageRecord() {
			if (Record) [[unlikely]]
				Close();
		}

		StageRecord(const StageRecord &) = delete;
		StageRecord &operator=(const StageRecord &) = delete;

		// Whether anybody reads this stage. Ask before measuring something the
		// stage does not already have.
		explicit operator bool() const {
			return Record.has_value();
		}

		// Adds one number only the stage knows.
		void Set(PhysicsField field, uint64_t value) {
			if (Record) [[unlikely]]
				Record->Set(field, value);
		}

	  private:
		void Open(ecs::Store &store, const PhysicsScope &scope, PhysicsObservationBoundary boundary);
		void Close();

		std::optional<PhysicsObservationRecord> Record;
		ecs::Store *World = nullptr;
		const PhysicsScope *Scope = nullptr;
		uint64_t Started = 0;
		int Unwinding = 0;
		// Counters of the world when the stage began, so the record has the change.
		uint64_t Before[3] = {};
	};

	// Adds the `physics.queries` record for the queries since the last one. Called
	// once per tick, after everything that may ask one.
	void RecordPhysicsQueries(ecs::Store &store);

	// The world's query counts, or null while nobody reads them.
	const PhysicsQueryTally *QueryTallyOf(const ecs::Store &store);

	void RegisterPhysicsObservations();
	void PreparePhysicsObservations(ecs::Store &store);
}
