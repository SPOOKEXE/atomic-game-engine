// A tree fed one change at a time answers as a grid built over what is left.

#include <engine/spatial/HashGrid.hpp>
#include <engine/spatial/ProxyTree.hpp>
#include <engine/spatial/Query.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <random>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.spatial.proxytree")
TEST_DEPENDS("engine.spatial.dynamicbvh")
TEST_DEPENDS("engine.spatial.query")
TEST_TIER("fast")

using engine::core::AABB;
using engine::core::Ray;
using engine::core::Vector3;
using engine::spatial::HashGrid;
using engine::spatial::LayerMask;
using engine::spatial::Proxy;
using engine::spatial::ProxyTree;
using engine::spatial::QueryResult;
using engine::spatial::TraversalBudget;

namespace {
	using Ids = std::vector<uint64_t>;

	template <class Index> Ids Overlapping(const Index &index, const AABB &box, LayerMask mask) {
		Ids found(4096);
		const QueryResult result = engine::spatial::OverlapBox(index, box, mask, found);
		REQUIRE_FALSE(result.Overflowed);
		found.resize(result.Written);
		std::sort(found.begin(), found.end());
		return found;
	}

	template <class Index> Ids Swept(const Index &index, const AABB &box, const Vector3 &motion) {
		Ids found(4096);
		found.resize(engine::spatial::ShapeCast(index, box, motion, LayerMask::All(), found).Written);
		std::sort(found.begin(), found.end());
		return found;
	}

	// The nearest box along a ray, smallest id first among equals.
	template <class Index> std::pair<float, uint64_t> Nearest(const Index &index, const Ray &ray) {
		std::pair<float, uint64_t> nearest{1000.0f, 0};
		engine::spatial::CastRay(
			index, ray, 1000.0f, LayerMask::All(), [&](const Proxy &proxy, float entry, float) {
				nearest = std::min(nearest, {entry, proxy.Id});
				return nearest.first;
			}
		);
		return nearest;
	}
}

