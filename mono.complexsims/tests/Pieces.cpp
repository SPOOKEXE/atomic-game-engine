// P1 of docs/system-plans/cloth-pieces.md (PS1): the piece finder agrees with
// itself under both link rules on every tear tick, repeats, runs only when
// something tore, and costs what the plan's budget allows.

#include "Pieces.hpp"

#include "Scenarios.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <string>
#include <vector>

using namespace complexsims;
using engine::deform::SolverKind;

TEST_CASE("a ring torn round a sheet's middle cuts one piece free under either rule", "[pieces]") {
	const PieceRule rule = GENERATE(PieceRule::Holds, PieceRule::StretchSeam);
	INFO((rule == PieceRule::Holds ? "Holds" : "Stretch and Seam"));
	// 32 x 32: the middle half is columns and rows 8 to 23, 16 x 16 = 256
	// particles whose lowest index is row 8, column 8: 8 x 32 + 8 = 264.
	const engine::deform::ParticleSystem sheet = MakeRingSheet(32);
	std::vector<uint32_t> labels;
	FindPieces(sheet, rule, labels);
	REQUIRE(labels.size() == 1024);
	const std::vector<Piece> pieces = ListPieces(sheet, labels);
	REQUIRE(pieces.size() == 2);
	CHECK(pieces[0].Id == 0);
	CHECK(pieces[0].Particles == 768);
	CHECK(pieces[1].Id == 264);
	CHECK(pieces[1].Particles == 256);
	CHECK(labels[8 * 32 + 8] == 264);
	CHECK(labels[23 * 32 + 23] == 264);
	CHECK(labels[7 * 32 + 8] == 0);
	CHECK(labels[1023] == 0);
	CHECK_FALSE(pieces[0].Held);
	CHECK_FALSE(pieces[1].Held);
}

namespace {
	// A run with the watch on, both rules' labels kept on every tick the
	// watch found again after the build.
	struct TearRun {
		std::vector<int> Ticks;
		std::vector<std::vector<uint32_t>> Labels;
		std::vector<size_t> Counts;
		size_t Finds = 0, TornTicks = 0, Disagreed = 0, Torn = 0;
	};

	TearRun RunWatched(const Options &options) {
		Scene scene = MakeScene(options);
		PieceWatch watch;
		watch.Update(scene.Net);
		TearRun run;
		std::vector<uint32_t> holds;
		size_t lastTorn = scene.Net.TornLinks();
		while (!scene.Done()) {
			const Sample &s = scene.Advance();
			// What the watch should have seen, read off the samples.
			if (s.Torn != lastTorn) ++run.TornTicks;
			lastTorn = s.Torn;
			if (!watch.Update(scene.Net)) continue;
			FindPieces(scene.Net.System(), PieceRule::Holds, holds);
			if (holds != watch.Labels) ++run.Disagreed;
			run.Ticks.push_back(s.Tick);
			run.Labels.push_back(watch.Labels);
			run.Counts.push_back(watch.Count);
		}
		run.Finds = watch.Finds;
		run.Torn = lastTorn;
		return run;
	}

	Options Tearing(const char *scenario, SolverKind solver, int rate) {
		Options o;
		o.Scenario = scenario;
		o.Solver = solver;
		o.Rate = rate;
		// The plan's trampoline probe (K23): carried, TearStretch 1.5, 30 studs/s.
		if (std::string(scenario) == "trampoline") {
			o.Coupling = Coupling::Carried;
			o.TearStretch = 1.5f;
			o.Speed = 30.0f;
		}
		return o;
	}
}

TEST_CASE(
	"both piece rules give the same labels on every tear tick, two runs give the same, and the finder runs "
	"only when the torn count moves",
	"[pieces]"
) {
	const char *scenario = GENERATE("tear", "trampoline");
	const SolverKind solver = GENERATE(SolverKind::XPBD, SolverKind::VBD);
	const int rate = GENERATE(60, 30);
	INFO(scenario << ", " << (solver == SolverKind::VBD ? "VBD" : "XPBD") << ", " << rate << " ticks");
	const Options options = Tearing(scenario, solver, rate);
	const TearRun first = RunWatched(options);
	INFO(
		first.Torn << " torn over " << first.TornTicks << " tear ticks, "
				   << (first.Counts.empty() ? size_t(0) : first.Counts.back()) << " pieces at the end"
	);
	REQUIRE(first.Torn > 0);
	REQUIRE(first.TornTicks > 0);
	// U1: Stretch and Seam alone give the pieces `Holds` gives.
	CHECK(first.Disagreed == 0);
	// The build's find and one per tick whose torn count moved, no more.
	CHECK(first.Finds == 1 + first.TornTicks);
	CHECK(first.Ticks.size() == first.TornTicks);
	const TearRun second = RunWatched(options);
	CHECK(second.Ticks == first.Ticks);
	CHECK(second.Labels == first.Labels);
}

TEST_CASE("a cloth that never tears is found once, as built, in one piece", "[pieces]") {
	Options o;
	o.Scenario = "catch";
	Scene scene = MakeScene(o);
	PieceWatch watch;
	watch.Update(scene.Net);
	while (!scene.Done()) {
		scene.Advance();
		watch.Update(scene.Net);
	}
	CHECK(watch.Finds == 1);
	CHECK(watch.Count == 1);
	const std::vector<Piece> pieces = ListPieces(scene.Net.System(), watch.Labels);
	REQUIRE(pieces.size() == 1);
	CHECK(pieces[0].Id == 0);
	CHECK(pieces[0].Particles == 32 * 24);
	CHECK(pieces[0].Held);
}

TEST_CASE("the piece finder costs at most twice the plan's scratch union-find", "[pieces][cost]") {
	// The plan's scratch numbers (cloth-pieces.md budget row): a union-find
	// over a grid's row and column links with one ring torn, g++ -O2, best of
	// 50, in us. This lattice also has Shear and Bend links to pass over, six
	// links a particle of 20 bytes each. Only the kept rule (Stretch and
	// Seam, U1) is held to it; `Holds` joins twice the links and is printed
	// beside it.
	struct Size {
		uint32_t Across;
		double Scratch;
	};
	const Size size = GENERATE(Size{32, 2.5}, Size{64, 10.3}, Size{128, 44.0}, Size{256, 175.0});
	const PieceRule rule = GENERATE(PieceRule::StretchSeam, PieceRule::Holds);
	const double us = double(PieceFindCost(size.Across, rule, 50)) * 1e-3;
	UNSCOPED_INFO(
		size.Across << " x " << size.Across << ", "
					<< (rule == PieceRule::Holds ? "Holds" : "Stretch and Seam") << ": " << us
					<< " us, scratch " << size.Scratch
	);
	if (rule == PieceRule::StretchSeam) CHECK(us <= 2.0 * size.Scratch);
}
