#pragma once

// The weight ladder (docs/system-plans/cloth-pieces.md PS2, P7) and the far
// Mend probe (U4): one rung run with its pieces watched, read the way the
// plan judges it.
//
//     Options o;
//     o.Scenario = "ladder";
//     o.Coupling = Coupling::Carried;
//     o.BallMass = 16.0f;
//     const Rung rung = RunRung(o);
//     rung.Share(); // peak stretch as a share of the tear limit
//
// `RunRung` takes any scenario; the bounce and fall-through readings mean
// something only where a ball is let go over a sheet (`ladder`).

#include "Pieces.hpp"
#include "Scenarios.hpp"

#include <cstdint>
#include <vector>

namespace complexsims {

	// A single particle every link round it has torn away: a speck of dust,
	// not a flap.
	struct Speck {
		uint32_t Particle = 0;
		// The tick it came free, its speed then, and the fastest it went
		// after, in studs/s.
		int Tick = 0;
		float Speed = 0.0f;
		float MostSpeed = 0.0f;
		// How far it was from where it came free at the run's end.
		float Travel = 0.0f;
	};

	// What one rung did.
	struct Rung {
		float Mass = 0.0f;
		// The TearStretch it ran with, 0 for none.
		float Tear = 0.0f;
		// The most `Sample::PeakLink` read (length over rest of any link a
		// tear reads), and on which tick.
		float PeakLink = 1.0f;
		int PeakTick = -1;
		// Each time the ball turned from rising to falling after its first
		// bounce: its centre's height over the sheet's plane as a share of
		// the height it was let go from.
		std::vector<float> Apexes;
		std::vector<int> ApexTicks;
		size_t Torn = 0;
		int FirstTear = -1;
		// Seconds from the first tear until the ball's centre was 5 studs
		// under every particle of every held piece (through the sheet and
		// past the flaps hanging from the rim), below 0 if it never was.
		// The plan's "5 studs below the sheet plane" alone is met inside the
		// dip: the mass 16 ball sinks 6 studs into an untorn sheet.
		float ThroughAfter = -1.0f;
		// The ball's lowest centre, under the plane.
		float Depth = 0.0f;
		// The pieces at the end, largest first.
		std::vector<Piece> Pieces;
		// Every particle an anchor holds is in one piece, and that piece is
		// held: the rim stays whole.
		bool RimWhole = true;
		std::vector<Speck> Specks;
		size_t Finds = 0;

		// Peak length as a share of the tear limit, `PeakLink / Tear` (the
		// plan's `StretchShare`, K22), 0 when it cannot tear.
		float Share() const {
			return Tear > 1.0f ? PeakLink / Tear : 0.0f;
		}
		// The stretch past rest as a share of the stretch a tear needs:
		// `(PeakLink - 1) / (Tear - 1)`. It reads 0 at rest and 1 at the
		// tear, as the video's HUD seems to (8% at its lightest ball).
		float StrainShare() const {
			return Tear > 1.0f ? (PeakLink - 1.0f) / (Tear - 1.0f) : 0.0f;
		}
	};

	// Runs `options` to its end with a `PieceWatch` on, and reads it as a
	// ladder rung.
	Rung RunRung(const Options &options);

	// The plan's U4: tear, wait `wait` seconds, Mend, step once.
	struct MendProbe {
		// No tear happened, so nothing was mended.
		bool Tore = false;
		int MendTick = -1;
		// Links set whole, and the longest of them over its rest as mended.
		size_t Mended = 0;
		float LongestMended = 0.0f;
		// The longest mended link over its rest after the step.
		float LongestAfter = 0.0f;
		// Links left torn because they were longer than Rest x TearStretch
		// (only with `nearOnly`).
		size_t Skipped = 0;
		// Pieces before the mend, after it, and after the step.
		size_t PiecesBefore = 0, PiecesMended = 0, PiecesAfter = 0;
		// The fastest free particle at the end of the step before the mend
		// and of the step after it, studs/s. A scrap falling free is fast
		// either way, so `Kick` is the yank itself: the most any particle's
		// speed changed over the step after the mend.
		float FastestBefore = 0.0f, FastestAfter = 0.0f, Kick = 0.0f;
		// The furthest any particle moved over the step after the mend, in
		// studs: a solve can pull a scrap across in one step and still end
		// it slow, which `Kick` alone would miss.
		float Moved = 0.0f;
		// Of the mended links, how many the step after tore again.
		size_t Retorn = 0;
	};

	// The engine's Mend (`ClothSystem.cpp` K7) sets every torn link of the
	// lattice whole; with `nearOnly` it skips links longer than Rest x
	// TearStretch, as PS9 would.
	MendProbe ProbeMend(const Options &options, float wait, bool nearOnly);
}
