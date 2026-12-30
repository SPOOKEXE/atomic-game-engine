// The light a view keeps by place in the world: what must not get into it, and what it is for.

#include "../StageFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "Truth.hpp"
#include "raytrace/RayCache.hpp"
#include "raytrace/RayLighting.hpp"
#include "raytrace/RayScene.hpp"
#include "resources/BuiltInShaders.hpp"
#include "upscale/TemporalViews.hpp"

#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <cstring>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.raytrace.cache")
TEST_DEPENDS("engine.render.raytrace.realtime")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr uint32_t WIDTH = 240, HEIGHT = 160;
	constexpr float QUARTER = std::numbers::pi_v<float> / 2;
	const glm::quat AHEAD(1, 0, 0, 0);
	const glm::quat DOWNWARDS = glm::angleAxis(QUARTER, glm::vec3(1, 0, 0));
	const glm::quat RIGHTWARDS = glm::angleAxis(QUARTER, glm::vec3(0, 1, 0));
	const glm::quat LEFTWARDS = glm::angleAxis(-QUARTER, glm::vec3(0, 1, 0));
	const core::Color3 WHITE{0.8f, 0.8f, 0.8f};

	std::string Traced(const char *name, bool caches) {
		const std::string node = std::string_view(name) == "Path Traced" ? "path-trace" : "ray-trace";
		return Preset(
			name, "set \"light-cache\" \"" + std::string(caches ? "on" : "off") + "\" \"" + node + "\"\n"
		);
	}

	const RayCache &CacheOf(Stage &stage) {
		const auto &temporal = RendererAccess::State(stage.Fixture.Render)->Temporal;
		REQUIRE(temporal != nullptr);
		REQUIRE(temporal->Holds(stage.View.Slot));
		const auto &rays = temporal->At(stage.View.Slot).Rays;
		REQUIRE(rays.size() == 1);
		return rays.begin()->second->Cache;
	}

	struct CellCount {
		// In use, and those that know enough paths for others to end at.
		uint32_t Used = 0, Known = 0;
	};

	CellCount CountCells(Stage &stage) {
		// As `ray-cache.glsl` lays them out, and `CACHE_ENOUGH` of `path-common.glsl`.
		constexpr uint32_t LIGHT = 2 * RAY_CACHE_CELLS, ENOUGH = 4;
		SDL_GPUDevice *const device = RendererAccess::State(stage.Fixture.Render)->Device;
		const uint32_t bytes = 6 * RAY_CACHE_CELLS * 4;
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = bytes;
		SDL_GPUTransferBuffer *const back = SDL_CreateGPUTransferBuffer(device, &info);
		REQUIRE(back != nullptr);
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(device);
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		const SDL_GPUBufferRegion cells{CacheOf(stage).Cells, 0, bytes};
		const SDL_GPUTransferBufferLocation to{back, 0};
		SDL_DownloadFromGPUBuffer(copy, &cells, &to);
		SDL_EndGPUCopyPass(copy);
		SDL_GPUFence *const fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		REQUIRE(SDL_WaitForGPUFences(device, true, &fence, 1));
		SDL_ReleaseGPUFence(device, fence);
		const auto *const words =
			static_cast<const uint32_t *>(SDL_MapGPUTransferBuffer(device, back, false));
		REQUIRE(words != nullptr);
		CellCount count;
		for (uint32_t cell = 0; cell < RAY_CACHE_CELLS; ++cell) {
			if (words[cell] == 0) continue;
			++count.Used;
			if ((words[LIGHT + 4 * cell + 3] & 0xffffu) >= ENOUGH) ++count.Known;
		}
		SDL_UnmapGPUTransferBuffer(device, back);
		SDL_ReleaseGPUTransferBuffer(device, back);
		return count;
	}

	float MeanLight(const HdrImage &image) {
		double sum = 0.0;
		for (const glm::vec4 &pixel : image.Pixels)
			sum += glm::dot(glm::vec3(pixel), glm::vec3(1.0f / 3.0f));
		return float(sum / double(image.Pixels.size()));
	}

	// A room with a lamp in its ceiling and one coloured wall on each side, which the camera at
	// its open end looks into or out of.
	void FurnishRoom(Stage &stage) {
		stage.Add({0, -2, -5}, UPWARDS, {8, 10}, WHITE);
		stage.Add({0, 2, -5}, DOWNWARDS, {8, 10}, WHITE);
		stage.Add({0, 0, -10}, AHEAD, {8, 4}, WHITE);
		stage.Add({-4, 0, -5}, RIGHTWARDS, {10, 4}, {0.75f, 0.1f, 0.08f});
		stage.Add({4, 0, -5}, LEFTWARDS, {10, 4}, {0.12f, 0.6f, 0.16f});
		stage.Add({1.5f, -1.2f, -6}, glm::angleAxis(0.4f, glm::vec3(0, 1, 0)), {1.6f, 1.6f}, WHITE);
		scene::DrawInstance &lamp = stage.Add({-1, 1.95f, -6}, DOWNWARDS, {2, 2}, WHITE);
		lamp.EmissiveTint = {1.0f, 0.9f, 0.7f};
		lamp.EmissiveStrength = 5.0f;
	}
}

