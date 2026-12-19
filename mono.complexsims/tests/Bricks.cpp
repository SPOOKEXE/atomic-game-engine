// cloth-remake.md S19 in the lab, under XPBD with the part carried: bricks
// fired at the bench's 10 to 120 studs/s pass a taut Spring trampoline unless
// a carried group takes more substeps while a part or its cloth moves fast,
// and a contact loss on the way out catches a ball dead at 0 and leaves the
// fling's own rebound at 1 or under a rest speed.

#include "Bricks.hpp"
#include "Scenarios.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

using namespace complexsims;
using engine::deform::SolverKind;

TEST_CASE(
	"fast bricks pass a carried Spring trampoline, and none does with substeps raised for fast parts", "[bricks]"
) {
	const int rate = GENERATE(60, 30);
	INFO("XPBD at " << rate << " ticks");
	BrickOptions o;
	o.Rate = rate;
	o.Settling = 0.1f;
	const BrickRun before = FireBricks(o);
	CHECK(before.Through > 0);
	o.FastShare = 0.25f;
	const BrickRun after = FireBricks(o);
	CHECK(after.Through == 0);
}

TEST_CASE("a contact loss on the way out catches a ball dead at 0 and keeps the fling at 1", "[bricks]") {
	const float speed = GENERATE(15.0f, 40.0f);
	INFO("P14's sheet, XPBD carried, 60 ticks, " << speed << " studs/s");
	Options o;
	o.Scenario = "fling";
	o.Coupling = Coupling::Carried;
	o.Speed = speed;
	o.Spawn = 3.2f;
	const float own = Run(o).Rebound / speed;
	o.ContactBounce = 0.0f;
	const Summary dead = Run(o);
	CHECK(dead.Rebound / speed <= 0.05f);
	CHECK_FALSE(dead.Through);
	o.ContactBounce = 1.0f;
	CHECK(Run(o).Rebound / speed == own);
	o.ContactBounce.reset();
	o.RestSpeed = 1.0f;
	CHECK(Run(o).Rebound / speed == own);
}
