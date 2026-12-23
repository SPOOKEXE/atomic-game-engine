// What impostors cost and save, printed for a person to read. Hidden, because times
// say nothing on a busy machine: run it alone with `[impostorcost]`.

#include "../RenderFixture.hpp"
#include "../foliage/FoliageShapes.hpp"
#include "../raytrace/WideLand.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "foliage/FoliageDevice.hpp"
#include "impostor/PartImpostors.hpp"
#include "nodes/SunCasters.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.impostorcost");

namespace {
	double MiddleOf(std::vector<double> values) {
		if (values.empty()) return 0.0;
		std::ranges::sort(values);
		return values[values.size() / 2];
	}

	double WorstOf(const std::vector<double> &values) {
		return values.empty() ? 0.0 : *std::ranges::max_element(values);
	}

	constexpr std::array<const char *, 6> PASSES{
		"shadow", "gbuffer", "foliage", "impostors", "shadow.far", "shadow.middle"
	};

	// What some frames took, in milliseconds.
	struct CostSamples {
		std::array<std::vector<double>, PASSES.size()> Gpu, Cpu;
		// From the call until the device was done with it.
		std::vector<double> Whole;
		// Every timed pass of the frame, on the device.
		std::vector<double> Device;
		FrameResult Last;
		// Triangles of plants, which `Last` does not know.
		uint64_t Plants = 0;

		void Print(const char *what) const {
			std::printf(
				"%-28s %9llu triangles %4u draws, frame %.2f worst %.2f, passes gpu %.3f worst %.3f",
				what,
				static_cast<unsigned long long>(Last.Triangles + Plants),
				unsigned(Last.DrawCalls),
				MiddleOf(Whole),
				WorstOf(Whole),
				MiddleOf(Device),
				WorstOf(Device)
			);
			for (size_t pass = 0; pass < PASSES.size(); ++pass)
				std::printf(
					", %s cpu %.3f gpu %.3f worst %.3f",
					PASSES[pass],
					MiddleOf(Cpu[pass]),
					MiddleOf(Gpu[pass]),
					WorstOf(Gpu[pass])
				);
			std::printf("\n");
		}

		// Everything a far plant or part is drawn by for the camera.
		double Camera() const {
			return MiddleOf(Gpu[1]) + MiddleOf(Gpu[2]) + MiddleOf(Gpu[3]);
		}
	};

	struct CostStage {
		// As a client has, which a test process has not. Few, for a machine in use.
		struct Workers {
			Workers() {
				parallel::Jobs::Start(4);
			}
			~Workers() {
				parallel::Jobs::Stop();
			}
		} Pool;
		test::FixtureDevice Device;
		SceneTarget Target{1920, 1080};
		OverlayImage Overlay;
		View Eye;
		core::Name Pipeline{"impostor-cost"};
		std::optional<RenderPassTimes> Times;

		CostStage() {
			Device.Initialise();
			graph::RenderGraph graph;
			core::Name offender;
			REQUIRE(
				graph::Build(graph::DefaultPbrDocument(), graph, offender) ==
				graph::PipelineDocumentStatus::Ok
			);
			REQUIRE(Device.Render.SetPipeline(Pipeline, graph));
			scene::RegisterSceneClasses();
			Times.emplace(Device.Render);
			Eye.World = 57;
			Eye.WorldName = core::Name("impostor-cost-world");
			Eye.Pipeline = Pipeline;
			Eye.Target = &Target;
			Eye.Camera.FarPlane = 12000.0f;
			Eye.OverrideLighting = true;
			Eye.Lighting.Direct = {1.9f, 1.75f, 1.4f};
			Eye.Lighting.Direction = core::Vector3{-0.62f, -0.55f, -0.35f}.Unit();
			Eye.Lighting.Ambient = Eye.Lighting.OutdoorAmbient = {0.2f, 0.24f, 0.3f};
			std::array<double, 3> load{};
			(void)getloadavg(load.data(), int(load.size()));
			std::printf("load average %.0f\n", load[0]);
		}

		const ImpostorLibrary &Library() {
			return *RendererAccess::State(Device.Render)->Impostors;
		}

