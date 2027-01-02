// Which water is over a place, and what it is like there.

#include "WaterWorld.hpp"

#include <engine/core/Random.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterField.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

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
	const water::RiverStretch whole{0, 5};
	const water::RiverChannels river(points, std::span(&whole, 1), 0.5f);
	REQUIRE(river.Pieces().size() > 1);
	float gentle = 0.0f, steep = 0.0f, above = 10.5f;
	bool falling = true, running = true, joined = true, inside = true, straight = true;
	float way = 0.0f;
	core::Vector3 last{0.0f, 10.5f, 0.0f};
	for (size_t piece = 0; piece < river.Pieces().size(); piece++) {
		const water::RiverPiece &cut = river.Pieces()[piece];
		const auto sections = river.SectionsOf(piece);
		REQUIRE(sections.size() == cut.Steps + 1);
		// Made once.
		CHECK(river.SectionsOf(piece).data() == sections.data());
		joined = joined && (sections.front().Centre + cut.Place).FuzzyEq(last, 1.0e-4f);
		for (size_t at = 0; at < sections.size(); at++) {
			const water::ChannelSection &section = sections[at];
			const core::Vector3 centre = section.Centre + cut.Place;
			CHECK_THAT(section.Right.Magnitude(), WithinAbs(1.0f, 1.0e-4f));
			CHECK_THAT(section.Right.Dot(section.Along), WithinAbs(0.0f, 1.0e-3f));
			falling = falling && centre.Y <= above + 1.0e-4f;
			above = centre.Y;
			// The metres along it only grow.
			falling = falling && (at == 0 ? section.Way == way : section.Way > way);
			way = section.Way;
			running = running && (at == 0 || !(centre == last));
			last = centre;
			for (const float side : {-1.0f, 1.0f})
				inside = inside && cut.Bounds.Contains(centre + section.Right * (section.HalfWidth * side)) &&
						 cut.Bounds.Contains(centre - core::Vector3{0.0f, section.Depth, 0.0f});
			// Between the head and the foot of the fall the sheet never turns back.
			if (centre.Y < 10.0f && centre.Y > 1.6f && at > 0)
				straight = straight && centre.X >= 60.0f - 1.0e-3f && centre.X <= 62.0f + 1.0e-3f;
			if (centre.X < 35.0f) gentle = std::max(gentle, section.Rapids);
			if (centre.Y < 9.0f && centre.Y > 2.5f) steep = std::max(steep, section.Rapids);
		}
	}
	CHECK(falling);
	CHECK(running);
	CHECK(joined);
	CHECK(inside);
	CHECK(straight);
	CHECK(last.FuzzyEq({100.0f, 1.3f, 40.0f}, 1.0e-4f));
	CHECK(gentle < 0.2f);
	CHECK(steep > 0.8f);

	// Too few points, points on top of each other, and no numbers at all.
	const water::RiverStretch one{0, 1};
	CHECK(water::RiverChannels(points, std::span(&one, 1), 0.0f).Pieces().empty());
	const float bad = std::nanf("");
	const std::vector<water::ChannelPoint> junk = {
		{{0.0f, 0.0f, 0.0f}, shape},
		{{0.0f, 0.0f, 0.0f}, {bad, bad, bad}},
		{{bad, 0.0f, 0.0f}, shape},
		{{0.0f, -9.0f, 0.0f}, shape},
		{{9.0e6f, 0.0f, 0.0f}, {-3.0f, -1.0f, 1.0e30f}},
		{{1.0e30f, 0.0f, 0.0f}, shape}
	};
	const water::RiverStretch all{0, 6};
	const water::RiverChannels wild(junk, std::span(&all, 1), 0.0f);
	REQUIRE(wild.Points().size() == 4);
	for (size_t piece = 0; piece < wild.Pieces().size(); piece++)
		for (const water::ChannelSection &section : wild.SectionsOf(piece)) {
			CHECK(std::isfinite(section.Centre.MagnitudeSquared()));
			CHECK(std::isfinite(section.HalfWidth));
			CHECK(std::isfinite(section.Along.MagnitudeSquared()));
		}
}

