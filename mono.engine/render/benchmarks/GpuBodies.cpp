// Device bodies (X1): heaps on a headless device. Run with
// `just gpu-body-field-bench`.
//
// A step is timed from submission to the device's last pass of it, over batches
// long enough that the wait costs nothing. What each scene was doing is printed
// beside its times, since a step costs what its contacts cost.

#include <engine/render/Renderer.hpp>
#include <engine/render/bodies/GpuBodies.hpp>
#include <engine/testing/Bench.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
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
				if (!StepGpuBodies(Render, BENCH_WORLD, {&View, 1}, 2 * GPU_BODY_STEP_SECONDS))
					throw std::runtime_error("the device refused a step");
				SDL_WaitForGPUIdle(device);
			}
			return std::chrono::duration<double, std::milli>(BodyClock::now() - began).count() / count;
		}
		void Tell(const char *phase, double milliseconds) {
			const GpuBodyReport report = Report();
			std::printf(
				"%-34s %7.3f ms a step | alive %u awake %u waiting %u | pairs %u contacts %u | lost %u/%u/%u "
				"uncoloured %u | %u B a body, %.0f MB\n",
				phase,
				milliseconds,
				report.Alive,
				report.Awake,
				report.Waiting,
				report.Pairs,
				report.Contacts,
				report.LostPairs,
				report.LostContacts,
				report.LostCells,
				report.Uncoloured,
				report.StateBytes,
				double(report.DeviceBytes) / 1048576.0
			);
			std::fflush(stdout);
		}

		GpuBodyReport Report() {
			StepGpuBodies(Render, BENCH_WORLD, {&View, 1}, 0.0f);
			return GpuBodyReportOf(Render, BENCH_WORLD, View.Source);
		}

		// Whether the heap sank or flew apart.
		void TellHeap(float floor) {
			const std::vector<GpuBodyPose> bodies = ReadGpuBodies(Render, BENCH_WORLD, View.Source);
			float lowest = 1e9f, highest = -1e9f, fastest = 0.0f;
			size_t asleep = 0;
			for (const GpuBodyPose &body : bodies) {
				lowest = std::min(lowest, body.Frame.Position.Y - floor);
				highest = std::max(highest, body.Frame.Position.Y - floor);
				fastest = std::max(fastest, body.Velocity.Magnitude());
				asleep += body.Asleep ? 1 : 0;
			}
			std::printf(
				"  heap of %zu: centres %.3f to %.3f m above the floor, fastest %.3f m/s, %zu asleep\n",
				bodies.size(),
				lowest,
				highest,
				fastest,
				asleep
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
