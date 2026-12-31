// Water in the pictures a view draws of the world itself: a mirror's, a doorway's and
// a round mouth's, from above and from below.

#include "../RenderFixture.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterStep.hpp>

#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstdlib>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.water-through-pictures")
TEST_DEPENDS("engine.render.water")

namespace {
	using namespace engine;
	using namespace engine::render;
	using core::Vector3;

	constexpr uint32_t WIDTH = 512, HEIGHT = 320;
	const core::Name WORLD("water-pictures-world"), PIPELINE("water-pictures");

	// The pixels water changed between two pictures of one place, and what they show.
	struct Wet {
		std::vector<uint8_t> Mask;
		// The wet picture, a pixel each.
		std::vector<glm::dvec3> Colours;
		size_t Pixels = 0;
		// Mean colour there, a byte a channel.
		glm::dvec3 Before{}, After{};
	};

	Wet Compare(const test::CapturedImage &dry, const test::CapturedImage &wet) {
		Wet result;
		result.Mask.assign(size_t(WIDTH) * HEIGHT, 0);
		result.Colours.assign(size_t(WIDTH) * HEIGHT, {});
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x) {
				glm::dvec3 colour[2];
				double most = 0;
				for (int channel = 0; channel < 3; ++channel) {
					colour[0][channel] =
						std::to_integer<int>(dry.Bytes[y * dry.RowStrideBytes + x * 4 + channel]);
					colour[1][channel] =
						std::to_integer<int>(wet.Bytes[y * wet.RowStrideBytes + x * 4 + channel]);
					most = std::max(most, std::abs(colour[0][channel] - colour[1][channel]));
				}
				result.Colours[y * WIDTH + x] = colour[1];
				if (most <= 12) continue;
				result.Mask[y * WIDTH + x] = 1;
				result.Pixels++;
				result.Before += colour[0];
				result.After += colour[1];
			}
		result.Before /= double(std::max<size_t>(result.Pixels, 1));
		result.After /= double(std::max<size_t>(result.Pixels, 1));
		return result;
	}
}

