// Who has which time: the rows `physics.body-rates` keeps, for a body alone, a welded set, a
// thing with a `LocalTime`, and what falls asleep or leaves.

#include "fixtures/TimeWorld.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/physics/BodyRates.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.physics.bodyrates")
TEST_TIER("fast")
TEST_DEPENDS("engine.scene.timevolume")

using namespace engine;
using Catch::Approx;
using core::CFrame;
using core::Vector3;
using ecs::Entity;
using physics::testing::ScopedJobs;
using physics::testing::TimeWorld;

namespace {
	double Counted(const char *name) {
		for (const core::Counter &entry : core::Metrics::Counters())
			if (entry.Name == core::Name(name)) return entry.Value;
		return 0.0;
	}
}

TEST_CASE("only what is in a volume has a row, and loses it outside", "[physics][bodyrates]") {
	TimeWorld world;
	const Entity inside = world.Box(CFrame(core::Vector3{0.0f, 50.0f, 0.0f}), {1.0f, 1.0f, 1.0f});
	const Entity outside = world.Box(CFrame(core::Vector3{30.0f, 50.0f, 0.0f}), {1.0f, 1.0f, 1.0f});
	const Entity wall = world.Box(CFrame(core::Vector3{3.0f, 50.0f, 0.0f}), {1.0f, 1.0f, 1.0f}, 0.0f);
	world.Tick();
	CHECK_FALSE(scene::AnyBodyRate(world.Store));

	const Entity zone = world.Zone({0.0f, 50.0f, 0.0f}, {20.0f, 20.0f, 20.0f}, 0.25f);
	const float before = world.Moving(inside).Linear.Y;
	world.Tick();
	CHECK(world.Rate(inside) == 0.25f);
	CHECK(world.Rate(outside) == 1.0f);
	CHECK_FALSE(world.Store.Has<scene::BodyRate>(outside));
	CHECK_FALSE(world.Store.Has<scene::BodyRate>(wall));
	// A quarter of the speed, and a sixteenth of the weight for one tick.
	CHECK(world.Moving(inside).Linear.Y == Approx(0.25f * before - 9.81f / 60.0f / 16.0f));

	world.SetRate(zone, 0.001f);
	world.Tick();
	CHECK(world.Store.Get<scene::BodyRate>(inside)->Held());
	const Vector3 stands = world.Place(inside);
	world.Tick(100);
	CHECK(world.Place(inside) == stands);

	world.Store.Destroy(zone);
	world.Tick();
	CHECK_FALSE(scene::AnyBodyRate(world.Store));
	CHECK(world.Moving(inside).Linear.Y < before);
}

TEST_CASE("a welded set has one time, that of its middle", "[physics][bodyrates]") {
	TimeWorld world;
	// A long bar of five, whose middle is outside and two of whose parts are inside.
	std::vector<Entity> bar;
	for (int at = 0; at < 5; at++) {
		bar.push_back(
			world.Box(CFrame(core::Vector3{static_cast<float>(at) * 2.0f, 50.0f, 0.0f}), {2.0f, 1.0f, 1.0f})
		);
		if (at == 0) continue;
		world.Weld(bar[static_cast<size_t>(at) - 1], bar[static_cast<size_t>(at)]);
	}
	world.Tick(2);
	const Entity zone = world.Zone({0.0f, 50.0f, 0.0f}, {7.0f, 40.0f, 20.0f}, 0.5f);
	world.Tick(2);
	for (const Entity part : bar)
		CHECK(world.Rate(part) == 1.0f);
	world.Store.GetMutable<scene::TimeVolume>(zone)->Size.X = 9.0f;
	world.Tick(2);
	for (const Entity part : bar)
		CHECK(world.Rate(part) == 0.5f);
	const Vector3 step = world.Place(bar[4]) - world.Place(bar[0]);
	CHECK(step.X == Approx(8.0f).margin(1e-3f));
}

