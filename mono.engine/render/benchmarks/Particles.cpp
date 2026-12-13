// Real ordinary-emitter recording cost, with GPU waits outside the CPU spans.
#include "RenderHookNames.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Bench.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.bench.particles")

namespace {
	using namespace engine;
	using Clock = std::chrono::steady_clock;
	constexpr uint32_t FRAMES = 16;

	struct ParticleFixture {
		ecs::Store World{"ordinary-particle-bench"};
		render::WorldViewFrame Frame;
		render::WorldCameraFrame Camera;
		render::WorldViewBinding Binding;
		render::View View;
		std::vector<ecs::Entity> Emitters;

		ParticleFixture(uint32_t count, float rate, float lifetime) {
			scene::RegisterSceneClasses();
			effects::RegisterEffectClasses();
			const auto workspace = scene::InstallServices(World);
			const auto slotsPerEmitter = static_cast<uint32_t>(std::ceil(rate * lifetime)) + 1;
			effects::InstallParticles(World, count * slotsPerEmitter);
			World.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
			const auto emitterClass = ecs::Classes::Find(core::Name("ParticleEmitter"));
			for (uint32_t index = 0; index < count; ++index) {
				scene::PartDesc host;
				host.Simulated = false;
				host.Frame.Position = {float(index % 320) * 2, 0, -float(index / 320) * 2};
				const auto part = scene::MakePart(World, host);
				if (!World.SetParent(part, workspace)) throw std::runtime_error("host parent refused");
				const auto emitter = World.CreateInstance(emitterClass);
				if (!World.SetParent(emitter, part)) throw std::runtime_error("emitter parent refused");
				auto *settings = World.GetMutable<effects::ParticleEmitter>(emitter);
				settings->Rate = rate;
				settings->Lifetime = {lifetime, lifetime};
				settings->Speed = {1, 3};
				settings->Acceleration = {0, -4, 0};
				Emitters.push_back(emitter);
			}
			effects::RefreshEmitters(World);
			Binding.Name = core::Name(World.Name());
			Binding.Identity = World.Identity();
			Binding.World = World.Identity();
			View.CameraFrame = core::CFrame::LookAt({320, 260, 450}, {320, 0, -150});
			View.Camera.FarPlane = 4000;
		}
		void Advance(uint32_t changed, uint32_t tick) {
			World.ClearChanges();
			for (uint32_t index = 0; index < changed; ++index) {
				auto *settings = World.GetMutable<effects::ParticleEmitter>(Emitters[index]);
				settings->Acceleration.X = (tick & 1u) == 0 ? .25f : -.25f;
			}
			effects::RefreshEmitters(World);
			effects::StepParticles(World, 1.0f / 60.0f);
			World.AdvanceTick(1.0f / 60.0f);
			render::CollectWorldView(World, Binding.Name, Frame);
			if (!render::BindWorldView(Frame, Camera, Binding, View))
				throw std::runtime_error("particle view binding refused");
		}
	};

	struct CpuSpanTotal {
		std::string_view Name;
		std::string_view Prefix;
		bool Inclusive;
		bool Self;
		double Milliseconds = 0;
		double SelfMilliseconds = 0;
		uint64_t Occurrences = 0;
	};

