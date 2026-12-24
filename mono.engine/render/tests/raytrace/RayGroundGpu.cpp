// Smooth ground as rays meet it: it shades, bounces and shows in mirrors as the
// ground that is drawn does.

#include "../StageFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "Truth.hpp"
#include "raytrace/RayScene.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/terrain/TerrainView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

TEST_SUITE_ID("engine.render.raytrace.ground")
TEST_DEPENDS("engine.render.raytrace.realtime")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	// A plain, and over it a long bank across the sun, from x = 6 on.
	float Bank(uint64_t, double x, double) {
		const double rise = std::clamp((x - 6.0) / 4.0, 0.0, 1.0);
		return float(0.2 * rise);
	}

	// A plain that ends in a hillside, a metre up for a metre along, 110 m ahead.
	float Hillside(uint64_t, double, double z) {
		return float(std::clamp((-z - 110.0) / 50.0, 0.0, 0.8));
	}

	// Hills up to thirty metres high and some fifty metres apart.
	float Hills(uint64_t, double x, double z) {
		return float(
			0.3 + 0.18 * std::sin(x / 21.0) * std::sin(z / 27.0) + 0.06 * std::sin(x / 7.0 + z / 9.0)
		);
	}

	// While it is set, whoever asks how high `StoppedHills` are waits, so a task that
	// makes ground is caught halfway.
	std::atomic<bool> Stopped = false;
	std::atomic<int> Caught = 0;
	float StoppedHills(uint64_t seed, double x, double z) {
		if (Stopped) {
			++Caught;
			Stopped.wait(true);
			--Caught;
		}
		return Hills(seed, x, z);
	}
	void Open() {
		Stopped = false;
		Stopped.notify_all();
	}

	struct Workers {
		Workers() {
			parallel::Jobs::Start();
		}
		~Workers() {
			parallel::Jobs::Stop();
		}
	};

	// A stage whose world has smooth ground, red all over.
	struct GroundStage : Stage {
		ecs::Store Store{"ray-ground"};
		std::optional<TerrainView> Ground;

		GroundStage(uint32_t width, uint32_t height, scene::TerrainHeightFunction shape = Bank)
			: Stage(width, height) {
			scene::RegisterSceneClasses();
			scene::RegisterTerrainGenerator(core::Name("ray_ground.Shape"), shape);
			scene::InstallServices(Store);
			auto &recipe = *Store.GetMutable<scene::Terrain>(scene::TerrainInstanceOf(Store));
			recipe.Generator = core::Name("ray_ground.Shape");
			recipe.VerticalExtent = 50.0f;
			recipe.Enabled = true;
			auto &smooth = *Store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(Store));
			smooth.Smooth = true;
			smooth.Horizon = 1000.0f;
			AddLayer({.Colour = {0.7f, 0.06f, 0.04f}});
			View.Camera.FarPlane = 2000.0f;
		}
		void AddLayer(const scene::TerrainLayer &layer) {
			const ecs::Entity made =
				Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainLayer")), "Layer");
			REQUIRE(Store.SetParent(made, scene::TerrainInstanceOf(Store)));
			Store.Set(made, layer);
		}
		void Follow() {
			CollectTerrain(Store, Ground);
			View.Terrain = Ground ? &*Ground : nullptr;
		}
		void Edit(const scene::TerrainEdit &edit) {
			REQUIRE(scene::EditTerrain(Store, edit));
		}
		// Puts the camera at a place, towards another.
		void Look(core::Vector3 from, core::Vector3 to, float view) {
			View.CameraFrame = core::CFrame::LookAt(from, to);
			View.Camera.FieldOfViewRadians = view;
		}
		// The mean of a small square of a picture around where a place shows in it.
		glm::vec3 Near(const HdrImage &image, core::Vector3 place) const {
			const core::Vector3 seen = View.CameraFrame.PointToObjectSpace(place);
			REQUIRE(seen.Z < 0.0f);
			const float size = float(image.Height) * 0.5f / std::tan(View.Camera.FieldOfViewRadians * 0.5f);
			const int x = int(float(image.Width) * 0.5f - seen.X / seen.Z * size),
					  y = int(float(image.Height) * 0.5f + seen.Y / seen.Z * size);
			glm::vec3 sum(0.0f);
			for (int down = -2; down <= 2; ++down)
				for (int right = -2; right <= 2; ++right) {
					REQUIRE((x + right >= 0 && x + right < int(image.Width)));
					REQUIRE((y + down >= 0 && y + down < int(image.Height)));
					sum += image.At(uint32_t(x + right), uint32_t(y + down));
				}
			return sum / 25.0f;
		}
		// Draws until the ground has arrived, and `more` frames for the light to settle.
		void Settle(int more) {
			int frames = 0;
			do {
				Follow();
				Draw();
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				REQUIRE(++frames < 6000);
			} while (!RendererAccess::State(Fixture.Render)->Terrain->Counts().Settled);
			for (int frame = 0; frame < more; ++frame)
				Draw();
		}
	};

	// The settled picture of the ground, which gets finer a while after it has arrived.
	HdrImage Settled(Stage &stage, int most = 1000) {
		return TracedTruth(stage, 2048, 6, 64, 40, most);
	}

	glm::vec3 MeanOver(const HdrImage &image, glm::vec2 low, glm::vec2 high) {
		glm::vec3 sum(0.0f);
		float count = 0.0f;
		for (uint32_t y = uint32_t(low.y * float(image.Height)); y < uint32_t(high.y * float(image.Height));
			 ++y)
			for (uint32_t x = uint32_t(low.x * float(image.Width)); x < uint32_t(high.x * float(image.Width));
				 ++x) {
				sum += image.At(x, y);
				++count;
			}
		REQUIRE(count > 0.0f);
		return sum / count;
	}
}