		void Frame(CostSamples *into) {
			const auto start = std::chrono::steady_clock::now();
			const FrameResult result = Device.Render.Render({&Eye, 1}, Overlay, nullptr, false);
			REQUIRE(result.Submitted);
			REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(Device.Render.Backend().Device)));
			const double took =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
			const bool timed = Times->Update();
			if (into == nullptr) return;
			into->Last = result;
			into->Whole.push_back(took);
			for (size_t pass = 0; timed && pass < PASSES.size(); ++pass) {
				into->Gpu[pass].push_back(Times->Gpu(core::Name(PASSES[pass])));
				into->Cpu[pass].push_back(Times->Cpu(core::Name(PASSES[pass])));
			}
			if (!timed) return;
			double all = 0.0;
			for (const auto &[pass, spent] : Times->Gpu())
				all += spent;
			into->Device.push_back(all);
		}

		// Until every atlas in view has been answered.
		void Settle() {
			for (int frame = 0; frame < 1500; ++frame) {
				Frame(nullptr);
				if (frame > 8 && Library().WorkSignature() == 0) break;
				SDL_Delay(1);
			}
		}

		// The same view without impostors and with them, by turns, because the
		// device's clock moves with its load and two runs apart are two clocks.
		template <class Choose> std::array<CostSamples, 2> Compare(const Choose &choose, int rounds = 6) {
			std::array<CostSamples, 2> out;
			choose(true);
			Settle();
			for (int round = 0; round < rounds; ++round)
				for (const bool impostors : {false, true}) {
					choose(impostors);
					for (int frame = 0; frame < 4; ++frame)
						Frame(nullptr);
					for (int frame = 0; frame < 30; ++frame)
						Frame(&out[impostors]);
					if (!Eye.Foliage.empty()) out[impostors].Plants = PlantTriangles();
				}
			return out;
		}

		// Triangles of the plants the camera's last frame drew, which only the device
		// knows.
		uint64_t PlantTriangles() {
			auto *const device = static_cast<SDL_GPUDevice *>(Device.Render.Backend().Device);
			const auto [buffer, draws] =
				RendererAccess::State(Device.Render)->Foliage->DrawsOf(FoliageEye::Camera);
			const auto bytes = uint32_t(draws * sizeof(SDL_GPUIndexedIndirectDrawCommand));
			if (bytes == 0) return 0;
			const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, bytes, 0};
			SDL_GPUTransferBuffer *const back = SDL_CreateGPUTransferBuffer(device, &info);
			REQUIRE(back != nullptr);
			SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(device);
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			const SDL_GPUBufferRegion from{buffer, 0, bytes};
			const SDL_GPUTransferBufferLocation to{back, 0};
			SDL_DownloadFromGPUBuffer(copy, &from, &to);
			SDL_EndGPUCopyPass(copy);
			REQUIRE(SDL_SubmitGPUCommandBuffer(command));
			REQUIRE(SDL_WaitForGPUIdle(device));
			const auto *const rows = static_cast<const SDL_GPUIndexedIndirectDrawCommand *>(
				SDL_MapGPUTransferBuffer(device, back, false)
			);
			REQUIRE(rows != nullptr);
			uint64_t triangles = 0;
			for (uint32_t draw = 0; draw < draws; ++draw)
				triangles += uint64_t(rows[draw].num_indices / 3) * rows[draw].num_instances;
			SDL_UnmapGPUTransferBuffer(device, back);
			SDL_ReleaseGPUTransferBuffer(device, back);
			return triangles;
		}

		uint64_t AtlasMebibytes() {
			return Library().Bytes() >> 20;
		}
	};

	scene::DrawInstance CostGround() {
		scene::DrawInstance ground;
		ground.Source = 1;
		ground.Frame.Position = {0.0f, -0.5f, 0.0f};
		ground.HalfExtent = {4000.0f, 0.5f, 4000.0f};
		ground.Tint = {0.07f, 0.13f, 0.03f};
		return ground;
	}

	// One species in a field of its own.
	struct CostWood {
		ecs::Store Store;
		ecs::Entity Field, Species;
		std::vector<FoliageFieldView> Fields;

		explicit CostWood(const char *name) : Store(name) {
			Field = Store.CreateInstance(scene::FoliageFieldClass(), "Field");
			Store.Set(Field, scene::Transform{});
			Species = Store.CreateInstance(scene::FoliageSpeciesClass(), "Oak");
			Store.SetParent(Species, Field);
			Look().AlphaCutoff = 0.0f;
		}
		scene::FoliageSpecies &Look() {
			return *Store.GetMutable<scene::FoliageSpecies>(Species);
		}
		// A hundred thousand trees of three levels on two and a half kilometres.
		void Grow(Renderer &renderer) {
			size_t level = 0;
			for (const int keep : {1, 3, 10}) {
				const core::Name mesh("impostor-cost.oak" + std::to_string(level));
				const test::FoliageShape shape = test::FoliageTreeShape(48, keep);
				std::printf("tree level %zu: %zu triangles\n", level, shape.Mesh.Indices.size() / 3);
				REQUIRE(renderer.AddMesh(mesh, shape.Mesh));
				Look().Meshes[level++] = mesh;
			}
			test::FoliageChance chance{5};
			std::vector<scene::FoliageInstance> plants;
			for (int at = 0; at < 100'000; ++at) {
				core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
				frame.Position = {chance(-1250.0f, 1250.0f), 0.0f, chance(-1250.0f, 1250.0f)};
				plants.push_back(scene::MakeFoliageInstance(frame, chance(1.0f, 1.9f)));
			}
			REQUIRE(scene::AddFoliage(Store, Field, core::Name("Oak"), plants));
		}
		void Show(View &view, float impostorDistance) {
			Look().ImpostorDistance = impostorDistance;
			CollectFoliage(Store, Fields);
			view.Foliage = Fields;
		}
	};

	// A ball of so many triangles, or a few less.
	test::FoliageShape CostBall(int triangles) {
		const int rings = std::max(int(std::sqrt(float(triangles) / 4.0f)), 2);
		const int sides = std::max(triangles / (2 * rings), 3);
		test::FoliageShape ball;
		const auto at = [&](int side, int ring) {
			const float turn = float(side) * 2.0f * std::numbers::pi_v<float> / float(sides);
			// Not quite to the poles, so every piece has four corners.
			const float up = (0.02f + 0.96f * float(ring) / float(rings)) * std::numbers::pi_v<float>;
			return core::Vector3{
				std::sin(up) * std::cos(turn), -std::cos(up), -std::sin(up) * std::sin(turn)
			};
		};
		for (int ring = 0; ring < rings; ++ring)
			for (int side = 0; side < sides; ++side)
				ball.Quad(
					{at(side, ring), at(side + 1, ring), at(side + 1, ring + 1), at(side, ring + 1)},
					{0.3f + 0.4f * float(side % 2), 0.6f, 0.2f}
				);
		ball.Finish();
		return ball;
	}
}

