// The open sea far off: how far it reaches, and that nothing in it ends at a line.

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

TEST_CASE("the sea runs to the horizon without a line in it", "[render][gpu][water][.]") {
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
	view.Camera.FarPlane = 400000;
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
	// The first row, from the top, that water covers from side to side.
	const auto shoreRow = [&](const test::CapturedImage &dry, const test::CapturedImage &wet) {
		uint32_t row = HEIGHT;
		while (row > 0) {
			uint32_t covered = 0;
			for (uint32_t x = 0; x < WIDTH; ++x)
				covered += std::abs(value(dry, x, row - 1) - value(wet, x, row - 1)) > 6 ? 1 : 0;
			if (covered < WIDTH * 9 / 10) break;
			row--;
		}
		return row;
	};
	// The row where a direction so many degrees under level is, `down` being the middle.
	const auto rowOf = [](float under, float down) {
		return HEIGHT * 0.5f * (1.0f + std::tan((under - down) * 0.01745329f) / 0.57735f);
	};

	const auto dryHigh = take("dry-high", 5000, 20), dryLow = take("dry-low", 1.7f, 4);
	const ecs::Entity sea = store.CreateInstance(scene::WaterBodyClass(), "Sea");
	store.GetMutable<scene::WaterBody>(sea)->Shape = scene::WaterShape::Ocean;
	auto *waves = store.GetMutable<scene::WaterWaves>(sea);
	waves->Model = scene::WaterWaveModel::WindSea;
	waves->WindSpeed = 14;
	waves->Fetch = 20;
	waves->Length = 40;
	REQUIRE(store.SetParent(sea, workspace));

	// From five kilometres up a sea that ended at the reach of its waves would lie under
	// the camera only, 51 degrees down.
	const auto high = take("high", 5000, 20);
	const float ends = std::atan(5000.0f / 200000.0f) / 0.01745329f;
	const uint32_t highRow = shoreRow(dryHigh, high), lowRow = shoreRow(dryLow, take("low", 1.7f, 4));
	INFO("rows " << highRow << " and " << lowRow);
	CHECK(float(highRow) < rowOf(ends, 20));
	CHECK(std::fabs(float(lowRow) - rowOf(0, 4)) < 4.0f);

	// A bed just under it 50 km off, where the depth image holds them in one step and may
	// take either for the nearer.
	std::vector<scene::DrawInstance> bed(1);
	bed[0].Source = 10;
	bed[0].Frame.Position = {0, -1.5f, -50000};
	bed[0].HalfExtent = {30000, 1, 20000};
	bed[0].Tint = {0.8f, 0.7f, 0.5f};
	view.Instances = bed;
	const auto shoal = take("shoal", 5000, 8);
	size_t dead = 0;
	for (uint32_t y = uint32_t(rowOf(2, 8)); y < HEIGHT; ++y)
		for (uint32_t x = 0; x < WIDTH; ++x)
			dead += value(shoal, x, y) == 0 ? 1 : 0;
	CHECK(dead == 0);
	view.Instances = {};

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
