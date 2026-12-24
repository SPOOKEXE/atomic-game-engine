// What smooth ground costs, printed for a person to read. Hidden, because times say
// nothing on a busy machine: run it alone with `[terraincost]`.

#include "../PassCosts.hpp"
#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/assets/Texture.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/terrain/TerrainView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.terraincost");

namespace {
	struct GroundTimes {
		std::vector<double> Values;
		double Middle() const {
			std::vector<double> sorted = Values;
			std::ranges::sort(sorted);
			return sorted.empty() ? 0.0 : sorted[sorted.size() / 2];
		}
		double Worst() const {
			return Values.empty() ? 0.0 : *std::ranges::max_element(Values);
		}
	};

	struct GroundCost {
		test::FixtureDevice Device;
		ecs::Store Store{"terrain-cost"};
		std::optional<TerrainView> Ground;
		SceneTarget Target;
		OverlayImage Overlay;
		View Eye;
		std::optional<RenderPassTimes> Times;
		// Milliseconds of one frame: the call, the ground's pass and the sun maps on
		// the device, and every pass together.
		GroundTimes Call, Terrain, Shadow, All;

		explicit GroundCost(uint32_t width = 1920, uint32_t height = 1080) : Target{width, height} {
			Device.Initialise();
			graph::RenderGraph graph;
			core::Name offender;
			const core::Name pipeline("terrain-cost");
			REQUIRE(
				graph::Build(graph::DefaultPbrDocument(), graph, offender) ==
				graph::PipelineDocumentStatus::Ok
			);
			REQUIRE(Device.Render.SetPipeline(pipeline, graph));
			scene::RegisterSceneClasses();
			scene::InstallServices(Store);
			Times.emplace(Device.Render);
			core::FrameGraph::SetEnabled(std::getenv("TERRAIN_PROFILE") != nullptr);
			Eye.World = 83;
			Eye.WorldName = core::Name("terrain-cost-world");
			Eye.Pipeline = pipeline;
			Eye.Target = &Target;
			Eye.OverrideLighting = true;
			Eye.Lighting.Direct = {1.6f, 1.5f, 1.3f};
			Eye.Lighting.Direction = core::Vector3{-0.5f, -0.6f, -0.4f}.Unit();
			Eye.Lighting.Ambient = {0.2f, 0.22f, 0.26f};
			Eye.Camera.NearPlane = 0.5f;
		}

		const TerrainCounts &Counts() {
			return RendererAccess::State(Device.Render)->Terrain->Counts();
		}

		void Frame(bool measured) {
			core::FrameGraph::BeginFrame();
			CollectTerrain(Store, Ground);
			Eye.Terrain = Ground ? &*Ground : nullptr;
			const auto start = std::chrono::steady_clock::now();
			REQUIRE(Device.Render.Render({&Eye, 1}, Overlay, nullptr, false).Submitted);
			const double took =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
			core::FrameGraph::EndFrame();
			REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(Device.Render.Backend().Device)));
			const bool timed = Times->Update();
			if (!measured) return;
			Call.Values.push_back(took);
			if (!timed) return;
			Terrain.Values.push_back(Times->Gpu(core::Name("terrain")));
			Shadow.Values.push_back(Times->Gpu(core::Name("shadow")));
			double all = 0.0;
			for (const auto &[pass, spent] : Times->Gpu())
				all += spent;
			All.Values.push_back(all);
		}

		// Milliseconds until the ground asked for is shown.
		double Settle(bool measured) {
			const auto start = std::chrono::steady_clock::now();
			size_t frames = 0;
			do {
				Frame(measured);
				SDL_Delay(1);
				REQUIRE(++frames < 60'000);
			} while (!Counts().Settled);
			return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
				.count();
		}

		void Look(const std::array<double, 3> &at, float turn) {
			const core::Vector3 eye{float(at[0]), float(at[1]), float(at[2])};
			Eye.CameraFrame =
				core::CFrame::LookAt(eye, eye + core::Vector3{std::cos(turn), -0.12f, std::sin(turn)});
		}

		// The ground's height under a place.
		double Under(double x, double z) {
			scene::TerrainFooting out;
			return scene::TerrainFootingAt(scene::TerrainSnapshotOf(Store), x, z, out) ? out.Height : 0.0;
		}

		void Print(const char *what) {
			const TerrainCounts &counts = Counts();
			std::printf(
				"%-22s %5u chunks %9u triangles %4llu MiB, call %.2f worst %.2f, gpu: terrain %.3f worst "
				"%.3f, "
				"shadow %.3f worst %.3f, all %.2f worst %.2f\n",
				what,
				counts.Chunks,
				counts.Triangles,
				static_cast<unsigned long long>(counts.Bytes >> 20),
				Call.Middle(),
				Call.Worst(),
				Terrain.Middle(),
				Terrain.Worst(),
				Shadow.Middle(),
				Shadow.Worst(),
				All.Middle(),
				All.Worst()
			);
			std::fflush(stdout);
			Call = Terrain = Shadow = All = {};
			// With `TERRAIN_PROFILE` a folder, where the processor's time went.
			if (const char *folder = std::getenv("TERRAIN_PROFILE")) {
				core::FrameGraph::WriteSnapshot(
					std::filesystem::path(folder) / (std::string(what).substr(0, 5) + ".txt")
				);
				core::FrameGraph::ResetHistory();
			}
		}
	};
}