// One floor and one back wall go through a wall without any thickness, from a sunny yard into a
// closed room, so the cells along it have a bright side and a black one.
TEST_CASE("light kept by place does not get through a thin wall", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	stage.View.Lighting.Direct = {8, 8, 8};
	stage.View.Lighting.Direction = {-0.5f, -0.7f, -0.3f};
	const float wall = 0.13f;
	stage.Add({0, -2, -4}, UPWARDS, {16, 16}, WHITE);
	stage.Add({0, 0, -8.1f}, AHEAD, {16, 4.2f}, WHITE);
	stage.Add({wall, 0, -4}, LEFTWARDS, {16, 4.2f}, WHITE);
	stage.Add({wall - 4, 2, -4}, DOWNWARDS, {8, 16}, WHITE);
	stage.Add({-6, 0, -4}, RIGHTWARDS, {16, 4.2f}, WHITE);
	stage.Add({0, 0, 3}, glm::angleAxis(2 * QUARTER, glm::vec3(0, 1, 0)), {16, 4.2f}, WHITE);
	stage.View.CameraFrame.Position = {-2.5f, 0, 2};
	const HdrImage dark = TracedTruth(stage, 256, 6);
	REQUIRE(MeanLight(dark) < 1e-6f);
	for (const char *name : {"Ray Traced Performance", "Ray Traced Quality", "Path Traced"}) {
		// Without the cache and with it.
		float yard[2]{}, most[2]{}, last[2]{};
		for (const bool caches : {false, true}) {
			stage.Use(Traced(name, caches));
			stage.View.Slot = caches ? 1 : 2;
			// The yard first, so that its light is known on its side of the wall. The turn on the way
			// into the room is a cut, so nothing is left of the yard but what is kept by place.
			stage.View.CameraFrame = core::CFrame::Angles(0, -1.0f, 0);
			stage.View.CameraFrame.Position = {2.5f, 0, 2};
			for (int frame = 0; frame < 60; ++frame)
				stage.Draw();
			yard[caches] = MeanLight(stage.Capture("image-export"));
			stage.View.CameraFrame = core::CFrame({-2.5f, 0, 2});
			for (int frame = 0; frame < 60; ++frame) {
				const HdrImage room = stage.Capture("image-export");
				last[caches] = MeanLight(room);
				most[caches] = std::max(most[caches], last[caches]);
				if (caches && frame < 3) room.Save("dark-room-" + std::to_string(frame) + "-" + name);
			}
		}
		UNSCOPED_INFO(
			name << ": yard " << yard[1] << ", room at most " << most[1] << " and in the end " << last[1]
				 << ", without the cache " << most[0] << " and " << last[0]
		);
		CHECK(yard[1] > 1.0f);
		CHECK(most[1] < most[0] + 1e-5f * yard[1]);
		CHECK(last[1] < last[0] + 1e-5f * yard[1]);
	}
}

// What lies behind the camera is lit by paths of its own, so a cut to it starts from known light
// and not from one path a pixel.
TEST_CASE("a camera that turns round finds the light there", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	FurnishRoom(stage);
	stage.View.CameraFrame.Position = {0, 0, -0.5f};
	const HdrImage truth = TracedTruth(stage, 2048, 16);
	truth.Save("turned-reference");
	for (const char *name : {"Ray Traced Quality", "Path Traced"}) {
		float errors[2]{};
		for (const bool caches : {false, true}) {
			stage.Use(Traced(name, caches));
			stage.View.Slot = caches ? 1 : 2;
			stage.View.CameraFrame = core::CFrame::Angles(0, 2 * QUARTER, 0);
			stage.View.CameraFrame.Position = {0, 0, -0.5f};
			for (int frame = 0; frame < 40; ++frame)
				stage.Draw();
			stage.View.CameraFrame = core::CFrame({0, 0, -0.5f});
			stage.Draw();
			const HdrImage turned = stage.Capture("image-export");
			turned.Save(std::string(caches ? "turned-" : "turned-without-") + name);
			errors[caches] = DisplayError(turned, truth);
		}
		UNSCOPED_INFO(name << ": two frames after a turn " << errors[1] << ", without " << errors[0]);
		CHECK(errors[1] < 0.95f * errors[0]);
	}
}

