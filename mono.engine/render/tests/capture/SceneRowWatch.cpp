// `SceneRowWatch` names the rows a plain comparison names, or says that it does not know.

#include <engine/core/Name.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/testing/CountedWork.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <capture/SceneRowWatch.hpp>
#include <cstdint>
#include <cstring>
#include <random>
#include <set>
#include <vector>

TEST_SUITE_ID("engine.render.scene-row-watch")

using engine::core::Name;
using engine::render::SceneRowWatch;
using engine::render::WrittenRows;
using engine::scene::DrawInstance;

namespace {
	struct RunningJobs {
		RunningJobs() {
			engine::parallel::Jobs::Start(4);
		}
		~RunningJobs() {
			engine::parallel::Jobs::Stop();
		}
	};

	std::vector<DrawInstance> Scene(size_t count) {
		std::vector<DrawInstance> rows(count);
		for (size_t index = 0; index < count; index++) {
			rows[index].Source = index + 1;
			rows[index].Frame.Position.X = static_cast<float>(index);
		}
		return rows;
	}

	std::vector<uint32_t> RowsOf(const SceneRowWatch::Changes &changes) {
		return {changes.Rows.begin(), changes.Rows.end()};
	}
}

TEST_CASE("the changed rows are the edited ones, whatever the size of the scene", "[render][row-watch]") {
	const RunningJobs jobs;
	std::mt19937 random(7);
	for (const size_t count : {size_t{1}, size_t{900}, size_t{9000}}) {
		SceneRowWatch watch;
		std::vector<DrawInstance> rows = Scene(count);
		CHECK_FALSE(watch.Observe(rows, 0).Known);

		for (int frame = 0; frame < 40; frame++) {
			// Fewer than the share that would send a large list to rest.
			std::vector<uint8_t> edited(count, 0);
			bool placedOnly = true;
			const size_t edits = std::uniform_int_distribution<size_t>(0, count / 8)(random);
			for (size_t edit = 0; edit < edits; edit++) {
				const size_t row = std::uniform_int_distribution<size_t>(0, count - 1)(random);
				if (edited[row] != 0) continue;
				edited[row] = 1;
				switch (std::uniform_int_distribution<int>(0, frame % 2 == 0 ? 1 : 3)(random)) {
				case 0:
					rows[row].Frame.Position.Y += 1.0f;
					break;
				case 1:
					rows[row].HalfExtent.Z += 0.5f;
					break;
				case 2:
					rows[row].Texture = rows[row].Texture.IsValid() ? Name() : Name("row-watch.texture");
					placedOnly = false;
					break;
				default:
					rows[row].Tint.R += 0.25f;
					placedOnly = false;
					break;
				}
			}
			std::vector<uint32_t> expected;
			for (uint32_t row = 0; row < count; row++)
				if (edited[row] != 0) expected.push_back(row);

			const SceneRowWatch::Changes &changes = watch.Observe(rows, 0);
			REQUIRE(changes.Known);
			REQUIRE(RowsOf(changes) == expected);
			REQUIRE(changes.PlacedOnly == placedOnly);
		}
	}
}

TEST_CASE(
	"a list of another length, a forgotten one and a too long one are not known", "[render][row-watch]"
) {
	SceneRowWatch watch;
	std::vector<DrawInstance> rows = Scene(50);
	watch.Observe(rows, 0);
	CHECK(watch.Observe(rows, 0).Known);

	rows.push_back(rows.back());
	CHECK_FALSE(watch.Observe(rows, 0).Known);
	CHECK(watch.Observe(rows, 0).Known);

	watch.Forget();
	CHECK_FALSE(watch.Observe(rows, 0).Known);
	CHECK(watch.Observe(rows, 0).Known);

	const std::vector<DrawInstance> many(SceneRowWatch::MAXIMUM_ROWS + 1);
	CHECK_FALSE(watch.Observe(many, 0).Known);
	CHECK_FALSE(watch.Observe(many, 0).Known);
	CHECK_FALSE(watch.Observe(rows, 0).Known);
	CHECK(watch.Observe(rows, 0).Known);
}

