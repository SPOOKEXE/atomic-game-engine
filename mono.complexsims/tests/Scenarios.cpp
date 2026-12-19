// The lab's scenarios run headless and held to what the engine's deform
// cases hold, and to the engine's measured numbers where the toy rigid world
// plays no part (cloth-remake.md, S9 and the S12 diagnosis).

#include "Scenarios.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <cstring>

using namespace complexsims;
using engine::deform::SolverKind;

namespace {
	Options Throw(const char *scenario, SolverKind solver, int rate, float speed) {
		Options o;
		o.Scenario = scenario;
		o.Solver = solver;
		o.Rate = rate;
		o.Speed = speed;
		return o;
	}

	const char *Name(SolverKind solver) {
		return solver == SolverKind::VBD ? "VBD" : "XPBD";
	}
}

TEST_CASE("the catch net holds its anchors and catches, and comes back as the engine's does", "[catch]") {
	const float speed = GENERATE(15.0f, 40.0f);
	const Summary r = Run(Throw("catch", SolverKind::XPBD, 60, speed));
	INFO("at " << speed << ": back " << r.Rebound << ", depth " << r.Depth << ", drift " << r.AnchorDrift);
	CHECK(r.AnchorDrift < 0.001f);
	CHECK_FALSE(r.Through);
	CHECK(r.Depth <= 2.5f);
	// The engine's case: back at 2.33 (15.6%) from 15 and 2.38 from 40, at the
	// default material. The ball is caught before the toy world's floor
	// matters, so the copy should give the same to the printed digits.
	CHECK(std::abs(r.Rebound - (speed == 15.0f ? 2.33f : 2.38f)) < 0.01f);
}

TEST_CASE("the closed catch net loses the entry as the engine's S12 diagnosis measured", "[catch]") {
	const SolverKind solver = GENERATE(SolverKind::XPBD, SolverKind::VBD);
	INFO(Name(solver));
	Options o = Throw("catch", solver, 60, 15.0f);
	o.Closed = true;
	const Summary r = Run(o);
	const double share = r.R / r.Entry;
	INFO("R " << share << ", back " << r.Rebound / r.Speed);
	REQUIRE(r.Hit);
	// The engine: R -0.969 back 0.125 under XPBD, -0.919 and 0.263 under VBD.
	CHECK(std::abs(share - (solver == SolverKind::XPBD ? -0.969 : -0.919)) < 0.002);
	CHECK(std::abs(r.Rebound / r.Speed - (solver == SolverKind::XPBD ? 0.125f : 0.263f)) < 0.002f);
}

TEST_CASE("a closed swinging sheet makes no energy past the meter's tolerance", "[energy]") {
	const SolverKind solver = GENERATE(SolverKind::XPBD, SolverKind::VBD);
	const int rate = GENERATE(60, 30);
	INFO(Name(solver) << " at " << rate << " ticks");
	Options o;
	o.Scenario = "swing";
	o.Solver = solver;
	o.Rate = rate;
	const Summary r = Run(o);
	const double scale = r.Energy.Scale;
	INFO("made at most " << r.MostMade / scale << " summed, " << r.MostStep / scale << " a step");
	// The engine's CLOSED_GROWTH: four times the largest remainder of a step
	// on the held sheet at rest. Only the step that built it is not judged.
	// Losing energy is allowed here: this holds only that none is made.
	REQUIRE(scale > 0.0);
	CHECK(r.Judged == 599);
	CHECK(r.MostMade / scale <= 2e-4);
}

TEST_CASE("the meter only reads: a metered catch ends on the bits of one that is not", "[energy]") {
	const SolverKind solver = GENERATE(SolverKind::XPBD, SolverKind::VBD);
	INFO(Name(solver));
	auto end = [&](bool metered) {
		Options o = Throw("catch", solver, 60, 15.0f);
		o.Metered = metered;
		o.Ticks = 60;
		Scene scene = MakeScene(o);
		while (!scene.Done())
			scene.Advance();
		return scene;
	};
	const Scene with = end(true), without = end(false);
	const auto &a = with.Net.System().Positions, &b = without.Net.System().Positions;
	REQUIRE(a.size() == b.size());
	CHECK(std::memcmp(a.data(), b.data(), a.size() * sizeof(a[0])) == 0);
	const Body &x = with.World.Bodies[size_t(with.Ball)], &y = without.World.Bodies[size_t(without.Ball)];
	CHECK(std::memcmp(&x.Position, &y.Position, sizeof(x.Position)) == 0);
	CHECK(std::memcmp(&x.Velocity, &y.Velocity, sizeof(x.Velocity)) == 0);
}

TEST_CASE("today's coupling makes energy on the fling sheet and carrying the ball does not", "[fling]") {
	const int rate = GENERATE(60, 30);
	const float speed = GENERATE(15.0f, 40.0f);
	INFO("XPBD at " << rate << " ticks, " << speed << " studs/s");
	Options o = Throw("fling", SolverKind::XPBD, rate, speed);
	// Made further out, so the ball's first tick is swept even at 40 studs/s
	// and 30 ticks (from 1.6 it would start that step inside the sheet).
	o.Spawn = 3.2f;
	const Summary today = Run(o);
	o.Coupling = Coupling::Carried;
	const Summary carried = Run(o);
	INFO(
		"today R " << today.R / today.Entry << " back " << today.Rebound / today.Speed << "; carried R "
				   << carried.R / carried.Entry << " back " << carried.Rebound / carried.Speed << " stretch "
				   << carried.MaxStretch
	);
	// U18: the ball told 1/substeps of what it gives makes several entries.
	CHECK(today.R / today.Entry > 5.0);
	// P13: over the hit, +0.01 of the entry or less. P14: back at 0.7 or
	// more, stretched 2 x at 15, never through, anchors within 0.001.
	CHECK(carried.R / carried.Entry <= 0.01);
	CHECK(carried.Rebound / carried.Speed >= 0.7f);
	if (speed == 15.0f) CHECK(carried.MaxStretch >= 2.0f);
	CHECK_FALSE(carried.Through);
	CHECK(carried.AnchorDrift < 0.001f);
}

