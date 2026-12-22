#pragma once

// Writes what real solver steps were given, so a benchmark can run the same
// steps again and compare every bit of what comes out.
//
//     deform::CaptureSteps(directory, 100);          // every hundredth tick
//     ...the game runs...
//     for (const StepInput &input : deform::ReadSteps(directory)) ...
//
// Arms the test hook `test.cloth-step-capture`, so a build without test hooks
// has none of it. Files hold values and no padding: two runs that agree to the
// bit write the same bytes. They are for the build that wrote them and are
// never a save format.
//
// @tier L9 · shared

#include <engine/core/Hooks.hpp>
#include <engine/deform/ParticleSystem.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace engine::deform {

	// One step as a solver was asked for it. A body's surface and limits, which
	// act between substeps, are not part of it.
	struct StepInput {
		std::string Name;
		float Delta = 0.0f;
		Settings Solve;
		std::vector<Collider> Colliders;
		ParticleSystem System;
	};

	// Gives `to` the particles and constraints of `from`, and nothing a solver
	// keeps of its own.
	void CopyInputs(const ParticleSystem &from, ParticleSystem &to);

	// The steps `directory` holds, by file name.
	std::vector<StepInput> ReadSteps(const std::filesystem::path &directory);

#if ENGINE_TEST_HOOKS
	// Writes every cloth and soft body step of each `every`th tick to `directory`.
	void CaptureSteps(const std::filesystem::path &directory, int every);
#endif
}
