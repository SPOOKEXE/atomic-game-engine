// The view's rows and its carriers kept as one list, with what is said of it.

#include <engine/render/presentation/WrittenRows.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <capture/CarriedRows.hpp>
#include <cstdint>
#include <cstring>
#include <random>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.render.carried-rows")

using namespace engine;

namespace {
	using Rows = std::vector<scene::DrawInstance>;

	bool Same(const scene::DrawInstance &one, const scene::DrawInstance &other) {
		return std::memcmp(&one, &other, sizeof(one)) == 0;
	}

	scene::DrawInstance Row(uint64_t source, float place) {
		scene::DrawInstance row;
		row.Source = source;
		row.Frame.Position = {place, 0.0f, 0.0f};
		return row;
	}
}

TEST_CASE("a list with carriers says of itself what is so", "[render][carried-rows]") {
	std::mt19937 random(3);
	const auto below = [&random](size_t count) { return random() % count; };
	uint64_t source = 0, revision = 1;
	Rows rows, carriers;
	while (rows.size() < 300)
		rows.push_back(Row(++source, 1.0f));
	Rows buffers[2] = {rows, {}};
	size_t buffer = 0;

	render::CarriedRows kept;
	Rows last;
	uint64_t lastRevision = 0;
	size_t still = 0, told = 0, unsaid = 0;
	for (int step = 0; step < 600; step++) {
		CAPTURE(step);
		render::WrittenRows written;
		const size_t kind = below(8);
		if (kind > 1) {
			written.From = revision;
			written.To = ++revision;
			written.Had = uint32_t(rows.size());
			for (size_t more = below(4); more-- > 0;) {
				const size_t row = below(rows.size());
				rows[row].Tint.R += 0.25f;
				written.Add(uint32_t(row));
			}
			if (kind == 3 || kind == 4) {
				const size_t gone = below(rows.size());
				rows[gone] = rows.back();
				rows.pop_back();
				written.Add(uint32_t(gone));
				written.Replaced = true;
			}
			if (kind == 4 || kind == 5) {
				written.Add(uint32_t(rows.size()));
				rows.push_back(Row(++source, 2.0f));
				written.Replaced = true;
			}
			if (kind == 6) {
				for (scene::DrawInstance &row : rows)
					row.Frame.Position.Y += 1.0f;
				written.Moved = true;
			}
			// Nobody says what was written.
			if (kind == 7) {
				rows[below(rows.size())].Tint.G += 0.25f;
				written = {};
			}
			buffer ^= 1;
			buffers[buffer] = rows;
		}
		switch (below(6)) {
		case 0:
			carriers.push_back(Row(1'000'000 + ++source, 3.0f));
			break;
		case 1:
			if (!carriers.empty()) carriers.pop_back();
			break;
		case 2:
			if (!carriers.empty()) carriers[below(carriers.size())].Frame.Position.Z += 1.0f;
			break;
		default:
			break;
		}

		// Once in a while a list comes that nobody promises.
		const bool promised = below(20) != 0;
		uint64_t given = promised ? revision : 0;
		const std::span<const scene::DrawInstance> list =
			kept.Join(buffers[buffer], carriers, given, written);
		Rows expected = rows;
		expected.insert(expected.end(), carriers.begin(), carriers.end());
		REQUIRE(std::ranges::equal(list, expected, Same));
		REQUIRE((given != 0) == promised);
		if (given != 0 && given == lastRevision) {
			still++;
			REQUIRE(std::ranges::equal(list, last, Same));
		} else if (written.TellsPlaces(given) && written.From == lastRevision) {
			told++;
			REQUIRE(written.RowsBefore(list.size()) == last.size());
			std::vector<bool> named(list.size());
			for (const uint32_t row : written.Listed())
				if (row < named.size()) named[row] = true;
			for (size_t row = 0; row < list.size(); row++) {
				if (named[row]) continue;
				REQUIRE(row < last.size());
				scene::DrawInstance before = last[row];
				if (written.Moved) before.Frame = list[row].Frame;
				REQUIRE(Same(before, list[row]));
			}
			// Another number of rows has the carriers written again, and else only few are.
			REQUIRE(written.Count <= 8 + carriers.size());
		} else
			unsaid++;
		last.assign(list.begin(), list.end());
		lastRevision = given;
	}
	CHECK(still > 30);
	CHECK(told > 200);
	CHECK(unsaid > 30);

	kept.Clear();
	uint64_t given = revision;
	render::WrittenRows written;
	CHECK(kept.Join(rows, carriers, given, written).size() == rows.size() + carriers.size());
	CHECK(written.From == 0);
}

TEST_CASE("only what was written is copied behind a promise", "[render][carried-rows]") {
	Rows rows{Row(1, 0.0f), Row(2, 0.0f), Row(3, 0.0f)};
	const Rows carriers{Row(9, 0.0f)};
	render::CarriedRows kept;
	uint64_t given = 5;
	render::WrittenRows written;
	(void)kept.Join(rows, carriers, given, written);
	// A broken promise shows that no other row was read.
	for (scene::DrawInstance &row : rows)
		row.Tint.R = 0.125f;
	written = {};
	written.From = 5;
	written.To = 6;
	written.Add(1);
	given = 6;
	const auto list = kept.Join(rows, carriers, given, written);
	CHECK(list[0].Tint.R != 0.125f);
	CHECK(list[1].Tint.R == 0.125f);
	CHECK(list[2].Tint.R != 0.125f);
	CHECK(written.Names(given));
	CHECK(written.Count == 1);
}
