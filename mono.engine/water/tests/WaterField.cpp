// Which water is over a place, and what it is like there.

#include "WaterWorld.hpp"

#include <engine/testing/Suite.hpp>
#include <engine/water/WaterField.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>

TEST_SUITE_ID("engine.water.field")
TEST_DEPENDS("engine.water.waves")

using namespace engine;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using water::testing::Calm;
using water::testing::WaterWorld;

TEST_CASE("shapes cover what they say and the highest water wins", "[water][field]") {
	WaterWorld world;
	const ecs::Entity lake = world.Lake({40.0f, 6.0f, 20.0f}, Calm());
	world.Store.Set(
		lake,
		scene::Transform{core::CFrame{{100.0f, 2.0f, 0.0f}} * core::CFrame::Angles(0.0f, 1.57079633f, 0.0f)}
	);
	const ecs::Entity sea = world.Lake({}, Calm());
	world.Store.GetMutable<scene::WaterBody>(sea)->Shape = scene::WaterShape::Ocean;
	world.Store.GetMutable<scene::WaterBody>(sea)->Size.Y = 50.0f;

	water::WaterField field = water::CompileWater(world.Store, 0.0);
	REQUIRE(field.Bodies.size() == 2);
	// Turned a quarter, its long side runs along Z.
	CHECK(field.At({100.0f, 0.0f, 18.0f})->Body == lake);
	CHECK_THAT(field.At({100.0f, 0.0f, 18.0f})->Height, WithinAbs(2.0f, 1.0e-5f));
	CHECK(field.At({112.0f, 0.0f, 0.0f})->Body == sea);
	CHECK(field.At({5000.0f, -3.0f, 5000.0f})->Body == sea);
	CHECK_FALSE(field.At({5000.0f, -60.0f, 5000.0f}).has_value());

	const auto &pool = field.Bodies[0].Body == lake ? field.Bodies[0] : field.Bodies[1];
	CHECK_THAT(pool.SurfaceArea(), WithinRel(800.0f, 1.0e-5f));
	CHECK_THAT(pool.Volume(), WithinRel(4800.0f, 1.0e-5f));

	world.Store.GetMutable<scene::WaterBody>(lake)->Shape = scene::WaterShape::Ellipse;
	world.Store.GetMutable<scene::WaterBody>(sea)->Enabled = false;
	field = water::CompileWater(world.Store, 0.0);
	REQUIRE(field.Bodies.size() == 1);
	CHECK_FALSE(field.At({109.0f, 0.0f, 18.0f}).has_value());
	CHECK(field.At({100.0f, 0.0f, 18.0f}).has_value());
	CHECK_THAT(field.Bodies[0].SurfaceArea(), WithinRel(800.0f * 0.785398f, 1.0e-4f));
}

TEST_CASE("the height over a place is the surface that has moved there", "[water][field]") {
	WaterWorld world;
	scene::WaterWaves waves;
	waves.Height = 1.2f;
	waves.Length = 16.0f;
	waves.Steepness = 1.0f;
	const ecs::Entity lake = world.Lake({400.0f, 30.0f, 400.0f}, waves);
	const water::WaterField field = water::CompileWater(world.Store, 37.25);
	REQUIRE(field.Bodies.size() == 1);
	const water::CompiledWater &body = field.Bodies.front();
	float worst = 0.0f;
	for (float x = -40.0f; x < 40.0f; x += 2.3f)
		for (float z = -40.0f; z < 40.0f; z += 3.1f) {
			// Away from the edge, so waves are whole.
			const water::WavePoint point = water::EvaluateWaves(body.Waves, x, z);
			const auto over = body.At({x + point.Offset.X, 0.0f, z + point.Offset.Z});
			REQUIRE(over.has_value());
			worst = std::max(worst, std::fabs(over->Height - point.Offset.Y));
		}
	CHECK(worst < 0.002f);
	CHECK(water::ShoreFadeAt(0.0f, 4.0f) == 0.0f);
	CHECK(water::ShoreFadeAt(4.0f, 4.0f) == 1.0f);
	const auto edge = body.At({199.99f, 0.0f, 0.0f});
	REQUIRE(edge.has_value());
	CHECK_THAT(edge->Height, WithinAbs(0.0f, 0.02f));
	CHECK(world.Store.Alive(lake));
}

TEST_CASE("a river follows its points and falls white where it is steep", "[water][field]") {
	const scene::WaterPoint shape{8.0f, 2.0f, 1.5f};
	const std::vector<water::ChannelPoint> points = {
		{{0.0f, 10.0f, 0.0f}, shape},
		{{40.0f, 9.8f, 0.0f}, shape},
		{{60.0f, 9.7f, 20.0f}, shape},
		{{62.0f, 1.0f, 22.0f}, {6.0f, 1.0f, 5.0f}},
		{{100.0f, 0.8f, 40.0f}, shape}
	};
	const auto sections = water::BuildChannel(points, 0.5f);
	REQUIRE(sections.size() > points.size());
	REQUIRE(sections.size() <= water::MAX_CHANNEL_SECTIONS);
	float gentle = 0.0f, steep = 0.0f;
	bool falling = true, running = true;
	for (size_t at = 0; at < sections.size(); at++) {
		const water::ChannelSection &section = sections[at];
		CHECK_THAT(section.Right.Magnitude(), WithinAbs(1.0f, 1.0e-4f));
		CHECK_THAT(section.Right.Dot(section.Along), WithinAbs(0.0f, 1.0e-3f));
		if (at > 0) {
			falling = falling && section.Centre.Y <= sections[at - 1].Centre.Y + 1.0e-4f;
			running = running && section.Distance > sections[at - 1].Distance;
		}
		if (section.Centre.X < 35.0f) gentle = std::max(gentle, section.Rapids);
		if (section.Centre.Y < 9.0f && section.Centre.Y > 2.5f) steep = std::max(steep, section.Rapids);
	}
	CHECK(falling);
	CHECK(running);
	CHECK_THAT(sections.front().Centre.Y, WithinAbs(10.5f, 1.0e-4f));
	CHECK(gentle < 0.2f);
	CHECK(steep > 0.8f);

	// Too few points, points on top of each other, and no numbers at all.
	CHECK(water::BuildChannel(std::span(points).first(1), 0.0f).empty());
	const float bad = std::nanf("");
	const std::vector<water::ChannelPoint> junk = {
		{{0.0f, 0.0f, 0.0f}, shape},
		{{0.0f, 0.0f, 0.0f}, {bad, bad, bad}},
		{{bad, 0.0f, 0.0f}, shape},
		{{1.0e9f, 0.0f, 0.0f}, {-3.0f, -1.0f, 1.0e30f}}
	};
	for (const water::ChannelSection &section : water::BuildChannel(junk, 0.0f)) {
		CHECK(std::isfinite(section.Centre.MagnitudeSquared()));
		CHECK(std::isfinite(section.HalfWidth));
	}
	CHECK(water::BuildChannel(junk, 0.0f).size() <= water::MAX_CHANNEL_SECTIONS);
}
