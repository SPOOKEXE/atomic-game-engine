// What a cloth step costs under each solver, at 4 substeps of 3 iterations.
// `docs/system-plans/cloth-performance.md` holds what was measured, and
// `ClothReplay.cpp` runs the cloths of the demos.
//
// Each case is a lattice hanging from its top edge over a ball it drapes on,
// stepped at sixty hertz after a second of settling, so contact, tethers and
// the multipliers' warm start are all in what is measured. The VBD rows run
// on the job system and, as `serial`, with every dispatch forced inline. The
// `pieces found` rows time `ParticleSystem::FindPieces` alone, which a step
// runs only when something tore.

#include <engine/deform/Lattice.hpp>
#include <engine/deform/ParticleSystem.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/testing/Bench.hpp>

#include <map>
#include <memory>
#include <tuple>

TEST_SUITE_ID("engine.deform.bench.cloth-solvers")

using namespace engine::deform;
using engine::testing::Consume;

namespace cloth_bench {
	// Started once for the whole binary: starting a pool inside a measured body
	// would measure the pool.
	struct Pool {
		Pool() {
			engine::parallel::Jobs::Start(0);
		}
		~Pool() {
			engine::parallel::Jobs::Stop();
		}
	};
	const Pool Workers;

	constexpr float TICK = 1.0f / 60.0f;

	struct Hanging {
		ParticleSystem System;
		Settings Step;
		Collider Ball;
	};

	Settings SettingsFor(SolverKind solver, bool self) {
		Settings settings;
		settings.Solver = solver;
		settings.Substeps = 4;
		settings.Iterations = 3;
		settings.Thickness = 0.02f;
		settings.SelfCollision = self;
		return settings;
	}

	// A 4 x 4 lattice of `side` particles a side pinned along its top edge
	// over a ball of radius 1, settled for a second; built once per case and
	// kept, so each sample continues the same motion.
	Hanging &Built(uint32_t side, SolverKind solver, bool self) {
		static std::map<std::tuple<uint32_t, SolverKind, bool>, std::unique_ptr<Hanging>> built;
		auto &slot = built[{side, solver, self}];
		if (slot) return *slot;
		slot = std::make_unique<Hanging>();
		LatticeShape shape;
		shape.Columns = shape.Rows = side;
		shape.Width = shape.Height = 4.0f;
		shape.Frame = engine::core::CFrame(Vector3(0, 1.5f, -1.0f));
		const Lattice lattice = BuildLattice(slot->System, shape);
		std::vector<uint32_t> held = lattice.Edge(LatticeEdge::Top);
		for (const uint32_t p : held)
			slot->System.Anchors.push_back({p, slot->System.Positions[p], 1.0f, {}});
		slot->System.Tether(held, TetherSlack(shape.Elasticity), false);
		slot->Ball.Size = Vector3(1, 0, 0);
		slot->Step = SettingsFor(solver, self);
		for (int i = 0; i < 60; ++i)
			slot->System.Step(TICK, slot->Step, std::span(&slot->Ball, 1));
		return *slot;
	}

	void Run(uint32_t side, SolverKind solver, bool self, int steps) {
		Hanging &hanging = Built(side, solver, self);
		for (int i = 0; i < steps; ++i)
			Consume(hanging.System.Step(TICK, hanging.Step, std::span(&hanging.Ball, 1)));
	}

	void Serial(uint32_t side, SolverKind solver, bool self, int steps) {
		engine::parallel::SetForceSerialCompute(true);
		Run(side, solver, self, steps);
		engine::parallel::SetForceSerialCompute(false);
	}

	// A lattice of `side` particles a side with every link from its middle
	// half (by column and row) out torn: two pieces, the cut the piece
	// finder's budget is set on (cloth-pieces.md P2). Built once a size.
	ParticleSystem &RingCut(uint32_t side) {
		static std::map<uint32_t, std::unique_ptr<ParticleSystem>> built;
		auto &slot = built[side];
		if (slot) return *slot;
		slot = std::make_unique<ParticleSystem>();
		LatticeShape shape;
		shape.Columns = shape.Rows = side;
		const Lattice lattice = BuildLattice(*slot, shape);
		auto inside = [&](uint32_t p) {
			const uint32_t column = (p - lattice.First) % side, row = (p - lattice.First) / side;
			return column >= side / 4 && column < 3 * side / 4 && row >= side / 4 && row < 3 * side / 4;
		};
		for (Link &link : slot->Links)
			if (inside(link.A) != inside(link.B)) link.Torn = true;
		return *slot;
	}

	void FindPiecesOf(uint32_t side, int finds) {
		ParticleSystem &system = RingCut(side);
		for (int i = 0; i < finds; ++i) {
			system.FindPieces();
			Consume(system.PieceCount);
		}
	}
}

using namespace cloth_bench;

BENCH("XPBD · 32 x 32", 20) {
	Run(32, SolverKind::XPBD, false, 20);
}

BENCH("VBD · 32 x 32", 20) {
	Run(32, SolverKind::VBD, false, 20);
}

BENCH("VBD · 32 x 32 serial", 20) {
	Serial(32, SolverKind::VBD, false, 20);
}

BENCH("XPBD · 32 x 32 self collision", 20) {
	Run(32, SolverKind::XPBD, true, 20);
}

BENCH("VBD · 32 x 32 offset self contact", 20) {
	Run(32, SolverKind::VBD, true, 20);
}

BENCH("VBD · 32 x 32 offset self contact serial", 20) {
	Serial(32, SolverKind::VBD, true, 20);
}

BENCH("XPBD · 64 x 64", 10) {
	Run(64, SolverKind::XPBD, false, 10);
}

BENCH("VBD · 64 x 64", 10) {
	Run(64, SolverKind::VBD, false, 10);
}

BENCH("VBD · 64 x 64 serial", 10) {
	Serial(64, SolverKind::VBD, false, 10);
}

BENCH("XPBD · 64 x 64 self collision", 10) {
	Run(64, SolverKind::XPBD, true, 10);
}

BENCH("VBD · 64 x 64 offset self contact", 10) {
	Run(64, SolverKind::VBD, true, 10);
}

BENCH("VBD · 64 x 64 offset self contact serial", 10) {
	Serial(64, SolverKind::VBD, true, 10);
}

BENCH("VBD · 128 x 128", 2) {
	Run(128, SolverKind::VBD, false, 2);
}

BENCH("VBD · 128 x 128 serial", 2) {
	Serial(128, SolverKind::VBD, false, 2);
}

BENCH("pieces found · 32 x 32 cut in a ring", 200) {
	FindPiecesOf(32, 200);
}

BENCH("pieces found · 64 x 64 cut in a ring", 100) {
	FindPiecesOf(64, 100);
}

BENCH("pieces found · 128 x 128 cut in a ring", 50) {
	FindPiecesOf(128, 50);
}

BENCH("pieces found · 256 x 256 cut in a ring", 20) {
	FindPiecesOf(256, 20);
}
