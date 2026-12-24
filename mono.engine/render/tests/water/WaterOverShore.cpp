// An ocean on a small coast, drawn: a beach the waves run up, a wall they stand
// against and the open sea past the box, all in one scene that is made once.

#include "../RenderFixture.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/Shores.hpp>
#include <engine/water/WaterStep.hpp>

#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.water-over-shore")
TEST_DEPENDS("engine.water.shores")
TEST_DEPENDS("engine.render.water")

namespace {
	using namespace engine;
	using namespace engine::render;
	using core::Vector3;

	constexpr uint32_t WIDTH = 320, HEIGHT = 180;
	constexpr float TICK = 1.0f / 60.0f;
	// Metres the beach climbs for each along X, and where it is level with the still water.
	constexpr float CLIMB = 0.1f, WATERLINE = 10.0f;

	// A share of the picture, from its top left corner.
	struct Patch {
		double Left, Top, Right, Bottom;
	};

	// How far two pictures are apart over `patch`, in bytes a channel.
	double Apart(const test::CapturedImage &a, const test::CapturedImage &b, const Patch &patch) {
		double total = 0, count = 0;
		for (auto y = static_cast<uint32_t>(patch.Top * HEIGHT); y < patch.Bottom * HEIGHT; y++)
			for (auto x = static_cast<uint32_t>(patch.Left * WIDTH); x < patch.Right * WIDTH; x++)
				for (uint32_t channel = 0; channel < 3; channel++) {
					const uint32_t at = x * 4 + channel;
					total += std::abs(
						std::to_integer<int>(a.Bytes[y * a.RowStrideBytes + at]) -
						std::to_integer<int>(b.Bytes[y * b.RowStrideBytes + at])
					);
					count++;
				}
		return total / count;
	}
}