TEST_CASE("rays meet the smooth ground", "[render][gpu][raytrace][rayground][.]") {
	GroundStage stage(320, 200);
	stage.View.CameraFrame.Position = {0.0f, 3.0f, 0.0f};
	// The sun is low, from the right and behind the bank that is built below.
	stage.View.Lighting.Direct = {2.4f, 2.2f, 2.0f};
	stage.View.Lighting.Direction = core::Vector3{-0.85f, -0.5f, 0.0f}.Unit();
	stage.View.Lighting.OutdoorAmbient = {0.2f, 0.3f, 0.6f};
	REQUIRE(
		scene::EditTerrain(
			stage.Store,
			{.Kind = scene::TerrainEditKind::Add,
			 .Shape = scene::TerrainBrushShape::Box,
			 .Centre = {9.0, 3.0, -12.0},
			 .Extent = {2.0f, 5.0f, 6.0f}}
		)
	);
	// A mirror on the left that shows the ground in front of it, and a white ceiling
	// that only the ground lights from below.
	scene::DrawInstance &mirror =
		stage.Add({-7.0f, 4.0f, -14.0f}, glm::quat(1, 0, 0, 0), {6.0f, 6.0f}, {0.95f, 0.95f, 0.95f});
	mirror.RoughnessMap = core::Name("stage.black");
	mirror.MetalnessMap = core::Name("stage.white");
	mirror.SpecularFactor = 1.0f;
	stage.Add(
		{-4.0f, 7.5f, -6.0f}, glm::angleAxis(1.5707963f, glm::vec3(1, 0, 0)), {8.0f, 6.0f}, {0.8f, 0.8f, 0.8f}
	);
	stage.Follow();
	const HdrImage truth = Settled(stage);
	truth.Save("ground-reference");
	for (const char *name : {"Ray Traced Performance", "Ray Traced Quality", "Path Traced"}) {
		INFO(name);
		stage.Use(Preset(name));
		stage.Settle(60);
		const HdrImage image = stage.Capture("image-export");
		image.Save(std::string("ground-") + name);
		// Where the bank's shadow falls, and beside it.
		const glm::vec3 shaded = MeanOver(image, {0.4f, 0.8f}, {0.6f, 0.95f});
		const glm::vec3 lit = MeanOver(image, {0.05f, 0.58f}, {0.2f, 0.64f});
		CHECK(shaded.r < 0.4f * lit.r);
		CHECK(shaded.r == Catch::Approx(MeanOver(truth, {0.4f, 0.8f}, {0.6f, 0.95f}).r).epsilon(0.12));
		CHECK(lit.r == Catch::Approx(MeanOver(truth, {0.05f, 0.58f}, {0.2f, 0.64f}).r).epsilon(0.12));
		// The mirror has red ground in its lower half where the sky was.
		const glm::vec3 mirrored = MeanOver(image, {0.30f, 0.53f}, {0.39f, 0.57f});
		CHECK(mirrored.r > 2.0f * mirrored.b);
		const glm::vec3 ceiling = MeanOver(image, {0.2f, 0.02f}, {0.4f, 0.1f});
		CHECK(ceiling.r > 1.5f * ceiling.b);
		const float apart = DisplayError(image, truth, [&](uint32_t x, uint32_t y) {
			return truth.At(x, y).r > 0.0f && image.At(x, y).r > 0.0f;
		});
		std::printf("%s is %.4f from the reference\n", name, apart);
		// Most of it is the hard edges against the sky and the sheen of ground seen flat on.
		CHECK(apart < 0.1f);
	}
}

