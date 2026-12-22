// What one view costs the owner thread when its scene is nearly empty.
//
// Every demo pays this before its scene adds anything: preparing the view,
// running the default graph and submitting. The floor is small, so this counts
// the owner thread's user-mode instructions for each `Renderer::Render` call
// (a busy machine moves wall time, not instruction counts). Worker threads and
// the driver's own threads are not counted.
#include <engine/core/FrameGraph.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/SceneTarget.hpp>
#include <engine/render/View.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/testing/Bench.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

#if defined(__linux__)
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

TEST_SUITE_ID("engine.render.bench.view-floor")

namespace {
	using namespace engine;
	constexpr uint32_t WARM_FRAMES = 16;
	constexpr uint32_t FRAMES = 256;

	// This thread's user-mode instruction count, or nothing where the kernel
	// refuses (no perf events, or a paranoid setting above 2). Other profilers
	// on the machine can take the counter away for a while; `Reading` says how
	// long it was actually counting so a partly counted frame can be told apart.
	class Instructions {
	  public:
		struct Reading {
			uint64_t Value = 0;
			uint64_t Enabled = 0;
			uint64_t Running = 0;
		};

		Instructions() {
#if defined(__linux__)
			perf_event_attr attr{};
			attr.type = PERF_TYPE_HARDWARE;
			attr.size = sizeof(attr);
			attr.config = PERF_COUNT_HW_INSTRUCTIONS;
			attr.exclude_kernel = 1;
			attr.exclude_hv = 1;
			attr.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
			Descriptor = static_cast<int>(syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0));
#endif
		}
		~Instructions() {
#if defined(__linux__)
			if (Descriptor >= 0) close(Descriptor);
#endif
		}
		Instructions(const Instructions &) = delete;
		Instructions &operator=(const Instructions &) = delete;

		bool Available() const {
			return Descriptor >= 0;
		}

		Reading Read() const {
			Reading reading;
#if defined(__linux__)
			if (Descriptor >= 0 && read(Descriptor, &reading, sizeof(reading)) != sizeof(reading))
				reading = {};
#endif
			return reading;
		}

	  private:
		int Descriptor = -1;
	};

	struct SpanTotal {
		std::string_view Name;
		double Milliseconds = 0;
	};

	enum class Motion { Still, Moving };

	void Measure(size_t count, Motion motion) {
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
		// On, as in a demo run, so the spans below have readings.
		core::FrameGraph::SetEnabled(true);
		render::Renderer renderer;
		if (!renderer.Initialise(nullptr)) throw std::runtime_error("view floor renderer unavailable");
		auto *device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
		render::SceneTarget target{320, 180};
		render::OverlayImage overlay;
		std::vector<scene::DrawInstance> rows(count);
		for (size_t index = 0; index < count; index++) {
			rows[index].Source = index + 1;
			rows[index].Frame =
				core::CFrame(core::Vector3(static_cast<float>(index % 4) * 3.0f, 0.0f, -10.0f));
		}
		render::View view;
		view.WorldName = core::Name("view-floor-bench");
		view.CameraFrame = core::CFrame::LookAt({0, 4, 10}, {0, 0, -10});
		view.Target = &target;
		view.Instances = rows;
		view.InstanceRevision = 1;

		std::array spans{
			SpanTotal{"Renderer::RenderView"},
			SpanTotal{"ViewPreparation::Begin"},
			SpanTotal{"execute graph"},
			SpanTotal{"shadow pass"},
			SpanTotal{"submit"},
		};
		const Instructions counter;
		// Frames the counter saw from start to end; the rest are left out.
		std::vector<uint64_t> perFrame;
		perFrame.reserve(FRAMES);
		for (uint32_t tick = 0; tick < WARM_FRAMES + FRAMES; tick++) {
			if (motion == Motion::Moving) {
				for (size_t index = 0; index < rows.size(); index++) {
					rows[index].Frame = core::CFrame(
						core::Vector3(
							static_cast<float>(index % 4) * 3.0f, 0.01f * static_cast<float>(tick), -10.0f
						)
					);
				}
				view.InstanceRevision = tick + 1;
			}
			if (!SDL_WaitForGPUIdle(device)) throw std::runtime_error(SDL_GetError());
			const bool measured = tick >= WARM_FRAMES;
			core::FrameGraph::BeginFrame();
			const Instructions::Reading before = counter.Read();
			const auto result = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			const Instructions::Reading after = counter.Read();
			core::FrameGraph::EndFrame();
			if (!result.Submitted) throw std::runtime_error("view floor submission failed");
			if (!measured) continue;
			const uint64_t enabled = after.Enabled - before.Enabled;
			if (enabled != 0 && after.Running - before.Running == enabled)
				perFrame.push_back(after.Value - before.Value);
			for (const auto &span : core::FrameGraph::Spans()) {
				if (span.Reported) continue;
				for (SpanTotal &total : spans) {
					if (span.Name != total.Name) continue;
					total.Milliseconds += span.Milliseconds;
					break;
				}
			}
		}
		// The median, since a frame that meets a driver allocation or a page
		// fault is not the floor.
		std::sort(perFrame.begin(), perFrame.end());
		std::cout << "view-floor rows=" << count << (motion == Motion::Moving ? " moving" : " still")
				  << " frames=" << FRAMES << " extent=320x180";
		if (counter.Available() && !perFrame.empty())
			std::cout << " render_instructions_p50=" << perFrame[perFrame.size() / 2]
					  << " counted_frames=" << perFrame.size();
		else
			std::cout << " render_instructions=unavailable";
		for (const SpanTotal &total : spans) {
			std::cout << " \"" << total.Name << "\"_us=" << total.Milliseconds * 1000.0 / FRAMES;
		}
		std::cout << '\n';
		testing::Consume(perFrame.data());
	}
}

BENCH("View floor · empty scene · one 320x180 view", 1) {
	Measure(0, Motion::Still);
}

BENCH("View floor · 16 still rows · one 320x180 view", 1) {
	Measure(16, Motion::Still);
}

BENCH("View floor · 16 moving rows · one 320x180 view", 1) {
	Measure(16, Motion::Moving);
}
