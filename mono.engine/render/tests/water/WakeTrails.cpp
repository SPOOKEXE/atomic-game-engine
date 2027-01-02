// The foam behind what moves in the water: it lies along the way a body came, stays there as the
// body turns, stops or leaves, and never comes or goes at once.

#include "../../src/water/WakeTrails.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

TEST_SUITE_ID("engine.render.wake-trails")

namespace {
	using namespace engine;
	using core::Vector3;

	constexpr float FRAME = 1.0f / 60.0f;

	// The white of all wakes over a place, the sum of `WakeCover` in `water-lighting.glsl` for
	// what lies behind the bodies.
	float FoamOver(const render::WaterWakes &wakes, size_t count, float x, float z) {
		float cover = 0.0f;
		for (size_t index = 0; index < count; index++) {
			const render::WaterWake &wake = wakes[index];
			const float radius = wake.Place.w;
			if (std::hypot(x - wake.Place.x, z - wake.Place.z) > wake.Motion.z) continue;
			glm::vec4 from = wake.Marks[0];
			float beside = 1.0e9f, behind = 0.0f, foam = 0.0f, along = 0.0f;
			for (size_t mark = 1; mark < static_cast<size_t>(wake.Motion.y); mark++) {
				const glm::vec4 to = wake.Marks[mark];
				const float wayX = to.x - from.x, wayZ = to.z - from.z, metres = std::hypot(wayX, wayZ);
				const float share = std::clamp(
					((x - from.x) * wayX + (z - from.z) * wayZ) / std::max(metres * metres, 1.0e-6f),
					0.0f,
					1.0f
				);
				const float away = std::hypot(x - from.x - wayX * share, z - from.z - wayZ * share);
				if (away < beside) {
					beside = away;
					behind = along + share * metres;
					foam = from.w + (to.w - from.w) * share;
				}
				along += metres;
				from = to;
			}
			if (foam <= 0.0f) continue;
			const float arm = std::fabs(beside - radius * 0.7f - behind * 0.3535534f);
			cover = std::max(cover, foam * std::max(1.0f - arm / (0.12f + 0.05f * behind), 0.0f));
		}
		return cover;
	}

	struct Wakes {
		render::WakeTrails Trails;
		render::WaterWakes Rows{};
		world::WorldOrigin Origin;
		double Seconds = 100.0;
		size_t Count = 0;

		void Step(const std::vector<render::WakeBody> &bodies, float seconds = FRAME) {
			Seconds += seconds;
			Trails.Step(bodies, Origin, Seconds);
			Rows = {};
			Count = Trails.Pack(Origin, Rows);
		}
		// Metres from the body to the end of its foam.
		float Length(size_t row = 0) const {
			float metres = 0.0f;
			for (size_t mark = 1; mark < static_cast<size_t>(Rows[row].Motion.y); mark++)
				metres += glm::length(glm::vec3(Rows[row].Marks[mark] - Rows[row].Marks[mark - 1]));
			return metres;
		}
	};
}

TEST_CASE("a wake lies where its body went", "[render][water]") {
	// A runner straight along X, then in a tight bend, then along Z. The foam that was there stays.
	Wakes wakes;
	constexpr float SPEED = 8.0f, RADIUS = 0.6f;
	Vector3 place{0.0f, 2.0f, 0.0f};
	float heading = 0.0f, most = 0.0f;
	std::vector<float> before;
	const auto look = [&] {
		std::vector<float> seen;
		for (float x = 10.0f; x < 24.0f; x += 0.25f)
			for (float z = -6.0f; z < 8.0f; z += 0.25f)
				seen.push_back(FoamOver(wakes.Rows, wakes.Count, x, z));
		return seen;
	};
	for (int step = 0; step < 240; step++) {
		// A quarter of a circle in a sixth of a second.
		if (step >= 120 && step < 130) heading += std::numbers::pi_v<float> * 0.05f;
		place = place + Vector3{std::cos(heading), 0.0f, std::sin(heading)} * (SPEED * FRAME);
		wakes.Step({{7, place, RADIUS, SPEED}});
		REQUIRE(wakes.Count == 1);
		const std::vector<float> now = look();
		// Clear of the body itself, no place of the water turns white or clear at once.
		if (!before.empty())
			for (size_t at = 0; at < now.size(); at++) {
				const float x = 10.0f + 0.25f * static_cast<float>(at / 56),
							z = -6.0f + 0.25f * static_cast<float>(at % 56);
				if (std::hypot(x - place.X, z - place.Z) < 2.5f) continue;
				most = std::max(most, std::fabs(now[at] - before[at]));
			}
		before = now;
		if (step == 119) {
			CHECK(wakes.Length() > 2.0f);
			CHECK(wakes.Length() < render::WakeLength(RADIUS) * 1.5f);
		}
	}
	INFO("from one frame to the next the foam changes by " << most);
	CHECK(most < 0.35f);

	// It stops, and the foam goes by its age alone.
	const float length = wakes.Length();
	float foam = wakes.Rows[0].Motion.x;
	CHECK(foam == 1.0f);
	int left = 0;
	for (; left < 240 && wakes.Count > 0; left++) {
		wakes.Step({{7, place, RADIUS, 0.0f}});
		if (wakes.Count == 0) break;
		CHECK(wakes.Rows[0].Motion.x >= foam - 0.05f);
		foam = wakes.Rows[0].Motion.x;
	}
	CHECK(left > 20);
	CHECK(left < 120);
	CHECK(length > 2.0f);
}

