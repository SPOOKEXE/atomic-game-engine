#include <engine/core/GrowingArray.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <new>
#include <numeric>

TEST_SUITE_ID("engine.core.growingarray")

using engine::core::GrowingArray;

TEST_CASE("an array that grows keeps its values where they are") {
	constexpr size_t MOST = size_t{64} << 20;
	GrowingArray<uint32_t> array(MOST);
	CHECK(array.empty());
	CHECK(array.HeldBytes() == 0);

	array.resize(1000);
	std::iota(array.begin(), array.end(), 0u);
	const uint32_t *const stood = array.data();
	// Uneven steps, across the borders of what is taken from the system at once.
	while (array.size() < (size_t{8} << 20)) {
		const size_t from = array.size();
		array.resize(from + from / 3 + 77);
		std::iota(array.begin() + from, array.end(), uint32_t(from));
	}
	bool same = true;
	for (size_t at = 0; at < array.size(); ++at)
		same &= array.data()[at] == uint32_t(at);
	CHECK(same);
#if !defined(__EMSCRIPTEN__)
	CHECK(array.data() == stood);
	// Addresses are kept for all of it, and memory only for what is in it.
	CHECK(array.HeldBytes() < array.size() * sizeof(uint32_t) + (size_t{2} << 20));
#endif

	const size_t held = array.HeldBytes();
	array.clear();
	CHECK(array.empty());
	CHECK(array.HeldBytes() == held);
	array.resize(MOST);
	array.data()[MOST - 1] = 7;
	CHECK(array.data()[MOST - 1] == 7);
	CHECK_THROWS_AS(array.resize(MOST + 1), std::bad_alloc);
	CHECK(array.size() == MOST);
}
