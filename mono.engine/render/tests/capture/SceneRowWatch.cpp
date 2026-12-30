// `SceneRowWatch` names the rows a plain comparison names, or says that it does not know.

#include <engine/core/Name.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <capture/SceneRowWatch.hpp>
#include <cstdint>
#include <random>
#include <vector>

TEST_SUITE_ID("engine.render.scene-row-watch")

using engine::core::Name;
using engine::render::SceneRowWatch;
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
	REQUIRE(changes.Before.size() == changes.Rows.size());
	for (size_t at = 0; at < changes.Rows.size(); at++) {
		CHECK(changes.Before[at].Source == before[changes.Rows[at]].Source);
		CHECK(changes.Before[at].Frame.Position.Y == before[changes.Rows[at]].Frame.Position.Y);
	}

	rows[4].Frame.Position.Y += 3.0f;
	CHECK(watch.Observe(rows, 0).Before.empty());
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
