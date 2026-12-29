// Smooth ground as rays meet it: it shades, bounces and shows in mirrors as the
// ground that is drawn does.

#include "../StageFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "Truth.hpp"
#include "raytrace/RayScene.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/terrain/TerrainView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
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

	float Plain(uint64_t, double, double) {
		return 0.0f;
	}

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
			// Near enough that the ground has soon arrived.
			smooth.Horizon = 300.0f;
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

	// What light is traced in. Null before the first traced frame.
	RayScene *LightScene(RendererAccess::Impl &state) {
		for (const RayTraceState::World &held : state.Rays->Worlds)
			if (held.Use == RayUse::Light) return held.Scene.get();
		return nullptr;
	}

	// The picture of the ground at its finest.
	HdrImage Settled(Stage &stage) {
		return TracedTruth(stage, 256, 6);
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

// A mirror shows what rays find, and the same view past where it hung is drawn. The ground is
// black, so all there is to see is a lamp's highlight on it, from high enough that ground
// seen flat on does not hide how strongly it reflects.
TEST_CASE("ground in a mirror shines as strongly as drawn ground", "[render][gpu][raytrace][rayground][.]") {
	GroundStage stage(96, 60, Plain);
	stage.Lights.push_back(
		{.Position = {0.0f, 12.0f, 16.0f}, .Range = 60.0f, .Colour = {300.0f, 300.0f, 300.0f}}
	);
	const core::Name floor("ray_ground.floor"), distant("ray_ground.distant");
	const scene::TerrainLayer black{.Colour = {0.0f, 0.0f, 0.0f}, .Roughness = 0.4f};
	scene::TerrainLayer over = black;
	over.Material = distant;
	over.From = 2.0f;
	// A closed wood and not one in patches, whose crowns are too small to show.
	over.CrownSize = 0.05f;
	over.Index = 5;
	stage.AddLayer(over);

	struct Round {
		const char *Name;
		// The factor of the ground's material, or no material, and that of a layer over it
		// which shows from two metres on, or no such layer.
		std::optional<float> Floor, Distant;
	};
	const std::array rounds{
		Round{"no material", {}, {}},
		Round{"the usual material", 1.0f, {}},
		Round{"half as strong", 0.5f, {}},
		Round{"half as strong from afar", 1.0f, 0.5f},
		Round{"no reflection", 0.0f, {}},
	};
	const auto lay = [&](const Round &round) {
		const auto record = [&](const core::Name &material, float factor) {
			scene::MaterialMaps maps;
			maps.SpecularFactor = factor;
			scene::RecordMaterial(stage.Store, material, maps);
		};
		record(floor, round.Floor.value_or(1.0f));
		record(distant, round.Distant.value_or(1.0f));
		stage.Store.Each<const scene::TerrainLayer>([&](ecs::Entity entity, const scene::TerrainLayer &held) {
			auto &layer = *stage.Store.GetMutable<scene::TerrainLayer>(entity);
			if (held.Index == over.Index) {
				layer.Grows = round.Distant.has_value();
				return;
			}
			layer = black;
			if (round.Floor) layer.Material = floor;
		});
	};
	const auto shine = [&](const std::string &name) {
		const HdrImage image = stage.Capture("image-export");
		image.Save(name);
		return MeanOver(image, {0.3f, 0.3f}, {0.7f, 0.7f}).g;
	};

	std::array<float, rounds.size()> drawn{};
	stage.Use(Raster());
	stage.Look({0.0f, 12.0f, -8.0f}, {0.0f, 0.0f, 4.0f}, 0.7f);
	for (size_t index = 0; index < rounds.size(); ++index) {
		lay(rounds[index]);
		stage.Settle(4);
		drawn[index] = shine(std::string("shine-drawn-") + rounds[index].Name);
	}
	CHECK(drawn[0] > 0.05f);
	for (const size_t half : {2, 3})
		CHECK(drawn[half] == Catch::Approx(0.5f * drawn[0]).epsilon(0.05));

	scene::DrawInstance &mirror =
		stage.Add({0.0f, 4.0f, 0.0f}, glm::quat(1, 0, 0, 0), {16.0f, 8.0f}, {1.0f, 1.0f, 1.0f});
	mirror.RoughnessMap = core::Name("stage.black");
	mirror.MetalnessMap = core::Name("stage.white");
	mirror.SpecularFactor = 1.0f;
	stage.Use(Preset("Ray Traced Performance"));
	stage.Look({0.0f, 12.0f, 8.0f}, {0.0f, 0.0f, -4.0f}, 0.7f);
	// Only the factors change from one round to the next, which has to reach the rays too.
	for (size_t index = 0; index < rounds.size(); ++index) {
		lay(rounds[index]);
		// Rays keep the light of earlier frames for a while, and at first they have none.
		stage.Settle(index == 0 ? 120 : 12);
		const std::string name = std::string("shine-mirrored-") + rounds[index].Name;
		float mirrored = shine(name), before = -1.0f;
		for (int tries = 0; tries < 20 && std::abs(mirrored - before) > 0.005f * drawn[0]; ++tries) {
			before = mirrored;
			for (int frame = 0; frame < 12; ++frame)
				stage.Draw();
			mirrored = shine(name);
		}
		std::printf("%s: %.4f drawn, %.4f in the mirror\n", rounds[index].Name, drawn[index], mirrored);
		INFO(rounds[index].Name);
		CHECK(mirrored == Catch::Approx(drawn[index]).epsilon(0.15).margin(0.005));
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
	GroundStage stage(240, 150, Hills);
	stage.Store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(stage.Store))->Horizon = 1000.0f;
	// A ray starts a pixel's size above the ground, which hides the fault in a wider lens.
	stage.Look({0.0f, 150.0f, 0.0f}, {0.0f, -40.0f, -500.0f}, 0.1f);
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
	const std::array presets{"Ray Traced Performance", "Path Traced"};
	std::array<std::vector<glm::vec3>, 2> seen;
	for (const float horizon : {2000.0f, 512.0f, 256.0f}) {
		stage.Store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(stage.Store))->Horizon =
			horizon;
		for (size_t index = 0; index < presets.size(); ++index) {
			stage.Use(Preset(presets[index]));
			stage.Settle(100);
			const HdrImage image = stage.Capture("image-export");
			image.Save("horizon-" + std::to_string(int(horizon)) + "-" + presets[index]);
			const glm::vec3 light = MeanOver(image, {0.4f, 0.1f}, {0.6f, 0.25f});
			seen[index].push_back(light);
			std::printf("%s to %.0f m: %.4f %.4f %.4f\n", presets[index], horizon, light.r, light.g, light.b);
		}
	}
	for (size_t index = 0; index < presets.size(); ++index) {
		INFO(presets[index]);
		CHECK(seen[index][0].r > 0.05f);
		for (const glm::vec3 &light : seen[index])
			CHECK(std::abs(light.r - seen[index][0].r) < 0.08f * seen[index][0].r);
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
	// The first sets of the rays' ground go from coarse to fine, and an edit waits for the
	// one being made. This is about ground that is all there: no set follows for longer
	// than the ground rests between two of them.
	const RayScene *const rays = LightScene(*RendererAccess::State(stage.Fixture.Render));
	REQUIRE(rays != nullptr);
	for (int frames = 0, rested = 0; rested < 60; ++frames) {
		REQUIRE(frames < 6000);
		stage.Draw();
		rested = rays->Ground.Working() ? 0 : rested + 1;
	}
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

// A world that closes and a preset that is switched off leave tasks halfway through a
// piece of ground. No frame waits for them, and nothing of the rays is left.
TEST_CASE("rays let go of a world without a wait", "[render][gpu][raytrace][rayground][.]") {
	Workers workers;
	GroundStage stage(320, 200, StoppedHills);
	RendererAccess::Impl &state = *RendererAccess::State(stage.Fixture.Render);
	stage.Use(Preset("Ray Traced Performance"));
	stage.Look({0.0f, 30.0f, 0.0f}, {40.0f, 10.0f, 60.0f}, 1.1f);
	stage.Settle(5);
	const auto sceneOf = [&] {
		return LightScene(state);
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