// The rays' ground is coarser than the drawn one, so light could find a way between.
TEST_CASE("no light gets through the smooth ground", "[render][gpu][raytrace][rayground][.]") {
	GroundStage stage(480, 300, Hillside);
	stage.View.Lighting.Direct = {2.4f, 2.2f, 2.0f};
	stage.View.Lighting.OutdoorAmbient = {0.02f, 0.03f, 0.06f};

	SECTION("into a tunnel under a hill, or past a thin ridge") {
		for (int step = 0; step < 14; ++step)
			stage.Edit(
				{.Kind = scene::TerrainEditKind::Subtract,
				 .Centre = {0.0, 6.0, -108.0 - step * 4.0},
				 .Extent = {5, 0, 0}}
			);
		stage.Edit(
			{.Kind = scene::TerrainEditKind::Add,
			 .Shape = scene::TerrainBrushShape::Box,
			 .Centre = {-34.0, 4.0, -80.0},
			 .Extent = {0.75f, 8.0f, 24.0f}}
		);
		for (const auto &[what, sun, from, to, view, dark, lit] :
			 {std::tuple{
				  "tunnel",
				  core::Vector3{0.1f, -0.97f, -0.2f},
				  core::Vector3{0.0f, 5.0f, 0.0f},
				  core::Vector3{0.0f, 8.0f, -120.0f},
				  0.35f,
				  std::array{
					  core::Vector3{0.0f, 6.0f, -160.0f},
					  core::Vector3{2.5f, 6.0f, -150.0f},
					  core::Vector3{-2.5f, 5.0f, -150.0f}
				  },
				  core::Vector3{12.0f, 14.0f, -124.0f}
			  },
			  std::tuple{
				  "ridge",
				  core::Vector3{0.9f, -0.44f, 0.0f},
				  core::Vector3{0.0f, 18.0f, 0.0f},
				  core::Vector3{-20.0f, 2.0f, -80.0f},
				  0.5f,
				  std::array{
					  core::Vector3{-33.2f, 6.0f, -80.0f},
					  core::Vector3{-28.0f, 0.0f, -72.0f},
					  core::Vector3{-22.0f, 0.0f, -84.0f}
				  },
				  core::Vector3{-4.0f, 0.0f, -80.0f}
			  }}) {
			INFO(what);
			stage.View.Lighting.Direction = sun.Unit();
			stage.Look(from, to, view);
			stage.Follow();
			const HdrImage truth = Settled(stage);
			truth.Save(std::string("closed-") + what + "-reference");
			const float bright = stage.Near(truth, lit).r;
			for (const char *name : {"Ray Traced Performance", "Ray Traced Quality", "Path Traced"}) {
				INFO(name);
				stage.Use(Preset(name));
				stage.Settle(90);
				const HdrImage image = stage.Capture("image-export");
				image.Save(std::string("closed-") + what + "-" + name);
				CHECK(stage.Near(image, lit).r > 0.7f * bright);
				for (const core::Vector3 &place : dark) {
					INFO(place.X << " " << place.Y << " " << place.Z);
					const float found = stage.Near(image, place).r, truly = stage.Near(truth, place).r;
					std::printf("%s %s: %.4f, truly %.4f, lit %.4f\n", what, name, found, truly, bright);
					CHECK(truly < 0.2f * bright);
					CHECK(found < truly + 0.03f * bright);
				}
			}
		}
	}
	SECTION("from a lamp just under it") {
		stage.View.Lighting.Direct = {0, 0, 0};
		stage.Add({0.0f, 2.0f, -14.0f}, glm::quat(1, 0, 0, 0), {6.0f, 4.0f}, {0.8f, 0.8f, 0.8f});
		stage.Look({0.0f, 3.0f, 0.0f}, {0.0f, 1.0f, -14.0f}, 0.8f);
		stage.Use(Preset("Path Traced"));
		const auto wall = [&](std::optional<float> height) {
			stage.Lights.clear();
			if (height) {
				SceneLight &lamp = stage.Lights.emplace_back();
				lamp.Position = {0.0f, *height, -12.0f};
				lamp.Range = 20.0f;
				lamp.Shadows = true;
				lamp.Colour = {8.0f, 8.0f, 8.0f};
			}
			stage.Settle(90);
			const HdrImage image = stage.Capture("image-export");
			image.Save("lamp-" + (height ? std::to_string(int(*height * 10.0f)) : std::string("none")));
			return stage.Near(image, {0.0f, 1.5f, -14.0f}).r;
		};
		const float none = wall({}), over = wall(1.0f), under = wall(-0.4f);
		std::printf(
			"wall %.4f without, %.4f with a lamp, %.4f with it under the ground\n", none, over, under
		);
		CHECK(over > none + 0.2f);
		CHECK(under < none + 0.02f);
	}
}