TEST_CASE("a kept promise is believed and a new revision is compared", "[render][row-watch]") {
	SceneRowWatch watch;
	std::vector<DrawInstance> rows = Scene(20);
	watch.Observe(rows, 5);

	// Breaking the promise shows that the rows were not read again.
	rows[3].Frame.Position.Y = 9.0f;
	CHECK(watch.Observe(rows, 5).Known);
	CHECK(watch.Observe(rows, 5).Rows.empty());

	const SceneRowWatch::Changes &changes = watch.Observe(rows, 6);
	CHECK(changes.Known);
	CHECK(RowsOf(changes) == std::vector<uint32_t>{3});

	// The same revision of another span promises nothing.
	std::vector<DrawInstance> other = rows;
	other[7].Frame.Position.Y = 2.0f;
	CHECK(RowsOf(watch.Observe(other, 6)) == std::vector<uint32_t>{7});
}

TEST_CASE("only the rows that were written are compared, if somebody lists them", "[render][row-watch]") {
	const RunningJobs jobs;
	constexpr size_t COUNT = 5000;
	std::mt19937 random(11);
	for (const bool tell : {false, true}) {
		SceneRowWatch told, plain;
		std::vector<DrawInstance> rows = Scene(COUNT);
		uint64_t revision = 1;
		told.Observe(rows, revision, tell);
		plain.Observe(rows, revision, tell);
		const SceneRowWatch::Changes *seen = nullptr;
		const auto observe = [&](const WrittenRows &written) {
			auto work =
				engine::testing::CountWork([&] { seen = &told.Observe(rows, revision, tell, &written); });
			return work["render.rows.watch"].Visited;
		};
		for (int frame = 0; frame < 60; frame++) {
			WrittenRows written;
			written.From = revision;
			const size_t edits = random() % 40;
			for (size_t edit = 0; edit < edits; edit++) {
				const uint32_t row = random() % COUNT;
				// Some are written with what they have, and some twice.
				if (random() % 4 != 0) rows[row].Frame.Position.Y += 1.0f;
				if (random() % 4 == 0) rows[row].Tint.G += 0.125f;
				if (random() % 16 == 0) rows[row].Source = 100000 + random() % 100000;
				written.Add(row);
			}
			written.To = ++revision;
			CHECK(observe(written) <= edits);
			// The other one is told nothing, and compares them all.
			const SceneRowWatch::Changes &all = plain.Observe(rows, revision, tell);
			const SceneRowWatch::Changes &few = *seen;
			REQUIRE(few.Known);
			CHECK(RowsOf(few) == RowsOf(all));
			CHECK(few.PlacedOnly == all.PlacedOnly);
			CHECK(few.OrderStands == all.OrderStands);
			CHECK(few.Told == all.Told);
			CHECK(std::ranges::equal(few.Came, all.Came));
			CHECK(few.Gone.size() == all.Gone.size());
		}

		// A list since a revision this one never saw, one of another revision, and one that
		// is full say nothing.
		WrittenRows missed;
		missed.From = revision + 1;
		missed.To = revision += 2;
		rows[3].Frame.Position.Y += 1.0f;
		CHECK(observe(missed) == COUNT);
		CHECK(RowsOf(*seen) == std::vector<uint32_t>{3});
		WrittenRows other;
		other.From = revision;
		other.To = revision + 7;
		revision++;
		rows[4].Frame.Position.Y += 1.0f;
		CHECK(observe(other) == COUNT);
		CHECK(RowsOf(*seen) == std::vector<uint32_t>{4});
		WrittenRows full;
		full.From = revision;
		for (uint32_t row = 0; row <= WrittenRows::MOST; row++)
			full.Add(row);
		full.To = ++revision;
		rows[4000].Frame.Position.Y += 1.0f;
		CHECK(observe(full) == COUNT);
		CHECK(RowsOf(*seen) == std::vector<uint32_t>{4000});
	}
}

