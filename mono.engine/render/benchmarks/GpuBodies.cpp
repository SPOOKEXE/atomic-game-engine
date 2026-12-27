// Device bodies (X1): heaps on a headless device. Run with
// `just bench suite.engine.render.bench.gpu-bodies`.
//
// A step is timed from submission to the device's last pass of it, over batches
// long enough that the wait costs nothing. What each scene was doing is printed
// beside its times, since a step costs what its contacts cost.

#include "../tests/bodies/BodyTwin.hpp"

#include <engine/core/Random.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/SceneTarget.hpp>
#include <engine/render/View.hpp>
#include <engine/render/bodies/GpuBodies.hpp>
#include <engine/render/bodies/GpuCasts.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/testing/Bench.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <vector>

TEST_SUITE_ID("engine.render.bench.gpu-bodies")

namespace {
	using namespace engine;
	using namespace engine::render;
	using BodyClock = std::chrono::steady_clock;

	constexpr GpuBodyWorld BENCH_WORLD{51, {}};

	struct BodyBench {
		Renderer Render;
		GpuBodyFieldView View;
		// The world's colliders, when the field meets them.
		GpuBodyObstacles Obstacles;
		bool World = false;

		BodyBench(uint32_t bodies, core::Vector3 half) {
			SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
			if (!SDL_Init(SDL_INIT_VIDEO) || !Render.Initialise(nullptr))
				throw std::runtime_error("no device to simulate with");
			View.Source = ecs::Entity{3};
			View.DefinitionRevision = 1;
			View.Gravity = {0.0f, -9.81f, 0.0f};
			View.Field.MaxBodies = bodies;
			View.Field.HalfExtent = half;
			View.Field.SolidBounds = true;
			using Kind = scene::GpuBodyShapeKind;
			const auto shape = [&](size_t slot, Kind kind, core::Vector3 extent) {
				View.Field.Shapes[slot].Kind = kind;
				View.Field.Shapes[slot].HalfExtent = extent;
				View.Field.Shapes[slot].MinimumScale = 0.6f;
			};
			shape(0, Kind::Sphere, {0.25f, 0.25f, 0.25f});
			shape(1, Kind::Box, {0.25f, 0.2f, 0.3f});
			shape(2, Kind::Capsule, {0.15f, 0.35f, 0.15f});
			shape(3, Kind::Hull, {0.3f, 0.3f, 0.3f});
			View.Field.Shapes[3].Points = {
				{0.3f, 0, 0},
				{-0.25f, 0.1f, 0},
				{0, 0.3f, 0.05f},
				{0.05f, -0.28f, 0},
				{0, 0, 0.3f},
				{0, 0.05f, -0.27f},
				{0.2f, 0.2f, 0.15f},
				{-0.2f, -0.15f, 0.2f}
			};
		}
		~BodyBench() {
			Render.Shutdown();
			SDL_QuitSubSystem(SDL_INIT_VIDEO);
		}

		void Burst(uint32_t count, core::Vector3 at, core::Vector3 region) {
			scene::GpuBodyCommand command;
			command.Count = count;
			command.Sequence = View.Field.NextCommand++;
			command.Seed = 5;
			command.Frame = core::CFrame(at);
			command.Region = region;
			View.Field.Commands.push_back(command);
			++View.DefinitionRevision;
		}
		void Push(core::Vector3 at, float radius, float speed) {
			scene::GpuBodyCommand command;
			command.Kind = scene::GpuBodyCommandKind::Impulse;
			command.Sequence = View.Field.NextCommand++;
			command.Frame = core::CFrame(at);
			command.Region = {radius, 0, 0};
			command.Velocity = {speed, 0, 0};
			View.Field.Commands.push_back(command);
			++View.DefinitionRevision;
		}