TEST_CASE("mirrors, doorways and mouths show water and not its bed", "[render][gpu][water][.]") {
	test::FixtureDevice device;
	device.Initialise();
	graph::RenderGraph graph;
	core::Name offender;
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(device.Render.SetPipeline(PIPELINE, graph));
	RenderCounterReader work(device.Render);

	ecs::Store store("water-pictures");
	scene::RegisterSceneClasses();
	water::RegisterWaterTypes();
	const ecs::Entity workspace = scene::InstallServices(store);

	SceneTarget target{WIDTH, HEIGHT};
	OverlayImage overlay;
	View view;
	view.World = 734;
	view.WorldName = WORLD;
	view.Pipeline = PIPELINE;
	view.Target = &target;
	view.Camera.FarPlane = 400.0f;
	view.CameraFrame = core::CFrame::LookAt({0, 3, 6}, {0, 2, 0});
	view.OverrideLighting = true;
	view.Lighting.Direct = {1.2f, 1.1f, 1.0f};
	view.Lighting.Direction = Vector3{-0.4f, -0.8f, -0.45f}.Unit();
	view.Lighting.Ambient = {0.25f, 0.27f, 0.3f};

	// A red bed, which nothing blue in these scenes can be mistaken for.
	const auto bed = [](uint64_t source, float x) {
		scene::DrawInstance row;
		row.Source = source;
		row.Frame.Position = {x, -3.5f, 0};
		row.HalfExtent = {60, 0.5f, 60};
		row.Tint = {0.8f, 0.2f, 0.12f};
		return row;
	};
	const auto take = [&](const std::vector<scene::DrawInstance> &rows, const std::string &name) {
		view.Instances = rows;
		view.Damage = {.Scene = true, .Objects = true, .Environment = true};
		SyncWater(device.Render, store, WORLD);
		for (int frame = 0; frame < 3; ++frame)
			REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
		REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(device.Render.Backend().Device)));
		device.Render.PumpCompute();
		auto image = test::CaptureSlot(device.Render, view.Slot, WIDTH, HEIGHT);
		// Set to a folder, each picture is kept there to look at.
		if (const char *folder = std::getenv("MONO_WATER_IMAGES"))
			test::WriteImagePreview(std::filesystem::path(folder) / (name + ".ppm"), image.View());
		return image;
	};
	// Fills and empties one lake `side` metres across round `x`, `z`, its surface at `height`.
	ecs::Entity lake;
	const auto fill = [&](float x, float height, float z, float side) {
		lake = store.CreateInstance(scene::WaterBodyClass(), "Lake");
		auto *body = store.GetMutable<scene::WaterBody>(lake);
		body->Shape = scene::WaterShape::Rectangle;
		body->Size = {side, height + 3.0f, side};
		store.GetMutable<scene::Transform>(lake)->Frame.Position = {x, height, z};
		auto *waves = store.GetMutable<scene::WaterWaves>(lake);
		waves->Height = 0.15f;
		waves->Length = 5.0f;
		REQUIRE(store.SetParent(lake, workspace));
	};
	struct Shown {
		Wet Picture;
		uint64_t Surfaces = 0;
	};
	const auto show = [&](const std::vector<scene::DrawInstance> &rows,
						  Vector3 place,
						  const std::string &name,
						  float side = 40.0f) {
		const auto dry = take(rows, name + "-dry");
		const uint64_t before = work[RenderCounter::WaterSurfaces];
		fill(place.X, place.Y, place.Z, side);
		const auto wet = take(rows, name + "-wet");
		store.DestroyInstance(lake);
		return Shown{Compare(dry, wet), work[RenderCounter::WaterSurfaces] - before};
	};
	const auto waterAndNotBed = [](const Shown &shown) {
		INFO(
			shown.Picture.Pixels << " pixels went from " << shown.Picture.Before.x << ", "
								 << shown.Picture.Before.z << " to " << shown.Picture.After.x << ", "
								 << shown.Picture.After.z << " in red and blue"
		);
		CHECK(shown.Surfaces > 0);
		CHECK(shown.Picture.Pixels > 2000);
		CHECK(shown.Picture.Before.x > shown.Picture.Before.z * 1.5);
		CHECK(shown.Picture.After.z > shown.Picture.After.x);
	};

	SECTION("a mirror shows the lake behind the camera") {
		scene::SurfacePane pane;
		pane.Centre = {0, 2, -3};
		pane.Normal = {0, 0, 1};
		pane.First = {5, 0, 0};
		pane.Second = {0, 2, 0};
		const auto eye = scene::ReflectCamera(pane, view.CameraFrame, {});
		REQUIRE(eye.Renders);
		SurfaceView surface;
		surface.Frame = eye.Frame;
		surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
		surface.PaneCentre = pane.Centre;
		surface.PaneNormal = pane.Normal;
		surface.PaneFirst = pane.First;
		surface.PaneSecond = pane.Second;
		surface.Width = 640;
		surface.Height = 256;
		view.Surfaces = {&surface, 1};
		scene::DrawInstance mirror;
		mirror.Source = 2;
		mirror.Frame.Position = {0, 2, -3.05f};
		mirror.HalfExtent = {5, 2, 0.05f};
		mirror.Surface = 0;
		waterAndNotBed(show({bed(1, 0), mirror}, {0, 0, 30}, "mirror"));
		// Out of the mirror's sight there is nothing to draw.
		CHECK(show({bed(1, 0), mirror}, {300, 0, 30}, "mirror-away").Surfaces == 0);
	}

	scene::WormholeState pair;
	pair.FrameA = core::CFrame{Vector3{0, 2, 0}};
	pair.FrameB = core::CFrame{Vector3{200, 2, 0}};
	pair.EntityA = 71;
	pair.EntityB = 72;
	view.Lighting.WormholeCount = 1;
	const std::vector<scene::DrawInstance> rows{bed(1, 0), bed(2, 200)};
	SECTION("a doorway shows the surface the eye would see past it") {
		pair.Shape = scene::WormholeShape::Box;
		pair.Size = {3.0f, 1.9f, 0.01f};
		pair.Depth = pair.Softness = 0.01f;
		view.Lighting.Wormholes[0] = pair;
		// So wide that no shore is near, where the picture has to guess how deep a lake is.
		const Shown through = show(rows, {200, 0, -22}, "doorway", 100.0f);
		waterAndNotBed(through);
		// The same eye in the far place: the main surface lies on the same pixels
		// and lets the same colours of the bed through.
		view.Lighting.WormholeCount = 0;
		view.CameraFrame.Position.X += 200;
		const Shown there = show(rows, {200, 0, -22}, "doorway-there", 100.0f);
		size_t both = 0;
		glm::dvec3 past{}, near{};
		for (size_t at = 0; at < there.Picture.Mask.size(); ++at) {
			if (through.Picture.Mask[at] == 0 || there.Picture.Mask[at] == 0) continue;
			both++;
			past += through.Picture.Colours[at];
			near += there.Picture.Colours[at];
		}
		INFO(both << " of " << through.Picture.Pixels << " pixels are water without the doorway too");
		CHECK(double(both) > double(through.Picture.Pixels) * 0.97);
		past /= double(both);
		near /= double(both);
		INFO(
			"red, green and blue " << past.x << ", " << past.y << ", " << past.z << " through it and "
								   << near.x << ", " << near.y << ", " << near.z << " there"
		);
		for (int channel = 0; channel < 3; ++channel)
			CHECK(std::abs(past[channel] - near[channel]) < 8);
	}
	SECTION("water past a doorway mirrors what stands behind it") {
		pair.Shape = scene::WormholeShape::Box;
		pair.Size = {3.0f, 1.9f, 0.01f};
		pair.Depth = pair.Softness = 0.01f;
		view.Lighting.Wormholes[0] = pair;
		// A green wall on the far bank, which neither the bed nor the sky can be mistaken for.
		std::vector<scene::DrawInstance> walled = rows;
		walled.push_back(bed(3, 200));
		walled.back().Frame.Position = {200, 4, -44};
		walled.back().HalfExtent = {30, 5, 0.5f};
		walled.back().Tint = {0.04f, 0.8f, 0.05f};
		const Shown through = show(walled, {200, 0, -22}, "mirrored");
		// The same with the doorway three centimetres before the eye, which its near plane then nearly
		// touches.
		view.Lighting.Wormholes[0].FrameA.Position = {0, 3, 5.97f};
		view.Lighting.Wormholes[0].FrameB.Position = {200, 3, 5.97f};
		const Shown stepping = show(walled, {200, 0, -22}, "mirrored-stepping");
		view.Lighting.WormholeCount = 0;
		view.CameraFrame.Position.X += 200;
		const Shown there = show(walled, {200, 0, -22}, "mirrored-there");
		size_t both = 0, green = 0, same = 0, wet = 0, other = 0;
		for (size_t at = 0; at < there.Picture.Mask.size(); ++at) {
			const auto mirrors = [](const glm::dvec3 &colour) { return colour.y > colour.z * 1.15; };
			// The middle rows: further off waves are finer than a pixel, and nearer the picture has the
			// bed show where a lake that ends in the open has its edge.
			const size_t row = at / WIDTH;
			if (row >= 152 && row < 184 && stepping.Picture.Mask[at] != 0 && there.Picture.Mask[at] != 0) {
				wet++;
				other += mirrors(stepping.Picture.Colours[at]) != mirrors(there.Picture.Colours[at]);
			}
			if (through.Picture.Mask[at] == 0 || there.Picture.Mask[at] == 0) continue;
			both++;
			if (!mirrors(there.Picture.Colours[at])) continue;
			green++;
			same += mirrors(through.Picture.Colours[at]);
		}
		INFO(
			"of " << both << " pixels of water " << green << " mirror the wall once the eye is through, and "
				  << same << " of them through the doorway"
		);
		CHECK(green > both / 5);
		CHECK(same > green * 9 / 10);
		INFO(other << " of " << wet << " pixels of water mirror another thing just before the step");
		CHECK(wet > size_t{WIDTH} * 24);
		CHECK(other < wet / 64);
	}
	SECTION("a lamp past a doorway glints on the water before it") {
		pair.Shape = scene::WormholeShape::Box;
		pair.Size = {3.0f, 1.9f, 0.01f};
		pair.Depth = pair.Softness = 0.01f;
		SceneLight lamp;
		lamp.Position = {200, 3, -46};
		lamp.Range = 60;
		lamp.Colour = {60, 40, 15};
		// What the lamp adds to the red of the water, which the sky mirrors none of.
		const auto adds = [&](const std::string &name) {
			view.Lights = {};
			const Shown dark = show(rows, {200, 0, -22}, name + "-dark");
			view.Lights = {&lamp, 1};
			const Shown lit = show(rows, {200, 0, -22}, name + "-lit");
			double added = 0;
			for (size_t at = 0; at < lit.Picture.Mask.size(); ++at)
				if (lit.Picture.Mask[at] != 0 && dark.Picture.Mask[at] != 0)
					added += std::max(lit.Picture.Colours[at].x - dark.Picture.Colours[at].x, 0.0);
			return added;
		};
		view.Lighting.Wormholes[0] = pair;
		const double through = adds("lamp");
		view.Lighting.WormholeCount = 0;
		view.CameraFrame.Position.X += 200;
		const double there = adds("lamp-there");
		INFO("the lamp adds " << through << " through the doorway and " << there << " there");
		CHECK(there > 5000);
		CHECK(through > there * 0.7);
		CHECK(through < there * 1.4);
	}
	SECTION("a doorway into deep water shows its surface from below") {
		pair.Shape = scene::WormholeShape::Box;
		pair.Size = {3.0f, 1.9f, 0.01f};
		pair.Depth = pair.Softness = 0.01f;
		view.Lighting.Wormholes[0] = pair;
		const Shown below = show(rows, {200, 4.6f, -12}, "below");
		CHECK(below.Surfaces > 0);
		CHECK(below.Picture.Pixels > 2000);
		// Whole from its nearest row to its furthest, in every column.
		size_t holes = 0;
		for (uint32_t x = 0; x < WIDTH; ++x) {
			uint32_t first = HEIGHT, last = 0, wet = 0;
			for (uint32_t y = 0; y < HEIGHT; ++y)
				if (below.Picture.Mask[y * WIDTH + x] != 0) {
					first = std::min(first, y);
					last = y;
					wet++;
				}
			if (wet != 0) holes += last - first + 1 - wet;
		}
		INFO(holes << " dry pixels among " << below.Picture.Pixels << " of the surface overhead");
		CHECK(double(holes) < double(below.Picture.Pixels) * 0.01);
	}
	SECTION("a round mouth shows it in its picture of the other side") {
		pair.Shape = scene::WormholeShape::Sphere;
		pair.Size = {1.7f, 1.7f, 1.7f};
		pair.Depth = 0.3f;
		pair.Softness = 0.1f;
		view.Lighting.Wormholes[0] = pair;
		waterAndNotBed(show(rows, {200, 0, -12}, "mouth"));
	}
}
