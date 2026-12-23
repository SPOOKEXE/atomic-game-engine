// Which door a travelling client takes and how it lines up with it. The
// handover itself needs servers, and `just portal-crowd` runs that.

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <loadtest/Travel.hpp>
#include <map>
#include <string>

TEST_SUITE_ID("tools.loadtest.travel")

using engine::core::Vector3;
using loadtest::DoorPoint;
using loadtest::FurthestFromDoor;
using loadtest::NextDoor;
using loadtest::Obstacle;
using loadtest::RoundObstacles;

TEST_CASE("three crossings see every one of four worlds, and a cohort spreads over the doors", "[loadtest]") {
	const std::array<std::string, 4> worlds{"a", "b", "c", "d"};
	std::map<std::string, uint32_t> first;
	for (uint32_t ordinal = 0; ordinal < 12; ordinal++) {
		std::string here = worlds[ordinal % 4];
		std::map<std::string, uint32_t> visits{{here, 1}};
		for (int crossing = 0; crossing < 3; crossing++) {
			std::vector<std::string> doors;
			for (const auto &world : worlds)
				if (world != here) doors.push_back(world);
			const auto door = NextDoor(doors, visits, ordinal);
			REQUIRE(door.has_value());
			here = doors[*door];
			visits[here]++;
			if (crossing == 0) first[worlds[ordinal % 4] + here]++;
		}
		CHECK(visits.size() == 4);
	}
	CHECK(first.size() == 12);
	CHECK_FALSE(NextDoor({}, {}, 3).has_value());
}

TEST_CASE("a body may be as far from its door as it can have walked since", "[loadtest]") {
	// A satellite link that lost one message: two and a quarter seconds of walking.
	CHECK(FurthestFromDoor(2.25, true) > 36.2f);
	CHECK(FurthestFromDoor(0.5, true) < 36.2f);
	// With no network in the way it is there within a second, however long that took.
	CHECK(FurthestFromDoor(2.25, false) == 16.0f);
}

TEST_CASE("a slow client answers for itself and not for those who walked on with it", "[loadtest]") {
	// Everybody has time to stop and be counted, in a short run a quarter of it.
	CHECK_FALSE(loadtest::TimeToStop(139.0, 180.0));
	CHECK(loadtest::TimeToStop(140.0, 180.0));
	CHECK_FALSE(loadtest::TimeToStop(14.0, 20.0));
	CHECK(loadtest::TimeToStop(15.0, 20.0));

	loadtest::TravelReport report;
	report.Finished = true;
	report.Crossings.resize(3);
	CHECK(loadtest::WhyUnfinished(report, 3).empty());
	// It stopped with the rest, two doors into three.
	report.Crossings.resize(2);
	CHECK(loadtest::WhyUnfinished(report, 3) == "not through 3 doors in time");
	report.Crossings.resize(9);
	report.Finished = false;
	CHECK(loadtest::WhyUnfinished(report, 3) == "still walking at the end");
	report.State = "lost its connection to 'far'";
	CHECK(loadtest::WhyUnfinished(report, 3) == report.State);
}

TEST_CASE("a body walks round what is in the way, lines up with a door and goes through", "[loadtest]") {
	const Vector3 mouth{16.0f, 3.5f, 0.0f};
	// A landmark in the middle, a door post on each side and somebody standing
	// off the line.
	const std::array<Obstacle, 4> obstacles{
		Obstacle{{0.0f, 0.0f, 0.0f}, 8.0f},
		Obstacle{{16.0f, 0.0f, 3.2f}, 1.9f},
		Obstacle{{16.0f, 0.0f, -3.2f}, 1.9f},
		Obstacle{{3.0f, 0.0f, 11.0f}, 2.2f},
	};
	for (const float facing : {1.0f, -1.0f}) {
		for (const Vector3 start : {
				 Vector3{-14.0f, 2.7f, 0.0f},
				 Vector3{-9.0f, 2.7f, 12.0f},
				 Vector3{0.0f, 2.7f, -15.0f},
				 Vector3{0.0f, 2.7f, 7.0f},
				 Vector3{28.0f, 2.7f, 9.0f},
			 }) {
			INFO("from " << start.X << ", " << start.Z << " facing " << facing);
			Vector3 at = start;
			const float side = start.X < mouth.X ? -1.0f : 1.0f;
			int steps = 0;
			for (; steps < 400 && (at.X - mouth.X) * side > 0.0f; steps++) {
				const Vector3 to = DoorPoint(at, mouth, {facing, 0.0f, 0.0f});
				CHECK(to.Y == at.Y);
				const Vector3 heading = RoundObstacles(at, to, obstacles);
				CHECK(std::abs(heading.Magnitude() - 1.0f) < 1e-3f);
				CHECK(heading.Y == 0.0f);
				at = at + heading * 0.3f;
				if (steps < 8) continue;
				for (const Obstacle &obstacle : obstacles)
					CHECK(
						Vector3{at.X - obstacle.Centre.X, 0.0f, at.Z - obstacle.Centre.Z}.Magnitude() >
						obstacle.Radius - 0.4f
					);
			}
			CHECK(steps < 400);
			// In its own right-hand lane, and clear of the posts.
			const float lane = -side * (at.Z - mouth.Z);
			CHECK(lane > 0.6f);
			CHECK(lane < 1.5f);
		}
	}
}
