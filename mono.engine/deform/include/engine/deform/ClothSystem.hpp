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

#include <array>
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
		// Each particle's piece, named by the lowest particle in it counted
		// over the whole group, since a piece may run on through a seam: two
		// particles share one while whole Stretch and Seam links join them.
		// `NO_PIECE` for a particle a drop took out of the cloth.
		std::span<const uint32_t> Pieces;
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
	// particle still follows its anchor. `Place` and `Pin` refuse a dropped
	// particle (`DropPiece`).
	bool Pin(ecs::Store &store, ecs::Entity lattice, uint32_t column, uint32_t row, bool pinned);

	// How many of the cell sides (Stretch and Seam links) inside `lattice`
	// have torn. The Shear and Bend links that tear with them are not counted.
	size_t TornLinks(const ecs::Store &store, ecs::Entity lattice);

	// The links inside `lattice` as the last step left them, torn ones too,
	// with their ends counted from its first particle as in `ParticlesOf`.
	std::vector<Link> LinksOf(const ecs::Store &store, ecs::Entity lattice);

	// Rejoins the torn links inside `lattice` that may hold
	// (cloth-pieces.md PS9): not those to a dropped particle, which stays
	// out of the cloth, nor, while the group tears, those now longer than
	// their rest times its TearStretch, which the next step would yank shut
	// and tear again, so a scrap fallen away stays torn and its own piece.
	// Each link rejoined pulls its ends back to its rest length over the
	// next steps. Finds the pieces again and retethers the group, so a
	// scrap rejoined to a held piece is tethered as before it tore. Returns
	// how many cell sides, as `TornLinks` counts them.
	size_t Mend(ecs::Store &store, ecs::Entity lattice);

	// One piece of a group's cloth (cloth-pieces.md): particles still held
	// together by whole Stretch and Seam links. A step that tears drops each
	// free particle it leaves in a piece alone, as `DropPiece` would, so no
	// torn-off speck flies off (D7).
	struct ClothPiece {
		// Its lowest particle, counted over the whole group as
		// `LatticeParticles::Pieces` names it. Valid until the next step that
		// tears or the next Mend.
		uint32_t Id = 0;
		// An anchor or a script's Pin holds one of its particles.
		bool Held = false;
		size_t Particles = 0;
		// Its most stretched whole link, as `StretchOf` reads one.
		float Stretch = 0.0f;
	};

	// The pieces of `group` (a ClothGroup) by ascending Id, as the last step
	// left them, dropped particles in none. Empty until the group has
	// stepped once.
	std::vector<ClothPiece> PiecesOf(const ecs::Store &store, ecs::Entity group);

	// Takes the free piece `id` of `group` (a ClothGroup) out of its cloth
	// (cloth-pieces.md D4): its particles stay frozen where they are, draw
	// nothing, meet no part and no other particle, hold no energy and are in
	// no piece until the group is rebuilt. False, with nothing done, for an
	// id that names no piece as `PiecesOf` lists them (one already dropped
	// included) and for a held piece.
	bool DropPiece(ecs::Store &store, ecs::Entity group, uint32_t id);

	// Each particle of `lattice`'s most stretched whole link, Tethers left
	// out: its length over Rest times the TearStretch its group tears by
	// (the smallest over 1 among its lattices), so 1 tears as the step
	// ends, or over Rest alone when none tears. 0 for a particle no whole
	// link holds. In `ParticlesOf`'s order; empty until the group has
	// stepped once.
	std::vector<float> StretchOf(const ecs::Store &store, ecs::Entity lattice);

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
		// Its groups' pieces: sets of particles still held together by whole
		// Stretch and Seam links.
		size_t Pieces = 0;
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
		// Every group's piece of each particle, group by group: equal for
		// two runs only if the same links tore.
		uint64_t PieceHash = 0;
		// How many times groups found their pieces since the last step's
		// record: once a build, a step that tore or a Mend, else none.
		size_t PieceFinds = 0;
	};

	// Whether free pieces of torn cloth sleep when still (cloth-pieces.md
	// PS13), in every world; on unless a test turns it off to compare a
	// world with one that sleeps. Off, each sleeper wakes on its next step.
	void SetClothSleep(bool on);

	// How many particles of `entity` (a ClothGroup or a ClothLattice) sleep
	// as the last step left them.
	size_t SleepingOf(const ecs::Store &store, ecs::Entity entity);

	// Arms `test.cloth-islands`: each world's cloth step keeps its islands,
	// and with `logEvery` above 0 logs a summary every that many ticks.
	void WatchClothIslands(int logEvery = 0);
	void UnwatchClothIslands();

	// The islands of the world's last cloth step while watched, else nullopt.
	std::optional<ClothIslandRecord> ClothIslandsOf(const ecs::Store &store);

	// An input to an island's energy that the meter cannot count. A step with
	// any of them does not balance, and is not judged.
	enum class ClothEnergyInput : uint8_t {
		// The substep is not the last metered step's length, so the same
		// displacement reads as another speed.
		NewSubstep,
		// An anchor moved, or pulls with a strength under 1.
		AnchorWork,
		// A shape with no mass moved.
		MovingShape,
		// The inertia block (`DeformInertia`) moved or pulled the particles.
		Inertia,
		// Volumes or clusters, whose stored energy is not summed.
		ShapeKeeping,
		// The group was built, or its links given new rests or compliances.
		Rebuilt,
		Retuned,
		// A script pinned, placed, pushed or mended a particle, or the world's
		// origin moved, since the last step.
		Edited,
		// A body is welded to others, so the mass the cloth pushes is not the
		// mass that moves.
		Welded,
		// A group was not stepped on this side's CPU (the device took it, or
		// it is being rebuilt).
		Unmetered,
	};

	// A term an island's reading measured.
	enum class ClothEnergyTerm : uint8_t {
		// Every particle sum and counted loss.
		Particles,
		// The bodies' speeds and spins.
		Bodies,
		// The bodies' heights, which need the world's `Gravity`.
		BodyHeights,
	};

	// Where an island's energy is at one moment, in studs, seconds and the
	// masses the solver uses, summed in double. Pinned particles are the
	// island's boundary and hold none.
	struct ClothEnergySums {
		// Free particles' m v^2 / 2, and -m g . x in their group's gravity.
		double ParticleKinetic = 0.0;
		double ParticlePotential = 0.0;
		// Soft links' C^2 / (2 compliance), by `LinkKind`. A link stiffer
		// than VBD holds softly at the step's substep counts as hard under
		// either solver, and hard links hold none: see
		// `ClothEnergyIsland::HardError`.
		std::array<double, 5> Elastic{};
		// Its bodies' m v^2 / 2 (and w . I w / 2 for one cloth turns), and
		// -m g . x in the world's `Gravity`.
		double BodyKinetic = 0.0;
		double BodyPotential = 0.0;
		// Free particles' and bodies' m v.
		std::array<double, 3> Momentum{};

		double ElasticTotal() const {
			return Elastic[0] + Elastic[1] + Elastic[2] + Elastic[3] + Elastic[4];
		}
		double Total() const {
			return ParticleKinetic + ParticlePotential + ElasticTotal() + BodyKinetic + BodyPotential;
		}
	};

	// One island's energy over one cloth step: where it was and is, what the
	// counted terms did, and what is left.
	struct ClothEnergyIsland {
		std::vector<ecs::Entity> Groups;
		std::vector<ecs::Entity> Bodies;
		// Particles at their group's step start and end; bodies before the
		// island's first group readied and after its last finished.
		ClothEnergySums Start;
		ClothEnergySums End;
		// The change in kinetic energy by WindDrag towards Wind (signed: a
		// loss in still air), and the losses to Damping, SpringDamping and
		// the speed limit, summed over the substeps.
		double Air = 0.0;
		double Damping = 0.0;
		double Springs = 0.0;
		double MaxSpeed = 0.0;
		// The energy the links that tore this step held as they tore.
		double Torn = 0.0;
		// The bodies' rise from where the solver left them (Finish's place,
		// which gives no speed), as m |g| h.
		double Place = 0.0;
		// The largest |C| of a hard link (and stretch of a tether) at the
		// step's end, in studs.
		double HardError = 0.0;
		// Bits of `ClothEnergyInput` and of `ClothEnergyTerm`.
		uint32_t Uncounted = 0;
		uint32_t Available = 0;
		// Its groups that took a new substep this step with their particles'
		// last moves scaled to it (`CarriedSubsteps`), each judged at its
		// own substep.
		uint32_t Rescaled = 0;

		bool Has(ClothEnergyInput input) const {
			return (Uncounted >> uint32_t(input)) & 1u;
		}
		bool Measured(ClothEnergyTerm term) const {
			return (Available >> uint32_t(term)) & 1u;
		}
		// Every counted input measured, none uncounted: `Remainder` is the
		// solver's alone.
		bool Judged() const {
			return Uncounted == 0 && Measured(ClothEnergyTerm::Particles) &&
				   Measured(ClothEnergyTerm::Bodies) &&
				   (Bodies.empty() || Measured(ClothEnergyTerm::BodyHeights));
		}
		// What the counted terms do not explain: contact, friction, the
		// stretch limit, hard links, VBD's link damping, the coupling and the
		// solver's error. Above 0 the step made energy.
		double Remainder() const {
			return End.Total() - Start.Total() - (Air - Damping - Springs - MaxSpeed - Torn + Place);
		}
	};

	// One cloth step's energy by island, as the test hook `test.cloth-energy`
	// keeps it. Islands as in `ClothIslandRecord`.
	struct ClothEnergyRecord {
		uint64_t Tick = 0;
		std::vector<ClothEnergyIsland> Islands;
		// The meter's own time this step, summed over threads: its passes
		// inside every group's solve and its reads on the stepping thread
		// (those alone are `cloth energy` on the frame graph).
		uint64_t MeterNanoseconds = 0;
	};

	// Arms `test.cloth-energy`: each world's cloth step meters its islands,
	// and with `logEvery` above 0 logs each island every that many ticks.
	// The meter only reads: a step comes out the same to the bit.
	void WatchClothEnergy(int logEvery = 0);
	void UnwatchClothEnergy();

	// The energy of the world's last cloth step while watched, else nullopt.
	std::optional<ClothEnergyRecord> ClothEnergyOf(const ecs::Store &store);

	// How many tethers the group of `lattice` holds now, 0 when it has not
	// stepped: free particles held by a path of whole links to a pinned one.
	size_t TethersOf(const ecs::Store &store, ecs::Entity lattice);
#endif
}