// The rays have these hills in cells of tens of metres, under a high sun that no place
// is hidden from. Where the drawn ground is below that, a ray that started on it would
// find the dark.
TEST_CASE("far hills do not shade themselves", "[render][gpu][raytrace][rayground][.]") {
	GroundStage stage(480, 300, Hills);
	stage.Look({0.0f, 150.0f, 0.0f}, {0.0f, -40.0f, -500.0f}, 0.7f);
	stage.View.Lighting.Direct = {2.4f, 2.2f, 2.0f};
	stage.View.Lighting.Direction = core::Vector3{-0.2f, -1.0f, 0.1f}.Unit();
	stage.View.Lighting.OutdoorAmbient = {0.02f, 0.03f, 0.06f};
	stage.Follow();
	const HdrImage truth = Settled(stage);
	truth.Save("hills-reference");
	for (const char *name : {"Ray Traced Performance", "Ray Traced Quality", "Path Traced"}) {
		INFO(name);
		stage.Use(Preset(name));
		stage.Settle(90);
		const HdrImage image = stage.Capture("image-export");
		image.Save(std::string("hills-") + name);
		uint32_t dark = 0, all = 0;
		float is = 0.0f, should = 0.0f;
		for (uint32_t y = image.Height / 3; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x) {
				dark += image.At(x, y).r < 0.6f * truth.At(x, y).r;
				is += image.At(x, y).r;
				should += truth.At(x, y).r;
				++all;
			}
		std::printf("%s: %.2f %% too dark, %.3f of the light\n", name, 100.0 * dark / all, is / should);
		CHECK(dark < all / 1000);
		CHECK(is == Catch::Approx(should).epsilon(0.08));
	}
}

