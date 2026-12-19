// A case allowed to fail, and failing, for the execution case `a suite whose
// one case may fail and does is green`. A suite holding such a case must stay
// green: deform keeps two as the record of promises not yet met.

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("tools.testrunner.expected-failure")

TEST_CASE("a case allowed to fail fails", "[fixture][!mayfail]") {
	FAIL_CHECK("this failure is expected; the runner must read the suite as green");
}
