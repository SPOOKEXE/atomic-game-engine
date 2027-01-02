// What impostors cost and save, printed for a person to read. Times say nothing on a
// busy machine: run it alone with `just bench suite.engine.render.bench.impostorcost`.

#include "../tests/PictureScenes.hpp"
#include "../tests/foliage/FoliageShapes.hpp"
#include "../tests/raytrace/WideLand.hpp"
#include "CostDevice.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "foliage/FoliageDevice.hpp"
#include "impostor/PartImpostors.hpp"
#include "nodes/SunCasters.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/testing/Bench.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <numbers>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.bench.impostorcost")

namespace {
	double MiddleOf(std::vector<double> values) {
		if (values.empty()) return 0.0;
		std::ranges::sort(values);
		return values[values.size() / 2];
	}

	double WorstOf(const std::vector<double> &values) {
		return values.empty() ? 0.0 : *std::ranges::max_element(values);
	}

	constexpr std::array<const char *, 9> PASSES{
		"shadow",
		"gbuffer",
		"foliage",
		"impostors",
		"shadow.far",
		"shadow.middle",
		"surface-capture",
		"wormholes.cubes",
		"wormholes.far"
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
		bench::CostDevice Device;
		SceneTarget Target;
		OverlayImage Overlay;
		View Eye;
		core::Name Pipeline{"impostor-cost"};
		std::optional<RenderPassTimes> Times;
		// Called before each frame, for what is drawn again only when something changes.
		std::function<void()> Before;

		explicit CostStage(uint32_t width = 1920, uint32_t height = 1080) : Target{width, height} {
			Device.Initialise();
			graph::RenderGraph graph;
			core::Name offender;
			bench::Need(
				graph::Build(graph::DefaultPbrDocument(), graph, offender) ==
				graph::PipelineDocumentStatus::Ok
			);
			bench::Need(Device.Render.SetPipeline(Pipeline, graph));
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
			if (Before) Before();
			const auto start = std::chrono::steady_clock::now();
			const FrameResult result = Device.Render.Render({&Eye, 1}, Overlay, nullptr, false);
			bench::Need(result.Submitted);
			bench::Need(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(Device.Render.Backend().Device)));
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
			bench::Need(back != nullptr);
			SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(device);
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			const SDL_GPUBufferRegion from{buffer, 0, bytes};
			const SDL_GPUTransferBufferLocation to{back, 0};
			SDL_DownloadFromGPUBuffer(copy, &from, &to);
			SDL_EndGPUCopyPass(copy);
			bench::Need(SDL_SubmitGPUCommandBuffer(command));
			bench::Need(SDL_WaitForGPUIdle(device));
			const auto *const rows = static_cast<const SDL_GPUIndexedIndirectDrawCommand *>(
				SDL_MapGPUTransferBuffer(device, back, false)
			);
			bench::Need(rows != nullptr);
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
		// Trees of three levels on two and a half kilometres.
		void Grow(Renderer &renderer, int trees = 100'000) {
			size_t level = 0;
			for (const int keep : {1, 3, 10}) {
				const core::Name mesh("impostor-cost.oak" + std::to_string(level));
				const test::FoliageShape shape = test::FoliageTreeShape(48, keep);
				std::printf("tree level %zu: %zu triangles\n", level, shape.Mesh.Indices.size() / 3);
				bench::Need(renderer.AddMesh(mesh, shape.Mesh));
				Look().Meshes[level++] = mesh;
			}
			test::FoliageChance chance{5};
			std::vector<scene::FoliageInstance> plants;
			for (int at = 0; at < trees; ++at) {
				core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
				frame.Position = {chance(-1250.0f, 1250.0f), 0.0f, chance(-1250.0f, 1250.0f)};
				plants.push_back(scene::MakeFoliageInstance(frame, chance(1.0f, 1.9f)));
			}
			bench::Need(scene::AddFoliage(Store, Field, core::Name("Oak"), plants));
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

BENCH("what a far wood and a far town cost", 1) {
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
		bench::Need(cost[1].Plants < cost[0].Plants);
		stage.Eye.Foliage = {};
	}

	// Ten thousand parts of twenty meshes, as a town far off is.
	{
		std::vector<scene::DrawInstance> rows{ground};
		test::FoliageChance chance{11};
		for (int mesh = 0; mesh < 20; ++mesh) {
			test::FoliageShape shape = mesh % 2 == 0 ? test::FoliageRingShape() : test::FoliageCrateShape();
			// Equal meshes would share one atlas.
			shape.Mesh.Vertices.front().TexCoord[0] += float(mesh) * 0.01f;
			bench::Need(stage.Device.Render.AddMesh(
				core::Name("impostor-cost.part" + std::to_string(mesh)), shape.Mesh
			));
		}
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
		bench::Need(counts.Shown > 0);
	}
}

// The camera looks away from the wood, so only the picture shows it.
BENCH("what a wood in a mirror and in a doorway costs", 1) {
	CostStage stage(1280, 720);
	CostWood wood("picture-cost");
	wood.Grow(stage.Device.Render, 20'000);
	// Beyond the wood, with the back to it.
	const core::Vector3 eye{0.0f, 40.0f, -1400.0f};
	stage.Eye.CameraFrame = core::CFrame::LookAt(eye, eye + core::Vector3{0.0f, -0.05f, -1.0f});
	const auto measure = [&](const char *what) {
		const auto cost =
			stage.Compare([&](bool impostors) { wood.Show(stage.Eye, impostors ? 0.0f : -1.0f); }, 4);
		const FoliageCounts &counts = RendererAccess::State(stage.Device.Render)->Foliage->Counts();
		std::printf("%s, %u species as impostors\n", what, counts.PictureImpostors);
		bench::Need(counts.PictureImpostors > 0);
		// A mouth draws its sides by turns, so a middle frame says little.
		for (const bool impostors : {false, true}) {
			double picture = 0.0;
			for (const size_t pass : {size_t(6), size_t(7)})
				for (const double spent : cost[impostors].Gpu[pass])
					picture += spent / double(cost[impostors].Gpu[pass].size());
			std::printf("  %s: the picture %.3f ms a frame\n", impostors ? "impostors" : "meshes", picture);
			cost[impostors].Print(impostors ? "impostors" : "meshes");
		}
	};
	const scene::DrawInstance ground = CostGround();
	{
		const test::MirrorScene mirror(
			stage.Eye.CameraFrame, eye + core::Vector3{0.0f, 0.0f, -4.0f}, 5.0f, 2.8f, 1280, 720, 12000.0f
		);
		std::array rows{ground, mirror.Part};
		stage.Eye.Instances = rows;
		// A mirror whose scene stands still is not drawn again.
		stage.Before = [&] {
			rows[0].Tint.R = rows[0].Tint.R > 0.07f ? 0.07f : 0.071f;
			++stage.Eye.InstanceRevision;
		};
		stage.Eye.Surfaces = {&mirror.Surface, 1};
		measure("a wood in a mirror");
		stage.Eye.Surfaces = {};
		stage.Before = {};
	}
	// Both mouths look along Z, and the far one stands at the edge of the wood.
	const core::Vector3 door = eye + core::Vector3{0.0f, 0.0f, -4.0f};
	stage.Eye.Lighting.WormholeCount = 1;
	stage.Eye.Instances = {&ground, 1};
	for (const bool flat : {true, false}) {
		stage.Eye.Lighting.Wormholes[0] = test::PassageScene(
			flat ? scene::WormholeShape::Box : scene::WormholeShape::Sphere,
			door,
			{0.0f, 40.0f, 1300.0f},
			flat ? core::Vector2{5.0f, 2.8f} : core::Vector2{1.7f, 1.7f}
		);
		measure(flat ? "a wood in a doorway" : "a wood in a round mouth");
	}
}

// Every tree of a wide wood one by one, from 400 metres to 4 kilometres: 570,000 of two
// kinds in tiles of 256 metres, four tiles a field. What they cost a frame, and what a
// tile costs the main thread when it arrives.
BENCH("what each tree out to four kilometres costs", 1) {
	constexpr float TILE = 256.0f, NEAREST = 400.0f, FARTHEST = 4'000.0f;
	constexpr std::array<float, 2> TREES_IN_TILE{530.0f, 225.0f};
	CostStage stage(2560, 1440);
	const std::array species{core::Name("Beech"), core::Name("Palm")};
	ecs::Store store("far-ring");
	size_t level = 0;
	for (const int keep : {1, 3, 10}) {
		const test::FoliageShape shape = test::FoliageTreeShape(48, keep);
		bench::Need(
			stage.Device.Render.AddMesh(core::Name("far-ring." + std::to_string(level++)), shape.Mesh)
		);
	}
	for (const core::Name &name : species) {
		const ecs::Entity made = store.CreateInstance(scene::FoliageSpeciesClass(), std::string(name.Text()));
		auto &look = *store.GetMutable<scene::FoliageSpecies>(made);
		look.AlphaCutoff = 0.0f;
		look.CastShadow = false;
		for (size_t mesh = 0; mesh < 3; ++mesh)
			look.Meshes[mesh] = core::Name("far-ring." + std::to_string(mesh));
	}

	test::FoliageChance chance{5};
	// The trees of one tile, from the middle of its field.
	const auto tile = [&](float x, float z, std::vector<scene::FoliageBatch> &batches) {
		for (size_t kind = 0; kind < species.size(); ++kind) {
			std::vector<scene::FoliageInstance> plants;
			for (int at = 0; at < int(TREES_IN_TILE[kind]); ++at) {
				core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
				frame.Position = {x + chance(0.0f, TILE), 0.0f, z + chance(0.0f, TILE)};
				const float light = chance(0.8f, 1.1f);
				plants.push_back(
					scene::MakeFoliageInstance(frame, chance(1.0f, 1.9f), {light, light, light})
				);
			}
			batches.push_back(scene::MakeFoliageBatch(species[kind], std::move(plants)));
		}
	};
	size_t trees = 0, tiles = 0, fields = 0;
	std::vector<std::pair<ecs::Entity, std::vector<scene::FoliageBatch>>> last;
	for (float z = -FARTHEST - TILE; z < FARTHEST + TILE; z += 2 * TILE)
		for (float x = -FARTHEST - TILE; x < FARTHEST + TILE; x += 2 * TILE) {
			std::vector<scene::FoliageBatch> batches;
			for (const auto [column, row] : {std::pair{0, 0}, {1, 0}, {0, 1}, {1, 1}}) {
				const float left = float(column) * TILE - TILE, back = float(row) * TILE - TILE;
				const float away = std::hypot(x + TILE + left + TILE / 2, z + TILE + back + TILE / 2);
				if (away < NEAREST || away > FARTHEST) continue;
				tile(left, back, batches);
				++tiles;
			}
			if (batches.empty()) continue;
			for (const scene::FoliageBatch &batch : batches)
				trees += batch.Count();
			const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Tiles");
			store.Set(field, scene::Transform{core::CFrame{core::Vector3{x + TILE, 0.0f, z + TILE}}});
			++fields;
			if (batches.size() == 8 && last.size() < 40) last.emplace_back(field, batches);
			bench::Need(scene::SetFoliageBatches(store, field, std::move(batches)));
		}
	std::printf("%zu trees, %zu tiles, %zu fields\n", trees, tiles, fields);
	bench::Need(trees > 550'000);

	const scene::DrawInstance ground = CostGround();
	stage.Eye.Instances = {&ground, 1};
	std::vector<FoliageFieldView> shown;
	const auto show = [&](bool ring) {
		if (ring) CollectFoliage(store, shown);
		stage.Eye.Foliage =
			ring ? std::span<const FoliageFieldView>(shown) : std::span<const FoliageFieldView>();
	};
	// The two views of the island that see most of its wood.
	for (const auto &[name, height, down] :
		 {std::tuple{"over the crowns", 45.0f, 0.1f}, {"valley", 300.0f, 0.16f}}) {
		stage.Eye.CameraFrame = core::CFrame::LookAt({0.0f, height, 0.0f}, {0.6f, height - down, 0.8f});
		const auto cost = stage.Compare(show, 4);
		cost[0].Print(name);
		cost[1].Print("  with the ring");
		const FoliageCounts &counts = RendererAccess::State(stage.Device.Render)->Foliage->Counts();
		std::printf(
			"  ring: gpu %.2f ms more, cpu frame %.2f ms more, %u trees tested, %u draws, %llu triangles\n",
			MiddleOf(cost[1].Device) - MiddleOf(cost[0].Device),
			MiddleOf(cost[1].Whole) - MiddleOf(cost[0].Whole),
			counts.Candidates[0],
			counts.Draws[0],
			static_cast<unsigned long long>(cost[1].Plants)
		);
		if (const char *folder = std::getenv("TERRAIN_PICTURES")) {
			RequestSceneCapture(
				stage.Device.Render,
				std::filesystem::path(folder) /
					(std::string("ring-") + (height < 100 ? "crowns" : "valley") + ".bmp"),
				0
			);
			// Only a frame that is presented writes the file.
			(void)stage.Device.Render.Render({&stage.Eye, 1}, stage.Overlay, nullptr, true);
			stage.Frame(nullptr);
		}
	}

	// A tile arrives: its batches go into its field, the world is read, and the frame
	// that brings them to the device is recorded. Quiet frames beside it.
	std::array<std::vector<double>, 4> took;
	const auto since = [](std::chrono::steady_clock::time_point from) {
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
	};
	auto *const device = static_cast<SDL_GPUDevice *>(stage.Device.Render.Backend().Device);
	for (auto &[field, batches] : last) {
		// Without one tile, so that putting it back is an arrival.
		std::vector<scene::FoliageBatch> fewer(batches.begin() + 2, batches.end());
		bench::Need(scene::SetFoliageBatches(store, field, fewer));
		show(true);
		stage.Frame(nullptr);
		stage.Frame(nullptr);
		for (const bool arrives : {false, true}) {
			auto start = std::chrono::steady_clock::now();
			if (arrives) bench::Need(scene::SetFoliageBatches(store, field, batches));
			const double set = since(start);
			start = std::chrono::steady_clock::now();
			show(true);
			const double read = since(start);
			start = std::chrono::steady_clock::now();
			bench::Need(stage.Device.Render.Render({&stage.Eye, 1}, stage.Overlay, nullptr, false).Submitted);
			const double recorded = since(start);
			if (arrives) {
				took[0].push_back(set);
				took[1].push_back(read);
				took[2].push_back(recorded);
			} else {
				took[3].push_back(read + recorded);
			}
			bench::Need(SDL_WaitForGPUIdle(device));
		}
	}
	std::printf(
		"a tile arrives: set %.3f worst %.3f, read %.3f worst %.3f, frame %.3f worst %.3f; quiet frame %.3f "
		"worst %.3f ms\n",
		MiddleOf(took[0]),
		WorstOf(took[0]),
		MiddleOf(took[1]),
		WorstOf(took[1]),
		MiddleOf(took[2]),
		WorstOf(took[2]),
		MiddleOf(took[3]),
		WorstOf(took[3])
	);
}

BENCH("what crowns that shade themselves cost", 1) {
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
BENCH("what the shadows of a wide land cost", 1) {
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
	bench::Need(cost[0].Last.Submitted);
}

BENCH("what baking an impostor costs the frames it runs in", 1) {
	CostStage stage;
	stage.Eye.CameraFrame = core::CFrame::LookAt({0.0f, 40.0f, 300.0f}, {0.0f, 0.0f, 0.0f});
	const scene::DrawInstance ground = CostGround();
	stage.Eye.Instances = {&ground, 1};
	test::FoliageShape shape = test::FoliageTreeShape(48);
	std::printf("the mesh: %zu triangles\n", shape.Mesh.Indices.size() / 3);
	CostSamples still, baking;
	std::vector<double> frames, times;
	// One warm-up, which also makes the pipelines, and eight that count.
	for (int copy = 0; copy < 9; ++copy) {
		const std::string name = "impostor-bake.oak" + std::to_string(copy);
		CostWood wood(name.c_str());
		// An equal mesh would share the atlas of the last one.
		shape.Mesh.Vertices.front().TexCoord[0] += 0.01f;
		bench::Need(stage.Device.Render.AddMesh(core::Name(name), shape.Mesh));
		wood.Look().Meshes[0] = core::Name(name);
		test::FoliageChance chance{uint32_t(copy) + 3};
		std::vector<scene::FoliageInstance> plants;
		for (int at = 0; at < 2000; ++at) {
			core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
			frame.Position = {chance(-250.0f, 250.0f), 0.0f, chance(-250.0f, 100.0f)};
			plants.push_back(scene::MakeFoliageInstance(frame));
		}
		bench::Need(scene::AddFoliage(wood.Store, wood.Field, core::Name("Oak"), plants));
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
		while (stage.Library().Ready() == before && count < 4000) {
			stage.Frame(&into);
			++count;
		}
		bench::Need(stage.Library().Ready() == before + 1);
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

// More looks at once than there are places for, as when a town is loaded: every atlas is baked
// after the other, brought back from the device and compared.
BENCH("what baking an atlas for every place in a row costs", 1) {
	CostStage stage;
	constexpr size_t LOOKS = MAXIMUM_IMPOSTORS + 6;
	test::FoliageShape crate = test::FoliageCrateShape();
	std::vector<scene::DrawInstance> rows{CostGround()};
	for (size_t at = 0; at < LOOKS; ++at) {
		// An equal mesh would share the atlas of the last one.
		crate.Mesh.Vertices.front().TexCoord[0] += 0.01f;
		const core::Name mesh("impostor-row.crate" + std::to_string(at));
		bench::Need(stage.Device.Render.AddMesh(mesh, crate.Mesh));
		scene::DrawInstance &row = rows.emplace_back();
		row.Source = rows.size();
		row.Mesh = mesh;
		row.Frame.Position = {(float(at % 10) - 4.5f) * 4.0f, 1.0f + float(at / 10) * 4.0f, -60.0f};
		row.LodImpostorDistance = -1.0f;
	}
	stage.Eye.CameraFrame.Position = {0.0f, 12.0f, 0.0f};
	stage.Eye.Instances = rows;
	CostSamples still, first, baking;
	for (int frame = 0; frame < 160; ++frame)
		stage.Frame(frame < 60 ? nullptr : &still);
	for (scene::DrawInstance &row : rows)
		row.LodImpostorDistance = 1.0f;
	uint64_t held = 0;
	const auto start = std::chrono::steady_clock::now();
	do {
		// What is made once, before anything is baked, is counted by itself.
		stage.Frame(stage.Library().Bakes() == 0 ? &first : &baking);
		held = std::max(held, stage.Library().Bytes() + stage.Library().WorkBytes());
	} while (stage.Library().WorkSignature() != 0 && baking.Whole.size() < 6000);
	const double took =
		std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	still.Print("not baking");
	first.Print("until the first is baked");
	baking.Print("baking the others");
	std::printf(
		"%zu atlases of %zu looks in %zu frames, %.0f ms with nothing between frames; at most %llu MiB held, "
		"impostors cpu worst %.3f\n",
		stage.Library().Ready(),
		LOOKS,
		first.Whole.size() + baking.Whole.size(),
		took,
		static_cast<unsigned long long>(held >> 20),
		WorstOf(baking.Cpu[3])
	);
}

// A mesh of a million triangles, which one frame must not draw sixteen times.
BENCH("what baking the impostor of a heavy mesh costs a frame", 1) {
	CostStage stage;
	stage.Eye.CameraFrame = core::CFrame::LookAt({0.0f, 40.0f, 300.0f}, {0.0f, 0.0f, 0.0f});
	const scene::DrawInstance ground = CostGround();
	stage.Eye.Instances = {&ground, 1};
	stage.Frame(nullptr);
	// The first is small, and makes the pipelines and the working images.
	for (const int asked : {2'000, 100'000, 1'000'000}) {
		const test::FoliageShape ball = CostBall(asked);
		const std::string name = "impostor-heavy.ball" + std::to_string(asked);
		bench::Need(stage.Device.Render.AddMesh(core::Name(name), ball.Mesh));
		CostWood wood(name.c_str());
		wood.Look().Meshes[0] = core::Name(name);
		wood.Look().CastShadow = false;
		const std::vector plants{scene::MakeFoliageInstance(core::CFrame{})};
		bench::Need(scene::AddFoliage(wood.Store, wood.Field, core::Name("Oak"), plants));
		wood.Show(stage.Eye, 60.0f);
		CostSamples baking;
		const size_t before = stage.Library().Ready();
		for (int frame = 0; stage.Library().Ready() == before && frame < 1200; ++frame)
			stage.Frame(&baking);
		bench::Need(stage.Library().Ready() == before + 1);
		std::printf("%zu triangles, %zu frames\n", ball.Mesh.Indices.size() / 3, baking.Whole.size());
		baking.Print("baking");
		std::printf("impostors cpu worst %.3f\n", WorstOf(baking.Cpu[3]));
		stage.Eye.Foliage = {};
	}
}

BENCH("from how many triangles an impostor pays", 1) {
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
		bench::Need(stage.Device.Render.AddMesh(core::Name(name), ball.Mesh));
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
			bench::Need(scene::AddFoliage(wood.Store, wood.Field, core::Name("Oak"), plants));
			const auto cost =
				stage.Compare([&](bool impostors) { wood.Show(stage.Eye, impostors ? 0.001f : -1.0f); }, 4);
			bench::Need(cost[1].Plants < cost[0].Plants);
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