// Falls whose streaks light up at the same moment in the same places are seen at a glance.
TEST_CASE("no two falls run in step", "[water][field]") {
	const scene::WaterPoint shape{4.0f, 0.1f, 1.5f};
	std::vector<float> lucks;
	const auto lucksOf = [&](const core::Vector3 &spring, std::span<const float> ways) {
		// Two steps of one stream, with a ledge between them.
		const std::array points{
			water::ChannelPoint{spring, shape},
			water::ChannelPoint{spring + core::Vector3{4.0f, -0.01f, 0.0f}, shape},
			water::ChannelPoint{spring + core::Vector3{4.5f, -3.0f, 0.0f}, shape},
			water::ChannelPoint{spring + core::Vector3{7.0f, -3.1f, 0.0f}, shape},
			water::ChannelPoint{spring + core::Vector3{7.5f, -6.0f, 0.0f}, shape},
			water::ChannelPoint{spring + core::Vector3{12.0f, -6.1f, 0.0f}, shape}
		};
		const water::RiverStretch whole{0, static_cast<uint32_t>(points.size())};
		const water::RiverChannels river(points, std::span(&whole, 1), 0.0f, ways);
		std::vector<float> found;
		for (const water::ChannelSection &section : river.SectionsOf(0))
			if (section.Fallen > 0.0f && (found.empty() || found.back() != section.Luck))
				found.push_back(section.Luck);
		REQUIRE(found.size() == 2);
		return found;
	};
	// Streams alike in all but where they are.
	for (int stream = 0; stream < 8; stream++)
		for (const float luck : lucksOf({0.0f, 10.0f, 5.0f * static_cast<float>(stream)}, {})) {
			CHECK(luck >= 0.0f);
			CHECK(luck < 1.0f);
			lucks.push_back(luck);
		}
	std::ranges::sort(lucks);
	CHECK(std::ranges::adjacent_find(lucks, [](float one, float next) {
			  return next - one < 1.0e-3f;
		  }) == lucks.end());
	// Laid out anew somewhere else, a river that knows its metres has the falls it had.
	const std::array ways{800.0f, 804.0f, 807.0f, 809.5f, 812.5f, 817.0f};
	CHECK(lucksOf({0.0f, 10.0f, 0.0f}, ways) == lucksOf({350.0f, 10.0f, -80.0f}, ways));

	// Nor do two river bodies with one course, though the channels of each count from its own first point.
	WaterWorld world;
	for (const float z : {0.0f, 40.0f}) {
		const ecs::Entity river = world.Store.CreateInstance(scene::WaterBodyClass(), "River");
		world.Store.SetParent(river, world.Workspace);
		world.Store.GetMutable<scene::WaterBody>(river)->Shape = scene::WaterShape::River;
		for (const core::Vector3 place : {core::Vector3{0, 8.01f, z}, {16, 8, z}, {17, 0, z}}) {
			const ecs::Entity point = world.Store.CreateInstance(scene::WaterPointClass(), "Point");
			world.Store.SetParent(point, river);
			world.Store.GetMutable<scene::Transform>(point)->Frame.Position = place;
		}
	}
	const water::WaterField field = water::CompileWater(world.Store, 0.0);
	REQUIRE(field.Bodies.size() == 2);
	const auto luckOf = [](const water::CompiledWater &body) {
		return body.Rivers->SectionsOf(0).back().Luck;
	};
	CHECK(luckOf(field.Bodies[0]) > 0.0f);
	CHECK(std::fabs(luckOf(field.Bodies[0]) - luckOf(field.Bodies[1])) > 1.0e-3f);
}