TEST_CASE("what a far wood and a far town cost", "[.][render][impostorcost][gpu]") {
	CostStage stage;
	stage.Eye.CameraFrame = core::CFrame::LookAt({0.0f, 120.0f, 1300.0f}, {0.0f, 0.0f, 0.0f});
	const scene::DrawInstance ground = CostGround();

	// A wood of one kind of tree.
	{
		CostWood wood("impostor-cost");
		wood.Grow(stage.Device.Render);
		stage.Eye.Instances = {&ground, 1};
		const auto cost =
			stage.Compare([&](bool impostors) { wood.Show(stage.Eye, impostors ? 0.0f : -1.0f); });
		cost[0].Print("100000 trees, meshes");
		cost[1].Print("100000 trees, impostors");
		std::printf("%llu MiB of atlases\n", static_cast<unsigned long long>(stage.AtlasMebibytes()));
		CHECK(cost[1].Plants < cost[0].Plants);
		stage.Eye.Foliage = {};
	}

	// Ten thousand parts of twenty meshes, as a town far off is.
	{
		std::vector<scene::DrawInstance> rows{ground};
		test::FoliageChance chance{11};
		for (int mesh = 0; mesh < 20; ++mesh)
			REQUIRE(stage.Device.Render.AddMesh(
				core::Name("impostor-cost.part" + std::to_string(mesh)),
				(mesh % 2 == 0 ? test::FoliageRingShape() : test::FoliageCrateShape()).Mesh
			));
		for (int at = 0; at < 10'000; ++at) {
			scene::DrawInstance &row = rows.emplace_back();
			row.Source = rows.size();
			row.Mesh = core::Name("impostor-cost.part" + std::to_string(at % 20));
			row.Frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
			row.Frame.Position = {chance(-1250.0f, 1250.0f), 6.0f, chance(-1250.0f, 1000.0f)};
			row.HalfExtent = {6.0f, 6.0f, 6.0f};
			row.LodStrategyMode = scene::LodStrategy::Decimated;
		}
		const auto cost = stage.Compare([&](bool impostors) {
			for (scene::DrawInstance &row : rows)
				row.LodImpostorDistance = impostors ? 0.0f : -1.0f;
			stage.Eye.Instances = rows;
		});
		cost[0].Print("10000 parts, meshes");
		cost[1].Print("10000 parts, impostors");
		const PartImpostorCounts &counts =
			RendererAccess::State(stage.Device.Render)->PartImpostorDraws->Counts();
		std::printf(
			"shown %u in %u draws, %llu triangles spared, %llu MiB of atlases\n",
			counts.Shown,
			counts.Looks,
			static_cast<unsigned long long>(counts.Spared),
			static_cast<unsigned long long>(stage.AtlasMebibytes())
		);
		CHECK(counts.Shown > 0);
	}
}

