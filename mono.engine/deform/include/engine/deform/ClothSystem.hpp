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
// While a renderer offers its device (`engine/scene/deform/DeviceCloth.hpp`), a
// presenting step leaves the groups only the picture depends on to it, once a
// world has enough of them to be worth it. The functions below that take or give
// particles bring a group back to the CPU until it is next rebuilt: the first
// answer is where the device last said they were, some frames old.
//
// @tier L9 · shared

#include <engine/core/Hooks.hpp>
#include <engine/deform/Lattice.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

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

	// Each particle's texture coordinate as the lattice is drawn: its
	// ClothLatticeTuning's UVMode and TextureScale over the particles the last
	// step left. Empty until the group has stepped once.
	std::vector<core::Vector2> ParticleUVsOf(const ecs::Store &store, ecs::Entity lattice);

	// Adds `velocity` (units per second) to one particle.
	bool Push(ecs::Store &store, ecs::Entity lattice, uint32_t column, uint32_t row, const Vector3 &velocity);

	// Moves one particle to `position` with no velocity.
	bool
	Place(ecs::Store &store, ecs::Entity lattice, uint32_t column, uint32_t row, const Vector3 &position);

	// One particle's velocity over the last substep, in units per second.
	std::optional<Vector3>
	ParticleVelocity(const ecs::Store &store, ecs::Entity lattice, uint32_t column, uint32_t row);

	// A lattice particle by column and row, and its distance from the point asked about.
	struct NearestParticle {
		uint32_t Column = 0;
		uint32_t Row = 0;
		float Distance = 0.0f;
	};

	// The lattice's particle closest to `point`.
	std::optional<NearestParticle>
	FindNearestParticle(const ecs::Store &store, ecs::Entity lattice, const Vector3 &point);

	// Holds one particle still (true) or lets it go (false) until the group
	// rebuilds; with `Place`, a pinned particle is a grab handle. An anchored
	// particle still follows its anchor.
	bool Pin(ecs::Store &store, ecs::Entity lattice, uint32_t column, uint32_t row, bool pinned);

	// How many of the cell sides (Stretch and Seam links) inside `lattice`
	// have torn. The Shear and Bend links that tear with them are not counted.
	size_t TornLinks(const ecs::Store &store, ecs::Entity lattice);

	// The links inside `lattice` as the last step left them, torn ones too,
	// with their ends counted from its first particle as in `ParticlesOf`.
	std::vector<Link> LinksOf(const ecs::Store &store, ecs::Entity lattice);

	// Rejoins every torn link inside `lattice`; each pulls its ends back to
	// its rest length over the next steps. Returns how many cell sides, as
	// `TornLinks` counts them.
	size_t Mend(ecs::Store &store, ecs::Entity lattice);

	// Rebuilds a group (named by the group or any lattice in it) from its
	// lattices as authored on its next step: every particle back where it was
	// built, at rest, untorn and unpinned.
	bool ResetCloth(ecs::Store &store, ecs::Entity groupOrLattice);

	// Forgets the runtime for a world, e.g. when it closes.
	void ForgetCloth(const ecs::Store &store);

#if ENGINE_TEST_HOOKS
	// Groups that may meet, push or follow the same movable part, read the
	// same DeformColliderGroup, or follow cloth one of them draws, stepped
	// in order; other islands step beside them. Rebuilt every step.
	struct ClothIsland {
		// By ascending entity id; the first names the island.
		std::vector<ecs::Entity> Groups;
		// The parts the physics moves that tie it, by ascending entity id.
		std::vector<ecs::Entity> Bodies;
		size_t Particles = 0;
		// Its groups' solves, summed: worker time, not the step's.
		uint64_t SolveNanoseconds = 0;
	};

	// One step's islands, as the test hook `test.cloth-islands` keeps them.
	struct ClothIslandRecord {
		uint64_t Tick = 0;
		std::vector<ClothIsland> Islands;
		// Every group's particles (where each is and was a substep before),
		// then each island part's frame and velocities, as the step left
		// them. Two runs agree on it only if every step agreed to the bit.
		uint64_t Hash = 0;
	};

	// Arms `test.cloth-islands`: each world's cloth step keeps its islands,
	// and with `logEvery` above 0 logs a summary every that many ticks.
	void WatchClothIslands(int logEvery = 0);
	void UnwatchClothIslands();

	// The islands of the world's last cloth step while watched, else nullopt.
	std::optional<ClothIslandRecord> ClothIslandsOf(const ecs::Store &store);
#endif
}
