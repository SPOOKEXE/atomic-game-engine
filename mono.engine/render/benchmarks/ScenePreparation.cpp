// Owner-thread scene preparation for 100,000 rows that all move every frame,
// the shape of StressPhysics, through a headless renderer and one small view.
#include <engine/core/FrameGraph.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/SceneTarget.hpp>
#include <engine/render/View.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/testing/Bench.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.bench.scene-preparation")

namespace {
	using namespace engine;
	using Clock = std::chrono::steady_clock;
	constexpr uint32_t WARM_FRAMES = 8;
	constexpr uint32_t FRAMES = 32;
	constexpr uint32_t SIDE = 317;

	struct SpanTotal {
		std::string_view Name;
		double Milliseconds = 0;
		uint64_t Occurrences = 0;
	};

	// Every row moves and turns a little each frame, as falling physics blocks do.
	void Move(std::vector<scene::DrawInstance> &rows, uint32_t tick) {
		const float wave = 0.01f * static_cast<float>(tick);
		for (size_t index = 0; index < rows.size(); index++) {
			const float x = static_cast<float>(index % SIDE) * 2.0f;
			const float z = -static_cast<float>(index / SIDE) * 2.0f;
			const float y = std::sin(wave + static_cast<float>(index) * 0.001f);
			rows[index].Frame =
				core::CFrame(core::Vector3(x, y, z)) * core::CFrame::Angles(wave, wave * 0.5f, 0.0f);
		}
	}

	void Measure(size_t count) {
		if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
		struct VideoQuit {
			~VideoQuit() {
				SDL_QuitSubSystem(SDL_INIT_VIDEO);
			}
		} videoQuit;
		const bool profiling = core::FrameGraph::IsEnabled();
		struct ProfileRestore {
			bool Enabled;
			~ProfileRestore() {
				core::FrameGraph::SetEnabled(Enabled);
			}
		} restore{profiling};
		core::FrameGraph::SetEnabled(true);
		render::Renderer renderer;
		if (!renderer.Initialise(nullptr)) throw std::runtime_error("scene preparation renderer unavailable");
		auto *device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
		render::SceneTarget target{320, 180};
		render::OverlayImage overlay;
		std::vector<scene::DrawInstance> rows(count);
		for (size_t index = 0; index < count; index++) {
			rows[index].Source = index + 1;
		}
		render::View view;
		view.WorldName = core::Name("scene-preparation-bench");
		view.CameraFrame = core::CFrame::LookAt({316, 220, 200}, {316, 0, -316});
		view.Camera.FarPlane = 4000;
		view.Target = &target;
		view.Instances = rows;

		std::array spans{
			SpanTotal{"Renderer::RenderView"},
			SpanTotal{"ViewPreparation::Begin"},
			SpanTotal{"inspect scene instances"},
			SpanTotal{"copy scene instances"},
			SpanTotal{"order scene"},
			SpanTotal{"entity nodes"},
			SpanTotal{"group looks"},
			SpanTotal{"pack instances"},
			SpanTotal{"prepare instance metadata"},
			SpanTotal{"resolve resident instances"},
			SpanTotal{"resident.scene"},
			SpanTotal{"resident.scene.parallel probe"},
			SpanTotal{"resident.scene.parallel finish"},
			SpanTotal{"resident.camera"},
			SpanTotal{"ensure instance capacity"},
			SpanTotal{"stage resident instances"},
		};
		uint64_t renderNs = 0;
		for (uint32_t tick = 0; tick < WARM_FRAMES + FRAMES; tick++) {
			Move(rows, tick);
			view.InstanceRevision = tick + 1;
			if (!SDL_WaitForGPUIdle(device)) throw std::runtime_error(SDL_GetError());
			const bool measured = tick >= WARM_FRAMES;
			core::FrameGraph::BeginFrame();
			const auto started = Clock::now();
			const auto result = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			const auto elapsed = Clock::now() - started;
			core::FrameGraph::EndFrame();
			if (!result.Submitted) throw std::runtime_error("scene preparation submission failed");
			if (!measured) continue;
			renderNs += static_cast<uint64_t>(std::chrono::nanoseconds(elapsed).count());
			for (const auto &span : core::FrameGraph::Spans()) {
				if (span.Reported) continue;
				for (SpanTotal &total : spans) {
					if (span.Name != total.Name) continue;
					total.Milliseconds += span.Milliseconds;
					++total.Occurrences;
					break;
				}
			}
		}
		std::cout << "scene-preparation rows=" << count << " frames=" << FRAMES
				  << " extent=320x180 render_us=" << static_cast<double>(renderNs) / 1000.0 / FRAMES;
		for (const SpanTotal &total : spans) {
			std::cout << " \"" << total.Name << "\"_us=" << total.Milliseconds * 1000.0 / FRAMES;
		}
		std::cout << '\n';
		testing::Consume(renderNs);
	}
}

BENCH("Scene preparation · 100,000 moving rows · one 320x180 view", 1) {
	Measure(100'000);
}

BENCH("Scene preparation · 10,000 moving rows · one 320x180 view", 1) {
	Measure(10'000);
}