TEST_CASE("rows that come and go are followed, if somebody lists them", "[render][row-watch]") {
	const RunningJobs jobs;
	std::mt19937 random(12);
	const auto same = [](const DrawInstance &left, const DrawInstance &right) {
		return std::memcmp(&left, &right, sizeof(DrawInstance)) == 0;
	};
	for (const bool tell : {false, true}) {
		SceneRowWatch watch;
		std::vector<DrawInstance> rows = Scene(3000);
		// What the watch should know, by its own words.
		std::vector<DrawInstance> known = rows;
		uint64_t revision = 1, source = 1'000'000;
		watch.Observe(rows, revision, tell);
		for (int frame = 0; frame < 300; frame++) {
			CAPTURE(tell, frame);
			WrittenRows written;
			written.From = revision;
			written.To = ++revision;
			written.Had = uint32_t(rows.size());
			written.Replaced = true;
			const size_t most = frame % 10 == 0 ? 60 : 4;
			size_t moved = 0;
			for (size_t edits = random() % 3; edits > 0; edits--, moved++) {
				const uint32_t row = random() % rows.size();
				rows[row].Frame.Position.Y += 1.0f;
				written.Add(row);
			}
			size_t gone = random() % most, came = random() % most;
			for (size_t at = 0; at < gone; at++) {
				const uint32_t row = random() % rows.size();
				rows[row] = rows.back();
				rows.pop_back();
				written.Add(row);
			}
			for (size_t at = 0; at < came; at++) {
				written.Add(uint32_t(rows.size()));
				rows.push_back(rows[random() % rows.size()]);
				rows.back().Source = source++;
			}

			auto work = engine::testing::CountWork([&] { watch.Observe(rows, revision, tell, &written); });
			const SceneRowWatch::Changes &changes = watch.Observe(rows, revision, tell);
			CHECK(work["render.rows.watch"].Visited <= gone + came + moved);
			// The second look at the same list says that nothing is new, so it is asked once more
			// with a watch of its own below.
			REQUIRE(changes.Known);
			REQUIRE(changes.Rows.empty());

			SceneRowWatch other;
			other.Observe(known, written.From, tell);
			const SceneRowWatch::Changes &told = other.Observe(rows, revision, tell, &written);
			REQUIRE(told.Known);
			REQUIRE(told.Had == known.size());
			CHECK(told.PlacedOnly == (gone + came == 0));
			CHECK(told.OrderStands == (gone + came == 0));
			REQUIRE(told.Told == tell);
			if (tell) {
				// By what they draw: all that stays is in neither, wherever it stands now.
				std::vector<DrawInstance> left = known;
				for (const DrawInstance &row : told.Gone) {
					const auto at =
						std::ranges::find_if(left, [&](const auto &held) { return same(held, row); });
					REQUIRE(at != left.end());
					*at = left.back();
					left.pop_back();
				}
				for (const uint32_t row : told.Came)
					left.push_back(rows[row]);
				CHECK(told.Came.size() <= came + moved);
				CHECK(told.Gone.size() <= gone + moved);
				std::vector<DrawInstance> right = rows;
				std::ranges::sort(left, {}, &DrawInstance::Source);
				std::ranges::sort(right, {}, &DrawInstance::Source);
				REQUIRE(std::ranges::equal(left, right, same));
			}
			known.resize(rows.size());
			for (const uint32_t row : told.Rows)
				known[row] = rows[row];
			REQUIRE(std::ranges::equal(known, rows, same));
		}
		// The length alone is not enough to go by.
		WrittenRows unsaid;
		unsaid.From = revision;
		unsaid.To = ++revision;
		rows.pop_back();
		CHECK_FALSE(watch.Observe(rows, revision, tell, &unsaid).Known);
	}
}