TEST_CASE("a thing has a time of its own, with or without a volume", "[physics][bodyrates]") {
	TimeWorld world;
	const Entity slow = world.Box(CFrame(core::Vector3{0.0f, 50.0f, 0.0f}), {1.0f, 1.0f, 1.0f});
	const Entity bearer = world.Box(CFrame(core::Vector3{4.0f, 50.0f, 0.0f}), {1.0f, 1.0f, 1.0f});
	const auto own = [&](Entity thing, float scale, bool volumes) {
		const Entity made =
			world.Store.CreateInstance(ecs::Classes::Find(core::Name("LocalTime")), "LocalTime");
		world.Store.SetParent(made, thing);
		scene::LocalTime row;
		row.Scale = scale;
		row.Volumes = volumes;
		world.Store.Set(made, row);
	};
	own(slow, 0.5f, true);
	own(bearer, 1.0f, false);
	world.Tick();
	CHECK(world.Rate(slow) == 0.5f);
	CHECK(world.Rate(bearer) == 1.0f);
	world.Everywhere(0.25f);
	world.Tick();
	CHECK(world.Rate(slow) == 0.125f);
	CHECK(world.Rate(bearer) == 1.0f);
}

TEST_CASE("one that stops being simulated or moving has the time of the world", "[physics][bodyrates]") {
	TimeWorld world;
	const Entity parked = world.Box(CFrame(core::Vector3{0.0f, 50.0f, 0.0f}), {1.0f, 1.0f, 1.0f});
	const Entity scripted = world.Box(CFrame(core::Vector3{4.0f, 50.0f, 0.0f}), {1.0f, 1.0f, 1.0f});
	world.Everywhere(0.25f);
	world.Tick();
	REQUIRE(world.Rate(parked) == 0.25f);
	world.Store.Remove<scene::Motion>(parked);
	world.Store.GetMutable<scene::RigidBody>(scripted)->Kind = scene::BodyKind::Kinematic;
	world.Tick();
	CHECK_FALSE(world.Store.Has<scene::BodyRate>(parked));
	CHECK_FALSE(world.Store.Has<scene::BodyRate>(scripted));
	// One given its motion again has its time at once, and not a tick later.
	world.Store.Set(parked, scene::Motion{{4.0f, 0.0f, 0.0f}, {}});
	physics::SyncBodyRate(world.Store, parked);
	CHECK(world.Rate(parked) == 0.25f);
	CHECK(world.Moving(parked).Linear.X == 1.0f);
}

TEST_CASE("the same rows and motions at every worker count", "[physics][bodyrates]") {
	std::vector<uint64_t> hashes;
	for (const unsigned workers : {1u, 3u, 0u}) {
		const ScopedJobs jobs(workers);
		TimeWorld world;
		world.Floor();
		std::vector<Entity> bodies;
		for (int at = 0; at < 600; at++)
			bodies.push_back(world.Box(
				CFrame(
					core::Vector3{
						static_cast<float>(at % 20) * 1.2f,
						1.0f + static_cast<float>(at / 100) * 1.3f,
						static_cast<float>(at / 20 % 5) * 1.2f
					}
				),
				{1.0f, 1.0f, 1.0f}
			));
		scene::TimeVolume ball;
		ball.Frame = CFrame(core::Vector3{10.0f, 2.0f, 2.0f});
		ball.Radius = 6.0f;
		ball.Feather = 4.0f;
		ball.Rate = 0.2f;
		const Entity volume = world.Volume(ball);
		for (int tick = 0; tick < 120; tick++) {
			world.Store.GetMutable<scene::TimeVolume>(volume)->Frame.Position.X =
				static_cast<float>(tick) * 0.2f;
			world.Tick();
		}
		hashes.push_back(world.Hash(bodies));
	}
	CHECK(hashes[0] == hashes[1]);
	CHECK(hashes[0] == hashes[2]);
}

TEST_CASE("the counters say how many, and end with the last volume", "[physics][bodyrates]") {
	TimeWorld world;
	for (int at = 0; at < 3; at++)
		world.Box(CFrame(core::Vector3{static_cast<float>(at) * 4.0f, 50.0f, 0.0f}), {1.0f, 1.0f, 1.0f});
	world.Zone({0.0f, 50.0f, 0.0f}, {2.0f, 20.0f, 20.0f}, 0.0f);
	world.Zone({6.0f, 50.0f, 0.0f}, {8.0f, 20.0f, 20.0f}, 0.5f);
	const double volumes = Counted("time.volumes"), bodies = Counted("time.bodies");
	const double held = Counted("time.held");
	world.Tick();
	CHECK(Counted("time.volumes") - volumes == 2.0);
	CHECK(Counted("time.bodies") - bodies == 3.0);
	CHECK(Counted("time.held") - held == 1.0);
}
