// The window of cells the trodden ways lie in, on the CPU alone.

#include "foliage/TrampleWindow.hpp"

#include <engine/scene/foliage/Trample.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>

TEST_SUITE_ID("engine.render.tramplewindow")
TEST_DEPENDS("engine.scene.trample")

namespace {
	using namespace engine;
	using namespace engine::render;

	scene::TrampleTrail TrailOf(float seconds, uint64_t world = 5) {
		scene::TrampleTrail trail;
		trail.World = world;
		trail.Longest = seconds;
		trail.Seconds = 100.0;
		return trail;
	}

	// Walks along x in strips as `scene::StepTrample` makes them.
	void WalkOver(scene::TrampleTrail &trail, double from, double to, double z, double y = 0.0) {
		const double step = to > from ? 0.75 : -0.75;
		for (double x = from; (to - x) * step > 0.0; x += step) {
			scene::TrampleStamp stamp;
			stamp.From = {x, y, z};
			stamp.Way = {float(step), 0.0f, 0.0f};
			stamp.Side = 0.5f;
			stamp.Seconds = trail.Seconds;
			trail.Press(stamp);
		}
	}

	float WornOf(const TrampleWindow::Cell &cell) {
		return float(cell.Now.When >> 4 & 15u) / 15.0f;
	}
}

TEST_CASE("the window of trodden ground wraps, and what left it comes back", "[render][foliage][trample]") {
	scene::TrampleTrail trail = TrailOf(60.0f);
	TrampleWindow window;
	window.Follow(trail, 0.0, 0.0);
	CHECK_FALSE(window.Live());

	WalkOver(trail, -10.0, 10.0, 0.1);
	window.Follow(trail, 0.0, 0.0);
	REQUIRE(window.Live());
	CHECK_FALSE(window.TakeChanged().empty());
	const TrampleWindow::Cell *const middle = window.Find(3.0, 0.1);
	REQUIRE(middle != nullptr);
	const TrampleWindow::Cell kept = *middle;
	// Forward, flat, and nothing before it.
	CHECK(int8_t(kept.Now.Push & 0xFF) > 110);
	CHECK((kept.Now.Push >> 16 & 0xFF) > 200);
	CHECK(kept.Before == TrampleWindow::Press{});
	CHECK(WornOf(kept) == 0.0f);
	// Beside it nobody was.
	const TrampleWindow::Cell *const beside = window.Find(3.0, 3.0);
	CHECK((beside == nullptr || beside->Now == TrampleWindow::Press{}));

	// While nobody presses anything nothing changes, however the time goes and the eye turns.
	trail.Seconds += 5.0;
	window.Follow(trail, 1.0, 1.0);
	CHECK(window.TakeChanged().empty());

	// One window's width off the same rows hold other ground. Back again the way is as it was.
	const double width = TRAMPLE_CELL * double(TRAMPLE_TILE * TRAMPLE_TILES);
	for (const double away : {width, -3.0 * width, 1e7}) {
		window.Follow(trail, away, away);
		CHECK(window.Find(3.0, 0.1) == nullptr);
		CHECK(window.Find(away + 3.0, away + 0.1) == nullptr);
		CHECK_FALSE(window.Live());
		window.Follow(trail, 0.0, 0.0);
		const TrampleWindow::Cell *const back = window.Find(3.0, 0.1);
		REQUIRE(back != nullptr);
		CHECK(back->Now == kept.Now);
	}

	// Pressed again it is more worn, and the press before stays under it.
	trail.Seconds += 5.0;
	WalkOver(trail, 10.0, -10.0, 0.1);
	window.Follow(trail, 0.0, 0.0);
	const TrampleWindow::Cell twice = *window.Find(3.0, 0.1);
	CHECK(int8_t(twice.Now.Push & 0xFF) < -110);
	CHECK(twice.Before == kept.Now);
	CHECK(WornOf(twice) > 0.2f);

	// Another world's ground is not this one's, nor is this one's earlier self.
	scene::TrampleTrail other = TrailOf(60.0f, 6);
	WalkOver(other, -10.0, 10.0, 20.0);
	window.Follow(other, 0.0, 0.0);
	CHECK(window.Find(3.0, 20.0) != nullptr);
	CHECK((window.Find(3.0, 0.1) == nullptr || window.Find(3.0, 0.1)->Now == TrampleWindow::Press{}));

	// What has risen again gives its room back.
	other.Seconds += 60.0 * scene::TRAMPLE_WORN + 2.0;
	window.Follow(other, 0.0, 0.0);
	CHECK_FALSE(window.Live());
}

