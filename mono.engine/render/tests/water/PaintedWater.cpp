// Water painted into the smooth ground, on a real device: a ball and a box of it in the air,
// a pool in a dug hole, from outside and from inside.

#include "../terrain/GroundWorld.hpp"
#include "water/WaterGpu.hpp"

#include <engine/render/water/Water.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterStep.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;
using core::Vector3;

TEST_SUITE_ID("engine.render.painted-water")
TEST_DEPENDS("engine.render.water")
TEST_DEPENDS("engine.render.terrainpicture")

namespace {
	constexpr uint32_t WIDTH = 480, HEIGHT = 270;

	struct Pool : GroundWorld {
		// A pale wall behind the water and a red post beside it.
		std::array<scene::DrawInstance, 2> Rows;
		ecs::Entity Body;
		int Shot = 0;

		Pool() : GroundWorld(WIDTH, HEIGHT) {
			water::RegisterWaterTypes();
			Recipe().Generator = core::Name("Flat");
			Rows[0].Source = 1;
			Rows[0].Frame.Position = {0, 4, -14};
			Rows[0].HalfExtent = {10, 5, 0.5f};
			Rows[0].Tint = {.8f, .8f, .75f};
			Rows[1].Source = 2;
			Rows[1].Frame.Position = {1, 3, -9};
			Rows[1].HalfExtent = {0.4f, 4, 0.4f};
			Rows[1].Tint = {.9f, .2f, .1f};
			Seen.Instances = Rows;
			Seen.Camera.NearPlane = .1f;
			Seen.Camera.FarPlane = 2000;
			Seen.Camera.FieldOfViewRadians = 1.0f;
		}

		void Change(
			scene::TerrainMatter matter,
			scene::TerrainEditKind kind,
			scene::TerrainBrushShape shape,
			std::array<double, 3> at,
			const Vector3 &half
		) {
			REQUIRE(
				scene::EditTerrain(
					Store, {.Kind = kind, .Shape = shape, .Centre = at, .Extent = half}, matter
				)
			);
			Store.Each<const scene::WaterBody>([&](ecs::Entity entity, const scene::WaterBody &) {
				Body = entity;
			});
		}
		void Pour(scene::TerrainBrushShape shape, std::array<double, 3> at, const Vector3 &half) {
			Change(scene::TerrainMatter::Water, scene::TerrainEditKind::Add, shape, at, half);
		}
		void Dig(std::array<double, 3> at, const Vector3 &half) {
			Change(
				scene::TerrainMatter::Ground,
				scene::TerrainEditKind::Subtract,
				scene::TerrainBrushShape::Box,
				at,
				half
			);
		}

		// The picture once ground and water are on the device.
		std::vector<uint8_t> Look(const Vector3 &eye, const Vector3 &at, const std::string &name) {
			Seen.CameraFrame = core::CFrame::LookAt(eye, at);
			Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
			SyncWater(Device.Render, Store, Seen.WorldName);
			const auto settled = [&] {
				const auto &painted = RendererAccess::State(Device.Render)->PaintedWater;
				return painted == nullptr || painted->Counts().Settled;
			};
			size_t frames = 0;
			do {
				Settle();
				REQUIRE(++frames < 600);
			} while (!settled());
			std::vector<uint8_t> pixels = Take("last.png");
			// Set to a folder, each picture is kept there to look at.
			if (const char *folder = std::getenv("MONO_WATER_IMAGES")) {
				WriteImagePreview(
					std::filesystem::path(folder) / (std::to_string(Shot++) + "-" + name + ".ppm"),
					{WIDTH, HEIGHT, ImageFormat::Rgba8Unorm, std::as_bytes(std::span(pixels)), 0}
				);
			}
			return pixels;
		}
	};

	// Water takes the red out of what is behind it.
	bool Wet(const std::vector<uint8_t> &picture, uint32_t x, uint32_t y) {
		const uint8_t *const pixel = picture.data() + (size_t(y) * WIDTH + x) * 4;
		CAPTURE(x, y, int(pixel[0]), int(pixel[1]), int(pixel[2]));
		return pixel[1] > 10 && pixel[1] > pixel[0] * 1.8f && pixel[2] > pixel[0] * 1.8f;
	}

	// The pale wall with nothing before it.
	bool Pale(const std::vector<uint8_t> &picture, uint32_t x, uint32_t y) {
		const uint8_t *const pixel = picture.data() + (size_t(y) * WIDTH + x) * 4;
		return pixel[0] > 190 && pixel[1] > 190 && pixel[2] > 190;
	}
}

TEST_CASE("painted water is seen from every side and from inside", "[render][gpu][water]") {
	using enum scene::TerrainBrushShape;
	Pool world;
	std::vector<uint8_t> seen = world.Look({0, 3, 6}, {0, 3, -8}, "dry");
	CHECK(Pale(seen, 240, 108));
	world.Pour(Ball, {0, 4, -4}, {2.5f, 0, 0});
	seen = world.Look({0, 3, 6}, {0, 3, -8}, "ball");
	CHECK(Wet(seen, 240, 108));
	CHECK(Pale(seen, 130, 90));
	seen = world.Look({3, 9, 1}, {0, 4, -4}, "ball-top");
	CHECK(Wet(seen, 245, 71));
	CHECK(Pale(seen, 400, 100));
	seen = world.Look({3, 1, 1}, {0, 4, -4}, "ball-under");
	CHECK(Wet(seen, 250, 186));
	CHECK(Pale(seen, 400, 150));
	// From inside everything has the colour of the water, to the edge of the picture.
	seen = world.Look({0, 4, -3}, {0.5f, 3.5f, -9}, "ball-inside");
	CHECK(Wet(seen, 150, 100));
	CHECK(Wet(seen, 460, 250));
	seen = world.Look({0, 4, -3}, {0.5f, 8, -5}, "ball-inside-up");
	CHECK(Wet(seen, 240, 135));
	CHECK(Wet(seen, 50, 50));
	world.Pour(Box, {-6, 3, -4}, {2, 2, 2});
	seen = world.Look({-3, 6.5f, 4}, {-4, 3, -5}, "box");
	CHECK(Wet(seen, 390, 100));
	CHECK(Pale(seen, 230, 110));
	seen = world.Look({-6, 3, 6}, {-6, 3, -5}, "box-level");
	CHECK(Wet(seen, 230, 100));
	CHECK(Wet(seen, 420, 80));
	CHECK(Pale(seen, 300, 60));
	world.Dig({7, -1.5, -4}, {3, 2.5f, 4});
	world.Pour(Box, {7, -2, -4}, {3.5f, 1.6f, 4.5f});
	seen = world.Look({5, 4, 5}, {7, -1, -4}, "pool");
	CHECK(Wet(seen, 300, 200));
	seen = world.Look({7, -1.2f, -1}, {7, -1.8f, -8}, "pool-inside");
	CHECK(Wet(seen, 20, 20));
	CHECK(Wet(seen, 240, 200));
	seen = world.Look({0, 7, 12}, {0, 1, -6}, "all");
	CHECK(Wet(seen, 230, 100));
	CHECK(Pale(seen, 150, 80));
}
