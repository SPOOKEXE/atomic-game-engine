// What is sent of an array of rows: a device that takes in no more than the runs named has
// the same rows at the end.

#include "raytrace/SentRows.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

TEST_SUITE_ID("engine.render.raytrace.sent")

using namespace engine::render;

namespace {
	struct Row {
		float Value = 0.0f;
		uint32_t Name = 0;
	};
}

TEST_CASE("only the rows that changed are sent, and the device has all of them", "[render][raytrace]") {
	std::mt19937 random(3);
	std::vector<Row> rows(300), device;
	SentRows<Row> sent;
	size_t moved = 0;
	const auto send = [&] {
		// Rows past the end of the ones before are whatever was in that memory.
		device.resize(std::max(device.size(), rows.size()), {-7.0f, 99});
		sent.Begin(rows.size());
		for (uint32_t index = 0; index < rows.size(); ++index)
			sent.Put(index, rows[index]);
		size_t count = 0;
		uint32_t end = 0;
		for (const GeometryRange &range : sent.Changed()) {
			CHECK(range.Count > 0);
			CHECK((end == 0 || range.First > end));
			end = range.First + range.Count;
			REQUIRE(end <= rows.size());
			std::copy_n(sent.Rows().begin() + range.First, range.Count, device.begin() + range.First);
			count += range.Count;
		}
		CHECK(std::memcmp(device.data(), rows.data(), rows.size() * sizeof(Row)) == 0);
		return count;
	};
	// Rows of nothing but zeros are sent like any others.
	CHECK(send() == 300);
	CHECK(send() == 0);
	rows[17].Value = 1.0f;
	CHECK(send() == 1);
	// A zero of the other sign is another row.
	rows[40].Value = -0.0f;
	rows[42].Name = 5;
	rows[200].Name = 6;
	CHECK(send() == 4);
	CHECK(sent.Changed().size() == 2);
	// Ones that went and came back are not taken for those that were there.
	rows.resize(100);
	CHECK(send() == 0);
	std::fill(device.begin() + 100, device.end(), Row{3.0f, 3});
	rows.resize(150);
	CHECK(send() == 50);
	rows.clear();
	CHECK(send() == 0);
	for (int step = 0; step < 200; ++step) {
		const size_t before = rows.size();
		if (step % 5 == 0) rows.resize(random() % 400);
		size_t changed = rows.size() > before ? rows.size() - before : 0;
		for (uint32_t change = random() % 8; change > 0 && !rows.empty(); --change, ++changed)
			rows[random() % rows.size()].Name = random();
		const size_t count = send();
		CHECK(count <= changed * 5);
		moved += count;
	}
	CHECK(moved > 0);
}