TEST_CASE(
	"light off the smooth ground is the same however far rays have it",
	"[render][gpu][raytrace][rayground][.]"
) {
	GroundStage stage(320, 200);
	// A ceiling two hundred metres up, which only the ground under it lights, out to
	// where a small horizon ends and past it.
	stage.View.CameraFrame.Position = {0.0f, 200.0f, 0.0f};
	stage.Add(
		{0.0f, 206.0f, -20.0f},
		glm::angleAxis(1.5707963f, glm::vec3(1, 0, 0)),
		{60.0f, 40.0f},
		{0.8f, 0.8f, 0.8f}
	);
	stage.View.Lighting.Direct = {2.4f, 2.2f, 2.0f};
	stage.View.Lighting.Direction = core::Vector3{-0.3f, -0.9f, 0.1f}.Unit();
	stage.View.Lighting.OutdoorAmbient = {0.2f, 0.3f, 0.6f};
	for (const char *name : {"Ray Traced Performance", "Path Traced"}) {
		INFO(name);
		stage.Use(Preset(name));
		std::vector<glm::vec3> seen;
		for (const float horizon : {4000.0f, 512.0f, 256.0f}) {
			stage.Store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(stage.Store))->Horizon =
				horizon;
			stage.Settle(120);
			const HdrImage image = stage.Capture("image-export");
			image.Save(std::string("horizon-") + std::to_string(int(horizon)) + "-" + name);
			seen.push_back(MeanOver(image, {0.4f, 0.1f}, {0.6f, 0.25f}));
			std::printf(
				"%s to %.0f m: %.4f %.4f %.4f\n", name, horizon, seen.back().r, seen.back().g, seen.back().b
			);
		}
		CHECK(seen[0].r > 0.05f);
		for (const glm::vec3 &light : seen)
			CHECK(std::abs(light.r - seen[0].r) < 0.08f * seen[0].r);
	}
}

TEST_CASE(
	"rays meet ground that is built and dug a few frames later", "[render][gpu][raytrace][rayground][.]"
) {
	GroundStage stage(320, 200, Hillside);
	stage.View.CameraFrame.Position = {0.0f, 3.0f, 0.0f};
	stage.View.Lighting.Direct = {2.4f, 2.2f, 2.0f};
	stage.View.Lighting.Direction = core::Vector3{-0.85f, -0.5f, 0.0f}.Unit();
	stage.Use(Preset("Ray Traced Performance"));
	stage.Settle(90);
	const core::Vector3 place{-2.0f, 0.0f, -8.0f};
	const float before = stage.Near(stage.Capture("image-export"), place).r;
	scene::TerrainEdit wall{
		.Kind = scene::TerrainEditKind::Add,
		.Shape = scene::TerrainBrushShape::Box,
		.Centre = {3.0, 2.0, -8.0},
		.Extent = {1.0f, 4.0f, 3.0f}
	};
	// Frames until the light there is on the other side of half.
	const auto until = [&](bool dark) {
		stage.Edit(wall);
		for (int frame = 1; frame < 200; ++frame) {
			stage.Follow();
			std::this_thread::sleep_for(std::chrono::milliseconds(4));
			if ((stage.Near(stage.Capture("image-export"), place).r < 0.5f * before) == dark) return frame;
		}
		return 200;
	};
	const int built = until(true);
	stage.Capture("image-export").Save("wall-built");
	wall.Kind = scene::TerrainEditKind::Subtract;
	const int dug = until(false);
	std::printf("shaded after %d frames, lit again after %d\n", built, dug);
	CHECK(built < 40);
	CHECK(dug < 40);
}