// Cells hold the light of a lamp where it was, so one that moves must be followed as fast as by
// paths that keep nothing.
TEST_CASE("light kept by place follows a lamp that moves", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	FurnishRoom(stage);
	stage.View.CameraFrame.Position = {0, 0, -0.5f};
	constexpr float FROM = -2.5f, TO = 2.5f;
	constexpr int STEPS = 60;
	const auto lampAt = [&](float x) { stage.Rows.back().Frame.Position.X = x; };
	lampAt(TO);
	const HdrImage truth = TracedTruth(stage, 2048, 16);
	truth.Save("lamp-moved-reference");
	for (const char *name : {"Ray Traced Quality", "Path Traced"}) {
		// As it arrives, and half a second later.
		float moving[2]{}, later[2]{};
		for (const bool caches : {false, true}) {
			stage.Use(Traced(name, caches));
			stage.View.Slot = caches ? 1 : 2;
			lampAt(FROM);
			for (int frame = 0; frame < 60; ++frame)
				stage.Draw();
			for (int step = 1; step <= STEPS; ++step) {
				lampAt(FROM + (TO - FROM) * float(step) / float(STEPS));
				stage.Draw();
			}
			const HdrImage arrived = stage.Capture("image-export");
			arrived.Save(std::string(caches ? "lamp-moved-" : "lamp-moved-without-") + name);
			moving[caches] = DisplayError(arrived, truth);
			for (int frame = 0; frame < 32; ++frame)
				stage.Draw();
			later[caches] = DisplayError(stage.Capture("image-export"), truth);
		}
		UNSCOPED_INFO(
			name << ": as it arrives " << moving[1] << ", without " << moving[0] << ", later " << later[1]
				 << ", without " << later[0]
		);
		CHECK(moving[1] <= 1.05f * moving[0]);
		CHECK(later[1] <= later[0]);
	}
}

// A cell of a wide hall gets a path only now and then, and one lamp that trembles must not make it
// forget the few it has: without cells to end at, every path goes on and the hall is full of blotches.
TEST_CASE("light kept by place stays known while a lamp moves", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	stage.Add({0, -3, -15}, UPWARDS, {40, 40}, WHITE);
	stage.Add({0, 3, -15}, DOWNWARDS, {40, 40}, WHITE);
	stage.Add({0, 0, -35}, AHEAD, {40, 6}, WHITE);
	stage.Add({-20, 0, -15}, RIGHTWARDS, {40, 6}, WHITE);
	stage.Add({20, 0, -15}, LEFTWARDS, {40, 6}, WHITE);
	scene::DrawInstance &lamp = stage.Add({0, 2.5f, -12}, DOWNWARDS, {2, 2}, WHITE);
	lamp.EmissiveTint = {1.0f, 0.9f, 0.7f};
	lamp.EmissiveStrength = 20.0f;
	stage.View.CameraFrame.Position = {0, 0, -1};
	stage.Use(Traced("Path Traced", true));
	const auto known = [&](bool moves) {
		for (int frame = 0; frame < 96; ++frame) {
			if (moves) stage.Rows.back().Frame.Position.X = frame % 2 == 0 ? 0.002f : 0.0f;
			stage.Draw();
		}
		const CellCount cells = CountCells(stage);
		REQUIRE(cells.Used > 1000);
		return float(cells.Known) / float(cells.Used);
	};
	const float still = known(false), moving = known(true);
	INFO("cells that know enough: " << still << " with a still lamp, " << moving << " with a moving one");
	CHECK(moving >= 0.9f * still);
}

// A camera that crosses a wide floor comes to ever new cells. Those it left are given up, and
// the table is as large on the last frame as on the first.
TEST_CASE("light kept by place stays within its table", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	stage.View.Lighting.Direct = {2, 2, 2};
	stage.View.Lighting.Direction = {-0.3f, -0.9f, -0.2f};
	stage.View.Camera.FarPlane = 4000.0f;
	stage.Add({0, -2, 0}, UPWARDS, {4000, 4000}, WHITE);
	for (int post = 0; post < 400; ++post)
		stage.Add(
			{float(post % 20) * 40.0f - 400.0f, 0, float(post / 20) * -40.0f},
			glm::angleAxis(float(post), glm::vec3(0, 1, 0)),
			{12, 16},
			WHITE
		);
	stage.Use(Traced("Ray Traced Quality", true));
	uint32_t most = 0;
	for (int frame = 0; frame < 600; ++frame) {
		stage.View.CameraFrame.Position.Z -= 1.0f;
		stage.Draw();
		if (frame % 100 == 99) most = std::max(most, CountCells(stage).Used);
	}
	CHECK(CacheOf(stage).Bytes == RAY_CACHE_BYTES);
	// Standing still, all but the cells in reach are let go of.
	for (int frame = 0; frame < 300; ++frame)
		stage.Draw();
	const uint32_t rested = CountCells(stage).Used;
	INFO("cells used at most " << most << " of " << RAY_CACHE_CELLS << ", at rest " << rested);
	CHECK(most > 1000);
	CHECK(most < RAY_CACHE_CELLS * 3 / 4);
	CHECK(rested < most);

	stage.Use(Traced("Ray Traced Quality", false));
	stage.Draw();
	CHECK(CacheOf(stage).Bytes < 1024);
}

// What is kept is an average over a place, so a picture that is to be the truth may not use it.
TEST_CASE("the reference has no code that reads kept light", "[render][raytrace]") {
	const auto names = [](std::string_view shader) {
		const std::vector<uint8_t> code = BuiltInShaderCode(shader);
		REQUIRE(!code.empty());
		return std::string_view(reinterpret_cast<const char *>(code.data()), code.size()).find("RayCells") !=
			   std::string_view::npos;
	};
	CHECK(names("ray-lighting-bounce.comp"));
	CHECK(names("ray-lighting-path.comp"));
	CHECK_FALSE(names("path-trace.comp"));
}
