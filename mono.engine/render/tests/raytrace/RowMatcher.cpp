// Which draw row is which from frame to frame, for what rays keep of each.

#include "raytrace/RowMatcher.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <map>
#include <random>
#include <set>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.rowmatcher")

namespace {
	using namespace engine::render;

	// Says of every list what a plain map of keys would, and that numbers are given
	// out and taken back as promised.
	class Checked {
	  public:
		void Take(const std::vector<RowKey> &keys) {
			const bool same = keys == Keys;
			std::vector<RowKey> given = keys;
			const bool changed = Rows.Match(std::move(given));
			CHECK(changed == !same);
			Keys = keys;
			REQUIRE(Rows.Ids().size() == keys.size());

			std::map<RowKey, uint32_t> now, seen;
			std::set<uint32_t> used;
			for (size_t row = 0; row < keys.size(); ++row) {
				RowKey key = keys[row];
				key.Occurrence = seen[key]++;
				const uint32_t id = Rows.Ids()[row];
				REQUIRE(id < Rows.Limit());
				REQUIRE(used.insert(id).second);
				const auto held = Held.find(key);
				if (held != Held.end()) REQUIRE(held->second == id);
				now[key] = id;
			}
			std::set<uint32_t> gone;
			for (const auto &[key, id] : Held)
				if (!now.contains(key)) gone.insert(id);
			if (changed) {
				CHECK(std::set<uint32_t>(Rows.Gone().begin(), Rows.Gone().end()) == gone);
				CHECK(Rows.Gone().size() == gone.size());
				for (const uint32_t id : gone)
					CHECK_FALSE(used.contains(id));
			}
			Held = std::move(now);
		}
		size_t Limit() const {
			return Rows.Limit();
		}

	  private:
		RowMatcher Rows;
		std::vector<RowKey> Keys;
		std::map<RowKey, uint32_t> Held;
	};
}

TEST_CASE("a row keeps its number while the rows around it come, go and change places", "[render]") {
	std::mt19937 random(7);
	const auto below = [&](size_t most) { return size_t(random() % std::max<size_t>(most, 1)); };
	// Lists whose keys never repeat, and ones where they often do.
	for (const bool repeats : {false, true}) {
		INFO((repeats ? "with" : "without") << " repeated keys");
		Checked rows;
		std::vector<RowKey> keys;
		uint64_t next = 1;
		const auto fresh = [&] {
			return RowKey{repeats ? below(12) : next++, below(2), uint32_t(below(2)), 0};
		};
		size_t most = 0;
		for (int step = 0; step < 600; ++step) {
			for (size_t change = below(4); change > 0; --change) {
				const size_t at = below(keys.size());
				switch (random() % 7) {
				case 0:
					keys.insert(keys.begin() + ptrdiff_t(at), fresh());
					break;
				case 1:
					keys.push_back(fresh());
					break;
				case 2:
					if (!keys.empty()) keys.erase(keys.begin() + ptrdiff_t(at));
					break;
				case 3:
					// As a store takes a row out: the last one takes its place.
					if (!keys.empty()) {
						keys[at] = keys.back();
						keys.pop_back();
					}
					break;
				case 4:
					if (!keys.empty()) std::swap(keys[at], keys[below(keys.size())]);
					break;
				case 5:
					if (!keys.empty()) keys[at] = fresh();
					break;
				default:
					if (step % 40 == 0) std::shuffle(keys.begin(), keys.end(), random);
					if (step % 97 == 0) keys.clear();
					break;
				}
			}
			if (keys.size() > 60) keys.resize(20);
			most = std::max(most, keys.size());
			rows.Take(keys);
		}
		// Numbers are used again, so the parts behind them stay as many as the rows were.
		CHECK(rows.Limit() <= most + 8);
	}
	// One key that turns up twice for a while, in lists of plain ones.
	Checked rows;
	std::vector<RowKey> keys;
	for (uint64_t source = 1; source <= 20; ++source)
		keys.push_back({source, 0, 0, 0});
	rows.Take(keys);
	keys[5] = keys[15];
	rows.Take(keys);
	keys.insert(keys.begin() + 3, keys[0]);
	rows.Take(keys);
	keys.erase(keys.begin());
	rows.Take(keys);
	keys[4] = {40, 0, 0, 0};
	rows.Take(keys);
}
