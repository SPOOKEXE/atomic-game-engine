// Roads and pads seen from above: their layer lies where the ground was worked, up to the
// edge, and far off a road thinner than a pixel still colours as much ground as it covers.

#include "GroundWorld.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainWorks.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

TEST_SUITE_ID("engine.render.terrainworks");
TEST_DEPENDS("engine.render.terrainpicture");

TEST_CASE("roads and pads are covered with their layer near by and far off", "[render][terrain][gpu]") {
	constexpr int WIDE = 480, HIGH = 480;
	constexpr float FIELD = 0.6f;
	GroundWorld world(WIDE, HIGH);
	world.Recipe().Generator = core::Name("Flat");
	world.Recipe().VerticalExtent = 10.0f;
	world.Recipe().Enabled = true;
	world.Settings().Horizon = 4000.0f;
	world.Settings().Detail = 1.0f;
	// Dim ones: the tone curve is close to straight there, so shares can be read from the picture.
	world.AddLayer("Ground", {.Colour = {0.24f, 0.12f, 0.1f}, .Index = 0});
	world.AddLayer("Stone", {.Colour = {0.1f, 0.12f, 0.24f}, .Index = 3, .Grows = false});
	const auto put = [&](const char *name) {
		const ecs::Entity made = world.Store.CreateInstance(ecs::Classes::Find(core::Name(name)), name);
		REQUIRE(world.Store.SetParent(made, scene::TerrainInstanceOf(world.Store)));
		return made;
	};
	const ecs::Entity road = put("TerrainRoad"), pad = put("TerrainPad"), bare = put("TerrainPad");
	scene::TerrainRoad way;
	way.Points = {{-400.0f, -230.0f}, {-40.0f, -23.0f}, {40.0f, 23.0f}, {400.0f, 230.0f}};
	way.Width = 3.0f;
	way.Wear = 0.0f;
	way.Layer = 3;
	world.Store.Set(road, way);
	scene::TerrainPad place;
	place.Position = {-12.0f, 0.0f, 12.0f};
	place.Size = {12.0f, 8.0f};
	place.Turn = 25.0f;
	place.Wear = 0.0f;
	place.Layer = 3;
	world.Store.Set(pad, place);
	// One without a layer is covered as the ground round it.
	place.Position = {14.0f, 0.0f, -12.0f};
	place.Layer = -1;
	world.Store.Set(bare, place);

	const auto look = [&](float up, const char *name) {
		world.Seen.CameraFrame = core::CFrame::LookAt({0.0f, up, 0.01f}, {});
		world.Seen.Camera.FieldOfViewRadians = FIELD;
		world.Seen.Camera.FarPlane = 6000.0f;
		world.Settle();
		return world.Take(name);
	};
	// Pixels of a picture that lie on a work or beside all of them, and those of the wrong layer.
	const auto wrong = [&](const std::vector<uint8_t> &picture, float up) {
		const auto works = scene::TerrainSnapshotOf(world.Store).Works;
		REQUIRE(works != nullptr);
		const double metres = 2.0 * up * std::tan(FIELD * 0.5) / HIGH;
		size_t covered = 0, open = 0, off = 0;
		for (int row = 0; row < HIGH; ++row)
			for (int column = 0; column < WIDE; ++column) {
				const double x = (column + 0.5 - WIDE * 0.5) * metres, z = (row + 0.5 - HIGH * 0.5) * metres;
				bool on = false, edge = false;
				for (const scene::TerrainWorks::Pad &at : works->Pads()) {
					if (at.Layer < 0) continue;
					const double offX = x - at.X, offZ = z - at.Z;
					const double alongX = std::abs(offX * at.TurnX + offZ * at.TurnZ);
					const double alongZ = std::abs(offZ * at.TurnX - offX * at.TurnZ);
					on |= alongX < at.HalfX - 1.5 && alongZ < at.HalfZ - 1.5;
					edge |= alongX < at.HalfX + 0.7 && alongZ < at.HalfZ + 0.7;
				}
				const auto line = works->Points();
				for (size_t at = 1; at < line.size(); ++at) {
					const double wayX = line[at].X - line[at - 1].X, wayZ = line[at].Z - line[at - 1].Z;
					const double offX = x - line[at - 1].X, offZ = z - line[at - 1].Z;
					const double share =
						std::clamp((offX * wayX + offZ * wayZ) / (wayX * wayX + wayZ * wayZ), 0.0, 1.0);
					const double away = std::hypot(offX - share * wayX, offZ - share * wayZ);
					on |= away < 1.0;
					edge |= away < 2.2;
				}
				if (edge && !on) continue;
				const uint8_t *pixel = &picture[size_t(row * WIDE + column) * 4];
				++(on ? covered : open);
				off += (pixel[2] > pixel[0]) != on ? 1 : 0;
			}
		INFO(covered << " pixels of works, " << open << " of land, " << off << " wrong");
		CHECK(covered > 6'000);
		CHECK(open > 100'000);
		return off;
	};
	const std::vector<uint8_t> stone = look(60.0f, "works-near.bmp");
	CHECK(wrong(stone, 60.0f) < 100);

	// From 1400 metres a pixel is 1.8 metres wide, and from 2800 it is wider than the road.
	constexpr float HEIGHTS[]{1'400.0f, 2'800.0f};
	std::vector<uint8_t> far[2];
	for (int at = 0; at < 2; ++at)
		far[at] = look(HEIGHTS[at], at == 0 ? "works-far.bmp" : "works-further.bmp");

	// Moved, it is somewhere else at once and nowhere twice.
	way.Points = {{-300.0f, 200.0f}, {-20.0f, -10.0f}, {300.0f, -200.0f}};
	world.Store.Set(road, way);
	CHECK(wrong(look(60.0f, "works-moved.bmp"), 60.0f) < 100);
	world.Store.DestroyInstance(road);
	world.Store.DestroyInstance(pad);
	world.Store.DestroyInstance(bare);
	CHECK(Count(look(60.0f, "works-none.bmp"), [](int r, int, int b) { return b > r; }) == 0);

	// How much bluer each picture is than the same one of bare ground tells the area covered.
	const auto linear = [](uint8_t value) { return std::pow(value / 255.0, 2.2); };
	const size_t middle = size_t(HIGH / 2 * WIDE + WIDE / 2) * 4;
	const double full = linear(stone[middle + 2]) - linear(look(60.0f, "works-none.bmp")[middle + 2]);
	REQUIRE(full > 0.05);
	const double area = 2.0 * std::hypot(400.0, 230.0) * 3.0 + 12.0 * 8.0;
	for (int at = 0; at < 2; ++at) {
		const std::vector<uint8_t> none = look(HEIGHTS[at], "works-none-far.bmp");
		const double metres = 2.0 * HEIGHTS[at] * std::tan(FIELD * 0.5) / HIGH;
		double seen = 0.0;
		for (size_t pixel = 2; pixel < none.size(); pixel += 4)
			seen += linear(far[at][pixel]) - linear(none[pixel]);
		seen *= metres * metres / full;
		INFO(HEIGHTS[at] << " m up: " << seen << " square metres seen of " << area);
		CHECK(seen > 0.7 * area);
		CHECK(seen < 1.4 * area);
	}
}