TEST_CASE("the window of trodden ground is bounded and quick", "[render][foliage][trample]") {
	// Somebody walks for hours all over the place, more than is remembered.
	scene::TrampleTrail trail = TrailOf(3600.0f);
	for (int row = 0; trail.Next < scene::MAXIMUM_TRAMPLE_STAMPS + 500; ++row)
		WalkOver(trail, -120.0, 120.0, double(row % 60) * 4.0 - 118.0);
	TrampleWindow window;
	const auto spent = [&](auto &&work) {
		const auto began = std::chrono::steady_clock::now();
		work();
		return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - began).count();
	};
	double whole = 0.0;
	int frames = 0;
	do {
		whole = std::max(whole, spent([&] { window.Follow(trail, 0.0, 0.0); }));
	} while (++frames < 100 && window.Filling());
	CHECK(frames == int(scene::MAXIMUM_TRAMPLE_STAMPS / MAXIMUM_TRAMPLE_REPLAY));
	// The oldest rows that are remembered are there and so are the newest.
	CHECK(window.Find(119.0, -110.0) != nullptr);
	CHECK(window.Find(-119.0, -14.0) != nullptr);
	CHECK(
		window.Bytes().size() <=
		(TrampleWindow::TABLE_PAGES + MAXIMUM_TRAMPLE_PAGES) * size_t(TrampleWindow::PAGE_BYTES)
	);
	(void)window.TakeChanged();

	double step = 1e9, still = 1e9, tile = 1e9;
	size_t pages = 0;
	for (int walked = 0; walked < 40; ++walked) {
		WalkOver(trail, double(walked), double(walked) + 0.7, 0.5);
		step = std::min(step, spent([&] { window.Follow(trail, 0.0, 0.0); }));
		pages = std::max(pages, window.TakeChanged().size());
		still = std::min(still, spent([&] { window.Follow(trail, 0.0, 0.0); }));
	}
	// A strip lies in four tiles at most, and two of their rows in the table's pages.
	CHECK(pages <= 6);
	for (int walked = 1; walked < 9; ++walked)
		tile = std::min(tile, spent([&] { window.Follow(trail, 4.0 * walked, 0.0); }));
	std::printf(
		"trample window: %.1f us a step, %.2f us a frame, %.0f us a tile of eye, %.0f us a frame after a "
		"jump\n",
		step,
		still,
		tile,
		whole
	);
	// Far above what it takes, for a machine that does something else too.
	CHECK(step < 500.0);
	CHECK(still < 100.0);
}

TEST_CASE("the window lies in the ground it is told of", "[render][foliage][trample]") {
	// Up is +X here: the way goes along +Y, over ground a thousand kilometres from the world's zero.
	constexpr double FAR = 1.0e6;
	const scene::TrampleChart chart = scene::TrampleChart::Of({1.0f, 0.0f, 0.0f});
	scene::TrampleTrail trail = TrailOf(60.0f);
	for (int step = 0; step < 12; ++step) {
		scene::TrampleStamp stamp;
		stamp.From = {FAR, 0.75 * step, 0.1};
		stamp.Way = {0.0f, 0.75f, 0.0f};
		stamp.Side = 0.5f;
		stamp.Seconds = trail.Seconds;
		trail.Press(stamp);
	}
	const auto told = [&](double y, double z) { return chart.Into(std::array{FAR, y, z}); };
	TrampleWindow window;
	const auto eye = told(0.0, 0.0);
	window.Follow(trail, eye[0], eye[2], chart);
	const auto on = told(4.0, 0.1), beside = told(4.0, 3.0);
	const TrampleWindow::Cell *const cell = window.Find(on[0], on[2]);
	REQUIRE(cell != nullptr);
	CHECK(cell->Now != TrampleWindow::Press{});
	const TrampleWindow::Cell *const away = window.Find(beside[0], beside[2]);
	CHECK((away == nullptr || away->Now == TrampleWindow::Press{}));
	// Told of level ground it reads all again, and there the way goes straight up.
	window.Follow(trail, FAR, 0.0);
	const TrampleWindow::Cell *const under = window.Find(FAR, 0.1);
	REQUIRE(under != nullptr);
	CHECK(under->Now != TrampleWindow::Press{});
	CHECK(window.Find(FAR + 4.0, 0.1) == nullptr);
}