TEST_CASE("what crowns that shade themselves cost", "[.][render][crowncost][gpu]") {
	CostStage stage;
	const scene::DrawInstance ground = CostGround();
	CostWood wood("crown-cost");
	wood.Grow(stage.Device.Render);
	stage.Eye.Instances = {&ground, 1};
	for (const bool inside : {false, true}) {
		stage.Eye.CameraFrame = inside ? core::CFrame::LookAt({0.0f, 2.0f, 0.0f}, {100.0f, 6.0f, 30.0f})
									   : core::CFrame::LookAt({0.0f, 120.0f, 1300.0f}, {0.0f, 0.0f, 0.0f});
		const auto cost = stage.Compare([&](bool shaded) {
			wood.Look().CrownShade = shaded ? 1.0f : 0.0f;
			wood.Show(stage.Eye, 0.0f);
		});
		cost[0].Print(inside ? "in the wood, plain" : "over the wood, plain");
		cost[1].Print(inside ? "in the wood, shaded" : "over the wood, shaded");
	}
}

// Which map of the sun costs what, and which things in it, by leaving kinds of
// thing out of the casters by turns.
TEST_CASE("what the shadows of a wide land cost", "[.][render][shadowcost][gpu]") {
	CostStage stage;
	test::WideLand land(stage.Device.Render);
	stage.Eye.CameraFrame = core::CFrame::Angles(-0.12f, 0.0f, 0.0f);
	stage.Eye.CameraFrame.Position = {0.0f, 60.0f, 0.0f};
	stage.Eye.Camera.FieldOfViewRadians = 1.1f;
	stage.Eye.Lighting.Direction = {0.5f, -0.55f, -0.65f};
	struct Casters {
		const char *Name;
		// The widest half extent that casts, in metres, and whether the hills do.
		float Least, Most;
		bool Hills;
		// As `SunCasters::FarTexels`.
		float Texels = 1.0f;
	};
	constexpr std::array<Casters, 5> CASTERS{
		{{"everything casts", 0.0f, 1.0e9f, true},
		 {"and nothing is left out", 0.0f, 1.0e9f, true, 0.0f},
		 {"only the hills cast", 1.0e9f, 1.0e9f, true},
		 {"only things under 4 m", 0.0f, 4.0f, false},
		 {"only things over 4 m", 4.0f, 1.0e9f, false}}
	};
	std::array<CostSamples, CASTERS.size()> cost;
	for (int round = 0; round < 3; ++round)
		for (size_t which = 0; which < CASTERS.size(); ++which) {
			const Casters &casters = CASTERS[which];
			for (uint32_t row = 0; row < land.Rows.size(); ++row) {
				const core::Vector3 half = land.Rows[row].HalfExtent;
				const float widest = std::max({half.X, half.Y, half.Z});
				land.Rows[row].CastShadow =
					row < land.FirstThing ? casters.Hills : widest >= casters.Least && widest < casters.Most;
			}
			stage.Eye.Instances = land.Rows;
			++stage.Eye.InstanceRevision;
			stage.Frame(nullptr);
			SunCasters &sun = *RendererAccess::State(stage.Device.Render)->SunPicks;
			sun.FarTexels = casters.Texels;
			// Until every heavy mesh has its coarse copy.
			do {
				stage.Frame(nullptr);
			} while (sun.Shapes().Waiting() > 0);
			for (int frame = 0; frame < 4; ++frame)
				stage.Frame(nullptr);
			for (int frame = 0; frame < 10; ++frame)
				stage.Frame(&cost[which]);
		}
	for (size_t which = 0; which < CASTERS.size(); ++which)
		cost[which].Print(CASTERS[which].Name);
	CHECK(cost[0].Last.Submitted);
}

