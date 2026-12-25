// Fog over water: what is seen through it or in it has the fog of the whole way once.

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

TEST_SUITE_ID("engine.render.water-fog")
TEST_DEPENDS("engine.render.water")

TEST_CASE("a black bed and a black wall keep one fog through water", "[render][gpu][water][.]") {
	using namespace engine;
	using namespace engine::render;
	using core::Vector3;
	constexpr uint32_t SIZE = 240;
	const core::Name world("water-fog-world"), name("water-fog");
	test::FixtureDevice device;
	device.Initialise();
	graph::RenderGraph graph;
	core::Name offender;
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(device.Render.SetPipeline(name, graph));
	ecs::Store store("water-fog");
	scene::RegisterSceneClasses();
	water::RegisterWaterTypes();
	const ecs::Entity workspace = scene::InstallServices(store);

	// Nothing is lit and nothing shines, so all light in the picture is fog.
	std::vector<scene::DrawInstance> rows(2);
	rows[0].Source = 10;
	rows[0].Frame.Position = {0, -3, 0};
	rows[0].HalfExtent = {2000, 1, 2000};
	rows[1].Source = 11;
	rows[1].Frame.Position = {0, 10, -90.5f};
	rows[1].HalfExtent = {40, 10, 0.5f};
	for (scene::DrawInstance &row : rows)
		row.Tint = {0, 0, 0};

	SceneTarget target{SIZE, SIZE};
	OverlayImage overlay;
	View view;
	view.World = 739;
	view.WorldName = world;
	view.Pipeline = name;
	view.Target = &target;
	view.Instances = rows;
	view.Camera.FarPlane = 6000;
	view.OverrideLighting = true;
	view.Lighting.Direct = {0, 0, 0};
	view.Lighting.Ambient = view.Lighting.OutdoorAmbient = {0, 0, 0};
	view.Lighting.FogColor = {0.5f, 0.6f, 0.7f};
	view.Lighting.FogStart = 0;
	view.Lighting.FogEnd = 2000;

	const auto take =
		[&](const char *label, const Vector3 &eye, const Vector3 &at, const Vector3 &up, float lens) {
			view.CameraFrame = core::CFrame::LookAt(eye, at, up);
			view.Camera.FieldOfViewRadians = lens * 0.01745329f;
			view.Damage = {.Scene = true, .Objects = true, .Environment = true};
			SyncWater(device.Render, store, world);
			for (int frame = 0; frame < 4; ++frame)
				REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
			REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(device.Render.Backend().Device)));
			device.Render.PumpCompute();
			auto image = test::CaptureSlot(device.Render, view.Slot, SIZE, SIZE);
			// Set to a folder, each picture is kept there to look at.
			if (const char *folder = std::getenv("MONO_WATER_IMAGES"))
				test::WriteImagePreview(
					std::filesystem::path(folder) / ("fog-" + std::string(label) + ".ppm"), image.View()
				);
			return image;
		};
	// The green of a few pixels round one in the middle column.
	const auto green = [](const test::CapturedImage &image, uint32_t row) {
		int sum = 0;
		for (uint32_t y = row - 2; y <= row + 2; ++y)
			for (uint32_t x = SIZE / 2 - 2; x <= SIZE / 2 + 2; ++x)
				sum += std::to_integer<int>(image.Bytes[y * image.RowStrideBytes + x * 4 + 1]);
		return double(sum) / 25.0;
	};
	const auto down = [&](const char *label) {
		return green(take(label, {0, 1000, 0}, {0, 0, 0}, {0, 0, -1}, 10), SIZE / 2);
	};
	// Six metres over the water and level, near enough for a sharp mirror.
	const auto along = [&](const char *label) { return take(label, {0, 6, 0}, {0, 6, -90}, {0, 1, 0}, 20); };

	// The same kilometre of haze, which is another line than a fog with an end.
	const auto hazy = [&](const char *label) {
		view.Lighting.HazeDistance = 1000;
		const double seen = down(label);
		view.Lighting.HazeDistance = 0;
		return seen;
	};

	const double bed = down("bed"), hazyBed = hazy("hazy-bed");
	const ecs::Entity lake = store.CreateInstance(scene::WaterBodyClass(), "Lake");
	auto *body = store.GetMutable<scene::WaterBody>(lake);
	body->Shape = scene::WaterShape::Rectangle;
	body->Size = {3000, 2, 3000};
	store.GetMutable<scene::WaterWaves>(lake)->Model = scene::WaterWaveModel::Calm;
	auto *look = store.GetMutable<scene::WaterAppearance>(lake);
	look->Colour = look->Absorption = {0, 0, 0};
	look->Turbidity = look->Foam = look->Ripples = look->Roughness = 0;
	REQUIRE(store.SetParent(lake, workspace));

	const double through = down("through"), hazyThrough = hazy("hazy-through");
	// Half of what shows is the dark water's own now, and its haze is the surface's.
	look->Absorption = {0.3f, 0.3f, 0.3f};
	const double murky = down("murky"), hazyMurky = hazy("hazy-murky");
	look->Absorption = {0, 0, 0};
	view.Lighting.FogEnd = 200;
	const auto level = along("mirrored");
	// The wall six metres up is straight ahead, and mirrored 7.6 degrees under level.
	const double wall = green(level, SIZE / 2), mirrored = green(level, SIZE / 2 + 91);
	INFO(
		"bed " << bed << " through water " << through << ", in haze " << hazyBed << " through water "
			   << hazyThrough << ", murky " << murky << " and " << hazyMurky << ", wall " << wall
			   << " mirrored " << mirrored
	);
	CHECK(bed > 40);
	CHECK(std::abs(through - bed) < 3);
	CHECK(hazyBed > 40);
	CHECK(hazyBed > bed + 5);
	CHECK(std::abs(hazyThrough - hazyBed) < 3);
	CHECK(std::abs(murky - bed) < 3);
	CHECK(std::abs(hazyMurky - hazyBed) < 3);
	CHECK(wall > 40);
	// Some of that light is the wall with its fog and the rest the bed there, which is
	// nearer. Fogged again it would be as bright as the wall itself.
	CHECK(mirrored > wall * 0.7);
	CHECK(mirrored < wall - 4);
}
