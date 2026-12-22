#pragma once

#include <engine/core/Hooks.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Observation.hpp>

#include <cinttypes>
#include <cstdio>
#include <string_view>

namespace engine::physics::bench {
	// Runs `stage` once with the physics hook family on and prints what its records
	// say, hook name first:
	//
	//   # 8000 mixed · physics.pre-solve stage_ns=812004 candidate_pairs=9120 ...
	//
	// Called while a fixture is built, so the measured runs record nothing. `stage`
	// runs the pipeline stages the numbers should describe.
	template <class Stage> void PrintHookNumbers(ecs::Store &store, std::string_view label, Stage &&stage) {
		const core::HookMask asked = store.Hooks().AskedBy(core::HookConsumer::Host);
		store.AskHooks(core::HookConsumer::Host, asked | core::HookMask{core::HookFamily::Physics});
		ClearPhysicsObservations(store);
		stage(store);
		for (const PhysicsObservationRecord &record : CopyPhysicsObservationRecords(store)) {
			if (record.Boundary == PhysicsObservationBoundary::Memory) continue;
			const std::string_view hook = record.Hook();
			std::printf(
				"# %.*s · %.*s",
				static_cast<int>(label.size()),
				label.data(),
				static_cast<int>(hook.size()),
				hook.data()
			);
			if (record.Timed()) std::printf(" stage_ns=%" PRIu64, record.StageNanoseconds);
			for (const PhysicsFieldInfo &field : PhysicsFieldsOf(record.Boundary))
				if (const auto value = record.Value(field.Field))
					std::printf(
						" %.*s=%" PRIu64, static_cast<int>(field.Name.size()), field.Name.data(), *value
					);
			std::printf("\n");
		}
		ClearPhysicsObservations(store);
		store.AskHooks(core::HookConsumer::Host, asked);
	}
}