TEST_CASE("a list too long to keep is known for as long as it is promised", "[render][row-watch]") {
	SceneRowWatch watch;
	std::vector<DrawInstance> many(SceneRowWatch::MAXIMUM_ROWS + 1);
	const std::vector<DrawInstance> others(many.size());
	CHECK_FALSE(watch.Observe(many, 5).Known);
	CHECK(watch.Observe(many, 5).Known);
	CHECK(watch.Observe(many, 5).Rows.empty());

	// A new revision, another list, a shorter one and no promise at all.
	CHECK_FALSE(watch.Observe(many, 6).Known);
	CHECK_FALSE(watch.Observe(others, 6).Known);
	CHECK_FALSE(watch.Observe(many, 6).Known);
	CHECK_FALSE(watch.Observe(std::span(many).first(SceneRowWatch::MAXIMUM_ROWS), 6).Known);
	CHECK_FALSE(watch.Observe(many, 6).Known);
	CHECK_FALSE(watch.Observe(many, 0).Known);
	CHECK_FALSE(watch.Observe(many, 0).Known);
	CHECK_FALSE(watch.Observe(many, 7).Known);
	CHECK(watch.Observe(many, 7).Known);
	watch.Forget();
	CHECK_FALSE(watch.Observe(many, 7).Known);
}

TEST_CASE("a list whose rows only moved is told as such, however long it is", "[render][row-watch]") {
	const RunningJobs jobs;
	for (const size_t count : {size_t{9000}, SceneRowWatch::MAXIMUM_ROWS + 5}) {
		SceneRowWatch watch;
		std::vector<DrawInstance> rows = Scene(count);
		uint64_t revision = 3;
		CHECK_FALSE(watch.Observe(rows, revision).OnlyMoved);
		const auto told = [&](std::vector<uint32_t> listed, uint64_t from) {
			WrittenRows written;
			written.From = from;
			written.To = ++revision;
			written.Moved = true;
			for (const uint32_t row : listed)
				written.Add(row);
			return watch.Observe(rows, revision, false, &written).OnlyMoved;
		};
		// Through the rest that so many moved rows bring, too.
		for (int frame = 0; frame < 40; frame++) {
			for (DrawInstance &row : rows)
				row.Frame.Position.Z += 1.0f;
			REQUIRE(told({}, revision));
		}
		// Not when a look may be another, nor for one that does not go on from the last.
		CHECK_FALSE(told({4}, revision));
		CHECK_FALSE(told({}, revision - 1));
		CHECK(told({}, revision));
		CHECK_FALSE(watch.Observe(rows, revision + 1).OnlyMoved);
	}
}

TEST_CASE("a list that mostly moves rests and then starts anew", "[render][row-watch]") {
	SceneRowWatch watch;
	std::vector<DrawInstance> rows = Scene(2048);
	const auto moveAll = [&] {
		for (DrawInstance &row : rows)
			row.Frame.Position.Y += 1.0f;
	};
	watch.Observe(rows, 0);
	moveAll();
	// The busy frame itself is still answered.
	const SceneRowWatch::Changes &busy = watch.Observe(rows, 0);
	CHECK(busy.Known);
	CHECK(busy.Rows.size() == rows.size());

	for (uint32_t frame = 0; frame < SceneRowWatch::REST_FRAMES; frame++) {
		moveAll();
		CHECK_FALSE(watch.Observe(rows, 0).Known);
	}
	// The first list after the rest is only kept, so the edits made meanwhile are not lost.
	CHECK_FALSE(watch.Observe(rows, 0).Known);
	rows[11].Frame.Position.Y += 1.0f;
	CHECK(RowsOf(watch.Observe(rows, 0)) == std::vector<uint32_t>{11});
}