	void Measure(uint32_t count, uint32_t changed, float rate = 5, float lifetime = 1) {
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
		if (!renderer.Initialise(nullptr)) throw std::runtime_error("particle renderer unavailable");
		if (!renderer.Capabilities().HasCompute) throw std::runtime_error("particle compute unavailable");
		renderer.SetProfiling(render::ProfilingTier::Full);
		auto *device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
		render::SceneTarget target{960, 540};
		render::OverlayImage overlay;
		ParticleFixture fixture(count, rate, lifetime);
		fixture.View.Target = &target;
		// The upload budget admits at most 2,048 emitter rows per frame. Finish
		// admission and fill each emission ring, then allow a second of steady
		// retirement before measuring. Keep the existing two-second minimum.
		const auto admissionFrames = (count + 2047) / 2048;
		const auto warmFrames =
			std::max(120u, static_cast<uint32_t>(std::ceil(lifetime * 60)) + admissionFrames + 60);
		for (uint32_t tick = 0; tick < warmFrames; ++tick) {
			fixture.Advance(0, tick);
			if (!SDL_WaitForGPUIdle(device)) throw std::runtime_error(SDL_GetError());
			const auto result = renderer.Render(std::span(&fixture.View, 1), overlay, nullptr, false);
			if (!result.Submitted) throw std::runtime_error("particle warm-up submission failed");
		}
		static const core::Name STEP_PASS("particle-step");
		static const core::Name TRANSPARENT_PASS("transparent");
		uint64_t recording = 0;
		double gpuStep = 0, gpuTransparent = 0;
		std::array cpuSpans{
			CpuSpanTotal{"prepare particles", "cpu_prepare", true, true},
			CpuSpanTotal{"particles.step", "cpu_particle_step", true, true},
			CpuSpanTotal{"draw particles", "cpu_particle_draw", false, true},
			CpuSpanTotal{"particles.draw plan", "cpu_particle_draw_plan", true, false},
			CpuSpanTotal{"FrameBatch::plan pipelines", "cpu_pipeline_plan", true, false},
			CpuSpanTotal{"submit.scene", "cpu_scene_submit", true, false},
			CpuSpanTotal{"FrameBatch::submit command", "cpu_batch_submit_scope", true, false},
		};
		size_t droppedProfileSpans = 0;
		uint32_t timestamps = 0, particles = 0, drawn = 0, dispatches = 0;
		const auto heapBefore = renderer.MemoryStatistics();
		render::RenderCounterReader work(renderer);
		render::RenderPassTimes times(renderer);
		for (uint32_t tick = 0; tick < FRAMES; ++tick) {
			fixture.Advance(changed, tick);
			if (!SDL_WaitForGPUIdle(device)) throw std::runtime_error(SDL_GetError());
			core::FrameGraph::BeginFrame();
			const auto started = Clock::now();
			const auto result = renderer.Render(std::span(&fixture.View, 1), overlay, nullptr, false);
			recording += static_cast<uint64_t>(
				std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - started).count()
			);
			core::FrameGraph::EndFrame();
			if (!result.Submitted) throw std::runtime_error("particle measured submission failed");
			particles = result.Particles;
			drawn = result.ParticlesDrawn;
			dispatches += result.ComputeDispatches;
			droppedProfileSpans += core::FrameGraph::Dropped();
			for (const auto &span : core::FrameGraph::Spans()) {
				if (span.Reported || span.Category != core::ProfileCategory::Render) continue;
				for (auto &total : cpuSpans) {
					if (span.Name != total.Name) continue;
					total.Milliseconds += span.Milliseconds;
					total.SelfMilliseconds += span.SelfMilliseconds;
					++total.Occurrences;
					break;
				}
			}
			work.Update();
			const double step = times.Update() ? times.Gpu(STEP_PASS) : 0.0;
			if (const double transparent = times.Gpu(TRANSPARENT_PASS); step > 0 && transparent > 0) {
				gpuStep += step * 1000.0;
				gpuTransparent += transparent * 1000.0;
				++timestamps;
			}
		}
		const auto heapAfter = renderer.MemoryStatistics();
		if (std::getenv("MONO_ORDINARY_PARTICLE_REPORT") != nullptr) {
			std::cout << "ordinary-particle-report emitters=" << count << " changed=" << changed
					  << " rate=" << rate << " lifetime=" << lifetime << " warm_frames=" << warmFrames
					  << " slots_per_emitter=" << particles / count << " slots=" << particles
					  << " drawn=" << drawn << " frames=" << FRAMES
					  << " cameras=1 extent=960x540 cpu_record_ns=" << recording / FRAMES;
			// Durations are per measured frame; retained occurrence counts expose
			// absent spans. The batch submit scope can be only an ownership check.
			for (const auto &total : cpuSpans) {
				if (total.Inclusive)
					std::cout << ' ' << total.Prefix << "_us=" << total.Milliseconds * 1000 / FRAMES;
				if (total.Self)
					std::cout << ' ' << total.Prefix << "_self_us=" << total.SelfMilliseconds * 1000 / FRAMES;
				std::cout << ' ' << total.Prefix << "_spans=" << total.Occurrences;
			}
			std::cout
				<< " cpu_profile_dropped_spans=" << droppedProfileSpans << " gpu_timing_reads=" << timestamps
				<< " gpu_step_us=" << (timestamps == 0 ? 0 : gpuStep / timestamps)
				<< " gpu_transparent_us=" << (timestamps == 0 ? 0 : gpuTransparent / timestamps)
				<< " dispatches=" << dispatches
				<< " work_upload_bytes=" << work[render::RenderCounter::ParticlesWorkUploadBytes]
				<< " emit_work_upload_bytes=" << work[render::RenderCounter::ParticlesEmitWorkUploadBytes]
				<< " emission_dispatch_lanes=" << work[render::RenderCounter::ParticlesEmissionDispatchLanes]
				<< " integration_dispatch_lanes="
				<< work[render::RenderCounter::ParticlesIntegrationDispatchLanes]
				<< " parameter_upload_bytes=" << work[render::RenderCounter::ParticlesParameterUploadBytes]
				<< " curve_upload_bytes=" << work[render::RenderCounter::ParticlesCurveUploadBytes]
				<< " gpu_allocated_bytes=" << heapAfter.AllocatedBytes - heapBefore.AllocatedBytes
				<< " gpu_live_bytes=" << heapAfter.LiveBytes
				<< render::bench::HookNames(
					   {render::RenderBoundary::PassGpu, render::RenderBoundary::Particles}
				   )
				<< '\n';
		}
		testing::Consume(particles);
		renderer.Shutdown();
	}
}

BENCH("Ordinary particles | 1k emitters | unchanged", FRAMES) {
	Measure(1'000, 0);
}
BENCH("Ordinary particles | 10k emitters | unchanged", FRAMES) {
	Measure(10'000, 0);
}
BENCH("Ordinary particles | 100k emitters | unchanged", FRAMES) {
	Measure(100'000, 0);
}
BENCH("Ordinary particles | 10k emitters | one changed", FRAMES) {
	Measure(10'000, 1);
}
BENCH("Ordinary particles | 10k emitters | 101 slots | unchanged", FRAMES) {
	Measure(10'000, 0, 20, 5);
}
