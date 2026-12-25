// The sea in every frame the engine ships: a world that picks another one keeps its water.

#include "../RenderFixture.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterStep.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.water-frames")
TEST_DEPENDS("engine.render.water")

TEST_CASE("every frame the engine ships shows the sea", "[render][gpu][water][.]") {
	using namespace engine;
	using namespace engine::render;
	using core::Name;
	using core::Vector3;
	constexpr uint32_t WIDTH = 512, HEIGHT = 320;
	const Name world("water-frames-world");
	test::FixtureDevice device;
	device.Initialise();

	struct Shipped {
		std::string Name;
		graph::PipelineDocument Document;
	};
	std::vector<Shipped> frames;
	for (const Name name : graph::BuiltinFrames())
		frames.push_back({std::string(name.Text()), *graph::BuiltinFrame(name)});
	frames.push_back({"No Compute", graph::DefaultPbrTierBDocument()});

	ecs::Store store("water-frames");
	scene::RegisterSceneClasses();
	water::RegisterWaterTypes();
	const ecs::Entity workspace = scene::InstallServices(store);

	// A red bed with a red pillar on it that stands out of the sea.
	scene::DrawInstance bed;
	bed.Source = 1;
	bed.Frame.Position = {0, -14, 0};
	bed.HalfExtent = {2000, 0.5f, 2000};
	bed.Tint = {0.8f, 0.2f, 0.12f};
	scene::DrawInstance pillar = bed;
	pillar.Source = 2;
	pillar.Frame.Position = {4, -5, 0};
	pillar.HalfExtent = {1.5f, 9, 1.5f};
	const std::vector<scene::DrawInstance> rows{bed, pillar};

	std::array<std::vector<test::CapturedImage>, 2> images;
	for (const bool wet : {false, true}) {
		if (wet) {
			const ecs::Entity sea = store.CreateInstance(scene::WaterBodyClass(), "Sea");
			store.GetMutable<scene::WaterBody>(sea)->Shape = scene::WaterShape::Ocean;
			REQUIRE(store.SetParent(sea, workspace));
		}
		SyncWater(device.Render, store, world);
		for (size_t index = 0; index < frames.size(); ++index) {
			const Shipped &frame = frames[index];
			INFO(frame.Name);
			const Name pipeline("water-frames-" + frame.Name);
			if (!wet) REQUIRE(device.Render.SetPipelineDocument(pipeline, frame.Document));
			SceneTarget target{WIDTH, HEIGHT};
			OverlayImage overlay;
			View view;
			view.World = 741;
			view.WorldName = world;
			view.Pipeline = pipeline;
			view.Target = &target;
			view.Instances = rows;
			// Neither the slot nor what it remembers is shared between two frames.
			view.Slot = 1 + index;
			view.CameraFrame = core::CFrame::LookAt({0, 14, 24}, {0, 0, 0});
			view.Camera.FarPlane = 3000;
			view.Camera.OrthographicSize = 24;
			view.Camera.ObliqueDistance = 28;
			view.Camera.Projection = frame.Name == "Default Pseudo 3D" ? scene::CameraProjection::Oblique
									 : frame.Name == "Default Orthographic" || frame.Name == "Default 2D"
										 ? scene::CameraProjection::Orthographic
										 : scene::CameraProjection::Perspective;
			view.OverrideLighting = true;
			view.Lighting.Direct = {1.2f, 1.1f, 1.0f};
			view.Lighting.Direction = Vector3{-0.4f, -0.8f, -0.45f}.Unit();
			view.Lighting.Ambient = view.Lighting.OutdoorAmbient = {0.25f, 0.27f, 0.3f};
			view.Damage = {.Scene = true, .Objects = true, .Environment = true};
			// Rays need their trees and an upscaler its samples.
			for (int drawn = 0; drawn < 12; ++drawn)
				REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
			REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(device.Render.Backend().Device)));
			device.Render.PumpCompute();
			images[wet].push_back(test::CaptureSlot(device.Render, view.Slot, WIDTH, HEIGHT));
			// Set to a folder, each picture is kept there to look at.
			if (const char *folder = std::getenv("MONO_WATER_IMAGES")) {
				std::string file = "frames-" + frame.Name + (wet ? "-sea.ppm" : "-dry.ppm");
				std::ranges::replace(file, ' ', '-');
				test::WriteImagePreview(std::filesystem::path(folder) / file, images[wet].back().View());
			}
		}
	}

	const auto channel = [](const test::CapturedImage &image, uint32_t x, uint32_t y, size_t which) {
		return std::to_integer<int>(image.Bytes[y * image.RowStrideBytes + x * 4 + which]);
	};
	for (size_t index = 0; index < frames.size(); ++index) {
		INFO(frames[index].Name);
		const test::CapturedImage &dry = images[0][index], &sea = images[1][index];
		// All of the picture is bed when dry, and all but the pillar is sea when not. Water
		// 13 m deep hides nearly all red, and the pillar is still in front of it.
		size_t red = 0, hidden = 0, kept = 0;
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x) {
				const int before = channel(dry, x, y, 0) - channel(dry, x, y, 2);
				const int after = channel(sea, x, y, 0) - channel(sea, x, y, 2);
				if (before < 40) continue;
				++red;
				hidden += after < before / 4;
				kept += after > before * 3 / 4;
			}
		INFO("red " << red << ", hidden " << hidden << ", kept " << kept);
		CHECK(red > size_t(WIDTH) * HEIGHT * 7 / 10);
		CHECK(hidden * 100 > red * 80);
		// What stands out of the water is under one part in a hundred.
		CHECK(kept * 200 > red);
	}
}