TEST_CASE("a tree edited a proxy at a time agrees with a grid built over the rest", "[proxytree]") {
	std::mt19937 random(7);
	const auto between = [&](float low, float high) {
		return low + (high - low) * static_cast<float>(random() % 100000) / 100000.0f;
	};
	const auto point = [&] { return Vector3{between(-40, 40), between(-4, 4), between(-40, 40)}; };
	const auto box = [&] {
		const float size = random() % 20 == 0 ? 15.0f : 1.0f;
		return AABB::FromCentre(point(), Vector3{between(0, size), between(0, size), between(0, size)});
	};

	ProxyTree tree;
	std::map<uint32_t, Proxy> held;
	uint64_t next = 1;
	for (int round = 0; round < 60; round++) {
		for (int edit = 0; edit < 80; edit++) {
			const uint32_t choice = random() % 10;
			// Grows for the first half, shrinks to nothing after it.
			if (held.empty() || choice < (round < 30 ? 6u : 2u)) {
				const Proxy proxy{next++, box(), LayerMask{1u << (random() % 3)}};
				const uint32_t leaf = tree.Insert(proxy);
				REQUIRE(held.emplace(leaf, proxy).second);
				continue;
			}
			auto at = held.begin();
			std::advance(at, static_cast<long>(random() % held.size()));
			if (choice < 8) {
				tree.Remove(at->first);
				held.erase(at);
			} else {
				const Vector3 step = choice == 8 ? Vector3{0.1f, 0.0f, 0.0f} : point();
				at->second.Bounds = AABB{at->second.Bounds.Minimum + step, at->second.Bounds.Maximum + step};
				tree.Move(at->first, at->second);
			}
		}

		REQUIRE(tree.ProxyCount() == held.size());
		if (held.size() > 1)
			CHECK(
				static_cast<double>(tree.Height()) <= 2.0 * std::log2(static_cast<double>(held.size())) + 2
			);
		std::vector<Proxy> all;
		for (const auto &[leaf, proxy] : held)
			all.push_back(proxy);
		HashGrid grid;
		grid.Rebuild(all);
		for (int ask = 0; ask < 20; ask++) {
			const AABB volume = box();
			const LayerMask mask{uint32_t(1 + random() % 7)};
			CHECK(Overlapping(tree, volume, mask) == Overlapping(grid, volume, mask));
			const Vector3 motion = ask == 0 ? Vector3{} : point();
			CHECK(Swept(tree, volume, motion) == Swept(grid, volume, motion));
			const Ray ray{point(), ask == 0 ? Vector3{0, -1, 0} : point().Unit()};
			CHECK(Nearest(tree, ray) == Nearest(grid, ray));
		}
	}

	// A box that is not a number is in nobody's way and hides nobody.
	tree.Clear();
	CHECK(tree.ProxyCount() == 0);
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const AABB unit = AABB::FromCentre(Vector3{5, 0, 0}, Vector3{1, 1, 1});
	const uint32_t broken =
		tree.Insert({1, AABB{Vector3{nan, nan, nan}, Vector3{nan, nan, nan}}, LayerMask::All()});
	(void)tree.Insert({2, unit, LayerMask::All()});
	(void)tree.Insert({3, unit, LayerMask::All()});
	CHECK(Overlapping(tree, unit, LayerMask::All()) == Ids{2, 3});
	tree.Move(broken, {1, unit, LayerMask::All()});
	CHECK(Overlapping(tree, unit, LayerMask::All()) == Ids{1, 2, 3});

	// A question stops where its allowance ends and says so.
	for (uint64_t id = 10; id < 200; id++)
		(void)tree.Insert({id, unit, LayerMask::All()});
	Ids found(512);
	TraversalBudget few;
	few.Remaining = 20;
	CHECK(engine::spatial::OverlapBox(tree, unit, LayerMask::All(), found, few).BudgetExhausted);
	TraversalBudget many;
	many.Remaining = 1'000'000;
	CHECK(
		engine::spatial::ShapeCast(tree, unit, Vector3{1, 0, 0}, LayerMask::All(), found, many).Written == 193
	);
}

TEST_CASE("a small box in a wide field of boxes is answered in a few steps", "[proxytree]") {
	constexpr int SIDE = 160;
	std::vector<AABB> boxes;
	for (int row = 0; row < SIDE; row++)
		for (int column = 0; column < SIDE; column++)
			boxes.push_back(
				AABB::FromCentre(Vector3{float(column) * 4.0f, 0, float(row) * 4.0f}, Vector3{1, 1, 1})
			);

	// Row by row as a file lists them, and in no order as play does.
	for (const bool mixed : {false, true}) {
		CAPTURE(mixed);
		std::mt19937 random(11);
		if (mixed)
			for (size_t at = boxes.size() - 1; at > 0; at--)
				std::swap(boxes[at], boxes[random() % (at + 1)]);
		ProxyTree tree;
		std::vector<uint32_t> leaves;
		for (size_t at = 0; at < boxes.size(); at++)
			leaves.push_back(tree.Insert({at + 1, boxes[at], LayerMask::All()}));

		constexpr int64_t ASKED = 500;
		const auto steps = [&] {
			TraversalBudget budget;
			budget.Remaining = 10'000'000;
			Ids found(16);
			for (int64_t ask = 0; ask < ASKED; ask++) {
				const Vector3 at{float(random() % 640), 0, float(random() % 640)};
				const AABB box = AABB::FromCentre(at, Vector3{1, 1, 1});
				(void)engine::spatial::OverlapBox(tree, box, LayerMask::All(), found, budget);
			}
			return (10'000'000 - static_cast<int64_t>(budget.Remaining)) / ASKED;
		};
		CHECK(steps() < 150);
		for (size_t at = 0; at < leaves.size(); at += 2) {
			tree.Remove(leaves[at]);
			leaves[at] = tree.Insert({at + 1, boxes[at], LayerMask::All()});
		}
		CHECK(steps() < 150);
	}
}
