#pragma once

// The cloth step's energy meter: an island's groups' step sums
// (`StepEnergy.hpp`) and its bodies, read before its first group readies and
// after its last finishes, kept per island while `test.cloth-energy` is armed.
//
//     IslandMeter meter;   // one an island, made after the islands are built
//     meter.Bodies.push_back(MeterBody(store, part, gathered));
//     AddBodies(store, meter.Bodies, meter.Island, meter.Island.Start);
//     ... the island's groups step with `ParticleSystem::Energy` set ...
//     AddGroup(energy, meter.Island);
//     AddBodies(store, meter.Bodies, meter.Island, meter.Island.End);
//
// What physics does to a body between ticks is physics' and not counted, so
// an island's change is the cloth step's alone. Only reads: nothing here
// writes what a step reads.
//
// @tier L9 · shared

#include "StepEnergy.hpp"

#include <engine/core/TestHook.hpp>
#include <engine/deform/ClothSystem.hpp>

#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::deform::detail {

	// Armed with how many ticks lie between logged island energies; armed at
	// all, each cloth step meters its islands for `ClothEnergyOf`.
	ENGINE_TEST_HOOK(EnergyHook, "test.cloth-energy");

#if ENGINE_TEST_HOOKS
	// A body an island holds, as the meter weighs it.
	struct MeteredBody {
		ecs::Entity Part;
		// `scene::MassOf`, which both the gather and `physics::ApplyImpulse`
		// weigh a part by (cloth-remake.md U15); 0 for one with no collider.
		double Mass = 0.0;
		// One over its inertia about its own axes, as the solver turns it
		// (`InverseInertia`); zero for one cloth does not turn.
		Vector3 InverseInertia;
		// Joined to others: the solver pushes it with its own mass, and the
		// physics moves the assembly.
		bool Welded = false;
	};

	struct IslandMeter {
		ClothEnergyIsland Island;
		std::vector<MeteredBody> Bodies;
	};

	// `part` as the meter weighs it, turning as `gathered` (the collider a
	// group's gather made of it) says, or not at all for none.
	MeteredBody MeterBody(const ecs::Store &store, ecs::Entity part, const Collider *gathered);

	// Adds the bodies' energy and momentum to `sums`, and marks in `island`
	// what could be measured: their heights need the world's `Gravity`.
	void AddBodies(
		const ecs::Store &store,
		std::span<const MeteredBody> bodies,
		ClothEnergyIsland &island,
		ClothEnergySums &sums
	);

	// Adds one group's step to its island.
	void AddGroup(const StepEnergy &energy, ClothEnergyIsland &island);

	// Logs one line an island.
	void LogEnergy(const ClothEnergyRecord &record);

	inline void Mark(ClothEnergyIsland &island, ClothEnergyInput input) {
		island.Uncounted |= 1u << uint32_t(input);
	}
	inline void Mark(ClothEnergyIsland &island, ClothEnergyTerm term) {
		island.Available |= 1u << uint32_t(term);
	}
#endif
}
