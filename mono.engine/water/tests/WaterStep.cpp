// Bodies in water, through the whole pipeline a server runs.

#include "WaterWorld.hpp"

#include <engine/physics/BodyMotion.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/Buoyancy.hpp>
#include <engine/water/WaterField.hpp>
#include <engine/water/WaterStep.hpp>
#include <engine/world/WallClock.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

TEST_SUITE_ID("engine.water.step")
TEST_DEPENDS("engine.water.buoyancy")
TEST_DEPENDS("engine.water.field")

using namespace engine;
using Catch::Matchers::WithinAbs;
using water::testing::Calm;
using water::testing::TICK;
using water::testing::WaterWorld;

TEST_CASE("a box and a boat rest at the waterline for a minute", "[water][buoyancy]") {
	WaterWorld world;
	const ecs::Entity lake = world.Lake({200.0f, 20.0f, 200.0f}, Calm());
	// Half as dense as water, so half of it stands out.
	const ecs::Entity box = world.Box({-20.0f, 1.5f, 0.0f}, {1.0f, 1.0f, 1.0f}, 500.0f);
	// A flat hull with a cabin welded high on it: top heavy, and stable because it
	// is wide.
	const ecs::Entity hull = world.Box({0.0f, 1.0f, 0.0f}, {4.0f, 0.5f, 1.5f}, 300.0f);
	const ecs::Entity cabin = world.Box({0.5f, 2.0f, 0.0f}, {1.0f, 0.5f, 1.0f}, 200.0f);
	world.Weld(hull, cabin);
	// Lighter than anything that floats: an explicit step throws this one.
	const ecs::Entity cork = world.Box({20.0f, 2.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, 0.7f);

	world.Run(20.0f);
	float highest = 0.0f, lowest = 0.0f, fastest = 0.0f;
	const float boxRest = world.At(box).Y, boatRest = world.At(hull).Y;
	for (int tick = 0; tick < 40 * 60; tick++) {
		world.Systems.Tick(world.Store, TICK);
		highest = std::max({highest, world.At(box).Y - boxRest, world.At(hull).Y - boatRest});
		lowest = std::min({lowest, world.At(box).Y - boxRest, world.At(hull).Y - boatRest});
		for (const ecs::Entity part : {box, hull, cabin, cork})
			fastest = std::max(fastest, world.MotionOf(part).Linear.Magnitude());
	}

	// The lake is 40,000 square metres, so what floats raises it under 0.2 mm.
	CHECK_THAT(boxRest, WithinAbs(0.0f, 0.01f));
	// 4.4 tonnes on 24 square metres sink 0.1833 m; the hull is 1 m tall.
	const float boatMass = 24.0f * 300.0f + 4.0f * 200.0f;
	CHECK_THAT(boatRest, WithinAbs(0.5f - boatMass / 1000.0f / 24.0f, 0.02f));
	CHECK_THAT(world.At(cork).Y, WithinAbs(1.0f, 0.01f));
	CHECK(world.Up(hull).Y > 0.999f);
	CHECK(highest < 0.002f);
	CHECK(lowest > -0.002f);
	CHECK(fastest < 0.05f);
	// Nothing moves here, so the solver may stop asking.
	CHECK(physics::Sleeping(world.Store, box));
	CHECK(physics::Sleeping(world.Store, hull));

	// Until the lake drains from under them.
	world.Store.GetMutable<scene::WaterBody>(lake)->Level = -2.0f;
	world.Run(20.0f);
	CHECK_THAT(world.At(box).Y, WithinAbs(boxRest - 2.0f, 0.01f));
	CHECK_THAT(world.At(hull).Y, WithinAbs(boatRest - 2.0f, 0.01f));
	CHECK_THAT((world.At(cabin) - world.At(hull)).Magnitude(), WithinAbs(std::hypot(0.5f, 1.0f), 0.01f));
}

TEST_CASE("a tall boat rolled over in waves stays bounded and floats", "[water][buoyancy]") {
	WaterWorld world;
	scene::WaterWaves waves;
	waves.Height = 0.8f;
	waves.Length = 18.0f;
	world.Lake({400.0f, 20.0f, 400.0f}, waves);
	const ecs::Entity hull = world.Box({0.0f, 1.0f, 0.0f}, {4.0f, 0.5f, 1.5f}, 300.0f);
	const ecs::Entity cabin = world.Box({0.5f, 2.0f, 0.0f}, {1.0f, 0.5f, 1.0f}, 200.0f);
	world.Weld(hull, cabin);
	// A plank and a cork: long and thin, and nearly weightless.
	const ecs::Entity plank = world.Box({15.0f, 0.5f, 0.0f}, {3.0f, 0.05f, 0.2f}, 600.0f);
	const ecs::Entity cork = world.Box({-15.0f, 1.0f, 0.0f}, {0.2f, 0.2f, 0.2f}, 5.0f);
	// Drops from high up and goes right under.
	const ecs::Entity dropped = world.Box({0.0f, 25.0f, 30.0f}, {1.0f, 1.0f, 1.0f}, 700.0f);

	float firstHalf = 0.0f, secondHalf = 0.0f, tilt = 1.0f;
	bool bounded = true;
	for (int tick = 0; tick < 60 * 60; tick++) {
		world.Systems.Tick(world.Store, TICK);
		if (tick < 10 * 60) continue;
		float energy = 0.0f;
		for (const ecs::Entity part : {hull, plank, cork, dropped}) {
			const scene::Motion motion = world.MotionOf(part);
			energy = std::max(energy, motion.Linear.MagnitudeSquared() + motion.Angular.MagnitudeSquared());
			const core::Vector3 at = world.At(part);
			bounded = bounded && std::fabs(at.Y) < 1.5f && std::isfinite(at.X) && std::isfinite(at.Z);
		}
		(tick < 35 * 60 ? firstHalf : secondHalf) = std::max(tick < 35 * 60 ? firstHalf : secondHalf, energy);
		tilt = std::min(tilt, world.Up(hull).Y);
	}
	CHECK(bounded);
	// Waves move them, and go on moving them no harder.
	CHECK(firstHalf > 0.01f);
	CHECK(secondHalf < firstHalf * 1.5f);
	CHECK(secondHalf < 9.0f);
	CHECK(tilt > 0.8f);
}

TEST_CASE(
	"a box of water in the air holds what is in it and nothing beside or under it", "[water][buoyancy]"
) {
	WaterWorld world;
	const ecs::Entity tank = world.Store.CreateInstance(scene::WaterVolumeClass(), "Tank");
	REQUIRE(world.Store.SetParent(tank, world.Workspace));
	REQUIRE(world.Store.IsA(tank, scene::WaterBodyClass()));
	// Its water is from 8 to 14 and turned a quarter, so that it is 10 wide along X.
	world.Store.Set(
		tank,
		scene::Transform{core::CFrame{{0.0f, 11.0f, 0.0f}} * core::CFrame::Angles(0.0f, 1.57079633f, 0.0f)}
	);
	REQUIRE(world.Store.Get<scene::WaterBody>(tank)->Shape == scene::WaterShape::Box);
	world.Store.GetMutable<scene::WaterBody>(tank)->Size = {4.0f, 6.0f, 10.0f};
	world.Store.Set(tank, Calm());

	const water::WaterField field = water::CompileWater(world.Store, 0.0);
	REQUIRE(field.Bodies.size() == 1);
	CHECK_THAT(field.Bodies.front().Volume(), WithinAbs(240.0f, 1.0e-3f));
	CHECK(field.At({4.9f, 8.1f, 1.9f}).has_value());
	CHECK_FALSE(field.At({4.9f, 7.9f, 1.9f}).has_value());
	CHECK_FALSE(field.At({1.9f, 9.0f, 4.9f}).has_value());

	// How much of a cube of two metres is wet, as it goes from the middle through a side, a
	// corner and the bottom.
	std::vector<water::FloatCell> cells;
	scene::Collider cube;
	cube.Extent = {1.0f, 1.0f, 1.0f};
	water::CutIntoCells(cube, {}, ecs::NULL_ENTITY, cells);
	const auto wet = [&](core::Vector3 at) {
		return water::Submerge(field, core::CFrame{at}, cells).Submerged;
	};
	CHECK_THAT(wet({0.0f, 11.0f, 0.0f}), WithinAbs(8.0f, 1.0e-3f));
	CHECK_THAT(wet({5.0f, 11.0f, 0.0f}), WithinAbs(4.0f, 1.0e-3f));
	CHECK_THAT(wet({5.0f, 11.0f, 2.0f}), WithinAbs(2.0f, 1.0e-3f));
	CHECK_THAT(wet({0.0f, 7.5f, 0.0f}), WithinAbs(2.0f, 1.0e-3f));
	CHECK_THAT(wet({0.0f, 14.5f, 0.0f}), WithinAbs(2.0f, 1.0e-3f));
	CHECK(wet({6.1f, 11.0f, 0.0f}) == 0.0f);
	CHECK(wet({0.0f, 6.9f, 0.0f}) == 0.0f);

	const ecs::Entity crate = world.Box({-2.5f, 9.5f, 0.0f}, {0.5f, 0.5f, 0.5f}, 500.0f);
	const ecs::Entity stone = world.Box({2.5f, 13.0f, 0.0f}, {0.5f, 0.5f, 0.5f}, 2500.0f);
	const ecs::Entity beside = world.Box({8.0f, 11.0f, 0.0f}, {0.5f, 0.5f, 0.5f}, 100.0f);
	const ecs::Entity under = world.Box({0.0f, 7.0f, 0.0f}, {0.5f, 0.5f, 0.5f}, 100.0f);
	world.Run(1.0f);
	// Free fall takes both 4.9 m down in the second.
	CHECK_THAT(world.At(beside).Y, WithinAbs(11.0f - 4.9f, 0.2f));
	CHECK_THAT(world.At(under).Y, WithinAbs(7.0f - 4.9f, 0.2f));
	world.Run(19.0f);
	// Half under, in water that it raises by half a cubic metre on 40 square metres.
	CHECK_THAT(world.At(crate).Y, WithinAbs(14.0125f, 0.02f));
	CHECK(world.At(stone).Y < 0.0f);
}

TEST_CASE("a river carries, a lake fills, and a dense part sinks", "[water][flow]") {
	WaterWorld world;
	const ecs::Entity river = world.Lake({0.0f, 0.0f, 0.0f}, Calm());
	{
		auto *body = world.Store.GetMutable<scene::WaterBody>(river);
		body->Shape = scene::WaterShape::River;
		for (int at = 0; at < 4; at++) {
			const ecs::Entity point = world.Store.CreateInstance(scene::WaterPointClass(), "Point");
			world.Store.SetParent(point, river);
			world.Store.Set(point, scene::Transform{core::CFrame{{at * 40.0f, 0.0f, 100.0f}}});
			world.Store.Set(point, scene::WaterPoint{10.0f, 3.0f, 2.0f});
		}
	}
	const ecs::Entity adrift = world.Box({10.0f, 0.0f, 100.0f}, {0.5f, 0.5f, 0.5f}, 500.0f);

	// 100 square metres: a 10 t box half under raises it by 0.1 m.
	const ecs::Entity pond = world.Store.CreateInstance(scene::WaterBodyClass(), "Pond");
	world.Store.SetParent(pond, world.Workspace);
	world.Store.Set(pond, scene::Transform{core::CFrame{{0.0f, 0.0f, -50.0f}}});
	world.Store.Set(pond, Calm());
	world.Store.GetMutable<scene::WaterBody>(pond)->Size = {10.0f, 6.0f, 10.0f};
	scene::WaterBalance balance;
	balance.Dynamic = true;
	balance.Inflow = 5.0f;
	balance.OverflowLevel = 0.5f;
	world.Store.Set(pond, balance);
	const ecs::Entity barge = world.Box({0.0f, 0.5f, -50.0f}, {2.5f, 1.0f, 1.0f}, 1000.0f * 0.5f);
	const ecs::Entity anchor = world.Box({3.5f, 0.0f, -50.0f}, {0.2f, 0.2f, 0.2f}, 5000.0f);

	world.Run(5.0f);
	// Five cubic metres a second on a hundred square metres.
	CHECK_THAT(world.Store.Get<scene::WaterBody>(pond)->Level, WithinAbs(0.25f, 0.003f));
	CHECK(world.At(anchor).Y < -2.0f);
	world.Run(15.0f);
	const scene::WaterBody filled = *world.Store.Get<scene::WaterBody>(pond);
	CHECK_THAT(filled.Level, WithinAbs(0.5f, 0.001f));
	CHECK_THAT(filled.Displaced, WithinAbs(0.1f, 0.006f));
	CHECK_THAT(world.At(barge).Y, WithinAbs(filled.Level + filled.Displaced, 0.03f));

	CHECK_THAT(world.MotionOf(adrift).Linear.X, WithinAbs(2.0f, 0.1f));
	CHECK(world.At(adrift).X > 40.0f);
	CHECK_THAT(world.At(adrift).Z, WithinAbs(100.0f, 0.5f));
	const water::WetBody *wet = water::WetBodyOf(world.Store, adrift);
	REQUIRE(wet != nullptr);
	CHECK(wet->Body == river);
	CHECK_THAT(wet->Submerged, WithinAbs(0.5f, 0.02f));
}

TEST_CASE(
	"two worlds told the same things agree bit for bit, and nonsense is survived", "[water][determinism]"
) {
	const auto run = [] {
		WaterWorld world;
		scene::WaterWaves waves;
		waves.Model = scene::WaterWaveModel::WindSea;
		world.Lake({300.0f, 10.0f, 300.0f}, waves);
		std::vector<ecs::Entity> parts;
		for (int at = 0; at < 24; at++)
			parts.push_back(world.Box(
				{(at % 6) * 1.5f, 0.5f + (at / 6) * 1.2f, (at % 5) * 1.3f},
				{0.5f, 0.3f + 0.01f * at, 0.5f},
				300.0f + 20.0f * at
			));
		world.Run(6.0f);
		std::vector<core::Vector3> places;
		for (const ecs::Entity part : parts)
			places.push_back(world.At(part));
		return places;
	};
	const auto first = run(), second = run();
	bool same = true;
	for (size_t at = 0; at < first.size(); at++)
		same =
			same && first[at].X == second[at].X && first[at].Y == second[at].Y && first[at].Z == second[at].Z;
	CHECK(same);

	WaterWorld world;
	scene::WaterWaves waves;
	const float bad = std::numeric_limits<float>::quiet_NaN(), huge = std::numeric_limits<float>::max();
	waves.Height = huge;
	waves.Length = bad;
	waves.Direction = huge;
	waves.Count = -7;
	const ecs::Entity lake = world.Lake({huge, bad, -4.0f}, waves);
	const ecs::Entity ocean = world.Lake({}, waves);
	{
		auto *body = world.Store.GetMutable<scene::WaterBody>(ocean);
		body->Shape = scene::WaterShape::Ocean;
		body->Density = huge;
		body->FormDrag = bad;
		body->LinearDrag = huge;
		body->Flow = {bad, huge, 0.0f};
	}
	const ecs::Entity part = world.Box({0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, 500.0f);
	const ecs::Entity scale = world.Store.CreateInstance(scene::BuoyancyClass(), "Buoyancy");
	world.Store.SetParent(scale, part);
	world.Store.Set(scale, scene::Buoyancy{huge, huge});
	world.Run(1.0f);
	const core::Vector3 at = world.At(part);
	CHECK((std::isfinite(at.X) && std::isfinite(at.Y) && std::isfinite(at.Z)));
	world.Store.Destroy(lake);
	world.Store.Destroy(ocean);
	world.Run(0.1f);
	CHECK(water::WetBodyOf(world.Store, part) == nullptr);
}

TEST_CASE("a splash is told by the clock of the water and only by what fell in", "[water][flow]") {
	WaterWorld world;
	(void)world.Lake({200.0f, 20.0f, 200.0f}, Calm());
	// One that moves deep down came into view there and never met the surface.
	const ecs::Entity deep = world.Box({20.0f, -8.0f, 0.0f}, {0.5f, 0.5f, 0.5f}, 3000.0f);
	world.Store.Set(deep, scene::Motion{.Linear = {0.0f, -3.0f, 0.0f}, .Angular = {}});
	world.Run(TICK);
	REQUIRE(water::WetBodyOf(world.Store, deep) != nullptr);
	CHECK(water::WetBodyOf(world.Store, deep)->Impact > 0.5f);
	CHECK(water::WaterStateOf(world.Store)->Splashes.empty());

	const ecs::Entity part = world.Box({3.0f, 3.0f, 2.0f}, {0.5f, 0.5f, 0.5f}, 900.0f);
	for (int tick = 0; tick < 120 && water::WaterStateOf(world.Store)->Splashes.empty(); tick++)
		world.Run(TICK);
	const water::WaterState &state = *water::WaterStateOf(world.Store);
	REQUIRE(state.Splashes.size() == 1);
	const water::WaterSplash splash = state.Splashes.front();
	CHECK(splash.Seconds == state.Field.Seconds);
	CHECK(splash.Speed == water::WetBodyOf(world.Store, part)->Impact);
	CHECK_THAT(splash.Place.X, WithinAbs(3.0, 0.05));
	CHECK_THAT(splash.Place.Y, WithinAbs(0.0, 0.01));

	// A function of the clock and nothing else.
	const water::SplashRing met = water::SplashAt(splash, splash.Seconds);
	const water::SplashRing open = water::SplashAt(splash, splash.Seconds + 0.5);
	CHECK(met.Speed == splash.Speed);
	CHECK(met.Radius == splash.Radius);
	CHECK(open.Speed < met.Speed);
	CHECK(open.Speed > 0.0f);
	CHECK(open.Radius > met.Radius);
	CHECK(water::SplashAt(splash, splash.Seconds - 0.1).Speed == 0.0f);
	CHECK(water::SplashAt(splash, splash.Seconds + 5.0).Speed == 0.0f);
	world.Run(1.5f);
	CHECK(water::WaterStateOf(world.Store)->Splashes.empty());
}

TEST_CASE("late word of the server never sets a replica's water back", "[water][flow]") {
	world::RegisterWallClockTypes();
	WaterWorld client;
	(void)client.Lake();
	constexpr double STEP = 1.0 / 60.0;
	const auto hear = [&](uint64_t tick) {
		client.Store.SetAdoptOnly(false);
		client.Store.SetResource(world::ServerClock{0.0, STEP});
		client.Store.SetResource(world::AuthorityTick{tick, client.Store.Time().Elapsed});
		client.Store.SetAdoptOnly(true);
	};
	constexpr uint64_t BEGINS = 5000;
	hear(BEGINS);
	client.Run(TICK);
	CHECK_THAT(water::WaterSeconds(client.Store), WithinAbs(double(BEGINS + 1) * STEP, 1.0e-6));

	// Each word is up to three ticks old, another number of them each time.
	double last = water::WaterSeconds(client.Store);
	bool runs = true;
	for (uint64_t tick = 1; tick < 900; tick++) {
		hear(BEGINS + tick - tick * 7 % 4);
		client.Run(TICK);
		const double now = water::WaterSeconds(client.Store);
		runs = runs && now - last > 0.85 * STEP && now - last < 1.15 * STEP;
		last = now;
	}
	CHECK(runs);
	CHECK_THAT(last, WithinAbs(double(BEGINS + 900) * STEP - 1.5 * STEP, 1.5 * STEP));

	// A server that is somewhere else altogether is believed at once.
	hear(BEGINS * 3);
	client.Run(TICK);
	CHECK_THAT(water::WaterSeconds(client.Store), WithinAbs(double(BEGINS * 3 + 1) * STEP, 1.0e-6));
}
