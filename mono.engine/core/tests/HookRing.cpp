#include <engine/core/HookRing.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <vector>

TEST_SUITE_ID("engine.core.hookring")
TEST_TIER("fast")

using engine::core::HookRing;

TEST_CASE("a hook ring keeps the newest records and counts the rest", "[hooks]") {
	HookRing<int, 3> ring;
	CHECK(ring.Size() == 0);
	CHECK_FALSE(ring.Take().has_value());

	for (int record = 1; record <= 5; record++)
		ring.Append(record);
	CHECK(ring.Copy() == std::vector<int>{3, 4, 5});
	CHECK(ring.Overwritten() == 2);

	// Taking frees a slot, so the next record replaces nothing.
	CHECK(ring.Take() == 3);
	ring.Append(6);
	CHECK(ring.Copy() == std::vector<int>{4, 5, 6});
	CHECK(ring.Overwritten() == 2);

	ring.Clear();
	CHECK(ring.Copy().empty());
	CHECK(ring.Overwritten() == 0);
	ring.Append(7);
	CHECK(ring.Copy() == std::vector<int>{7});
}

TEST_CASE("a hook ring refills after being drained before it was full", "[hooks]") {
	// Take moves a record out and leaves its slot, including a move-only one.
	HookRing<std::unique_ptr<int>, 3> ring;
	for (int round = 0; round < 4; round++) {
		ring.Append(std::make_unique<int>(round));
		ring.Append(std::make_unique<int>(round + 10));
		CHECK(**ring.Take() == round);
		CHECK(**ring.Take() == round + 10);
		CHECK_FALSE(ring.Take().has_value());
	}
	CHECK(ring.Overwritten() == 0);
}
