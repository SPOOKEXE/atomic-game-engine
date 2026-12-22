#pragma once

// The engine's Spring trampoline firing case (mono.complexsims/suites/deform/tests/ClothSystem.cpp,
// `FireAtTrampoline`) on the lab's toy world, for cloth-remake.md S19: a 10
// stud sheet of 30 by 30 particles held on four sides 5 studs up, Edge
// contact, pushing parts, 12 substeps and 3 iterations, thickness 0.08, fired
// at with 0.6 x 0.3 x 0.4 bricks from above and around every quarter second
// for 8 s at the bench's 10 to 120 studs/s, then a heap set down on it.
//
// The toy world has no contact between bricks, so the heap is one layer of
// six bricks apart from each other, not the engine's two layers of twelve.

#include "Cloth.hpp"

#include <string>
#include <vector>

namespace complexsims {

	struct BrickOptions {
		deform::SolverKind Solver = deform::SolverKind::XPBD;
		int Rate = 60;
		StretchMode Mode = StretchMode::Spring;
		float Strength = 1000.0f;
		// The fastest brick fired (the bench's 120; the kept case's 60).
		int Fastest = 120;
		float Bounciness = -1.0f;
		int Substeps = 12;
		int Iterations = 3;
		float Thickness = 0.08f;
		bool Carried = true;
		// `ClothSettings`' S19 tries: substeps raised for fast parts, the
		// contact loss, and the Face tries.
		float FastShare = 0.0f, ContactBounce = -1.0f, RestSpeed = 0.0f;
		bool FaceDeepest = false, FaceByCentre = false, FacesLast = false;
		// Seconds of firing, then of the heap settling.
		float Firing = 8.0f, Settling = 20.0f;
		// Bricks in the heap (one layer: at most 6).
		int Heap = 6;
		// Print each brick that passes, tick by tick, around its pass.
		bool Trace = false;
		// Only fire brick `Only` (1 based), when above 0.
		int Only = 0;
		// With `Only`: print the deepest-cutting face after each stage of
		// each substep of the ticks from `StagesFrom` to `StagesTo`.
		int StagesFrom = 0, StagesTo = -1;
		// Print the heap's first brick every `Watch` ticks (0: never).
		int Watch = 0;
	};

	struct BrickRun {
		int Fired = 0, Through = 0;
		// The speed each brick that went through was fired at.
		std::vector<float> ThroughSpeeds;
		// The heap's fastest brick in the second ending at 5 s, 10 s, 15 s
		// and 20 s after it was set down (0 past the run's end).
		float Restless[4] = {0, 0, 0, 0};
		// The largest Stretch link over its rest at any tick.
		float Worst = 0.0f;
		// The cloth step's wall time a tick, mean, in microseconds.
		double StepMicros = 0.0;
	};

	BrickRun FireBricks(const BrickOptions &options);
}
