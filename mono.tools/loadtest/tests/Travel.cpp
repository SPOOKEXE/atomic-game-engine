// Which door a travelling client takes and how it lines up with it. The
// handover itself needs servers, and `just portal-crowd` runs that.

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <loadtest/Travel.hpp>
#include <map>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("tools.loadtest.travel")

using engine::core::Vector3;
using loadtest::DoorPoint;
using loadtest::FurthestFromDoor;
using loadtest::NextDoor;
using loadtest::Obstacle;
using loadtest::RoundObstacles;
using loadtest::SecondsThrough;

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
	// Word that it went through came 1.6 s late, and the body had walked 31 studs.
	const double late = SecondsThrough(10.0, 9.33, 7.8);
	CHECK(FurthestFromDoor(10.0 - 9.33, true) < 31.1f);
	CHECK(FurthestFromDoor(late, true) > 31.1f);
	// A source that still shows a body it was said to have sent off adds nothing.
	CHECK(SecondsThrough(10.0, 9.33, 9.9) == 10.0 - 9.33);
	// One drawn at the other door, a hundred studs away, is caught however late.
	CHECK(FurthestFromDoor(late, true) < 100.0f);
	CHECK(FurthestFromDoor(SecondsThrough(10.0, 8.6, 5.0), true) < 100.0f);
}

TEST_CASE("a body nobody sees comes out of its door and stops on the far plaza", "[loadtest]") {
	constexpr double STEP = 1.0 / 30.0;
	// Walked at 16 studs a second for as long as it is told to. It went through at
	// zero, the source's last tick with it came then, and the far side is first seen
	// after `silence`. `heardAt` is when word came that it is through.
	const auto walked = [&](double silence, double heardAt) {
		double studs = 0.0;
		for (double now = 0.0; now < silence; now += STEP)
			if (loadtest::WalksOnUnseen(SecondsThrough(now, now < heardAt ? now : heardAt, 0.0)))
				studs += 16.0 * STEP;
		return studs;
	};
	// Seen soon, it does not stop on the way.
	CHECK(walked(1.0, 0.5) > 15.0);
	// The hub's far edge is 76 studs from a door, and one walked 98 in 6.57 s.
	CHECK(walked(6.57, 0.7) > 16.0);
	CHECK(walked(6.57, 0.7) < 40.0);
	// Nor does it matter that word itself was held up as long.
	CHECK(walked(6.57, 6.5) == walked(6.57, 0.7));
}

TEST_CASE("a client steers through a door however old the place it hears", "[loadtest]") {
	// The door is walked to over a link of so many ticks each way that loses nothing.
	constexpr double STEP = 1.0 / 30.0;
	const Vector3 mouth{0.0f, 0.0f, 0.0f}, normal{0.0f, 0.0f, 1.0f};
	const auto ticksToThrough = [&](size_t late, bool predicts) {
		Vector3 body{14.0f, 0.0f, 12.0f};
		std::vector<Vector3> places(late + 1, body), moves(2 * late, Vector3{});
		for (int tick = 0; tick < 900; tick++) {
			const Vector3 heard = places[places.size() - 1 - late];
			// Sent after the newest move the heard place has in it.
			const std::span<const Vector3> under(moves.end() - static_cast<ptrdiff_t>(2 * late), moves.end());
			const Vector3 ahead = predicts ? loadtest::WalkedOn(heard, under, STEP) : heard;
			moves.push_back(loadtest::SteerToDoor(heard, ahead, mouth, normal, {}));
			const Vector3 next =
				loadtest::WalkedOn(body, std::span(moves).subspan(moves.size() - 1 - late, 1), STEP);
			if (body.Z > 0.0f && next.Z <= 0.0f && std::abs(next.X) < 2.1f) return tick;
			body = next;
			places.push_back(body);
		}
		return 900;
	};
	for (const size_t late : {size_t{0}, size_t{2}, size_t{5}, size_t{10}}) {
		CAPTURE(late);
		CHECK(ticksToThrough(late, true) < 120);
	}
	// By the heard place alone it goes round and round in front of the door.
	CHECK(ticksToThrough(10, false) == 900);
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
