// The wormhole cost gate: four visible mouths of mixed shape at 4K. Reports
// march steps per lensed pixel, the lens pass's GPU time and the cube
// captures' GPU time (`wormholes.cubes`), from the renderer's pass timings.
//
// Device work is opt-in (MONO_WORMHOLE_GPU_BENCH=1, `just wormhole-gpu-bench`)
// so CPU benchmark batches stay headless. Frames are paced to a capped rate.

#include "RendererTestHooks.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/testing/Bench.hpp>

#include <SDL3/SDL.h>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.render.bench.wormholes")

namespace {
	using namespace engine;

	uint32_t Setting(const char *name, uint32_t fallback, uint32_t maximum) {
		const char *configured = std::getenv(name);
		if (!configured) return fallback;
		const std::string_view text(configured);
		uint32_t value = 0;
		const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value, 10);
		if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || value == 0 ||
			value > maximum)
			throw std::runtime_error(std::string(name) + " is out of range");
		return value;
	}

	// The mean step count over lensed pixels of an RGBA16F step image.
	double MeanSteps(render::Renderer &renderer, core::Name resource, uint32_t width, uint32_t height) {
		auto *device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
		auto *texture = static_cast<SDL_GPUTexture *>(renderer.ResourceTexture(resource, 0));
		if (device == nullptr || texture == nullptr) throw std::runtime_error("no step image to read");
		const size_t stride = (size_t(width) * 8 + 255) / 256 * 256;
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = uint32_t(stride * height);
		SDL_GPUTransferBuffer *transfer = render::gpu::CreateTransferBuffer(device, &info);
		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		SDL_GPUTextureRegion source{};
		source.texture = texture;
		source.w = width;
		source.h = height;
		source.d = 1;
		SDL_GPUTextureTransferInfo destination{};
		destination.transfer_buffer = transfer;
		destination.pixels_per_row = uint32_t(stride / 8);
		destination.rows_per_layer = height;
		SDL_DownloadFromGPUTexture(copy, &source, &destination);
		SDL_EndGPUCopyPass(copy);
		SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		SDL_WaitForGPUFences(device, true, &fence, 1);
		SDL_ReleaseGPUFence(device, fence);
		const auto *mapped =
			static_cast<const std::byte *>(SDL_MapGPUTransferBuffer(device, transfer, false));
		double sum = 0.0;
		uint64_t lensed = 0;
		for (uint32_t y = 0; y < height; ++y) {
			for (uint32_t x = 0; x < width; ++x) {
				uint16_t half = 0;
				std::memcpy(&half, mapped + y * stride + x * 8, sizeof(half));
				const float steps = glm::unpackHalf1x16(half);
				if (steps < 0.0f) continue;
				sum += steps;
				++lensed;
			}
		}
		SDL_UnmapGPUTransferBuffer(device, transfer);
		render::gpu::ReleaseTransferBuffer(device, transfer);
		std::cout << "wormhole bench: lensed pixels " << lensed << " of " << uint64_t(width) * height << '\n';
		return lensed ? sum / double(lensed) : 0.0;
	}
}