TEST_CASE("a boat leaves a longer wake than a wader, and what leaves the water no gap", "[render][water]") {
	Wakes wakes;
	for (int step = 0; step < 300; step++)
		wakes.Step(
			{{1, {static_cast<float>(step) * 8.0f * FRAME, 0.0f, 0.0f}, 0.6f, 8.0f},
			 {2, {static_cast<float>(step) * 8.0f * FRAME, 0.0f, 90.0f}, 3.0f, 8.0f}}
		);
	REQUIRE(wakes.Count == 2);
	const size_t boat = wakes.Rows[0].Place.w > 1.0f ? 0 : 1;
	CHECK(wakes.Length(boat) > 15.0f);
	CHECK(wakes.Length(boat) > 3.0f * wakes.Length(1 - boat));

	// The zero of the world moves, and the foam does not.
	const float beforeX = wakes.Rows[boat].Marks[3].x;
	wakes.Origin.Steps[0] += 1;
	const float shift = wakes.Origin.Step;
	wakes.Step({{1, {40.0f - shift, 0.0f, 0.0f}, 0.6f, 8.0f}, {2, {40.0f - shift, 0.0f, 90.0f}, 3.0f, 8.0f}});
	REQUIRE(wakes.Count == 2);
	CHECK(std::fabs(wakes.Rows[boat].Marks[3].x + shift - beforeX) < 6.0f);

	// Both are lifted out, and one is put down far off: what they left fades where it is.
	float most = 0.0f, foam = wakes.Rows[boat].Marks[1].w;
	wakes.Step({{1, {500.0f - shift, 0.0f, 0.0f}, 0.6f, 8.0f}});
	CHECK(wakes.Count == 3);
	for (int step = 0; step < 30; step++) {
		wakes.Step({});
		most = std::max(most, foam - wakes.Rows[boat].Marks[1].w);
		foam = wakes.Rows[boat].Marks[1].w;
	}
	CHECK(most < 0.1f);
	for (int step = 0; step < 300; step++)
		wakes.Step({});
	CHECK(wakes.Count == 0);
	// A clock that is set back begins anew.
	wakes.Step({{1, {}, 1.0f, 5.0f}});
	wakes.Step({{1, {}, 1.0f, 5.0f}}, -50.0f);
	CHECK(wakes.Count == 1);
}

TEST_CASE("a crowd in the water does not take turns at its wakes", "[render][water]") {
	// Forty runners about as fast as each other: some have a wake and keep it.
	Wakes wakes;
	std::vector<float> before(41, 0.0f);
	float most = 0.0f;
	int changes = 0;
	for (int step = 0; step < 600; step++) {
		std::vector<render::WakeBody> crowd;
		for (int runner = 0; runner < 40; runner++)
			crowd.push_back(
				{static_cast<uint64_t>(runner + 1),
				 {static_cast<float>(step) * 0.1f, 0.0f, static_cast<float>(runner) * 5.0f},
				 0.6f,
				 6.0f + std::sin(static_cast<float>(step * (runner + 3)) * 0.05f)}
			);
		wakes.Step(crowd);
		REQUIRE(wakes.Count <= render::MOST_WAKE_TRAILS);
		std::vector<float> now(41, 0.0f);
		for (size_t row = 0; row < wakes.Count; row++)
			now[static_cast<size_t>(std::lround(wakes.Rows[row].Place.z / 5.0f))] = wakes.Rows[row].Motion.x;
		for (size_t runner = 0; runner < now.size(); runner++) {
			most = std::max(most, std::fabs(now[runner] - before[runner]));
			if (step > 60) changes += (now[runner] > 0.0f) != (before[runner] > 0.0f) ? 1 : 0;
		}
		before = now;
	}
	CHECK(most < 0.1f);
	CHECK(changes == 0);
}
