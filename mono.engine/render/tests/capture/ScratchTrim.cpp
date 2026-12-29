#include "capture/ScratchTrim.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

TEST_SUITE_ID("engine.render.scratchtrim")

using engine::render::ScratchTrim;

TEST_CASE("no scratch array stays at its peak after the trim period", "[render][scratch-trim]") {
	constexpr size_t PEAK = 1'000'000;
	constexpr size_t STEADY = 70'000;
	ScratchTrim trim;
	std::vector<uint32_t> rows(PEAK), order(STEADY, 7), small(1000);
	small.resize(10);
	const size_t smallRoom = small.capacity();
	uint64_t frame = 1;
	const auto round = [&] {
		trim.Begin(frame++);
		trim.Offer(rows);
		trim.Offer(order);
		trim.Offer(small);
	};

	round();
	rows.assign(STEADY, 3);
	const uint32_t *const steady = order.data();

	// The period that saw the peak ends with the room kept, the next one gives it back.
	for (uint64_t step = 0; step < 2 * ScratchTrim::PERIOD_FRAMES; ++step)
		round();
	CHECK(rows.capacity() < 2 * STEADY);
	CHECK(rows == std::vector<uint32_t>(STEADY, 3));

	// An array that uses its room keeps it, and so does one that is not worth the copy.
	CHECK(order.data() == steady);
	CHECK(small.capacity() == smallRoom);

	// A size that comes back within every period does not allocate again each time.
	rows.resize(PEAK);
	const uint32_t *const swinging = rows.data();
	for (uint64_t step = 0; step < 3 * ScratchTrim::PERIOD_FRAMES; ++step) {
		rows.resize(step % 2 == 0 ? STEADY : PEAK);
		round();
	}
	CHECK(rows.data() == swinging);

	// What is no longer used goes entirely.
	rows.clear();
	for (uint64_t step = 0; step < 2 * ScratchTrim::PERIOD_FRAMES; ++step)
		round();
	CHECK(rows.capacity() == 0);
}