TEST_CASE("the changed rows are told as they were, if asked", "[render][row-watch]") {
	const RunningJobs jobs;
	SceneRowWatch watch;
	std::vector<DrawInstance> rows = Scene(9000);
	const uint64_t first = watch.Observe(rows, 0, true).Sequence;
	const std::vector<DrawInstance> before = rows;
	for (const size_t row : {size_t{4}, size_t{1500}, size_t{8999}})
		rows[row].Frame.Position.Y += 3.0f;

	const SceneRowWatch::Changes &changes = watch.Observe(rows, 0, true);
	CHECK(changes.Sequence == first + 1);
	CHECK(RowsOf(changes) == std::vector<uint32_t>{4, 1500, 8999});
	CHECK(changes.Told);
	CHECK(std::ranges::equal(changes.Came, changes.Rows));
	REQUIRE(changes.Gone.size() == changes.Rows.size());
	for (size_t at = 0; at < changes.Rows.size(); at++) {
		CHECK(changes.Gone[at].Source == before[changes.Rows[at]].Source);
		CHECK(changes.Gone[at].Frame.Position.Y == before[changes.Rows[at]].Frame.Position.Y);
	}

	rows[4].Frame.Position.Y += 3.0f;
	CHECK_FALSE(watch.Observe(rows, 0).Told);
	CHECK(watch.Observe(rows, 0).Sequence == first + 3);
}

TEST_CASE("a promise is believed through a rest and right after it", "[render][row-watch]") {
	SceneRowWatch watch;
	std::vector<DrawInstance> rows = Scene(2048);
	watch.Observe(rows, 1);
	for (DrawInstance &row : rows)
		row.Frame.Position.Y += 1.0f;
	CHECK(watch.Observe(rows, 2).Rows.size() == rows.size());
	for (uint32_t frame = 0; frame < SceneRowWatch::REST_FRAMES + 3; frame++) {
		CHECK(watch.Observe(rows, 2).Known);
		CHECK(watch.Observe(rows, 2).Rows.empty());
	}
	rows[7].Frame.Position.Y += 1.0f;
	CHECK(RowsOf(watch.Observe(rows, 3)) == std::vector<uint32_t>{7});

	// Another list ends it, also in the middle of a rest.
	for (DrawInstance &row : rows)
		row.Frame.Position.Y += 1.0f;
	watch.Observe(rows, 4);
	CHECK(watch.Observe(rows, 4).Known);
	CHECK_FALSE(watch.Observe(rows, 5).Known);
	CHECK(watch.Observe(rows, 5).Known);
}

TEST_CASE("rows that came, went and moved are told, whatever their places", "[render][row-watch]") {
	const RunningJobs jobs;
	std::mt19937 random(3);
	const auto below = [&](size_t end) { return std::uniform_int_distribution<size_t>(0, end - 1)(random); };
	for (const size_t count : {size_t{0}, size_t{5}, size_t{300}, size_t{6000}}) {
		SceneRowWatch watch;
		std::vector<DrawInstance> rows = Scene(count);
		uint64_t next = count + 1;
		watch.Observe(rows, 0, true);
		for (int frame = 0; frame < 150; frame++) {
			const std::vector<DrawInstance> before = rows;
			size_t touched = 0;
			for (size_t edit = below(8); edit > 0; edit--) {
				const size_t kind = below(5);
				const auto place = [&] { return rows.begin() + ptrdiff_t(below(rows.size())); };
				if (kind == 0 || rows.empty()) {
					// Several at once, at the end of a table somewhere in the list.
					const size_t many = 1 + below(40);
					const size_t at = below(rows.size() + 1);
					std::vector<DrawInstance> fresh(many);
					for (DrawInstance &row : fresh)
						row.Source = next++;
					rows.insert(rows.begin() + ptrdiff_t(at), fresh.begin(), fresh.end());
					touched += many;
				} else if (kind == 1) {
					// As the store removes one.
					const auto gone = place();
					*gone = rows.back();
					rows.pop_back();
					touched += 3;
				} else if (kind == 2) {
					rows.erase(place());
					touched += 1;
				} else {
					place()->Frame.Position.Y += 1.0f;
					touched += 2;
				}
			}
			const SceneRowWatch::Changes &changes = watch.Observe(rows, 0, true);
			REQUIRE(changes.Told);
			INFO("rows " << count << ", frame " << frame << ", touched " << touched);
			// No more than what was done, but for rows whose neighbours are gone as well.
			CHECK(changes.Came.size() + changes.Gone.size() <= 4 * touched);
			// Without what came and what is gone both lists are one and the same.
			std::set<uint64_t> gone;
			for (const DrawInstance &row : changes.Gone)
				gone.insert(row.Source);
			std::vector<DrawInstance> stayed, stays;
			for (const DrawInstance &row : before)
				if (!gone.contains(row.Source)) stayed.push_back(row);
			for (uint32_t row = 0; row < rows.size(); row++)
				if (!std::ranges::binary_search(changes.Came, row)) stays.push_back(rows[row]);
			REQUIRE(stayed.size() == stays.size());
			REQUIRE(
				(stays.empty() ||
				 std::memcmp(stayed.data(), stays.data(), stays.size() * sizeof(DrawInstance)) == 0)
			);
		}
	}
}