TEST_CASE("what smooth ground costs to look at, walk on and dig", "[.][render][terraincost][gpu]") {
	// With workers, as a game has. Without them the frame meshes the ground itself.
	struct Workers {
		Workers() {
			parallel::Jobs::Start();
		}
		~Workers() {
			parallel::Jobs::Stop();
		}
	} workers;
	std::array<double, 3> load{};
	(void)getloadavg(load.data(), int(load.size()));
	std::printf("load average %.0f\n", load[0]);
	for (const float horizon : {4096.0f, 120'000.0f}) {
		GroundCost ground;
		{
			auto &recipe = *ground.Store.GetMutable<scene::Terrain>(scene::TerrainInstanceOf(ground.Store));
			recipe.Generator = core::Name("Island");
			recipe.Seed = 7;
			recipe.VerticalExtent = 2400.0f;
			recipe.Enabled = true;
			auto &smooth =
				*ground.Store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(ground.Store));
			smooth.Smooth = true;
			smooth.Horizon = horizon;
		}
		ground.Eye.Camera.FarPlane = horizon * 1.5f;
		std::printf("horizon %.0f m\n", double(horizon));
		std::array<double, 3> at{-15'000.0, 0.0, -5'000.0};
		at[1] = ground.Under(at[0], at[2]) + 1.8;
		ground.Look(at, 0.6f);
		const double first = ground.Settle(true);
		std::printf("shown whole after %.0f ms\n", first);
		ground.Print("loading");
		for (int frame = 0; frame < 120; ++frame)
			ground.Frame(true);
		ground.Print("still, on the ground");

		// A run and a flight. The ground must stay finest where the eye is.
		for (const auto &[what, metres, high] :
			 {std::tuple{"run, 8 m/s", 8.0 / 60.0, 1.8},
			  std::tuple{"flight, 200 m/s", 200.0 / 60.0, 300.0}}) {
			for (int frame = 0; frame < 240; ++frame) {
				at[0] += metres;
				at[1] = ground.Under(at[0], at[2]) + high;
				ground.Look(at, 0.6f);
				ground.Frame(true);
			}
			ground.Print(what);
		}

		// A steady stroke, a dab each third frame, and one single dab.
		at[1] = ground.Under(at[0], at[2]) + 12.0;
		ground.Look(at, 0.6f);
		ground.Settle(false);
		GroundTimes dabs;
		for (int frame = 0; frame < 120; ++frame) {
			if (frame % 3 == 0) {
				const double x = at[0] + 20.0 + frame * 0.2, z = at[2] + 14.0;
				const auto start = std::chrono::steady_clock::now();
				REQUIRE(
					scene::EditTerrain(
						ground.Store,
						{.Kind = scene::TerrainEditKind::Add,
						 .Centre = {x, ground.Under(x, z), z},
						 .Extent = {4, 4, 4},
						 .Blend = 2.0f}
					)
				);
				dabs.Values.push_back(
					std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
						.count()
				);
			}
			ground.Frame(true);
		}
		std::printf("a dab of 4 m: %.2f ms, worst %.2f\n", dabs.Middle(), dabs.Worst());
		ground.Print("stroke");
		ground.Settle(false);
		REQUIRE(
			scene::EditTerrain(
				ground.Store,
				{.Kind = scene::TerrainEditKind::Subtract,
				 .Centre = {at[0] + 30.0, ground.Under(at[0] + 30.0, at[2] + 20.0), at[2] + 20.0},
				 .Extent = {6, 6, 6}}
			)
		);
		std::printf("one dab is shown after %.1f ms\n", ground.Settle(false));
		CHECK(ground.Counts().Triangles > 0);
	}
}

