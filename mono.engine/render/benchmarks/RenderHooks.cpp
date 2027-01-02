// What the `render` hook family costs the recording thread: the same headless
// frame with the family off and on, in alternating blocks, so drift in the
// machine lands on both sides.
//
// Device work is opt-in (MONO_RENDER_HOOK_BENCH=1, `just bench suite.engine.render.bench.render-hooks`) so
// CPU benchmark batches stay headless. Frames are paced to a capped rate.

#include "RenderHookNames.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/testing/Bench.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.render.bench.render-hooks")

namespace {
	using namespace engine;
	using Clock = std::chrono::steady_clock;

	constexpr size_t BLOCKS = 8;
	constexpr size_t FRAMES_PER_BLOCK = 60;
	constexpr size_t WARM_FRAMES = 60;
	constexpr auto PERIOD = std::chrono::microseconds(1'000'000 / 60);

	double At(std::vector<double> samples, size_t percent) {
		std::ranges::sort(samples);
		return samples[(samples.size() - 1) * percent / 100];
	}

	std::vector<scene::DrawInstance> Boxes(core::Name mesh) {
		std::vector<scene::DrawInstance> boxes;
		for (int row = 0; row < 40; row++) {
			for (int column = 0; column < 50; column++) {
				scene::DrawInstance box;
				box.Source = 1 + boxes.size();
				box.Mesh = mesh;
				box.Frame = core::CFrame(core::Vector3{float(column - 25), float(row - 20), -30.0f});
				box.HalfExtent = {0.4f, 0.4f, 0.4f};
				boxes.push_back(box);
			}
		}
		return boxes;
	}
}

BENCH("an off hook family asked at a boundary", 1'000'000) {
	static core::HookSwitch hooks;
	uint64_t on = 0;
	for (size_t index = 0; index < 1'000'000; index++) {
		engine::testing::Consume(hooks);
		on += hooks.Has(core::HookFamily::Render);
	}
	engine::testing::Consume(on);
}

BENCH("render hook family off and on | 2000 boxes, two views", 1) {
	const char *enabled = std::getenv("MONO_RENDER_HOOK_BENCH");
	if (!enabled || std::string_view(enabled) != "1") return;
	if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
	struct VideoLifetime {
		~VideoLifetime() {
			SDL_QuitSubSystem(SDL_INIT_VIDEO);
		}
	} video;
	render::Renderer renderer;
	if (!renderer.Initialise(nullptr)) throw std::runtime_error(SDL_GetError());

	const core::Name card("render-hooks.bench.card");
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
	const std::vector<scene::DrawInstance> boxes = Boxes(card);
	const render::SceneTarget target{1280, 720};
	std::array<render::View, 2> views;
	for (size_t slot = 0; slot < views.size(); slot++) {
		views[slot].World = 771;
		views[slot].WorldName = core::Name("render-hooks.bench");
		views[slot].Slot = slot;
		views[slot].Target = &target;
		views[slot].Instances = boxes;
	}

	render::OverlayImage overlay;
	auto next = Clock::now();
	const auto draw = [&] {
		for (render::View &view : views)
			view.Damage.Scene = true;
		const auto began = Clock::now();
		const bool submitted = renderer.Render(views, overlay, nullptr, false).Submitted;
		const double milliseconds = std::chrono::duration<double, std::milli>(Clock::now() - began).count();
		if (!submitted) throw std::runtime_error("bench frame was not submitted");
		next = std::max(next + PERIOD, Clock::now());
		std::this_thread::sleep_until(next);
		return milliseconds;
	};
	for (size_t frame = 0; frame < WARM_FRAMES; frame++)
		(void)draw();

	std::array<std::vector<double>, 2> times;
	size_t records = 0;
	for (size_t block = 0; block < BLOCKS; block++) {
		const bool on = block % 2 == 1;
		std::optional<render::RenderHookScope> scope;
		if (on) scope.emplace(renderer);
		for (size_t frame = 0; frame < FRAMES_PER_BLOCK; frame++)
			times[on].push_back(draw());
		if (on)
			records +=
				render::RenderNodeRecords(renderer).size() + render::RenderStageRecords(renderer).size();
	}
	renderer.Shutdown();

	const double off = At(times[0], 50);
	const double on = At(times[1], 50);
	std::cout << std::fixed << std::setprecision(3) << "render hooks bench 1280x720, " << boxes.size()
			  << " boxes, " << views.size() << " views, " << times[0].size() << " frames each at <= 60 fps"
			  << render::bench::HookNames(
					 {render::RenderBoundary::Frame,
					  render::RenderBoundary::View,
					  render::RenderBoundary::Node,
					  render::RenderBoundary::Pass}
				 )
			  << "\n  Render CPU ms with the family off: p50 " << off << ", p95 " << At(times[0], 95)
			  << "\n  Render CPU ms with the family on:  p50 " << on << ", p95 " << At(times[1], 95)
			  << "\n  p50 difference: " << (on - off) * 1000.0 << " us, " << (on - off) / off * 100.0
			  << " %, " << records / (BLOCKS / 2) << " records held after " << FRAMES_PER_BLOCK
			  << " frames\n";
}