// What the ground costs rays on an island of 120 km with mountains of 2.4 km, printed
// for a person to read, with a picture of each. Hidden, because times say nothing on a
// busy machine: run it alone, one section at a time.
// A world that closes and a preset that is switched off leave tasks halfway through a
// piece of ground. No frame waits for them, and nothing of the rays is left.
TEST_CASE("rays let go of a world without a wait", "[render][gpu][raytrace][rayground][.]") {
	Workers workers;
	GroundStage stage(320, 200, StoppedHills);
	RendererAccess::Impl &state = *RendererAccess::State(stage.Fixture.Render);
	stage.Use(Preset("Ray Traced Performance"));
	stage.Look({0.0f, 30.0f, 0.0f}, {40.0f, 10.0f, 60.0f}, 1.1f);
	stage.Settle(5);
	const auto sceneOf = [&]() -> RayScene * {
		for (const RayTraceState::World &held : state.Rays->Worlds)
			if (held.Use == RayUse::Light) return held.Scene.get();
		return nullptr;
	};
	REQUIRE(sceneOf() != nullptr);

	const bool closes = GENERATE(true, false);
	// Opens the way after a while, so that a wait shows as a failure and not as a hang.
	std::atomic<bool> late = false, over = false;
	std::thread rescue([&] {
		for (int waits = 0; waits < 2000 && !over; ++waits)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		late = !over;
		Open();
	});
	Stopped = true;
	stage.Look({4000.0f, 30.0f, 0.0f}, {4040.0f, 10.0f, 60.0f}, 1.1f);
	int frames = 0;
	// The rays' ground lets the drawn one go first for a while.
	for (; frames < 2000 && (Caught < 2 || sceneOf()->Ground.Making() == 0); ++frames) {
		stage.Draw();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	const size_t making = sceneOf()->Ground.Making();
	bool kept = false;
	if (closes) {
		// The drawn ground is `ForgetTerrain`'s, and would wait here.
		ForgetRays(state, stage.View.World, stage.View.WorldName);
	} else {
		stage.Use(Preset("Raster Upscaled"));
		for (int frame = 0; frame < 200; ++frame)
			stage.Draw();
		// Somebody may only be trying another preset.
		kept = sceneOf() != nullptr;
		for (int frame = 0; frame < 60; ++frame)
			stage.Draw();
	}
	const bool gone = sceneOf() == nullptr;
	const size_t ending = state.Rays->Ends.Outstanding();
	const bool waited = late;
	over = true;
	rescue.join();
	CHECK(making > 0);
	CHECK(kept == !closes);
	CHECK(gone);
	CHECK(ending > 0);
	CHECK_FALSE(waited);

	for (frames = 0; state.Rays->Ends.Outstanding() > 0 && frames < 2000; ++frames) {
		stage.Draw();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	CHECK(state.Rays->Ends.Outstanding() == 0);
	// And back.
	stage.Use(Preset("Ray Traced Performance"));
	stage.Settle(5);
	REQUIRE(sceneOf() != nullptr);
	for (frames = 0; sceneOf()->Working() && frames < 4000; ++frames) {
		stage.Draw();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	CHECK(sceneOf()->Ground.ShownTriangles() > 1'000);
}

TEST_CASE("what smooth ground costs rays", "[.][raygroundcost][gpu]") {
	Workers workers;
	GroundStage stage(1280, 720);
	auto &recipe = *stage.Store.GetMutable<scene::Terrain>(scene::TerrainInstanceOf(stage.Store));
	recipe.Generator = core::Name("Island");
	recipe.Seed = 7;
	recipe.VerticalExtent = 2400.0f;
	stage.Store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(stage.Store))->Horizon = 120'000.0f;
	stage.AddLayer({.Colour = {0.13f, 0.22f, 0.06f}, .MinimumHeight = 4.0f, .Index = 1});
	stage.AddLayer({.Colour = {0.24f, 0.22f, 0.2f}, .MinimumSlope = 32.0f, .Index = 2});
	stage.AddLayer(
		{.Colour = {0.85f, 0.88f, 0.92f},
		 .MaximumSlope = 45.0f,
		 .MinimumHeight = 1500.0f,
		 .HeightBlend = 200.0f,
		 .Index = 3}
	);
	stage.View.Camera.FarPlane = 180'000.0f;
	stage.View.Camera.FieldOfViewRadians = 1.1f;
	stage.View.Lighting.Direct = {2.4f, 2.2f, 1.9f};
	stage.View.Lighting.Direction = core::Vector3{-0.6f, -0.4f, 0.5f}.Unit();
	stage.View.Lighting.OutdoorAmbient = {0.35f, 0.45f, 0.65f};
	core::FrameGraph::SetEnabled(true);
	RenderPassTimes times(stage.Fixture.Render);
	RendererAccess::Impl &state = *RendererAccess::State(stage.Fixture.Render);

	const auto under = [&](double x, double z) {
		scene::TerrainFooting out;
		REQUIRE(scene::TerrainFootingAt(scene::TerrainSnapshotOf(stage.Store), x, z, out));
		return out.Height;
	};
	std::array<double, 3> at{-15'000.0, 0.0, -5'000.0};
	// Near the eye, as it is kept in a world this wide.
	REQUIRE(world::ShiftWorldOrigin(stage.Store, {-15, 0, -5}));
	const auto look = [&](double high, float down) {
		at[1] = under(at[0], at[2]) + high;
		const core::Vector3 eye = world::LocalPositionOf(stage.Store, {at[0], at[1], at[2]});
		stage.View.CameraFrame = core::CFrame::LookAt(eye, eye + core::Vector3{0.83f, down, 0.56f});
	};
	std::map<std::string, std::vector<double>> spent;
	const auto frame = [&] {
		core::FrameGraph::BeginFrame();
		stage.Follow();
		const auto start = std::chrono::steady_clock::now();
		stage.Draw();
		spent["call"].push_back(
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count()
		);
		core::FrameGraph::EndFrame();
		std::map<std::string, double> zones;
		const std::vector<core::FrameSpan> &spans = core::FrameGraph::Spans();
		for (const core::FrameSpan &span : spans) {
			if (span.Name.find("terrain") == std::string_view::npos && !span.Name.starts_with("ray scene"))
				continue;
			// The rays' chunks and the drawn ones go through the same functions.
			bool rays = false;
			for (uint32_t up = span.Parent; up < spans.size() && !rays; up = spans[up].Parent)
				rays = spans[up].Name == "ray scene ground";
			zones[(rays ? "rays: " : "") + std::string(span.Name)] += span.Milliseconds;
		}
		for (const auto &[zone, took] : zones)
			if (took > 0.02) spent["zone " + zone].push_back(took);
		REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(stage.Fixture.Render.Backend().Device)));
		if (!times.Update()) return;
		double all = 0.0;
		for (const auto &[pass, took] : times.Gpu()) {
			all += took;
			if (took > 0.05) spent["gpu " + std::string(core::Name::FromId(pass).Text())].push_back(took);
		}
		spent["gpu all"].push_back(all);
	};
	const auto print = [&](const std::string &what) {
		const RayScene &scene = RaySceneFor(state, stage.View, RayUse::Light);
		const GeometryScene &trees = scene.Geometry;
		const size_t bytes = trees.Triangles().size() * 48 + trees.Corners().size() * 16 +
							 trees.MeshNodes().size() * 32 + trees.Instances().size() * 80;
		std::printf(
			"%s: rays hold %u triangles (%u shown) in %u chunks to %.0f m, %.1f MiB;",
			what.c_str(),
			scene.Ground.HeldTriangles(),
			scene.Ground.ShownTriangles(),
			scene.Ground.ChunkCount(),
			scene.Ground.Reach(),
			double(bytes) / 1048576.0
		);
		for (auto &[name, values] : spent) {
			std::ranges::sort(values);
			std::printf(" %s %.2f (%.2f),", name.c_str(), values[values.size() / 2], values.back());
		}
		std::printf("\n");
		std::fflush(stdout);
		spent.clear();
	};
	const auto settle = [&] {
		int frames = 0;
		do {
			frame();
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
			REQUIRE(++frames < 20'000);
		} while (!state.Terrain->Counts().Settled || RaySceneFor(state, stage.View, RayUse::Light).Working());
	};
	std::array<double, 3> load{};
	(void)getloadavg(load.data(), int(load.size()));
	std::printf("load %.1f\n", load[0]);

	SECTION("looking") {
		const auto [view, high, down] =
			GENERATE(table<const char *, double, float>({{"eye", 1.8, -0.02f}, {"above", 1500.0, -0.35f}}));
		const char *const name = GENERATE(
			"Raster",
			"Raster Upscaled",
			"Ray Traced Performance",
			"Ray Traced Quality",
			"Path Traced",
			"reference"
		);
		DYNAMIC_SECTION(view << " " << name) {
			look(high, down);
			if (std::string_view(name) == "reference") {
				stage.Follow();
				Settled(stage, 20'000).Save(std::string("island-") + view + "-reference");
				return;
			}
			stage.Use(std::string_view(name) == "Raster" ? Raster() : Preset(name));
			settle();
			spent.clear();
			for (int count = 0; count < 90; ++count)
				frame();
			print(std::string(view) + " " + name);
			stage.Capture("image-export").Save(std::string("island-") + view + "-" + name);
		}
	}
	SECTION("walking and digging") {
		stage.Use(Preset("Ray Traced Quality"));
		look(1.8, -0.02f);
		settle();
		spent.clear();
		for (const auto &[what, metres, high] :
			 {std::tuple{"run, 8 m/s", 8.0 / 60.0, 1.8},
			  std::tuple{"flight, 200 m/s", 200.0 / 60.0, 300.0}}) {
			size_t late = 0;
			// Of every thread of the process, so the making of both sets of chunks is in it.
			const std::clock_t began = std::clock();
			for (int count = 0; count < 240; ++count) {
				at[0] += metres;
				look(high, -0.1f);
				frame();
				late += !state.Terrain->Counts().Settled;
				std::this_thread::sleep_for(std::chrono::milliseconds(8));
			}
			std::printf(
				"drawn ground behind in %zu of 240 frames, %.2f ms of processor a frame. ",
				late,
				double(std::clock() - began) * 1000.0 / CLOCKS_PER_SEC / 240.0
			);
			print(what);
			stage.Capture("image-export")
				.Save(std::string("island-moving-") + std::string(what).substr(0, 3));
		}
		look(12.0, -0.1f);
		settle();
		spent.clear();
		const std::clock_t began = std::clock();
		for (int count = 0; count < 120; ++count) {
			const double x = at[0] + 20.0 + count * 0.2, z = at[2] + 14.0;
			if (count % 3 == 0)
				REQUIRE(
					scene::EditTerrain(
						stage.Store, {.Centre = {x, under(x, z), z}, .Extent = {4, 4, 4}, .Blend = 2.0f}
					)
				);
			frame();
			std::this_thread::sleep_for(std::chrono::milliseconds(8));
		}
		std::printf(
			"%.2f ms of processor a frame. ", double(std::clock() - began) * 1000.0 / CLOCKS_PER_SEC / 120.0
		);
		print("stroke");
		settle();
		REQUIRE(
			scene::EditTerrain(
				stage.Store,
				{.Kind = scene::TerrainEditKind::Subtract,
				 .Centre = {at[0] + 30, under(at[0] + 30, at[2] + 20), at[2] + 20},
				 .Extent = {6, 6, 6}}
			)
		);
		int drawn = 0, traced = 0;
		for (int count = 1; count < 400 && (drawn == 0 || traced == 0); ++count) {
			frame();
			std::this_thread::sleep_for(std::chrono::milliseconds(8));
			if (drawn == 0 && state.Terrain->Counts().Settled) drawn = count;
			if (traced == 0 && drawn != 0 && !RaySceneFor(state, stage.View, RayUse::Light).Ground.Working())
				traced = count;
		}
		std::printf("one dab: drawn after %d frames, traced after %d\n", drawn, traced);

		// Switched off: what is left once the scene has been let go.
		stage.Use(Preset("Raster Upscaled"));
		for (int count = 0; count < 300; ++count)
			frame();
		spent.clear();
		for (int count = 0; count < 60; ++count) {
			at[0] += 8.0 / 60.0;
			look(1.8, -0.1f);
			frame();
		}
		size_t zones = 0;
		for (const auto &[name, values] : spent)
			zones += name.starts_with("zone ray") ? values.size() : 0;
		constexpr int CALLS = 100'000;
		const auto start = std::chrono::steady_clock::now();
		for (int call = 0; call < CALLS; ++call)
			RestRays(state);
		std::printf(
			"off: %zu scenes, %zu tasks, %zu spans of rays in 60 frames, %.0f ns a frame\n",
			state.Rays->Worlds.size(),
			state.Rays->Ends.Outstanding(),
			zones,
			std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / CALLS
		);
	}
}
