#include <engine/core/TestHook.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.core.testhook")
TEST_TIER("fast")

#if ENGINE_TEST_HOOKS

namespace {
	ENGINE_TEST_HOOK(ProbeFailure, "test.probe-failure");
}

TEST_CASE("a test hook acts only while armed", "[hooks]") {
	CHECK(ProbeFailure.Name() == "test.probe-failure");
	CHECK_FALSE(ProbeFailure.Armed());
	CHECK_FALSE(ProbeFailure.ArmedWith(0));

	ProbeFailure.Arm(2);
	CHECK(ProbeFailure.Armed());
	CHECK(ProbeFailure.ArmedWith(2));
	CHECK_FALSE(ProbeFailure.ArmedWith(1));
	CHECK(ProbeFailure.Value() == 2);

	// One boundary consumes it, the next does not.
	CHECK(ProbeFailure.Consume());
	CHECK_FALSE(ProbeFailure.Consume());

	ProbeFailure.Arm();
	ProbeFailure.Disarm();
	CHECK_FALSE(ProbeFailure.Armed());
}

#else

TEST_CASE("a build without test hooks never arms one", "[hooks]") {
	ENGINE_TEST_HOOK(ProbeFailure, "test.probe-failure");
	STATIC_CHECK_FALSE(ProbeFailure.Armed());
	STATIC_CHECK_FALSE(ProbeFailure.Consume());
}

#endif