TEST_CASE("what baking an impostor costs the frames it runs in", "[.][render][impostorcost][gpu]") {
	CostStage stage;
	stage.Eye.CameraFrame = core::CFrame::LookAt({0.0f, 40.0f, 300.0f}, {0.0f, 0.0f, 0.0f});
	const scene::DrawInstance ground = CostGround();
	stage.Eye.Instances = {&ground, 1};
	const test::FoliageShape shape = test::FoliageTreeShape(48);
	std::printf("the mesh: %zu triangles\n", shape.Mesh.Indices.size() / 3);
	CostSamples still, baking;
	std::vector<double> frames, times;
	// One warm-up, which also makes the pipelines, and eight that count.
	for (int copy = 0; copy < 9; ++copy) {
		const std::string name = "impostor-bake.oak" + std::to_string(copy);
		CostWood wood(name.c_str());
		REQUIRE(stage.Device.Render.AddMesh(core::Name(name), shape.Mesh));
		wood.Look().Meshes[0] = core::Name(name);
		test::FoliageChance chance{uint32_t(copy) + 3};
		std::vector<scene::FoliageInstance> plants;
		for (int at = 0; at < 2000; ++at) {
			core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
			frame.Position = {chance(-250.0f, 250.0f), 0.0f, chance(-250.0f, 100.0f)};
			plants.push_back(scene::MakeFoliageInstance(frame));
		}
		REQUIRE(scene::AddFoliage(wood.Store, wood.Field, core::Name("Oak"), plants));
		wood.Show(stage.Eye, -1.0f);
		for (int frame = 0; frame < 40; ++frame)
			stage.Frame(copy > 0 && frame >= 10 ? &still : nullptr);
		const size_t before = stage.Library().Ready();
		wood.Show(stage.Eye, 60.0f);
		CostSamples first;
		CostSamples &into = copy > 0 ? baking : first;
		const size_t had = into.Whole.size();
		const auto start = std::chrono::steady_clock::now();
		int count = 0;
		while (stage.Library().Ready() == before && count < 400) {
			stage.Frame(&into);
			++count;
		}
		REQUIRE(stage.Library().Ready() == before + 1);
		const double took =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		if (copy == 0) {
			std::printf("first bake ever: %d frames, %.1f ms, frame by frame:", count, took);
			for (const double frame : first.Whole)
				std::printf(" %.1f", frame);
			std::printf("\n");
			continue;
		}
		frames.push_back(double(into.Whole.size() - had));
		times.push_back(took);
		stage.Eye.Foliage = {};
	}
	still.Print("not baking");
	baking.Print("baking");
	std::printf(
		"one bake: %.0f frames, %.1f ms with nothing between frames; %llu MiB held while baking\n",
		MiddleOf(frames),
		MiddleOf(times),
		static_cast<unsigned long long>(stage.Library().WorkBytes() >> 20)
	);
}

