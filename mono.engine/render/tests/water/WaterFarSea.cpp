// The open sea far off: that nothing in it ends at a line.

#include "../RenderFixture.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterStep.hpp>

#include <cstdlib>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.water-far-sea")
TEST_DEPENDS("engine.render.water")

TEST_CASE("the sun's path has no line across it far off", "[render][gpu][water][.]") {
	using namespace engine;
	using namespace engine::render;
	using core::Vector3;
	constexpr uint32_t WIDTH = 480, HEIGHT = 480;
	const core::Name world("water-far-world"), name("water-far");
	test::FixtureDevice device;
	device.Initialise();
	graph::RenderGraph graph;
	core::Name offender;
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(device.Render.SetPipeline(name, graph));
	ecs::Store store("water-far");
	scene::RegisterSceneClasses();
	water::RegisterWaterTypes();
	const ecs::Entity workspace = scene::InstallServices(store);

	SceneTarget target{WIDTH, HEIGHT};
	OverlayImage overlay;
	View view;
	view.World = 738;
	view.WorldName = world;
	view.Pipeline = name;
	view.Target = &target;
	view.Camera.FarPlane = 6000;
	view.Camera.FieldOfViewRadians = 1.0471976f;
	view.OverrideLighting = true;
	view.Lighting.Direct = {1.6f, 1.5f, 1.3f};
	view.Lighting.Ambient = view.Lighting.OutdoorAmbient = {0.25f, 0.27f, 0.3f};

	// Looks out from `height`, so many degrees down, with the sun ahead.
	const auto take = [&](const std::string &label, float height, float down) {
		const float pitch = down * 0.01745329f;
		view.CameraFrame =
			core::CFrame::LookAt({0, height, 0}, {0, height - std::sin(pitch), -std::cos(pitch)});
		view.Lighting.Direction = Vector3{0, -0.342f, 0.94f};
		view.Damage = {.Scene = true, .Objects = true, .Environment = true};
		SyncWater(device.Render, store, world);
		for (int frame = 0; frame < 3; ++frame)
			REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
		REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(device.Render.Backend().Device)));
		device.Render.PumpCompute();
		auto image = test::CaptureSlot(device.Render, view.Slot, WIDTH, HEIGHT);
		// Set to a folder, each picture is kept there to look at.
		if (const char *folder = std::getenv("MONO_WATER_IMAGES"))
			test::WriteImagePreview(std::filesystem::path(folder) / ("far-" + label + ".ppm"), image.View());
		return image;
	};
	const auto value = [](const test::CapturedImage &image, uint32_t x, uint32_t y) {
		const size_t at = y * image.RowStrideBytes + x * 4;
		return std::to_integer<int>(image.Bytes[at]) + std::to_integer<int>(image.Bytes[at + 1]) +
			   std::to_integer<int>(image.Bytes[at + 2]);
	};
	// The row where a direction so many degrees under level is, `down` being the middle.
	const auto rowOf = [](float under, float down) {
		return HEIGHT * 0.5f * (1.0f + std::tan((under - down) * 0.01745329f) / 0.57735f);
	};

	const ecs::Entity sea = store.CreateInstance(scene::WaterBodyClass(), "Sea");
	store.GetMutable<scene::WaterBody>(sea)->Shape = scene::WaterShape::Ocean;
	auto *waves = store.GetMutable<scene::WaterWaves>(sea);
	waves->Model = scene::WaterWaveModel::WindSea;
	waves->WindSpeed = 14;
	waves->Fetch = 20;
	waves->Length = 40;
	REQUIRE(store.SetParent(sea, workspace));

	// Rows between two angles under level, from 15 m up.
	const auto band = [&](float from, float to, const auto &of) {
		double sum = 0;
		size_t rows = 0;
		for (uint32_t y = uint32_t(rowOf(from, 10)); y < uint32_t(rowOf(to, 10)); ++y, ++rows)
			sum += of(y);
		return sum / double(rows);
	};
	// Waves that run across the view show on toward the horizon. They ended with all the
	// others at one distance, as a line through the sun's path 100 m off.
	const auto path = take("path", 15, 10);
	const auto contrast = [&](uint32_t y) {
		double sum = 0;
		for (uint32_t x = 10; x + 10 < WIDTH; ++x)
			sum += std::abs(2 * value(path, x, y) - value(path, x - 10, y) - value(path, x + 10, y));
		return sum / WIDTH;
	};
	const double far = band(1.5f, 5, contrast), near = band(10, 15, contrast);
	INFO("contrast " << far << " far off and " << near << " near by");
	CHECK(far > near * 0.12);

	// Those that do end leave their roughness, so without any ripples too the sun is spread
	// wide there.
	store.GetMutable<scene::WaterAppearance>(sea)->Ripples = 0;
	const auto smooth = take("smooth", 15, 10);
	const double beside = band(1.5f, 5, [&](uint32_t y) {
		double sum = 0;
		for (uint32_t x = WIDTH * 5 / 16; x < WIDTH * 13 / 32; ++x)
			sum += value(smooth, x, y) / 3.0;
		return sum / (WIDTH * 3.0 / 32);
	});
	INFO("beside the sun " << beside);
	CHECK(beside > 60);
}
