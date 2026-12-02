#pragma once

// Steps every `ClothGroup` in a world and answers questions about its
// particles.
//
// Each group's lattices, seams and anchors are built into one
// `ParticleSystem`, kept per world (by `Store::Identity`) outside the store, and
// rebuilt whenever any of their authored rows changes. Anchors follow their
// targets: a part's `Transform`, an attachment's world frame, a bone's resolved
// frame, or a TrackedVertex or TrackedTriangle on a posed mesh. Parts with a
// `Collider` near the group push cloth out when `CollideWithParts` is on.
//
// `present` is the presenting side's flag: only then does a step write each
// lattice's EditableMesh, `Transform` and `Bounds`, so a server simulates for
// its own queries and replicates nothing per tick. A client simulates the same
// rows locally; the two are allowed to drift, as cloth is secondary motion.
//
// @tier L9 · shared

#include <engine/deform/Lattice.hpp>
#include <engine/ecs/Entity.hpp>

#include <optional>
#include <span>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::deform {

	// Advances every enabled group by `dt` seconds. Returns how many groups
	// stepped.
	size_t StepCloth(ecs::Store &store, float dt, bool present);

	// Adds `deform.cloth` to the Simulation phase, stepping by the tick's delta.
	void RegisterClothSystem(ecs::Scheduler &scheduler, bool present);

	// One lattice's particles as the last step left them.
	struct LatticeParticles {
		std::span<const Vector3> Positions;
		uint32_t Columns = 0;
		uint32_t Rows = 0;
	};

	// Nullopt until the lattice's group has stepped once, or when `lattice`
	// is not a ClothLattice under a ClothGroup.
	std::optional<LatticeParticles> ParticlesOf(const ecs::Store &store, ecs::Entity lattice);

	// Adds `velocity` (units per second) to one particle.
	bool Push(ecs::Store &store, ecs::Entity lattice, uint32_t column, uint32_t row, const Vector3 &velocity);

	// Moves one particle to `position` with no velocity.
	bool Place(ecs::Store &store, ecs::Entity lattice, uint32_t column, uint32_t row, const Vector3 &position);

	// Forgets the runtime for a world, e.g. when it closes.
	void ForgetCloth(const ecs::Store &store);
}