TEST_CASE("water falls in an arc and carries its foam a little way", "[water][field]") {
	const scene::WaterPoint shape{4.0f, 1.0f, 1.5f};
	// Over a lip at X 8, past a point on the way down, to a foot at X 16.
	std::vector<water::ChannelPoint> points = {
		{{0.0f, 20.02f, 0.0f}, shape},
		{{4.0f, 20.01f, 0.0f}, shape},
		{{8.0f, 20.0f, 0.0f}, shape},
		{{12.0f, 10.0f, 0.0f}, shape},
		{{16.0f, 2.0f, 0.0f}, shape}
	};
	for (int point = 1; point <= 30; point++)
		points.push_back({{16.0f + 4.0f * static_cast<float>(point), 2.0f, 0.0f}, shape});
	const water::RiverStretch whole{0, static_cast<uint32_t>(points.size())};
	const water::RiverChannels river(points, std::span(&whole, 1), 0.0f);
	REQUIRE(river.Pieces().size() > 2);

	std::vector<water::ChannelSection> all;
	for (size_t piece = 0; piece < river.Pieces().size(); piece++)
		for (water::ChannelSection section : river.SectionsOf(piece)) {
			section.Centre = section.Centre + river.Pieces()[piece].Place;
			// The section two pieces share is the same in both, foam and all.
			if (!all.empty() && std::fabs(all.back().Centre.X - section.Centre.X) < 1.0e-3f) {
				CHECK_THAT(section.Centre.Y, WithinAbs(all.back().Centre.Y, 1.0e-3f));
				CHECK_THAT(section.Way, WithinAbs(all.back().Way, 1.0e-3f));
				CHECK_THAT(section.Fallen, WithinAbs(all.back().Fallen, 1.0e-3f));
				CHECK(section.Luck == all.back().Luck);
				CHECK_THAT(section.Foam, WithinAbs(all.back().Foam, 0.02f));
				CHECK_THAT(section.Dip, WithinAbs(all.back().Dip, 1.0e-3f));
				continue;
			}
			all.push_back(section);
		}
	// From the lip on it is one and the same fall for as long as it is known which one.
	const float luck = std::ranges::find_if(all, [](const auto &at) { return at.Fallen > 0.0f; })->Luck;
	CHECK(luck > 0.0f);
	for (const water::ChannelSection &section : all)
		CHECK(section.Luck == (section.Fallen > 0.0f || section.Centre.X == 8.0f ? luck : 0.0f));
	const float bend = std::hypot(4.0f, 10.0f), down = std::hypot(4.0f, 8.0f);
	float foam = 1.0f, middle = 0.0f, far = 1.0f, dip = 0.0f;
	for (const water::ChannelSection &section : all) {
		const float x = section.Centre.X;
		CAPTURE(x, section.Centre.Y, section.Way, section.Fallen, section.Foam, section.Dip);
		// It sinks over the last four metres before the lip, most at it, and is back at its
		// height by the foot.
		if (x < 3.9f || x > 15.99f) CHECK(section.Dip < 1.0e-3f);
		if (x > 3.9f && x < 8.01f) {
			CHECK(section.Dip >= dip);
			dip = section.Dip;
		}
		if (x > 7.99f && x < 8.01f) CHECK_THAT(section.Dip, WithinAbs(0.52f, 1.0e-3f));
		if (x > 8.01f && x < 15.99f)
			CHECK_THAT(section.Dip, WithinAbs(0.52f * (1.0f - section.Fallen / 18.0f), 1.0e-3f));
		if (x < 8.01f) {
			CHECK(section.Fallen == 0.0f);
			CHECK(section.Rapids < 0.01f);
			CHECK(section.Foam < 0.01f);
		}
		if (x > 8.01f && x < 11.99f) {
			// Level at the lip, and down with the square of the way.
			const float share = (x - 8.0f) / 4.0f;
			CHECK_THAT(section.Centre.Y, WithinAbs(20.0f - 10.0f * share * share, 1.0e-3f));
			CHECK_THAT(section.Way, WithinAbs(8.0f + bend * share, 0.01f));
			CHECK_THAT(section.Fallen, WithinAbs(20.0f - section.Centre.Y, 1.0e-3f));
		}
		if (x > 12.01f && x < 15.99f) {
			CHECK_THAT(section.Centre.Y, WithinAbs(10.0f - 2.0f * (x - 12.0f), 1.0e-3f));
			CHECK_THAT(section.Fallen, WithinAbs(20.0f - section.Centre.Y, 1.0e-3f));
		}
		if (x > 16.01f) {
			CHECK_THAT(section.Way, WithinAbs(8.0f + bend + down + (x - 16.0f), 0.01f));
			CHECK(section.Foam <= foam + 1.0e-4f);
			foam = section.Foam;
			if (x < 24.0f) middle = foam;
			if (x > 80.0f) far = std::min(far, foam);
			if (x < 47.0f) CHECK_THAT(section.Fallen, WithinAbs(18.0f, 1.0e-3f));
			if (x > 50.0f) CHECK(section.Fallen == 0.0f);
		}
	}
	CHECK(middle > 0.3f);
	CHECK(middle < 0.9f);
	CHECK(far < 0.02f);

	// What floats and what is drawn have one surface: it dips in the middle of the lip and
	// lies level at its banks.
	for (const auto &[x, side, surface] :
		 {std::array{2.0f, 0.5f, 20.015f},
		  std::array{8.0f, 0.0f, 19.48f},
		  std::array{8.0f, 1.0f, 19.61f},
		  std::array{8.0f, -1.0f, 19.61f},
		  std::array{8.0f, 1.99f, 20.0f},
		  std::array{10.0f, 0.5f, 17.08f}}) {
		const auto spot = river.At(x, side);
		CAPTURE(x, side);
		REQUIRE(spot);
		CHECK_THAT(spot->SurfaceY, WithinAbs(surface, 0.05f));
	}

	// A step in a creek leaves less foam behind it than the fall, and lower than its water is
	// deep it still runs down over it.
	points = {
		{{0.0f, 1.3f, 0.0f}, {2.0f, 0.3f, 0.6f}},
		{{4.0f, 1.3f, 0.0f}, {2.0f, 0.3f, 0.6f}},
		{{4.5f, 1.0f, 0.0f}, {2.0f, 0.3f, 0.6f}},
		{{30.0f, 1.0f, 0.0f}, {2.0f, 0.3f, 0.6f}}
	};
	const water::RiverStretch creek{0, 4};
	const water::RiverChannels step(points, std::span(&creek, 1), 0.0f);
	const water::ChannelSection &below = step.SectionsOf(0).back();
	CHECK(below.Centre.X > 28.0f);
	float height = 2.0f;
	for (const water::ChannelSection &section : step.SectionsOf(0)) {
		CAPTURE(section.Centre.X, section.Dip);
		CHECK(section.Centre.Y - section.Dip <= height + 1.0e-4f);
		height = section.Centre.Y - section.Dip;
	}
	CHECK(below.Foam < 0.01f);
}

