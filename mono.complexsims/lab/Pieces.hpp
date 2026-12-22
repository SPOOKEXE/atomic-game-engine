#pragma once

// Cloth pieces (docs/system-plans/cloth-pieces.md, PS1): the connected sets of
// particles a torn cloth still holds together, each named by its lowest
// particle index.
//
//     PieceWatch watch;
//     while (!scene.Done()) {
//         scene.Advance();
//         if (watch.Update(scene.Net)) // found again: the torn count moved
//             watch.Pieces.size();
//     }
//
// Lab only: the engine has no pieces yet. The finder here is the one PS3 is to
// put in `ParticleSystem::Step`; the lab cannot hook the step, so `PieceWatch`
// runs it after a tick whose torn count changed.

#include "Cloth.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace complexsims {

	// Which whole links tie two particles into one piece.
	enum class PieceRule : uint8_t {
		// The engine's `Holds` (ParticleSystem.cpp): Stretch, Shear and Seam.
		Holds,
		// Stretch and Seam only: half the links joined, and the same pieces,
		// since a tear leaves a Shear link whole only with a whole way round
		// it (`TearAcrossCuts`). Measured equal on every tear tick of `tear`
		// and `trampoline` (U1, tests/Pieces.cpp), so it is the one kept.
		StretchSeam,
	};

	// Each particle's piece in `labels` (resized to the particle count): the
	// lowest particle index joined to it over whole links of `rule`. A
	// union-find over the links in link order that keeps the lower root, then
	// one pass giving each particle its root, so the labels depend on nothing
	// but which links are whole.
	void FindPieces(const deform::ParticleSystem &system, PieceRule rule, std::vector<uint32_t> &labels);

	// One piece: its id (lowest particle), its particle count, and whether an
	// anchor or a zero inverse mass holds any of its particles.
	struct Piece {
		uint32_t Id = 0;
		uint32_t Particles = 0;
		bool Held = false;
	};

	// The pieces `labels` name, by id, held as the system is now.
	std::vector<Piece> ListPieces(const deform::ParticleSystem &system, std::span<const uint32_t> labels);

	// A cloth's labels, found again only on a tick its torn count changed (a
	// tear; the lab has no Mend). The first `Update` finds them as built.
	// Held flags are read when asked (`ListPieces(system, Labels)`): the lab's
	// anchors reach the system only as each step begins, and a release drops
	// them without a tear.
	struct PieceWatch {
		PieceRule Rule = PieceRule::StretchSeam;
		std::vector<uint32_t> Labels;
		size_t Count = 0;
		// How many times the finder ran, and how long the last run and all of
		// them took.
		size_t Finds = 0;
		uint64_t LastNanoseconds = 0, TotalNanoseconds = 0;

		// True when it found the pieces again.
		bool Update(const Cloth &cloth);

	  private:
		size_t SeenTorn = SIZE_MAX;
	};

	// Best of `repeats` runs of `FindPieces` under `rule`, in ns, on a
	// `across` x `across` lattice with a ring of links torn round its middle
	// half (two pieces), as the plan's scratch budget was measured; the
	// lattice has every link kind, so a rule also skips the ones it ignores.
	uint64_t PieceFindCost(uint32_t across, PieceRule rule, int repeats);

	// That lattice: every link with one end in columns and rows
	// [across / 4, 3 across / 4) and one outside torn.
	deform::ParticleSystem MakeRingSheet(uint32_t across);
}
