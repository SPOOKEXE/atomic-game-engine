#pragma once

// Where one `ParticleSystem::Step` goes: nanoseconds and counts by phase.
//
// Solves run on workers, where the frame graph records nothing, so a system
// fills its own profile and whoever owns it reads it after the join. A system
// with none (`ParticleSystem::Profile` null) pays one branch a phase.
//
//     detail::StepProfile profile;
//     system.Profile = &profile;
//     system.Step(dt, settings, colliders);
//
// Nothing in a step reads it, so a profiled step ends where any other does.
//
// @tier L9 · shared

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace engine::deform::detail {

	// The parts of a step, each timed without the others.
	enum class StepPhase : uint8_t {
		// Readying the step and each substep: prediction, pins, multipliers.
		Predict,
		// XPBD's links, tethers, and volumes with clusters.
		Links,
		Tethers,
		Shapes,
		// Shapes against faces, links and particles.
		Faces,
		Edges,
		Particles,
		// The stretch limit's passes (its contact is in the three above).
		Limit,
		// Self contact: XPBD's whole pass, or VBD's search.
		Self,
		// What the caller does after each substep (a body's surface).
		After,
		// VBD: the contact search, the colours' Newton steps, pushed shapes,
		// and the multipliers.
		Search,
		Solve,
		Pushed,
		Duals,
		// Cloth pieces found again after a tear.
		Pieces,
		// Still pieces woken and put to sleep (cloth-pieces.md PS13).
		Sleep,
		Count,
	};

	constexpr std::array<std::string_view, size_t(StepPhase::Count)> STEP_PHASE_NAMES{
		"predict",
		"links",
		"tethers",
		"shapes",
		"faces",
		"edges",
		"particles",
		"limit",
		"self",
		"after",
		"search",
		"solve",
		"pushed",
		"duals",
		"pieces",
		"sleep",
	};

	// What was looked at and what was found.
	struct StepCounts {
		uint64_t Substeps = 0;
		// Particles, links and faces handed to contact by the near lists, over
		// every collider and pass, and those contact moved or rubbed.
		uint64_t ParticlesTried = 0;
		uint64_t ParticlesMet = 0;
		uint64_t LinksTried = 0;
		uint64_t LinksMet = 0;
		uint64_t FacesTried = 0;
		uint64_t FacesMet = 0;
		// Near lists made, over every collider.
		uint64_t ListsMade = 0;
		// Passes the stretch limit took to settle.
		uint64_t LimitPasses = 0;
		// Self contact's pairs measured and pushed apart.
		uint64_t PairsTried = 0;
		uint64_t PairsMet = 0;
		// VBD's contacts held, over every substep.
		uint64_t Touches = 0;
	};

	struct StepProfile {
		std::array<uint64_t, size_t(StepPhase::Count)> Nanoseconds{};
		StepCounts Counts;

		uint64_t Total() const {
			uint64_t total = 0;
			for (const uint64_t phase : Nanoseconds)
				total += phase;
			return total;
		}
	};

	// Times the scope it is in as one phase, when there is a profile.
	class PhaseTimer {
	  public:
		PhaseTimer(StepProfile *profile, StepPhase phase) : Profile(profile), Phase(phase) {
			if (Profile != nullptr) [[unlikely]]
				Began = std::chrono::steady_clock::now();
		}
		~PhaseTimer() {
			if (Profile != nullptr) [[unlikely]]
				Profile->Nanoseconds[size_t(Phase)] +=
					uint64_t((std::chrono::steady_clock::now() - Began) / std::chrono::nanoseconds(1));
		}
		PhaseTimer(const PhaseTimer &) = delete;
		PhaseTimer &operator=(const PhaseTimer &) = delete;

	  private:
		StepProfile *Profile;
		StepPhase Phase;
		std::chrono::steady_clock::time_point Began;
	};
}