TEST_CASE("a place finds its river among many as a walk over all of them does", "[water][field]") {
	// Winding rivers over four square kilometres, some narrow and some wide, that cross.
	uint32_t drawn = 0;
	const auto between = [&](float low, float high) { return core::Random::Range(drawn++, 7, low, high); };
	std::vector<water::ChannelPoint> points;
	std::vector<water::RiverStretch> stretches;
	for (int river = 0; river < 60; river++) {
		stretches.push_back({static_cast<uint32_t>(points.size()), 40});
		core::Vector3 at{between(-1000.0f, 1000.0f), between(20.0f, 80.0f), between(-1000.0f, 1000.0f)};
		float heading = between(0.0f, 6.28f);
		for (int point = 0; point < 40; point++) {
			points.push_back({at, {between(1.0f, 40.0f), between(0.2f, 4.0f), between(0.1f, 4.0f)}});
			heading += between(-0.9f, 0.9f);
			const float step = between(5.0f, 60.0f);
			at = at + core::Vector3{std::cos(heading) * step, between(-0.5f, 0.0f), std::sin(heading) * step};
		}
	}
	const water::RiverChannels rivers(points, stretches, 0.25f);

	// Each river alone and with no grid to miss it: the pieces are asked one by one.
	std::vector<std::unique_ptr<water::RiverChannels>> alone;
	for (const water::RiverStretch &stretch : stretches)
		alone.push_back(std::make_unique<water::RiverChannels>(points, std::span(&stretch, 1), 0.25f));
	int wet = 0, met = 0, differing = 0;
	for (int place = 0; place < 1500; place++) {
		const float x = between(-1200.0f, 1200.0f), z = between(-1200.0f, 1200.0f);
		std::optional<float> highest;
		int found = 0;
		for (const auto &river : alone) {
			float nearest = std::numeric_limits<float>::infinity();
			std::optional<float> surface;
			for (size_t piece = 0; piece < river->Pieces().size(); piece++) {
				const core::Vector3 &from = river->Pieces()[piece].Place;
				const auto sections = river->SectionsOf(piece);
				for (size_t index = 0; index + 1 < sections.size(); index++) {
					const core::Vector3 a = sections[index].Centre + from,
										b = sections[index + 1].Centre + from;
					const float runX = b.X - a.X, runZ = b.Z - a.Z;
					const float along = ((x - a.X) * runX + (z - a.Z) * runZ) / (runX * runX + runZ * runZ);
					const bool begins = piece == 0 && index == 0;
					const bool ends = piece + 1 == river->Pieces().size() && index + 2 == sections.size();
					if ((begins && along < 0.0f) || (ends && along > 1.0f)) continue;
					const float share = std::clamp(along, 0.0f, 1.0f);
					const float off = std::hypot(x - a.X - runX * share, z - a.Z - runZ * share);
					const float half = sections[index].HalfWidth +
									   (sections[index + 1].HalfWidth - sections[index].HalfWidth) * share;
					if (off <= half && off < nearest) {
						nearest = off;
						surface = a.Y + (b.Y - a.Y) * share;
					}
				}
			}
			if (!surface) continue;
			found++;
			if (!highest || *surface > *highest) highest = surface;
		}
		wet += highest ? 1 : 0;
		met += found > 1 ? 1 : 0;
		const auto spot = rivers.At(x, z);
		if (spot.has_value() != highest.has_value() || (spot && std::fabs(spot->SurfaceY - *highest) > 0.01f))
			differing++;
	}
	CAPTURE(wet, met);
	CHECK(wet > 150);
	CHECK(met > 15);
	CHECK(differing == 0);

	std::vector<uint32_t> over;
	const core::AABB corner{{-300.0f, -1.0e4f, -300.0f}, {300.0f, 1.0e4f, 300.0f}};
	rivers.Over(corner, over);
	std::vector<uint32_t> walked;
	for (uint32_t piece = 0; piece < rivers.Pieces().size(); piece++)
		if (rivers.Pieces()[piece].Bounds.Overlaps(corner)) walked.push_back(piece);
	CHECK(over == walked);
	CHECK(over.size() < rivers.Pieces().size() / 4);
	CHECK(rivers.Touches(corner, 0.0f));
	CHECK_FALSE(rivers.Touches({{-300.0f, 200.0f, -300.0f}, {300.0f, 210.0f, 300.0f}}, 1.0f));
}