// Each pass of the usual frame on an island of smooth ground, from its shore and from the air.
TEST_CASE("what each pass of an island costs", "[.][render][passcost][gpu]") {
	struct Workers {
		Workers() {
			parallel::Jobs::Start(4);
		}
		~Workers() {
			parallel::Jobs::Stop();
		}
	} workers;
	GroundCost ground(2560, 1440);
	auto &recipe = *ground.Store.GetMutable<scene::Terrain>(scene::TerrainInstanceOf(ground.Store));
	recipe.Generator = core::Name("Island");
	recipe.Seed = 7;
	recipe.VerticalExtent = 2400.0f;
	recipe.Enabled = true;
	auto &smooth = *ground.Store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(ground.Store));
	smooth.Smooth = true;
	smooth.Horizon = 120'000.0f;
	ground.Eye.Camera.NearPlane = 0.1f;
	ground.Eye.Camera.FarPlane = 160'000.0f;
	test::PassCosts costs(ground.Device.Render);
	for (const auto &[name, up] : {std::pair{"island-shore", 1.8}, {"island-above", 200.0}}) {
		ground.Look({3600.0, ground.Under(3600.0, -17600.0) + up, -17600.0}, 0.785f);
		ground.Settle(false);
		for (int frame = 0; frame < 260; ++frame) {
			ground.Frame(false);
			costs.Take(frame >= 60);
		}
		CHECK(costs.Frames() > 0);
		costs.Print(name);
	}
}

TEST_CASE("what the maps of its layers cost a view of smooth ground", "[.][render][terrainmapcost][gpu]") {
	struct Workers {
		Workers() {
			parallel::Jobs::Start();
		}
		~Workers() {
			parallel::Jobs::Stop();
		}
	} workers;
	std::array<double, 3> load{};
	(void)getloadavg(load.data(), int(load.size()));
	std::printf("load average %.0f\n", load[0]);
	for (const bool mapped : {false, true}) {
		GroundCost ground;
		const ecs::Entity terrain = scene::TerrainInstanceOf(ground.Store);
		auto &recipe = *ground.Store.GetMutable<scene::Terrain>(terrain);
		recipe.Generator = core::Name("Island");
		recipe.Seed = 7;
		recipe.VerticalExtent = 2400.0f;
		recipe.Enabled = true;
		auto &smooth = *ground.Store.GetMutable<scene::SmoothTerrain>(terrain);
		smooth.Smooth = true;
		smooth.Horizon = 120'000.0f;
		ground.Eye.Camera.FarPlane = 160'000.0f;
		// Any picture costs the same to read.
		const auto upload = [&](const std::string &name, assets::TextureFormat format) {
			assets::TextureData image;
			image.Width = image.Height = 1024;
			image.Format = format;
			uint32_t mixed = 1;
			for (size_t at = 0; at < size_t(1024) * 1024 * 4; ++at) {
				mixed = mixed * 1664525u + 1013904223u;
				image.Pixels.push_back(std::byte(96 + (mixed >> 26)));
			}
			REQUIRE(ground.Device.Render.AddTexture(core::Name(name), image));
			return core::Name(name);
		};
		const auto layer = [&](const char *name, scene::TerrainLayer settings) {
			const std::string material = std::string("terrain_cost.") + name;
			if (mapped) {
				scene::RecordMaterial(
					ground.Store,
					core::Name(material),
					{.Colour = upload(material + ".colour", assets::TextureFormat::RGBA8),
					 .Normal = upload(material + ".normal", assets::TextureFormat::RGBA8_LINEAR),
					 .Roughness = upload(material + ".rough", assets::TextureFormat::RGBA8_LINEAR)}
				);
				settings.Material = core::Name(material);
			}
			const ecs::Entity made =
				ground.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainLayer")), name);
			REQUIRE(ground.Store.SetParent(made, terrain));
			ground.Store.Set(made, settings);
		};
		layer("Grass", {.TileSize = 2.0f, .Index = 0});
		layer("Wood", {.TileSize = 3.0f, .MinimumSlope = 24.0f, .SlopeBlend = 8.0f, .Index = 1});
		layer("Sand", {.TileSize = 15.0f, .MaximumHeight = 3.0f, .HeightBlend = 2.0f, .Index = 2});
		layer("Rock", {.TileSize = 30.0f, .MinimumSlope = 36.0f, .SlopeBlend = 8.0f, .Index = 3});
		layer("Snow", {.TileSize = 2.0f, .MinimumHeight = 1500.0f, .HeightBlend = 120.0f, .Index = 4});
		for (const double up : {1.8, 200.0, 2000.0}) {
			const core::Vector3 at{3600.0f, float(ground.Under(3600.0, -17600.0) + up), -17600.0f};
			const float down = up < 10.0 ? 0.0f : 0.4f;
			ground.Eye.CameraFrame =
				core::CFrame::LookAt(at, at + core::Vector3{std::sqrt(0.5f), -down, std::sqrt(0.5f)});
			ground.Settle(false);
			for (int frame = 0; frame < 60; ++frame)
				ground.Frame(true);
			ground.Print(
				(std::string(mapped ? "maps, " : "colours, ") + std::to_string(int(up)) + " m").c_str()
			);
		}
	}
}