TEST_CASE("the sea runs up a drawn beach and leaves it dry", "[render][gpu][water][shore][.]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultPbrDocument(), pipeline, offender) == graph::PipelineDocumentStatus::Ok
	);
	const core::Name world("water-shore-world"), passes("water-shore-pipeline");
	REQUIRE(fixture.Render.SetPipeline(passes, pipeline));

	scene::RegisterSceneClasses();
	physics::RegisterPhysicsComponents();
	water::RegisterWaterTypes();
	ecs::Store store{"water-shore"};
	ecs::Scheduler systems;
	const ecs::Entity workspace = scene::InstallServices(store);
	physics::PreparePhysicsWorld(store, 4.0f);
	physics::RegisterPhysicsSystems(systems);
	water::RegisterWaterSystem(systems);

	// The beach is one tilted slab and the wall stands on it. Both are drawn as they collide.
	const float tilt = std::atan(CLIMB);
	const std::array<Vector3, 2> sizes{Vector3{90.0f, 2.0f, 70.0f}, Vector3{8.0f, 16.0f, 12.0f}};
	std::array<core::CFrame, 2> frames;
	frames[0] = core::CFrame::Angles(0.0f, 0.0f, tilt);
	frames[0].Position = Vector3{WATERLINE, 0.0f, 0.0f} - frames[0].UpVector();
	frames[1] = core::CFrame{{0.0f, 0.0f, -24.0f}};
	std::array<scene::DrawInstance, 2> rows;
	for (size_t index = 0; index < rows.size(); index++) {
		REQUIRE(store.SetParent(
			scene::MakePart(store, {.Frame = frames[index], .Size = sizes[index], .Simulated = false}),
			workspace
		));
		rows[index].Source = index + 1;
		rows[index].Frame = frames[index];
		rows[index].HalfExtent = sizes[index] * 0.5f;
		rows[index].Tint = index == 0 ? core::Color3{.75f, .65f, .45f} : core::Color3{.5f, .3f, .3f};
	}
	const ecs::Entity sea = store.CreateInstance(scene::WaterBodyClass(), "Sea");
	REQUIRE(store.SetParent(sea, workspace));
	auto *body = store.GetMutable<scene::WaterBody>(sea);
	body->Shape = scene::WaterShape::Ocean;
	body->Size = {110.0f, 6.0f, 90.0f};
	store.GetMutable<scene::WaterCells>(sea)->CellSize = 1.0f;
	auto *waves = store.GetMutable<scene::WaterWaves>(sea);
	waves->Height = 0.8f;
	waves->Length = 26.0f;
	waves->Direction = 0.0f;

	SceneTarget target{WIDTH, HEIGHT};
	OverlayImage overlay;
	View seen;
	seen.World = 734;
	seen.WorldName = world;
	seen.Target = &target;
	seen.Pipeline = passes;
	seen.Instances = rows;
	seen.Camera.NearPlane = .1f;
	seen.Camera.FarPlane = 900;
	seen.Camera.FieldOfViewRadians = 1.0f;
	seen.OverrideLighting = true;
	seen.Lighting.Ambient = {.35f, .35f, .35f};
	seen.Lighting.OutdoorAmbient = seen.Lighting.Ambient;
	size_t shot = 0;
	// Down on the beach: the sea to the left, sand to the right.
	const core::CFrame above =
		core::CFrame::LookAt({WATERLINE, 24.0f, 0.0f}, {WATERLINE, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
	const auto draw = [&](const core::CFrame &eye, const char *name) {
		seen.CameraFrame = eye;
		seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
		SyncWater(fixture.Render, store, world);
		REQUIRE(fixture.Render.Render(std::span(&seen, 1), overlay, nullptr, false).Submitted);
		REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device)));
		fixture.Render.PumpCompute();
		auto image = test::CaptureSlot(fixture.Render, seen.Slot, WIDTH, HEIGHT);
		if (const char *folder = std::getenv("MONO_WATER_IMAGES"))
			test::WriteImagePreview(
				std::filesystem::path(folder) / (std::to_string(shot++) + "-" + name + ".ppm"), image.View()
			);
		return image;
	};
	// Places on the beach by their metres of X, as `above` sees them.
	const auto strip = [&](float from, float to) {
		const auto across = [](float x) {
			// 24 metres up with a lens of one radian, on ground that comes nearer.
			const float half = std::tan(0.5f) * (24.0f - CLIMB * (x - WATERLINE)) * WIDTH / HEIGHT;
			return 0.5 + 0.5 * static_cast<double>((x - WATERLINE) / half);
		};
		return Patch{across(from), 0.3, across(to), 0.7};
	};

	for (int tick = 0; tick < 60; tick++)
		systems.Tick(store, TICK);
	const test::CapturedImage flat = draw(above, "without a shore");
	// The server step finds the ground and bakes the map.
	water::ShoreView shore;
	body = store.GetMutable<scene::WaterBody>(sea);
	body->ShoreWaves = true;
	for (int tick = 0; tick < 1800 && (shore.Map == nullptr || shore.Share < 1.0f); tick++) {
		systems.Tick(store, TICK);
		shore = water::ShoreOf(store, sea);
	}
	REQUIRE(shore.Map != nullptr);
	REQUIRE(shore.Share == 1.0f);

	// Its images arrive one a frame. After that a clock that stands still draws the same.
	test::CapturedImage last = draw(above, "arriving");
	int frames_ = 1;
	while (WaterMoving(fixture.Render, world) && frames_ < 20) {
		last = draw(above, "arriving");
		frames_++;
	}
	INFO("frames until the map was there: " << frames_);
	CHECK(frames_ > 2);
	CHECK(frames_ < 8);
	CHECK(Apart(last, draw(above, "still"), {0, 0, 1, 1}) == 0.0);

	// Six seconds, more than one wave, and the sand without any sea.
	std::vector<test::CapturedImage> beach;
	for (int step = 0; step < 14; step++) {
		for (int tick = 0; tick < 26; tick++)
			systems.Tick(store, TICK);
		beach.push_back(draw(above, "beach"));
	}
	store.GetMutable<scene::WaterBody>(sea)->Enabled = false;
	const test::CapturedImage sand = draw(above, "sand");
	store.GetMutable<scene::WaterBody>(sea)->Enabled = true;
	// How far any two pictures are apart there, and the picture nearest to bare sand is from it.
	const auto moved = [&](const Patch &patch) {
		double most = 0.0, least = 1e9;
		for (const test::CapturedImage &image : beach) {
			most = std::max(most, Apart(image, beach.front(), patch));
			least = std::min(least, Apart(image, sand, patch));
		}
		return std::array{most, least};
	};
	const auto under = moved(strip(2.0f, 5.0f)), washed = moved(strip(10.8f, 12.2f)),
			   dry = moved(strip(18.0f, 21.0f));
	INFO(
		"most change and least distance from bare sand: under water "
		<< under[0] << " " << under[1] << ", washed " << washed[0] << " " << washed[1] << ", dry " << dry[0]
		<< " " << dry[1]
	);
	CHECK(under[1] > 5.0);
	// The sheet comes and goes on sand that is wet all the time.
	CHECK(washed[0] > 3.0);
	CHECK(washed[1] > 3.0);
	CHECK(dry[0] == 0.0);
	CHECK(dry[1] == 0.0);

	// Past the box the sea is the one there was, to the byte.
	const core::CFrame outward = core::CFrame::LookAt({-70.0f, 6.0f, 0.0f}, {-200.0f, -8.0f, 0.0f});
	const test::CapturedImage open = draw(outward, "open sea");
	store.GetMutable<scene::WaterBody>(sea)->ShoreWaves = false;
	const test::CapturedImage before = draw(outward, "open sea before");
	CHECK(Apart(open, before, {0, 0, 1, 1}) < 0.02);
	CHECK(Apart(flat, beach.front(), strip(2.0f, 14.0f)) > 2.0);
}