TEST_CASE("a river is made again only when its points or its level change", "[water][field]") {
	WaterWorld world;
	const ecs::Entity river = world.Store.CreateInstance(scene::WaterBodyClass(), "River");
	world.Store.SetParent(river, world.Workspace);
	world.Store.GetMutable<scene::WaterBody>(river)->Shape = scene::WaterShape::River;
	std::vector<ecs::Entity> points;
	for (int point = 0; point < 5; point++) {
		points.push_back(world.Store.CreateInstance(scene::WaterPointClass(), "Point"));
		world.Store.SetParent(points.back(), river);
		world.Store.GetMutable<scene::Transform>(points.back())->Frame.Position = {
			static_cast<float>(point) * 30.0f, 5.0f - static_cast<float>(point), 0.0f
		};
	}
	const auto channels = [&] {
		const water::WaterField field = water::CompileWater(world.Store, 0.0);
		REQUIRE(field.Bodies.size() == 1);
		return field.Bodies[0].Rivers;
	};
	const auto first = channels();
	CHECK(channels() == first);
	water::StepWater(world.Store);
	CHECK(channels() == first);
	const auto before = water::CurrentWater(world.Store).At({45.0f, 3.0f, 0.0f});
	REQUIRE(before);

	// The world's zero moved: another place for the same channels.
	for (const ecs::Entity point : points)
		world.Store.GetMutable<scene::Transform>(point)->Frame.Position.X -= 512.0f;
	CHECK(channels() == first);
	const auto moved = water::CompileWater(world.Store, 0.0).At({45.0f - 512.0f, 3.0f, 0.0f});
	REQUIRE(moved);
	CHECK_THAT(moved->RestHeight, WithinAbs(3.5f, 1.0e-3f));
	CHECK_THAT(before->RestHeight, WithinAbs(moved->RestHeight, 1.0e-3f));

	world.Store.GetMutable<scene::WaterBody>(river)->Level = 0.25f;
	const auto risen = channels();
	CHECK(risen != first);
	CHECK(channels() == risen);
	world.Store.GetMutable<scene::WaterPoint>(points[2])->Width = 12.0f;
	CHECK(channels() != risen);
	const auto wide = channels();
	world.Store.Destroy(points[4]);
	CHECK(channels() != wide);

	// The last one held goes with the river.
	world.Store.Destroy(river);
	CHECK(water::CompileWater(world.Store, 0.0).Bodies.empty());
	CHECK(water::WaterStateOf(world.Store)->Rivers.empty());
}