TEST_CASE(
	"the slingshot reports its launch, and carrying the ball keeps the energy the band gives", "[slingshot]"
) {
	const float pull = GENERATE(2.0f, 3.0f, 4.0f);
	const SolverKind solver = GENERATE(SolverKind::XPBD, SolverKind::VBD);
	const int rate = GENERATE(60, 30);
	INFO(Name(solver) << " at " << rate << " ticks, pulled " << pull << " x");
	Options o;
	o.Scenario = "slingshot";
	o.Solver = solver;
	o.Rate = rate;
	o.Pull = pull;
	const Summary today = Run(o);
	o.Coupling = Coupling::Carried;
	const Summary carried = Run(o);
	for (const Summary *r : {&today, &carried}) {
		const Launch &l = r->Sling;
		INFO(
			"stored " << l.Stored << ", out " << l.ExitSpeed << " studs/s, efficiency " << l.Efficiency()
					  << ", most stretch " << r->MaxStretch
		);
		REQUIRE(l.Stored > 0.0);
		REQUIRE(l.ExitTick > l.Release);
		CHECK(l.Efficiency() > 0.0);
		CHECK(l.Efficiency() < 1.0);
		CHECK(r->MaxStretch >= pull);
		// Where the stored energy was at exit and what the split says went
		// add up: the meter's terms, the ball and band close the account.
		const Split &e = l.ToExit;
		const double held = l.Exit + l.BallRise * 9.81 + l.BandKinetic + l.BandElastic + l.BandRise;
		const double moved =
			e.R + e.Unjudged + e.Air - e.Damping - e.Springs - e.MaxSpeed - e.Torn + e.Place + e.Between;
		CHECK(std::abs(held - (l.Stored + moved)) <= 0.02 * l.Stored);
	}
	// The band slamming into a ball that waits out the step's substeps loses
	// most of the launch; carried, the ball keeps going with the pouch.
	CHECK(carried.Sling.Efficiency() > today.Sling.Efficiency());
	if (solver == SolverKind::XPBD) CHECK(carried.Sling.Efficiency() >= 0.3);
}

TEST_CASE("a free sheet and its ball carry what was thrown once the ball is carried", "[fling]") {
	const int substeps = GENERATE(1, 4, 8, 32);
	INFO("XPBD at " << substeps << " substeps");
	const FreeSheet today = FreeSheetProbe(SolverKind::XPBD, substeps, 1, Coupling::Today);
	const FreeSheet carried = FreeSheetProbe(SolverKind::XPBD, substeps, 1, Coupling::Carried);
	INFO("today " << today.Ball + today.Sheet << ", carried " << carried.Ball + carried.Sheet);
	// The engine's probe: 51.9, 69.0, 74.7 and 78.5 of 50 today.
	const double engine = substeps == 1 ? 51.9 : substeps == 4 ? 69.0 : substeps == 8 ? 74.7 : 78.5;
	CHECK(std::abs(today.Ball + today.Sheet - engine) < 0.06);
	// One substep has nothing to carry, so it is today's (the engine's 51.9,
	// 50.2 at 4 iterations: one substep's own error, not the coupling's).
	if (substeps == 1)
		CHECK(carried.Ball + carried.Sheet == today.Ball + today.Sheet);
	else
		CHECK(std::abs(carried.Ball + carried.Sheet - 50.0) <= 0.5);
}

TEST_CASE("every scenario runs to its end with finite readings", "[scenarios]") {
	for (const std::string &name : ScenarioNames()) {
		INFO(name);
		Options o;
		o.Scenario = name;
		Scene scene = MakeScene(o);
		REQUIRE(scene.Name == name);
		while (!scene.Done())
			scene.Advance();
		const Sample &last = scene.Samples.back();
		CHECK(std::isfinite(last.MaxStretch));
		CHECK(std::isfinite(last.Momentum.X + last.Momentum.Y + last.Momentum.Z));
		for (const Vector3 &p : scene.Net.System().Positions)
			REQUIRE(std::isfinite(p.X + p.Y + p.Z));
		// Every summary has a split over its window, on a real scale.
		const Split &e = scene.Result.Energy;
		CHECK(e.Steps > 0);
		CHECK(e.Scale > 0.0);
		CHECK_FALSE(e.ScaleName.empty());
		if (name == "tear") {
			CHECK(scene.Result.Torn > 0);
			// What the torn links held is a term of its own, not remainder.
			CHECK(e.Torn > 0.0);
			CHECK(std::abs(e.R) <= 0.2 * e.Scale);
		}
		if (name == "slingshot") CHECK(scene.Result.Sling.Exit > 0.0);
		// The trampoline catches the ball before the toy ground can take it.
		if (name == "trampoline") CHECK(e.Between >= -0.01 * e.Scale);
	}
}
