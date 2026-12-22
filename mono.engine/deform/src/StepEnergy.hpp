#pragma once

// The energy of one `ParticleSystem::Step`: what its particles and links held
// as it began and ended, and what the step's counted losses took.
//
// A system with none (`ParticleSystem::Energy` null) pays one branch a step and
// one a substep. With one, `Step` weighs its particles once, sums them at its
// start and end, and a pass of its own before each substep's prediction works
// out what Damping, WindDrag and MaxSpeed take, from the same float arithmetic
// the prediction does; the first substep's reads the start's sums instead of
// walking again. Nothing the solver reads is written, so a metered step ends
// where any other does.
//
//     detail::StepEnergy energy;
//     system.Energy = &energy;
//     system.Step(dt, settings, colliders);
//     energy.Remainder();   // above 0: the step made energy
//
// Kinetic energy is m |v|^2 / 2 with v = (Positions - Previous) / h, as the
// solver reads speed, so a step's start is read with the last step's h. A
// particle of inverse mass 0 or held by an anchor of strength 1 is the
// boundary: it holds no energy, and links to it store theirs. Bodies the
// cloth pushes are the cloth system's to add (`ClothEnergyRecord`).
//
// @tier L9 · shared

#include <engine/deform/ParticleSystem.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::deform::detail {

	// What a step's particles and links hold at one moment.
	struct EnergySums {
		// Free particles' m v^2 / 2 and -m g . x.
		double Kinetic = 0.0;
		double Potential = 0.0;
		// Soft links' C^2 / (2 Compliance), by `LinkKind`: those VBD would not
		// hold hard (`HeldHard`) at the substep read.
		std::array<double, 5> Elastic{};
		// The largest |C| of a hard link, or stretch of a hard tether, with a
		// free end, in studs.
		double HardError = 0.0;
		// Free particles' m v.
		std::array<double, 3> Momentum{};
		// Free particles' m |d|^2 and m d, d = Positions - Previous: Kinetic
		// and Momentum are worked out from them, and a substep's count that
		// begins where these were read takes them instead of a pass.
		double Squares = 0.0;
		std::array<double, 3> Moving{};

		bool operator==(const EnergySums &) const = default;

		double ElasticTotal() const {
			return Elastic[0] + Elastic[1] + Elastic[2] + Elastic[3] + Elastic[4];
		}
		double Total() const {
			return Kinetic + Potential + ElasticTotal();
		}
	};

	// Why a step's energy need not balance: inputs the meter cannot count.
	struct EnergyInputs {
		bool NewSubstep = false;
		bool AnchorWork = false;
		bool MovingShape = false;
		bool Inertia = false;
		bool ShapeKeeping = false;

		bool Any() const {
			return NewSubstep || AnchorWork || MovingShape || Inertia || ShapeKeeping;
		}
	};

	struct StepEnergy {
		EnergySums Start;
		EnergySums End;
		// Over the step's substeps: the change WindDrag made towards Wind
		// (signed), and what Damping, the speed limit and a caller's spring
		// damping after each substep took.
		double Air = 0.0;
		double Damping = 0.0;
		double MaxSpeed = 0.0;
		double Springs = 0.0;
		// What the links that tore at the step's end held.
		double Torn = 0.0;
		EnergyInputs Inputs;
		// The last metered step's substep, which reads the next one's start;
		// 0 before the first, which reads its start with its own.
		float LastSubstep = 0.0f;
		// Whether anything but a step may have written the particles, links
		// or anchors since the last step's end. The owner sets it; while it
		// is clear, that end is the next step's start and is not read again.
		bool Fresh = true;
		// The meter's own time, added each step until its reader clears it.
		uint64_t Nanoseconds = 0;
		// This step's mass of each particle that holds energy, 0 for the
		// boundary, and their sum (`Weigh`), so the passes divide nothing.
		std::vector<double> Masses;
		double Mass = 0.0;
		// Kept from step to step, read again when `Fresh` is set or the
		// substep changes: each particle's 1 / InverseMasses (0 for none), and
		// for each link then each tether 1 / (2 Compliance) where the meter
		// counts it soft at a substep of `KeptH`, 0 where it counts it hard.
		std::vector<double> Reciprocals;
		std::vector<double> Soft;
		float KeptH = 0.0f;

		// What the counted terms do not explain. Above 0 the step made energy.
		double Remainder() const {
			return End.Total() - Start.Total() - (Air - Damping - MaxSpeed - Springs - Torn);
		}
	};

	// Nanoseconds since `began`, for the meter's own time.
	inline uint64_t Elapsed(std::chrono::steady_clock::time_point began) {
		return uint64_t((std::chrono::steady_clock::now() - began) / std::chrono::nanoseconds(1));
	}

	// Whether particle `i` holds energy: movable, not pinned by `pinned`
	// (one byte a particle, set for those an anchor of strength 1 holds) and
	// not asleep.
	inline bool Free(const ParticleSystem &system, std::span<const uint8_t> pinned, size_t i) {
		return system.InverseMasses[i] != 0.0f && (i >= pinned.size() || pinned[i] == 0) &&
			   (i >= system.Asleep.size() || system.Asleep[i] == 0);
	}

	// One byte a particle, set for those an anchor of strength 1 holds.
	std::vector<uint8_t> PinnedBy(const ParticleSystem &system);

	// Each particle's mass while it holds energy, 0 for the boundary.
	std::vector<double> MassesOf(const ParticleSystem &system);

	// Fills `energy.Masses` and `energy.Mass` for the step about to run with
	// substeps of `h`, as `MassesOf` would, and brings its kept reciprocals
	// and `Soft` up to date. Call before `Fresh` is cleared.
	void Weigh(StepEnergy &energy, const ParticleSystem &system, float h);

	// The system's sums, reading speeds over a substep of `h`, with `masses`
	// as `MassesOf` gives them and `soft` as `Weigh` keeps it for `h`, or
	// empty to work it out.
	EnergySums MeasureEnergy(
		const ParticleSystem &system,
		const Settings &settings,
		std::span<const double> masses,
		std::span<const double> soft,
		float h
	);

	// The free particles' kinetic energy over a substep of `h`.
	double KineticEnergy(const ParticleSystem &system, std::span<const uint8_t> pinned, float h);

	// Adds to `energy` what the prediction of the next substep of `h` will do
	// to each free particle's speed: Damping, then WindDrag, then MaxSpeed.
	// With no MaxSpeed it works the first two out from the particles' m |d|^2
	// and m d, which differs from the solver's float steps by their rounding:
	// `at`'s when they were read from the particles as they stand, else a pass
	// of its own. With MaxSpeed it follows those steps particle by particle.
	void CountPrediction(
		StepEnergy &energy,
		const ParticleSystem &system,
		const Settings &settings,
		float h,
		const EnergySums *at = nullptr
	);

	// What a step's inputs leave uncounted, before it runs.
	EnergyInputs UncountedInputs(const ParticleSystem &system, std::span<const Collider> colliders);
}
