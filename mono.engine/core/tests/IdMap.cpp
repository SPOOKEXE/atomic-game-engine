// The flat map answers as a node map does through a long run of edits.

#include <engine/core/IdMap.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <random>
#include <unordered_map>

TEST_SUITE_ID("engine.core.idmap")
TEST_TIER("fast")

using engine::core::IdMap;

TEST_CASE("a flat id map agrees with a node map", "[idmap]") {
	IdMap map;
	std::unordered_map<uint64_t, uint32_t> model;
	CHECK(map.Find(7) == IdMap::NOTHING);
	CHECK_FALSE(map.Erase(7));

	// Few enough ids that most edits meet one that is held, with the high half
	// varied as an entity's generation is.
	std::mt19937 random(3);
	for (int step = 0; step < 60000; step++) {
		const uint64_t id = ((uint64_t{random() % 3} + 1) << 32) | (random() % 1500);
		// Fills, then drains.
		if (random() % 10 < (step < 30000 ? 7u : 3u)) {
			const auto value = static_cast<uint32_t>(step);
			map.Set(id, value);
			model[id] = value;
		} else {
			REQUIRE(map.Erase(id) == (model.erase(id) != 0));
		}
		REQUIRE(map.Size() == model.size());
		if (step % 5000 != 0) continue;
		for (uint64_t generation = 1; generation <= 3; generation++)
			for (uint64_t index = 0; index < 1500; index++) {
				const auto found = model.find((generation << 32) | index);
				REQUIRE(
					map.Find((generation << 32) | index) ==
					(found == model.end() ? IdMap::NOTHING : found->second)
				);
			}
	}

	map.Set(0, 5);
	CHECK_FALSE(map.Contains(0));
	map.Clear();
	CHECK(map.Size() == 0);
	for (const auto &[id, value] : model)
		REQUIRE_FALSE(map.Contains(id));
	map.Set(9, 1);
	CHECK(map.Find(9) == 1);
}
