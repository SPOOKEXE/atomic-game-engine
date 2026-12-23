#include "resources/TextureResidencyPlan.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

TEST_SUITE_ID("engine.render.textureresidencyplan")

using namespace engine::render::detail;

namespace {
	// A square texture's chain at four bytes a texel: the bytes from each level down.
	std::vector<size_t> Chain(uint32_t side) {
		std::vector<size_t> bytes;
		for (; side > 0; side /= 2)
			bytes.push_back(size_t(side) * side * 4);
		for (size_t level = bytes.size() - 1; level-- > 0;)
			bytes[level] += bytes[level + 1];
		return bytes;
	}

	size_t Total(const std::vector<ResidencyItem> &items) {
		size_t total = 0;
		for (const auto &item : items)
			total += item.ChainBytes[item.Target];
		return total;
	}
}

TEST_CASE("mip residency gives up unwanted detail first and settles", "[render][streaming]") {
	const auto chain = Chain(1024);
	const auto item = [&](uint32_t resident, uint32_t wanted, bool asked, float priority) {
		return ResidencyItem{
			.ChainBytes = chain,
			.Resident = resident,
			.Wanted = wanted,
			.Soon = wanted,
			.Base = 4,
			.Tail = 7,
			.Asked = asked,
			.Priority = priority,
		};
	};
	const size_t plenty = chain[0] * 16;

	// Room for all: what is asked for comes, what is already finer stays, what nobody asks for goes.
	std::vector items{item(4, 0, true, 9), item(1, 3, true, 5), item(0, 4, false, 1)};
	const size_t planned = PlanResidency(items, 1000, plenty);
	CHECK(planned == 1000 + Total(items));
	CHECK(items[0].Target == 0);
	CHECK(items[1].Target == 1);
	CHECK(items[2].Target == 4);

	// Tight: the second gives up what it does not need before the first gives up what it does.
	items = {item(0, 0, true, 9), item(0, 3, true, 5)};
	const size_t tight = chain[0] + chain[3] + chain[0] / 4;
	CHECK(PlanResidency(items, 0, tight) <= tight);
	CHECK(items[0].Target == 0);
	CHECK(items[1].Target == 3);

	// What is only wanted soon goes before anything that is wanted now, however much it is worth.
	items = {item(0, 0, true, 1), item(0, 3, true, 9)};
	items[1].Soon = 0;
	CHECK(PlanResidency(items, 0, plenty) == chain[0] * 2);
	CHECK(PlanResidency(items, 0, tight) <= tight);
	CHECK(items[0].Target == 0);
	CHECK(items[1].Target == 3);

	// Tighter: the least wanted goes coarse first, and only then anything below its base.
	items = {item(0, 0, true, 9), item(0, 0, true, 5), item(0, 0, true, 1)};
	const size_t some = chain[1] * 2 + chain[2] + chain[0] / 4;
	CHECK(PlanResidency(items, 0, some) <= some);
	CHECK(items[0].Target <= items[1].Target);
	CHECK(items[1].Target <= items[2].Target);
	CHECK(items[2].Target <= 4);
	const size_t scraps = chain[6] * 3 + chain[0] / 4;
	CHECK(PlanResidency(items, 0, scraps) <= scraps);
	CHECK(std::all_of(items.begin(), items.end(), [](const auto &row) { return row.Target > 4; }));
	// Not even the tails fit: the answer says so.
	CHECK(PlanResidency(items, chain[0], chain[0]) > chain[0]);
	CHECK(items[0].Target == 7);

	// Reaching the plan changes nothing about it, at any budget.
	for (size_t budget = scraps; budget < plenty; budget += chain[0] / 3) {
		items = {item(4, 0, true, 9), item(4, 1, true, 5), item(4, 2, true, 3), item(4, 4, false, 0)};
		(void)PlanResidency(items, 0, budget);
		const auto first = items;
		for (auto &row : items)
			row.Resident = row.Target;
		(void)PlanResidency(items, 0, budget);
		for (size_t index = 0; index < items.size(); ++index)
			CHECK(items[index].Target == first[index].Target);
	}
}