// A mesh of a million triangles, which one frame must not draw sixteen times.
TEST_CASE("what baking the impostor of a heavy mesh costs a frame", "[.][render][impostorbake][gpu]") {
	CostStage stage;
	stage.Eye.CameraFrame = core::CFrame::LookAt({0.0f, 40.0f, 300.0f}, {0.0f, 0.0f, 0.0f});
	const scene::DrawInstance ground = CostGround();
	stage.Eye.Instances = {&ground, 1};
	stage.Frame(nullptr);
	// The first is small, and makes the pipelines and the working images.
	for (const int asked : {2'000, 100'000, 1'000'000}) {
		const test::FoliageShape ball = CostBall(asked);
		const std::string name = "impostor-heavy.ball" + std::to_string(asked);
		REQUIRE(stage.Device.Render.AddMesh(core::Name(name), ball.Mesh));
		CostWood wood(name.c_str());
		wood.Look().Meshes[0] = core::Name(name);
		wood.Look().CastShadow = false;
		const std::vector plants{scene::MakeFoliageInstance(core::CFrame{})};
		REQUIRE(scene::AddFoliage(wood.Store, wood.Field, core::Name("Oak"), plants));
		wood.Show(stage.Eye, 60.0f);
		CostSamples baking;
		const size_t before = stage.Library().Ready();
		for (int frame = 0; stage.Library().Ready() == before && frame < 1200; ++frame)
			stage.Frame(&baking);
		REQUIRE(stage.Library().Ready() == before + 1);
		std::printf("%zu triangles, %zu frames\n", ball.Mesh.Indices.size() / 3, baking.Whole.size());
		baking.Print("baking");
		std::printf("impostors cpu worst %.3f\n", WorstOf(baking.Cpu[3]));
		stage.Eye.Foliage = {};
	}
}

TEST_CASE("from how many triangles an impostor pays", "[.][render][impostorcost][gpu]") {
	CostStage stage;
	stage.Eye.CameraFrame = core::CFrame::LookAt({}, {0.0f, 0.0f, -1.0f});
	const float slope = std::tan(stage.Eye.Camera.FieldOfViewRadians * 0.5f);
	const float focal = 540.0f / slope;
	std::printf("camera passes, ms on the device for ten thousand on the screen\n");
	for (const int asked : {24, 50, 100, 200, 300, 400, 800, 1600, 3200}) {
		const test::FoliageShape ball = CostBall(asked);
		const auto triangles = uint32_t(ball.Mesh.Indices.size() / 3);
		const std::string name = "impostor-pays.ball" + std::to_string(asked);
		// As large as it is when it changes over, which is where a picture has the
		// most pixels to fill for the triangles it spares.
		const float pixels = scene::ImpostorPixels(triangles, 4.0f) * (1.0f - scene::IMPOSTOR_FADE);
		const float away = 2.0f * ball.Radius * focal / pixels;
		REQUIRE(stage.Device.Render.AddMesh(core::Name(name), ball.Mesh));
		for (const float further : {1.0f, 3.0f}) {
			CostWood wood((name + (further > 1.0f ? ".far" : ".near")).c_str());
			wood.Look().Meshes[0] = core::Name(name);
			wood.Look().CastShadow = false;
			const int count = int(std::min(60'000.0f, 1.2e7f / (pixels * pixels)));
			test::FoliageChance chance{uint32_t(asked)};
			std::vector<scene::FoliageInstance> plants;
			for (int at = 0; at < count; ++at) {
				core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
				const float depth = away * further * chance(1.0f, 1.05f);
				frame.Position = {
					depth * slope * 1.7f * chance(-1.0f, 1.0f),
					depth * slope * 0.95f * chance(-1.0f, 1.0f),
					-depth
				};
				plants.push_back(scene::MakeFoliageInstance(frame));
			}
			REQUIRE(scene::AddFoliage(wood.Store, wood.Field, core::Name("Oak"), plants));
			const auto cost =
				stage.Compare([&](bool impostors) { wood.Show(stage.Eye, impostors ? 0.001f : -1.0f); }, 4);
			CHECK(cost[1].Plants < cost[0].Plants);
			const double share = 10'000.0 / count;
			std::printf(
				"%5u triangles, %4.1f px, %5d drawn: mesh %.3f, impostor %.3f\n",
				triangles,
				pixels / further,
				count,
				cost[0].Camera() * share,
				cost[1].Camera() * share
			);
			stage.Eye.Foliage = {};
		}
	}
}
