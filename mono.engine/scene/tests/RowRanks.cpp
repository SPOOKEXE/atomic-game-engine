#include <engine/core/Name.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/RowFacts.hpp>
#include <engine/scene/RowRanks.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

TEST_SUITE_ID("engine.scene.rowranks")
TEST_DEPENDS("engine.scene.drawinstance")

using engine::scene::DrawInstance;
using engine::scene::RowFacts;
using engine::scene::RowRanks;

// Rows join, leave by the last one that takes their place, and change their look. Whoever was
// not touched stands to all others that were not as before.
TEST_CASE("no row that comes, goes or changes has two others trade ranks", "[scene][drawinstance]") {
	std::mt19937 random(20270101);
	const auto below = [&](uint32_t count) { return uint32_t(random() % count); };
	std::vector<engine::core::Name> meshes;
	for (int mesh = 0; mesh < 12; mesh++)
		meshes.emplace_back("ranks." + std::to_string(mesh));
	const auto dress = [&](DrawInstance &row) {
		row.Mesh = meshes[below(12)];
		row.SpecularFactor = float(below(6)) * 0.1f;
		row.MaterialParameterMask = below(3) == 0 ? 1 : 0;
		row.MaterialParameters[0] = float(below(1000));
	};
	uint64_t source = 1;
	std::vector<DrawInstance> rows(3000);
	for (DrawInstance &row : rows) {
		row.Source = source++;
		dress(row);
	}

	RowRanks alone, helped, unpromised;
	RowFacts facts;
	uint64_t promise = 1;
	const auto readAll = [&](uint64_t from, const std::vector<uint32_t> &written) {
		(void)facts.Read(rows, promise, from, written);
		const RowFacts *known = facts.Read(rows, promise, from, written);
		alone.Read(rows, promise, from, written);
		helped.Read(rows, promise, from, written, known);
		unpromised.Read(rows, 0);
	};
	readAll(0, {});

	std::vector<uint64_t> before;
	for (int step = 0; step < 300; step++) {
		before.clear();
		for (const uint32_t row : alone.Rows())
			before.push_back(rows[row].Source);
		std::vector<uint32_t> written;
		std::unordered_set<uint64_t> touched;
		// Now and then so many that all are ranked again.
		const uint32_t edits = step % 40 == 39 ? 900 : below(8);
		for (uint32_t edit = 0; edit < edits; edit++) {
			const uint32_t row = below(uint32_t(rows.size()));
			switch (below(4)) {
			case 0:
				touched.insert(rows[row].Source);
				rows[row] = rows.back();
				rows.pop_back();
				written.push_back(row);
				break;
			case 1:
				written.push_back(uint32_t(rows.size()));
				rows.emplace_back().Source = source++;
				touched.insert(rows.back().Source);
				dress(rows.back());
				break;
			case 2:
				touched.insert(rows[row].Source);
				dress(rows[row]);
				written.push_back(row);
				break;
			default:
				// A tint and the values of an authored shader say nothing about the order.
				rows[row].Tint = {float(below(9)) / 9.0f, 0.0f, 1.0f};
				rows[row].MaterialParameters[0] = float(below(1000));
				written.push_back(row);
			}
		}
		const uint64_t from = promise++;
		readAll(from, written);

		INFO("step " << step);
		REQUIRE(alone.Count() == rows.size());
		REQUIRE(alone.Rows().size() == rows.size());
		REQUIRE(std::ranges::equal(alone.Rows(), helped.Rows()));
		REQUIRE(std::ranges::equal(alone.Rows(), unpromised.Rows()));
		std::vector<uint64_t> after;
		std::unordered_set<uint64_t> looks;
		for (uint32_t rank = 0; rank < rows.size(); rank++) {
			const uint32_t row = alone.Rows()[rank];
			REQUIRE(alone.RankOf(row) == rank);
			if (!touched.contains(rows[row].Source)) after.push_back(rows[row].Source);
			// Those of one look are neighbours.
			const uint64_t look = engine::scene::LookBesideValues(rows[row]);
			if (rank == 0 || look != engine::scene::LookBesideValues(rows[alone.Rows()[rank - 1]]))
				REQUIRE(looks.insert(look).second);
		}
		std::erase_if(before, [&](uint64_t one) { return touched.contains(one); });
		REQUIRE(before == after);

		// A part of them in any order comes out in the order of the ranks, and one that the
		// ranks do not know behind it.
		std::vector<uint32_t> some;
		for (uint32_t row = 0; row < rows.size(); row++)
			if (below(3) == 0) some.push_back(row);
		std::ranges::shuffle(some, random);
		std::vector<uint32_t> wanted = some;
		std::ranges::sort(wanted, {}, [&](uint32_t row) { return alone.RankOf(row); });
		some.insert(some.begin(), uint32_t(rows.size()));
		wanted.push_back(uint32_t(rows.size()));
		alone.Sort(some);
		REQUIRE(some == wanted);
	}
}

// A place whose materials go from value to value does not keep a number for each of them.
TEST_CASE("looks that are gone are forgotten and the others keep their order", "[scene][drawinstance]") {
	std::vector<DrawInstance> rows(64);
	for (uint32_t row = 0; row < rows.size(); row++) {
		rows[row].Source = 1 + row;
		rows[row].SpecularFactor = 1.0f + float((row * 7) % 5);
	}
	RowRanks ranks;
	ranks.Read(rows, 1);
	std::vector<uint32_t> first(ranks.Rows().begin(), ranks.Rows().end());
	std::erase(first, 9u);
	const std::vector<uint32_t> written{9};
	for (uint64_t promise = 2; promise < 10'000; promise++) {
		rows[9].SpecularFactor = 10.0f + float(promise);
		ranks.Read(rows, promise, promise - 1, written);
		REQUIRE(ranks.Rows().back() == 9);
		REQUIRE(std::ranges::equal(ranks.Rows().first(63), first));
	}
}