BENCH("wormhole lens and cubes | 4 mixed mouths", 1) {
	const char *enabled = std::getenv("MONO_WORMHOLE_GPU_BENCH");
	if (!enabled || std::string_view(enabled) != "1") return;
	const uint32_t width = Setting("MONO_WORMHOLE_GPU_BENCH_WIDTH", 3840, 3840);
	const uint32_t height = Setting("MONO_WORMHOLE_GPU_BENCH_HEIGHT", 2160, 2160);
	const uint32_t frames = Setting("MONO_WORMHOLE_GPU_BENCH_FRAMES", 120, 2000);
	const uint32_t cap = Setting("MONO_WORMHOLE_GPU_BENCH_FPS", 30, 240);

	if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
	struct VideoLifetime {
		~VideoLifetime() {
			SDL_QuitSubSystem(SDL_INIT_VIDEO);
		}
	} video;
	render::Renderer renderer;
	if (!renderer.Initialise(nullptr)) throw std::runtime_error(SDL_GetError());
	renderer.SetProfiling(render::ProfilingTier::Full);

	// Checker walls around each mouth, in both worlds, so the cubes have work.
	const core::Name card("wormhole.bench.card");
	assets::MeshData mesh;
	mesh.Vertices = {
		{{-1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
		{{1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
		{{1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
		{{-1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
	};
	mesh.Indices = {0, 1, 2, 0, 2, 3};
	mesh.ComputeBounds();
	if (!renderer.AddMesh(card, mesh)) throw std::runtime_error("bench card mesh refused");
	std::vector<scene::DrawInstance> instances;
	for (int world = 0; world < 2; ++world) {
		for (int row = -6; row <= 6; ++row) {
			for (int column = -10; column <= 10; ++column) {
				scene::DrawInstance tile;
				tile.Source = 100 + instances.size();
				tile.Mesh = card;
				tile.Frame =
					core::CFrame(core::Vector3{float(world * 500 + column * 3), float(row * 3), -20.0f});
				tile.HalfExtent = {1.5f, 1.5f, 0.05f};
				const bool dark = (row + column) % 2 == 0;
				tile.Tint = world == 0 ? core::Color3{dark ? 0.8f : 1.0f, dark ? 0.1f : 0.5f, 0.1f}
									   : core::Color3{0.1f, dark ? 0.2f : 0.6f, dark ? 0.8f : 1.0f};
				tile.CastShadow = false;
				instances.push_back(tile);
			}
		}
	}

	// Four pairs: a sphere (lens table), a square doorway, a torus and a
	// squashed cylinder (marched), mouths A side by side in front of the eye.
	struct Mouth {
		scene::WormholeShape Shape;
		core::Vector3 Size;
		float Squash;
	};
	const std::array<Mouth, 4> mouths{{
		{scene::WormholeShape::Sphere, {1.4f, 1.4f, 1.4f}, 1.0f},
		{scene::WormholeShape::Box, {1.4f, 1.8f, 0.08f}, 1.0f},
		{scene::WormholeShape::Torus, {1.4f, 0.5f, 1.4f}, 1.0f},
		{scene::WormholeShape::Cylinder, {1.1f, 1.1f, 1.0f}, 0.7f},
	}};
	render::SceneTarget target{width, height};
	render::View view;
	view.World = 941;
	view.WorldName = core::Name("wormhole.benchmark.world");
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.0f;
	view.Camera.FarPlane = 1000.0f;
	view.Camera.MaxImageWidth = width;
	view.Camera.MaxImageHeight = height;
	view.CameraFrame = core::CFrame::LookAt({0.0f, 0.5f, 9.0f}, {0.0f, 0.0f, 0.0f});
	view.Instances = instances;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {0.6f, 0.6f, 0.6f};
	for (size_t index = 0; index < mouths.size(); ++index) {
		scene::WormholeState pair;
		pair.FrameA = core::CFrame(core::Vector3{-6.0f + 4.0f * float(index), 0.0f, 0.0f});
		pair.FrameB = core::CFrame(core::Vector3{500.0f - 6.0f + 4.0f * float(index), 0.0f, 0.0f});
		pair.EntityA = 1 + 2 * index;
		pair.EntityB = 2 + 2 * index;
		pair.Shape = mouths[index].Shape;
		pair.Size = mouths[index].Size;
		pair.Depth = 0.3f;
		pair.Squash = mouths[index].Squash;
		pair.Softness = 0.15f;
		view.Lighting.Wormholes[index] = pair;
	}
	view.Lighting.WormholeCount = mouths.size();
	render::test_support::SetWormholeSynchronousBakeForTests(true);

	render::OverlayImage overlay;
	const core::Name lensPass("wormholes");
	const core::Name cubePass("wormholes.cubes");
	double lensMicroseconds = 0.0;
	double cubeMicroseconds = 0.0;
	uint32_t lensSamples = 0;
	uint32_t cubeSamples = 0;
	uint64_t lastTiming = renderer.PassTimingSequence();
	const auto period = std::chrono::microseconds(1000000 / cap);
	auto next = std::chrono::steady_clock::now();
	for (uint32_t frame = 0; frame < frames; ++frame) {
		// The eye drifts so the far cubes refresh on their distance schedule.
		view.CameraFrame =
			core::CFrame::LookAt({0.4f * std::sin(float(frame) * 0.05f), 0.5f, 9.0f}, {0.0f, 0.0f, 0.0f});
		view.Damage.Scene = true;
		(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		const uint64_t sequence = renderer.PassTimingSequence();
		if (sequence != lastTiming && frame > 8) {
			lastTiming = sequence;
			const auto &timings = renderer.PassTimings();
			if (const auto found = timings.find(lensPass.Id()); found != timings.end()) {
				lensMicroseconds += found->second;
				++lensSamples;
			}
			if (const auto found = timings.find(cubePass.Id()); found != timings.end()) {
				cubeMicroseconds += found->second;
				++cubeSamples;
			}
		}
		next += period;
		std::this_thread::sleep_until(next);
	}

	// One more frame with the step counts written instead of colour.
	render::test_support::SetWormholeStepOutputForTests(true);
	renderer.Inspect(core::Name("wormholed"));
	view.Damage.Scene = true;
	(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
	const double steps = MeanSteps(renderer, core::Name("wormholed"), width, height);
	renderer.Inspect({});
	render::test_support::SetWormholeStepOutputForTests(false);
	render::test_support::SetWormholeSynchronousBakeForTests(false);

	std::cout << std::fixed << std::setprecision(3) << "wormhole bench " << width << "x" << height << ", "
			  << mouths.size() << " mouths, " << frames << " frames at <= " << cap << " fps\n"
			  << "  march steps per lensed pixel: " << steps << " (the sphere reads its table: 0 steps)\n"
			  << "  lens pass GPU ms: " << (lensSamples ? lensMicroseconds / lensSamples / 1000.0 : -1.0)
			  << " (" << lensSamples << " frames)\n"
			  << "  cube update GPU ms: " << (cubeSamples ? cubeMicroseconds / cubeSamples / 1000.0 : -1.0)
			  << " (" << cubeSamples << " frames with a refresh)\n";
}