TEST_CASE("a list that has little in common with the last one is a new one", "[render][row-watch]") {
	SceneRowWatch watch;
	std::vector<DrawInstance> rows = Scene(9000);
	watch.Observe(rows, 0, true);
	// One stretch, however long, is told.
	rows.erase(rows.begin() + 100, rows.begin() + 4000);
	CHECK(watch.Observe(rows, 0, true).Gone.size() == 3900);
	CHECK(watch.Observe(rows, 0, true).Told);
	std::ranges::reverse(rows);
	rows.pop_back();
	CHECK_FALSE(watch.Observe(rows, 0, true).Told);
	CHECK(watch.Observe(rows, 0, true).Told);
	// One goes at the front and one comes at the end: all are elsewhere, and two are told.
	rows.erase(rows.begin());
	rows.emplace_back().Source = 77'777;
	const SceneRowWatch::Changes &shifted = watch.Observe(rows, 0, true);
	CHECK(shifted.Known);
	CHECK(shifted.Rows.size() == rows.size());
	REQUIRE(shifted.Told);
	CHECK(shifted.Came.size() == 1);
	CHECK(shifted.Gone.size() == 1);
	// And that is no reason to rest.
	CHECK(watch.Observe(rows, 0, true).Known);
}

TEST_CASE("values of a shader leave the order as it is, and are caught up with", "[render][row-watch]") {
	SceneRowWatch watch;
	std::vector<DrawInstance> rows = Scene(300);
	watch.Observe(rows, 0);
	const auto next = [&]() -> const SceneRowWatch::Changes & { return watch.Observe(rows, 0); };
	CHECK(next().OrderStands);

	rows[4].Frame.Position.Y = 2.0f;
	CHECK(next().OrderStands);
	rows[4].Texture = Name("row-watch.order");
	CHECK_FALSE(next().OrderStands);
	rows[4].MaterialParameterMask = 1;
	CHECK_FALSE(next().OrderStands);
	rows[4].Transparency = 0.5f;
	CHECK_FALSE(next().OrderStands);
	CHECK(next().OrderStands);

	// A value that changes in each frame has the rows ordered once in a while.
	size_t ordered = 0;
	for (uint32_t frame = 0; frame < 3u * SceneRowWatch::ORDER_FRAMES; frame++) {
		rows[4].MaterialParameters[15] += 1.0f;
		const SceneRowWatch::Changes &changes = next();
		REQUIRE(changes.Known);
		REQUIRE_FALSE(changes.PlacedOnly);
		REQUIRE(RowsOf(changes) == std::vector<uint32_t>{4});
		ordered += changes.OrderStands ? 0 : 1;
	}
	CHECK(ordered == 3);

	// And one that changed once has them ordered once more, promised or not.
	for (const uint64_t promise : {uint64_t{0}, uint64_t{5}}) {
		rows[7].MaterialParameters[0] += 1.0f;
		ordered = 0;
		for (uint32_t frame = 0; frame < 5u * SceneRowWatch::ORDER_FRAMES; frame++)
			ordered += watch.Observe(rows, promise).OrderStands ? 0 : 1;
		CHECK(ordered == 1);
	}
}
