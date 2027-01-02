// Water under a camera with parallel rays: from above at a slant, in a mirror, and with
// the camera itself in the water.

#include "../RenderFixture.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterStep.hpp>

#include <catch2/generators/catch_generators.hpp>

#include <cstdlib>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.water-flat-camera")
TEST_DEPENDS("engine.render.water")

TEST_CASE("a flat camera shows water from any distance and angle", "[render][gpu][water][view-modes][.]") {
	using namespace engine;
	using namespace engine::render;
	using core::Vector3;
	constexpr uint32_t WIDTH = 512, HEIGHT = 320;
	const core::Name world("water-flat-world"), name("water-flat");
	test::FixtureDevice device;
	device.Initialise();
	graph::RenderGraph graph;
	core::Name offender;
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(device.Render.SetPipeline(name, graph));
	ecs::Store store("water-flat");
	scene::RegisterSceneClasses();
	water::RegisterWaterTypes();
	const ecs::Entity workspace = scene::InstallServices(store);

	SceneTarget target{WIDTH, HEIGHT};
	OverlayImage overlay;
	View view;
	view.World = 737;
	view.WorldName = world;
	view.Pipeline = name;
	view.Target = &target;
	view.Camera.FarPlane = 6000;
	view.Camera.OrthographicSize = 24;
	view.OverrideLighting = true;
	view.Lighting.Direct = {1.2f, 1.1f, 1.0f};
	view.Lighting.Direction = Vector3{-0.4f, -0.8f, -0.45f}.Unit();
	view.Lighting.Ambient = view.Lighting.OutdoorAmbient = {0.25f, 0.27f, 0.3f};

	const auto take = [&](const std::string &label) {
		view.Damage = {.Scene = true, .Objects = true, .Environment = true};
		SyncWater(device.Render, store, world);
		for (int frame = 0; frame < 3; ++frame)
			REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
		REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(device.Render.Backend().Device)));
		device.Render.PumpCompute();
		auto image = test::CaptureSlot(device.Render, view.Slot, WIDTH, HEIGHT);
		// Set to a folder, each picture is kept there to look at.
		if (const char *folder = std::getenv("MONO_WATER_IMAGES"))
			test::WriteImagePreview(std::filesystem::path(folder) / ("flat-" + label + ".ppm"), image.View());
		return image;
	};
	// The share of pixels, in some rows, two pictures differ in.
	const auto apart = [](const test::CapturedImage &a,
						  const test::CapturedImage &b,
						  uint32_t top = 0,
						  uint32_t under = 320) {
		size_t count = 0;
		for (uint32_t y = top; y < under; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x) {
				int most = 0;
				for (size_t channel = 0; channel < 3; ++channel) {
					const size_t at = y * a.RowStrideBytes + x * 4 + channel;
					most = std::max(
						most, std::abs(std::to_integer<int>(a.Bytes[at]) - std::to_integer<int>(b.Bytes[at]))
					);
				}
				count += most > 12 ? 1 : 0;
			}
		return double(count) / (double(under - top) * WIDTH);
	};
	const auto fill = [&](scene::WaterShape shape) {
		const ecs::Entity lake = store.CreateInstance(scene::WaterBodyClass(), "Water");
		auto *body = store.GetMutable<scene::WaterBody>(lake);
		body->Shape = shape;
		body->Size = {400, 60, 400};
		REQUIRE(store.SetParent(lake, workspace));
		return lake;
	};
	// Looks at the water by the world's middle, `slope` degrees down, from so far.
	const auto stand = [&](float slope, float away) {
		const float turn = slope * 0.01745329f;
		const Vector3 from{0, std::sin(turn) * away, std::cos(turn) * away};
		view.CameraFrame = core::CFrame::LookAt(from, {});
		view.Camera.ObliqueDistance = away;
	};
	// A red bed far down, which the water hides most of.
	scene::DrawInstance bed;
	bed.Source = 1;
	bed.Frame.Position = {0, -20, 0};
	bed.HalfExtent = {3000, 0.5f, 3000};
	bed.Tint = {0.8f, 0.2f, 0.12f};
	std::vector<scene::DrawInstance> rows{bed};
	view.Instances = rows;

	const auto projection = GENERATE(scene::CameraProjection::Orthographic, scene::CameraProjection::Oblique);
	view.Camera.Projection = projection;
	const std::string mode(scene::Describe(projection));
	INFO(mode);

	SECTION("from above") {
		for (const auto shape : {scene::WaterShape::Ocean, scene::WaterShape::Rectangle})
			for (const float slope : {45.0f, 20.0f}) {
				const std::string label = mode + (shape == scene::WaterShape::Ocean ? "-sea-" : "-pool-") +
										  std::to_string(int(slope));
				INFO(label);
				stand(slope, 50);
				const auto dry = take(label + "-dry");
				const ecs::Entity water = fill(shape);
				const auto close = take(label + "-50");
				// All of the picture is water, and the same from far behind.
				CHECK(apart(dry, close) > 0.98);
				// Something a metre down shows through.
				scene::DrawInstance &sunk = rows.emplace_back(bed);
				sunk.Source = 2;
				sunk.Frame.Position = {0, -1.5f, 0};
				sunk.HalfExtent = {6, 0.5f, 6};
				view.Instances = rows;
				CHECK(apart(close, take(label + "-sunk")) > 0.05);
				rows.pop_back();
				view.Instances = rows;
				stand(slope, 2000);
				CHECK(apart(close, take(label + "-2000")) < 0.03);
				store.DestroyInstance(water);
			}
	}
	SECTION("in a mirror") {
		// A wall of mirror across the view, and the water before it.
		view.CameraFrame = core::CFrame::LookAt({0, 9, 40}, {0, 0, 0});
		scene::SurfacePane pane;
		pane.Centre = {0, 0, 0};
		pane.Normal = {0, 0, 1};
		pane.First = {22, 0, 0};
		pane.Second = {0, 14, 0};
		// As the scene plans one: watched from the viewer, which stands far behind.
		const scene::Viewer viewer = scene::ViewerOf(view.CameraFrame, view.Camera);
		core::CFrame from = view.CameraFrame;
		from.Position = viewer.Position;
		pane.NearPlane = view.Camera.NearPlane + viewer.Back;
		pane.FarPlane = view.Camera.FarPlane + viewer.Back;
		const auto eye = scene::ReflectCamera(pane, from, {});
		REQUIRE(eye.Renders);
		SurfaceView surface;
		surface.Frame = eye.Frame;
		surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
		surface.PaneCentre = pane.Centre;
		surface.PaneNormal = pane.Normal;
		surface.PaneFirst = pane.First;
		surface.PaneSecond = pane.Second;
		surface.Width = 640;
		surface.Height = 400;
		view.Surfaces = {&surface, 1};
		scene::DrawInstance &mirror = rows.emplace_back();
		mirror.Source = 2;
		mirror.Frame.Position = {0, 0, -0.05f};
		mirror.HalfExtent = {22, 14, 0.05f};
		mirror.Surface = 0;
		view.Instances = rows;
		const auto dry = take(mode + "-mirror-dry");
		const ecs::Entity water = fill(scene::WaterShape::Rectangle);
		store.GetMutable<scene::Transform>(water)->Frame.Position = {0, -4, 200.5f};
		// Its upper half shows the water in the mirror only, but for what is past the pane's
		// side and the strip before the pool.
		CHECK(apart(dry, take(mode + "-mirror-wet"), 0, HEIGHT / 2) > 0.8);
	}
	SECTION("in the water") {
		// Level, so the lower half of the picture starts in the water and the upper half
		// over it, with a wall to see through both.
		view.CameraFrame = core::CFrame::LookAt({0, 0, 30}, {0, 0, 0});
		view.Camera.ObliqueDistance = 0;
		scene::DrawInstance &wall = rows.emplace_back();
		wall.Source = 3;
		wall.HalfExtent = {60, 60, 0.5f};
		wall.Tint = {0.8f, 0.2f, 0.12f};
		view.Instances = rows;
		const auto dry = take(mode + "-under-dry");
		const ecs::Entity water = fill(scene::WaterShape::Rectangle);
		const auto wet = take(mode + "-under-wet");
		// Oblique rays lean down, and meet the surface from above there.
		if (projection == scene::CameraProjection::Orthographic)
			CHECK(apart(dry, wet, 0, HEIGHT / 2 - 12) < 0.02);
		CHECK(apart(dry, wet, HEIGHT / 2 + 12, HEIGHT) > 0.98);
		// Deeper down all of the lens is in it.
		view.CameraFrame = core::CFrame::LookAt({0, -14, 30}, {0, -14, 0});
		const auto deep = take(mode + "-under-deep");
		CHECK(apart(dry, deep) > 0.98);
		store.DestroyInstance(water);
	}
}