		// Runs steps two to a submission, as a slow frame would, and waits for
		// each so no desktop on the same device is starved.
		double Steps(uint32_t count) {
			auto *const device = static_cast<SDL_GPUDevice *>(Render.Backend().Device);
			SDL_WaitForGPUIdle(device);
			const auto began = BodyClock::now();
			for (uint32_t step = 0; step < count; step += 2) {
				if (!StepGpuBodies(
						Render,
						BENCH_WORLD,
						{&View, 1},
						2 * GPU_BODY_STEP_SECONDS,
						World ? &Obstacles : nullptr
					))
					throw std::runtime_error("the device refused a step");
				SDL_WaitForGPUIdle(device);
			}
			return std::chrono::duration<double, std::milli>(BodyClock::now() - began).count() / count;
		}
		void Tell(const char *phase, double milliseconds) {
			const GpuBodyReport report = Report();
			std::printf(
				"%-34s %7.3f ms a step | alive %u awake %u waiting %u | pairs %u contacts %u world %u | lost "
				"%u/%u/%u/%u uncoloured %u | %u B a body, %.0f MB\n",
				phase,
				milliseconds,
				report.Alive,
				report.Awake,
				report.Waiting,
				report.Pairs,
				report.Contacts,
				report.WorldPairs,
				report.LostPairs,
				report.LostContacts,
				report.LostCells,
				report.LostWorld,
				report.Uncoloured,
				report.StateBytes,
				double(report.DeviceBytes) / 1048576.0
			);
			std::fflush(stdout);
		}

		GpuBodyReport Report() {
			StepGpuBodies(Render, BENCH_WORLD, {&View, 1}, 0.0f, World ? &Obstacles : nullptr);
			return GpuBodyReportOf(Render, BENCH_WORLD, View.Source);
		}

		// Whether the heap sank or flew apart.
		// `beneath` is how far below `floor` a centre must be to have fallen
		// through what was there.
		void TellHeap(float floor, float beneath = 1e9f) {
			const std::vector<GpuBodyPose> bodies = ReadGpuBodies(Render, BENCH_WORLD, View.Source);
			float lowest = 1e9f, highest = -1e9f, fastest = 0.0f;
			size_t asleep = 0, under = 0;
			for (const GpuBodyPose &body : bodies) {
				under += body.Frame.Position.Y < floor - beneath ? 1 : 0;
				lowest = std::min(lowest, body.Frame.Position.Y - floor);
				highest = std::max(highest, body.Frame.Position.Y - floor);
				fastest = std::max(fastest, body.Velocity.Magnitude());
				asleep += body.Asleep ? 1 : 0;
			}
			std::printf(
				"  heap of %zu: centres %.3f to %.3f m above the floor, fastest %.3f m/s, %zu asleep, %zu "
				"fell "
				"through\n",
				bodies.size(),
				lowest,
				highest,
				fastest,
				asleep,
				under
			);
		}
	};

	void MeasureHeap(bool full) {
		BodyBench bench(100'000, {24.0f, 64.0f, 24.0f});
		bench.View.Field.CanSleep = false;
		bench.View.Field.FullPrecision = full;
		bench.Burst(100'000, {0.0f, -44.0f, 0.0f}, {23.0f, 19.0f, 23.0f});
		bench.Tell("falling", bench.Steps(60));
		bench.Tell("landing", bench.Steps(60));
		bench.Steps(480);
		bench.Tell("piled, none allowed to sleep", bench.Steps(60));
		bench.TellHeap(-64.0f);
		bench.View.Field.CanSleep = true;
		++bench.View.DefinitionRevision;
		bench.Steps(240);
		bench.Tell("allowed to sleep", bench.Steps(60));
		bench.TellHeap(-64.0f);
	}
}

BENCH("GpuBodies | 100,000 mixed bodies fall and pile up, packed", 1) {
	MeasureHeap(false);
}

BENCH("GpuBodies | 100,000 mixed bodies fall and pile up, full floats", 1) {
	MeasureHeap(true);
}

// What hearing of contacts costs beside the same scene in silence, with every
// shape asking and only hard knocks getting through.
BENCH("GpuBodies | 100,000 mixed bodies telling of their contacts", 1) {
	for (const bool told : {false, true}) {
		BodyBench bench(100'000, {24.0f, 64.0f, 24.0f});
		bench.View.Field.CanSleep = false;
		for (size_t slot = 0; slot < 4 && told; ++slot) {
			bench.View.Field.Shapes[slot].Events = scene::gpu_body_event::ENTER | scene::gpu_body_event::EXIT;
			bench.View.Field.Shapes[slot].ImpulseThreshold = 500.0f;
		}
		bench.Burst(100'000, {0.0f, -44.0f, 0.0f}, {23.0f, 19.0f, 23.0f});
		bench.Steps(60);
		const auto phase = [&](const char *name) {
			const uint64_t before = bench.Report().Events;
			const uint32_t lost = bench.Report().LostEvents;
			bench.Tell(name, bench.Steps(60));
			std::printf(
				"  %llu events heard and %u lost in those 60 steps\n",
				static_cast<unsigned long long>(bench.Report().Events - before),
				bench.Report().LostEvents - lost
			);
		};
		phase(told ? "landing, told of" : "landing, in silence");
		bench.Steps(480);
		phase(told ? "piled, told of" : "piled, in silence");
	}
}

BENCH("GpuBodies | 1,000,000 bodies, mostly asleep", 1) {
	BodyBench bench(1'000'000, {256.0f, 64.0f, 256.0f});
	bench.Burst(1'000'000, {0.0f, -62.0f, 0.0f}, {254.0f, 1.0f, 254.0f});
	bench.Tell("the first falling, the rest waiting", bench.Steps(60));
	for (uint32_t second = 0; second < 40; ++second) {
		bench.Steps(60);
		if (bench.Report().Awake < 5'000) break;
	}
	bench.Tell("nearly all asleep", bench.Steps(60));
	bench.TellHeap(-64.0f);
	for (uint32_t push = 0; push < 4; ++push)
		bench.Push({float(push) * 80.0f - 120.0f, -63.0f, 0.0f}, 20.0f, 12.0f);
	bench.Tell("four blasts of 20 m", bench.Steps(60));
	bench.Steps(540);
	bench.Tell("ten seconds after", bench.Steps(60));
	bench.TellHeap(-64.0f);
}

namespace {
	// Rolling ground of 18,432 triangles, with 64 pillars standing in it.
	void AddGround(BodyBench &bench) {
		constexpr int CELLS = 96;
		auto ground = std::make_shared<GpuBodyGeometry>();
		for (int j = 0; j <= CELLS; ++j)
			for (int i = 0; i <= CELLS; ++i) {
				const float x = -24.0f + 48.0f * float(i) / CELLS, z = -24.0f + 48.0f * float(j) / CELLS;
				ground->Points.push_back({x, -60.0f + 1.5f * std::sin(0.3f * x) * std::cos(0.25f * z), z});
			}
		for (int j = 0; j < CELLS; ++j)
			for (int i = 0; i < CELLS; ++i) {
				const uint32_t a = j * (CELLS + 1) + i, b = a + 1, c = a + CELLS + 1, d = c + 1;
				ground->Indices.insert(ground->Indices.end(), {a, c, b, b, c, d});
			}
		GpuBodyObstacle floor;
		floor.Source = ecs::Entity{100};
		floor.Shape = scene::ShapeKind::Mesh;
		floor.Geometry = ground;
		bench.Obstacles.Rows.push_back(floor);
		for (uint32_t pillar = 0; pillar < 64; ++pillar) {
			GpuBodyObstacle row;
			row.Source = ecs::Entity{200 + pillar};
			row.Frame = core::CFrame(
				core::Vector3(-21.0f + 6.0f * float(pillar % 8), -57.0f, -21.0f + 6.0f * float(pillar / 8))
			);
			row.Extent = {0.5f, 4.0f, 0.5f};
			bench.Obstacles.Rows.push_back(row);
		}
		bench.Obstacles.Revision = 1;
		bench.World = true;
	}
}

BENCH("GpuBodies | 100,000 mixed bodies on a mesh terrain and parts", 1) {
	BodyBench bench(100'000, {24.0f, 64.0f, 24.0f});
	AddGround(bench);
	bench.View.Field.CanSleep = false;
	bench.Burst(100'000, {0.0f, -36.0f, 0.0f}, {23.0f, 19.0f, 23.0f});
	bench.Tell("falling", bench.Steps(60));
	bench.Tell("landing", bench.Steps(60));
	bench.Steps(480);
	bench.Tell("piled, none allowed to sleep", bench.Steps(60));
	bench.TellHeap(-60.0f, 1.6f);
	bench.View.Field.CanSleep = true;
	++bench.View.DefinitionRevision;
	bench.Steps(240);
	bench.Tell("allowed to sleep", bench.Steps(60));
	bench.TellHeap(-60.0f, 1.6f);
}

BENCH("GpuBodies | drawing 100,000 bodies at rest, 1280 by 720", 1) {
	BodyBench bench(100'000, {24.0f, 64.0f, 24.0f});
	bench.Burst(100'000, {0.0f, -44.0f, 0.0f}, {23.0f, 19.0f, 23.0f});
	bench.Steps(1200);
	bench.Tell("settled", bench.Steps(2));

	graph::RenderGraph graph;
	core::Name offender;
	if (graph::Build(graph::DefaultPbrDocument(), graph, offender) != graph::PipelineDocumentStatus::Ok ||
		!bench.Render.SetPipeline(core::Name("body-bench"), graph))
		throw std::runtime_error("no pipeline to draw with");
	SceneTarget target{1280, 720};
	OverlayImage overlay;
	View view;
	view.World = BENCH_WORLD.Id;
	view.WorldName = BENCH_WORLD.Name;
	view.Pipeline = core::Name("body-bench");
	view.Target = &target;
	scene::DrawInstance floor;
	floor.Source = 1;
	floor.Frame.Position = {0.0f, -64.5f, 0.0f};
	floor.HalfExtent = {24.0f, 0.5f, 24.0f};
	view.Instances = {&floor, 1};
	view.CameraFrame = core::CFrame::LookAt({0.0f, -40.0f, 40.0f}, {0.0f, -62.0f, 0.0f});
	auto *const device = static_cast<SDL_GPUDevice *>(bench.Render.Backend().Device);
	// Frames drawn one at a time, each waited for, with the bodies still. The
	// camera sways a little so no frame is a retained picture.
	uint32_t drawn = 0;
	const auto look = [&] {
		const float sway = 0.01f * float(++drawn % 2);
		view.CameraFrame = core::CFrame::LookAt({sway, -40.0f, 40.0f}, {0.0f, -62.0f, 0.0f});
	};
	FrameResult last;
	const auto frames = [&](bool bodies) {
		view.Bodies =
			bodies ? std::span<const GpuBodyFieldView>(&bench.View, 1) : std::span<const GpuBodyFieldView>{};
		for (uint32_t frame = 0; frame < 10; ++frame) {
			look();
			bench.Render.Render({&view, 1}, overlay, nullptr, false);
		}
		SDL_WaitForGPUIdle(device);
		const auto began = BodyClock::now();
		constexpr uint32_t COUNT = 60;
		for (uint32_t frame = 0; frame < COUNT; ++frame) {
			look();
			last = bench.Render.Render({&view, 1}, overlay, nullptr, false);
			if (!last.Submitted) throw std::runtime_error("a frame was not drawn");
			SDL_WaitForGPUIdle(device);
		}
		return std::chrono::duration<double, std::milli>(BodyClock::now() - began).count() / COUNT;
	};
	// With the bodies first: a view without the field lets it go.
	const double with = frames(true);
	const FrameResult full = last;
	// Set to see what was drawn.
	if (const char *picture = std::getenv("BODY_BENCH_PICTURE")) {
		RequestSceneCapture(bench.Render, std::filesystem::path(picture), 0);
		look();
		bench.Render.Render({&view, 1}, overlay, nullptr, true);
		SDL_WaitForGPUIdle(device);
	}
	const double without = frames(false);
	const FrameResult bare = last;
	std::printf(
		"a frame without the bodies %7.3f ms (%u draws, %llu triangles), with them %7.3f ms (%u draws, %llu "
		"triangles)\n",
		without,
		bare.DrawCalls,
		static_cast<unsigned long long>(bare.Triangles),
		with,
		full.DrawCalls,
		static_cast<unsigned long long>(full.Triangles)
	);
	std::fflush(stdout);
}

// The same casts at the same heap, on the device and through the physics
// queries a tick would ask, with the heap's bodies standing in as colliders.
BENCH("GpuBodies | 65,536 casts at 100,000 bodies on a terrain", 1) {
	BodyBench bench(100'000, {24.0f, 64.0f, 24.0f});
	for (scene::GpuBodyShape &shape : bench.View.Field.Shapes)
		shape.MinimumScale = 1.0f;
	AddGround(bench);
	bench.Burst(100'000, {0.0f, -36.0f, 0.0f}, {23.0f, 19.0f, 23.0f});
	bench.Steps(900);
	bench.Tell("settled", bench.Steps(2));
	auto *const device = static_cast<SDL_GPUDevice *>(bench.Render.Backend().Device);
	const std::vector<GpuBodyPose> poses = ReadGpuBodies(bench.Render, BENCH_WORLD, bench.View.Source);
	test::BodyTwin twin(bench.View, poses, bench.Obstacles.Rows);
	parallel::Jobs::Start(0);

	for (const float radius : {0.0f, 0.1f, 0.5f}) {
		// From above the heap to somewhere in it.
		std::vector<GpuCast> casts;
		std::vector<physics::RaycastRequest> rays;
		std::vector<physics::ShapeCastRequest> balls;
		for (uint32_t index = 0; index < MAXIMUM_GPU_CASTS; ++index) {
			const auto between = [&](uint32_t lane, float low, float high) {
				return core::Random::Range(index, lane, low, high);
			};
			const core::Vector3 from{between(1, -22, 22), between(2, -50, -40), between(3, -22, 22)};
			const core::Vector3 to{between(4, -22, 22), between(5, -61, -56), between(6, -22, 22)};
			const core::Vector3 motion = (to - from) * 1.5f;
			casts.push_back({from, motion, radius});
			rays.push_back({{from, motion.Unit()}, motion.Magnitude()});
			scene::Collider ball;
			ball.Shape = scene::ShapeKind::Sphere;
			ball.Extent = {radius, radius, radius};
			balls.push_back({ball, core::CFrame(from), motion});
		}
		GpuCastBatch batch;
		const auto onDevice = [&] {
			SDL_WaitForGPUIdle(device);
			const auto began = BodyClock::now();
			const GpuCastTicket ticket = QueueGpuCasts(bench.Render, BENCH_WORLD, bench.View.Source, casts);
			SDL_WaitForGPUIdle(device);
			const double taken = std::chrono::duration<double, std::milli>(BodyClock::now() - began).count();
			if (CollectGpuCasts(bench.Render, ticket, batch) != GpuCastStatus::Ready)
				throw std::runtime_error("no answer to a batch of casts");
			return taken;
		};
		onDevice();
		double best = 1e9;
		for (uint32_t turn = 0; turn < 10; ++turn)
			best = std::min(best, onDevice());
		// The host sweeps far fewer balls in a second, so it is given fewer.
		const size_t asked = radius == 0.0f ? casts.size() : 2'048;
		std::vector<std::optional<physics::ColliderHit>> hits(asked);
		double host = 1e9;
		for (uint32_t turn = 0; turn < 3; ++turn) {
			const auto began = BodyClock::now();
			if (radius == 0.0f)
				physics::RaycastBatch(twin.Store, std::span(rays).first(asked), {}, hits);
			else
				physics::ShapeCastBatch(twin.Store, std::span(balls).first(asked), {}, hits);
			host =
				std::min(host, std::chrono::duration<double, std::milli>(BodyClock::now() - began).count());
		}
		size_t met = 0, unfinished = 0, apart = 0;
		for (size_t index = 0; index < casts.size(); ++index) {
			const GpuCastHit &hit = batch.Hits[index];
			met += hit.Found ? 1 : 0;
			unfinished += hit.Complete ? 0 : 1;
			if (index >= asked) continue;
			const std::optional<physics::ColliderHit> &other = hits[index];
			apart += hit.Found != other.has_value() ||
							 (hit.Found && std::abs(hit.Distance - other->Distance) > 0.01f)
						 ? 1
						 : 0;
		}
		std::printf(
			"casts of radius %.1f m: device %7.3f ms, %6.1f million a second | host %8.3f ms, %6.3f million "
			"a "
			"second on %zu workers | %zu met something, %zu unfinished, %zu of %zu more than 1 cm apart\n",
			radius,
			best,
			double(casts.size()) / best / 1000.0,
			host,
			double(asked) / host / 1000.0,
			size_t(parallel::Jobs::WorkerCount()),
			met,
			unfinished,
			apart,
			asked
		);
		std::fflush(stdout);
	}
}
