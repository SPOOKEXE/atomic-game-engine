#include "weather/WeatherGpu.hpp"

#include "RayConsumerProfile.hpp"
#include "RendererTestHooks.hpp"

#include <engine/render/Renderer.hpp>
#include <engine/testing/Bench.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.render.bench.weather-gpu")

BENCH("weather descriptor CPU preparation and bounded full-field grid", 1000) {
	engine::scene::WeatherCompute controls;
	const auto compiled = engine::weather::Compile(controls);
	if (!compiled) return;
	const auto anchor = engine::weather::InitialAnchor(compiled->Definition);
	for (uint32_t iteration = 0; iteration < 1000; ++iteration) {
		const auto grid = engine::render::WeatherGridOf(controls);
		const auto time = engine::weather::ResolveTime(anchor, (uint64_t{1} << 60) + iteration);
		if (grid && time)
			engine::testing::Consume(
				engine::render::WeatherSignature(
					engine::render::WeatherUniformsOf(compiled->Definition, *time, *grid)
				)
			);
	}
}

namespace {
	using namespace engine;
	constexpr uint32_t DEFAULT_PHASE_FRAMES = 512;
	constexpr uint32_t MAINTENANCE_FRAMES = 96;
	constexpr std::array<const char *, 7> WEATHER_PASSES{
		"weather-clock",
		"weather-field",
		"weather-summary",
		"weather-integrate",
		"weather-history",
		"weather-reconstruct",
		"weather-shadow-map"
	};
	using render::RenderCounter;
	constexpr std::array WEATHER_WORK{
		RenderCounter::WeatherFieldDispatches,	  RenderCounter::WeatherSummaryDispatches,
		RenderCounter::WeatherRayDispatches,	  RenderCounter::WeatherShadowDispatches,
		RenderCounter::WeatherTemporalDispatches, RenderCounter::WeatherReconstructDispatches,
		RenderCounter::WeatherGeneratedBytes,	  RenderCounter::WeatherPageUploadBytes,
		RenderCounter::WeatherHistoryCopyBytes,	  RenderCounter::WeatherHistorySamples,
		RenderCounter::WeatherHistoryResets,	  RenderCounter::WeatherFieldCacheHits,
		RenderCounter::WeatherSummaryCacheHits,	  RenderCounter::WeatherShadowCacheHits,
		RenderCounter::WeatherResidencyCacheHits, RenderCounter::WeatherGeneratedCells,
		RenderCounter::WeatherRayPixels,		  RenderCounter::WeatherShadowTexels,
		RenderCounter::WeatherPageUploads,		  RenderCounter::WeatherResidentBricks,
		RenderCounter::WeatherClockDispatches,	  RenderCounter::WeatherClockAnchors,
		RenderCounter::WeatherClockAdvances,	  RenderCounter::WeatherClockCacheHits,
		RenderCounter::WeatherClockUniformBytes,
	};
	constexpr std::array DISPATCH_COUNTERS{
		RenderCounter::WeatherFieldDispatches,
		RenderCounter::WeatherSummaryDispatches,
		RenderCounter::WeatherPageUploads,
		RenderCounter::WeatherClockDispatches,
	};

	// A counter's name in the report: its metric name without the module.
	std::string_view WorkName(RenderCounter counter) {
		return render::Describe(counter).substr(sizeof("render.weather.") - 1);
	}

	uint32_t BenchmarkExtent(const char *name, uint32_t fallback, uint32_t maximum) {
		const char *configured = std::getenv(name);
		if (!configured) return fallback;
		const std::string_view text(configured);
		uint32_t extent = 0;
		const auto parsed = std::from_chars(text.data(), text.data() + text.size(), extent, 10);
		if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || extent == 0 ||
			extent > maximum)
			throw std::runtime_error(
				std::string(name) + " must be a decimal integer in 1.." + std::to_string(maximum)
			);
		return extent;
	}

	uint64_t BenchmarkTick(const char *name, uint64_t fallback, uint32_t phaseFrames) {
		const char *configured = std::getenv(name);
		if (!configured) return fallback;
		const std::string_view text(configured);
		uint64_t tick = 0;
		const auto parsed = std::from_chars(text.data(), text.data() + text.size(), tick, 10);
		const uint64_t maximum = std::numeric_limits<uint64_t>::max() - phaseFrames;
		if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || tick > maximum)
			throw std::runtime_error(
				std::string(name) + " must be a decimal uint64 no greater than " + std::to_string(maximum) +
				" so the advancing phase cannot overflow"
			);
		return tick;
	}

	struct PassTiming {
		double Microseconds = 0;
		uint32_t Samples = 0;
		std::vector<uint64_t> Nanoseconds;
	};
	struct WeatherPhase {
		const char *Name = "cold";
		const char *Role = "first_submission";
		bool TailEvidenceInsufficient = false;
		uint32_t Frames = 0;
		int64_t RecordingNanoseconds = 0;
		uint64_t CounterObserverNanoseconds = 0;
		uint64_t SubmittedComputeDispatches = 0;
		std::array<PassTiming, WEATHER_PASSES.size()> Timings{};
		std::array<double, WEATHER_WORK.size()> Before{};
		std::array<double, WEATHER_WORK.size()> After{};
		render::GpuMemoryStatistics InitialHeap;
		render::GpuMemoryStatistics FinalHeap;
		core::HeapTotals CpuBefore, CpuAfter;
		std::vector<uint64_t> RecordingSamples, CompletionSamples;
		std::chrono::steady_clock::time_point LastStarted;
		struct CounterEvent {
			uint32_t Frame = 0;
			uint64_t Tick = 0;
			std::array<double, DISPATCH_COUNTERS.size()> Deltas{};
		};
		std::array<CounterEvent, 16> CounterEvents{};
		size_t CounterEventCount = 0;
		uint64_t CounterEventTotal = 0, CounterEventDropped = 0;
	};

	template <size_t COUNT>
	std::array<double, COUNT>
	ReadCounters(render::RenderCounterReader &work, const std::array<RenderCounter, COUNT> &counters) {
		std::array<double, COUNT> values{};
		for (size_t index = 0; index < COUNT; ++index)
			values[index] = static_cast<double>(work[counters[index]]);
		return values;
	}

	double PhaseWork(const WeatherPhase &phase, RenderCounter counter) {
		for (size_t index = 0; index < WEATHER_WORK.size(); ++index)
			if (counter == WEATHER_WORK[index]) return phase.After[index] - phase.Before[index];
		return 0;
	}

	void PrintCount(std::ostream &out, double count) {
		const auto flags = out.flags();
		const auto precision = out.precision();
		out << std::fixed << std::setprecision(0) << count;
		out.flags(flags);
		out.precision(precision);
	}

	bool ValidateWeatherPhases(
		const std::array<WeatherPhase, 4> &phases, bool inactive, std::string_view scenario
	) {
		bool valid = true;
		const auto expect = [&](const WeatherPhase &phase, RenderCounter counter, bool positive) {
			const double observed = PhaseWork(phase, counter);
			if (positive ? observed > 0 : observed == 0) return;
			std::cerr << "weather-gpu workload refused: scenario=" << scenario << " phase=" << phase.Name
					  << " counter=" << WorkName(counter) << " expected=" << (positive ? "positive" : "zero")
					  << " observed=";
			PrintCount(std::cerr, observed);
			std::cerr << '\n';
			valid = false;
		};
		if (inactive) {
			for (const auto &phase : phases)
				for (const RenderCounter counter :
					 {RenderCounter::WeatherClockDispatches,
					  RenderCounter::WeatherFieldDispatches,
					  RenderCounter::WeatherSummaryDispatches,
					  RenderCounter::WeatherRayDispatches,
					  RenderCounter::WeatherShadowDispatches})
					expect(phase, counter, false);
			return valid;
		}
		// Work counters remain required even when completed device timestamps are unavailable.
		for (const RenderCounter counter :
			 {RenderCounter::WeatherClockDispatches,
			  RenderCounter::WeatherClockAnchors,
			  RenderCounter::WeatherFieldDispatches,
			  RenderCounter::WeatherSummaryDispatches,
			  RenderCounter::WeatherRayDispatches,
			  RenderCounter::WeatherShadowDispatches})
			expect(phases[0], counter, true);
		expect(phases[1], RenderCounter::WeatherClockDispatches, false);
		expect(phases[1], RenderCounter::WeatherClockCacheHits, true);
		expect(phases[1], RenderCounter::WeatherFieldCacheHits, true);
		expect(phases[1], RenderCounter::WeatherRayDispatches, true);
		expect(phases[1], RenderCounter::WeatherSummaryCacheHits, true);
		for (const RenderCounter counter :
			 {RenderCounter::WeatherClockDispatches, RenderCounter::WeatherFieldDispatches})
			expect(phases[2], counter, false);
		for (const RenderCounter counter :
			 {RenderCounter::WeatherClockCacheHits,
			  RenderCounter::WeatherFieldCacheHits,
			  RenderCounter::WeatherRayDispatches})
			expect(phases[2], counter, true);
		for (const RenderCounter counter :
			 {RenderCounter::WeatherClockDispatches,
			  RenderCounter::WeatherClockAdvances,
			  RenderCounter::WeatherFieldDispatches,
			  RenderCounter::WeatherSummaryDispatches,
			  RenderCounter::WeatherRayDispatches})
			expect(phases[3], counter, true);
		return valid;
	}

	void PrintPhase(const WeatherPhase &phase, std::ostream &out) {
		out << "weather-gpu phase=" << phase.Name << " role=" << phase.Role << " frames=" << phase.Frames
			<< " cpu_record_ns=" << phase.RecordingNanoseconds / std::max(phase.Frames, 1u)
			<< " counter_observer_cpu_ns=" << phase.CounterObserverNanoseconds
			<< " cpu_record_excludes_observer=1 completion_includes_post_observer=1"
			<< " submitted_compute_dispatches=" << phase.SubmittedComputeDispatches;
		if (phase.TailEvidenceInsufficient) out << " tail_evidence=insufficient";
		for (size_t index = 0; index < WEATHER_PASSES.size(); ++index) {
			const auto &timing = phase.Timings[index];
			out << " gpu_" << WEATHER_PASSES[index] << "_us=";
			if (timing.Samples)
				out << timing.Microseconds / timing.Samples;
			else
				out << "unavailable";
			out << " gpu_" << WEATHER_PASSES[index] << "_samples=" << timing.Samples;
			ray_consumer_bench::PrintTails(WEATHER_PASSES[index], timing.Nanoseconds, out);
		}
		for (size_t index = 0; index < WEATHER_WORK.size(); ++index) {
			out << ' ' << WorkName(WEATHER_WORK[index]) << "=";
			PrintCount(out, phase.After[index] - phase.Before[index]);
		}
		out << " live_bytes=" << phase.FinalHeap.LiveBytes << " peak_bytes=" << phase.FinalHeap.PeakBytes
			<< " allocated_bytes=" << phase.FinalHeap.AllocatedBytes - phase.InitialHeap.AllocatedBytes
			<< " released_bytes=" << phase.FinalHeap.ReleasedBytes - phase.InitialHeap.ReleasedBytes
			<< " buffer_bytes=" << phase.FinalHeap.BufferBytes
			<< " transfer_bytes=" << phase.FinalHeap.TransferBufferBytes
			<< " texture_bytes=" << phase.FinalHeap.TextureBytes
			<< " live_buffers=" << phase.FinalHeap.Buffers
			<< " live_transfers=" << phase.FinalHeap.TransferBuffers
			<< " live_textures=" << phase.FinalHeap.Textures
			<< " counter_events_total=" << phase.CounterEventTotal
			<< " counter_events_dropped=" << phase.CounterEventDropped
			<< " created_buffers=" << phase.FinalHeap.BufferAllocations - phase.InitialHeap.BufferAllocations
			<< " created_transfers="
			<< phase.FinalHeap.TransferBufferAllocations - phase.InitialHeap.TransferBufferAllocations
			<< " created_textures="
			<< phase.FinalHeap.TextureAllocations - phase.InitialHeap.TextureAllocations
			<< " memory=logical_payload_not_driver_commitment gpu_sampling=renderer_schedule_actual_counts";
		ray_consumer_bench::PrintTails("recording", phase.RecordingSamples, out);
		ray_consumer_bench::PrintTails("completion", phase.CompletionSamples, out);
		out << " cpu_heap=" << (core::HeapProfile::IsCompiledIn() ? "available" : "unavailable");
		if (core::HeapProfile::IsCompiledIn())
			out << " cpu_allocated_bytes=" << phase.CpuAfter.TotalBytes - phase.CpuBefore.TotalBytes
				<< " cpu_allocated_blocks=" << phase.CpuAfter.TotalBlocks - phase.CpuBefore.TotalBlocks
				<< " cpu_live_bytes_entry=" << phase.CpuBefore.LiveBytes
				<< " cpu_live_blocks_entry=" << phase.CpuBefore.LiveBlocks
				<< " cpu_live_bytes_end=" << phase.CpuAfter.LiveBytes
				<< " cpu_live_blocks_end=" << phase.CpuAfter.LiveBlocks
				<< " cpu_process_lifetime_peak_bytes=" << phase.CpuAfter.PeakBytes
				<< " profiler_overhead_bytes=" << phase.CpuAfter.OverheadBytes
				<< " block_overhead_bytes=" << core::HeapProfile::BlockOverhead()
				<< " dropped_scopes_delta=" << phase.CpuAfter.DroppedScopes - phase.CpuBefore.DroppedScopes
				<< " foreign_frees_delta=" << phase.CpuAfter.ForeignFrees - phase.CpuBefore.ForeignFrees
				<< " cpu_interval_peak=unavailable"
				<< " cpu_peak_basis=process_lifetime_including_setup_and_prior_phases"
				<< " cpu_memory_basis=tracked_cpp_requested_payload timing_valid=0";
		out << '\n';
	}
	void PrintCounterEvents(const std::array<WeatherPhase, 4> &phases, std::ostream &out) {
		for (const auto &phase : phases) {
			out << "weather-gpu-counter-events phase=" << phase.Name << " total=" << phase.CounterEventTotal
				<< " captured=" << phase.CounterEventCount << " dropped=" << phase.CounterEventDropped
				<< '\n';
			for (size_t eventIndex = 0; eventIndex < phase.CounterEventCount; ++eventIndex) {
				const auto &event = phase.CounterEvents[eventIndex];
				out << "weather-gpu-counter-event phase=" << phase.Name << " frame_0based=" << event.Frame
					<< " tick=" << event.Tick;
				for (size_t counter = 0; counter < DISPATCH_COUNTERS.size(); ++counter) {
					out << ' ' << WorkName(DISPATCH_COUNTERS[counter]) << '=';
					PrintCount(out, event.Deltas[counter]);
				}
				out << '\n';
			}
		}
	}
}

BENCH("opt-in weather device scenario CPU harness", 1) {
	using namespace engine;
	// Device checks remain opt-in so ordinary CPU benchmark batches stay headless.
	const char *enabled = std::getenv("MONO_WEATHER_GPU_BENCH");
	if (!enabled || std::string_view(enabled) != "1") return;
	uint32_t width = 1920;
	uint32_t height = 1080;
	uint32_t shadowResolution = 256;
	uint64_t initialTick = 0;
	uint32_t phaseFrames = DEFAULT_PHASE_FRAMES;
	// A second view halves the strength of its cloud shadows, so it needs its own map.
	uint32_t viewCount = 1;
	// How tall the cloud layer is: a storm that reaches from 1 to 11 km is 10000.
	uint32_t thickness = uint32_t(engine::scene::WeatherCompute{}.ThicknessMetres);
	// The usual view looks down at the ground. The sky view fills the image with cloud.
	bool sky = false;
	bool diagnostics = false;
	const auto scenario =
		ray_consumer_bench::Setting("MONO_WEATHER_GPU_BENCH_SCENE", std::string_view("simple"));
	if (scenario != "inactive" && scenario != "empty" && scenario != "simple" && scenario != "complex" &&
		scenario != "busy")
		throw std::runtime_error("unknown weather GPU benchmark scene");
	// The cloud preset shapes the shadow march: stratus fills a third of the layer.
	const auto profile =
		ray_consumer_bench::Setting("MONO_WEATHER_GPU_BENCH_PROFILE", std::string_view("cumulus"));
	constexpr std::array<std::string_view, 4> PROFILES{"cumulus", "stratus", "storm", "voxel"};
	const auto profileIndex = std::ranges::find(PROFILES, profile) - PROFILES.begin();
	if (profileIndex == std::ssize(PROFILES))
		throw std::runtime_error("unknown weather GPU benchmark profile");
	try {
		const char *configuredDiagnostics = std::getenv("MONO_WEATHER_GPU_BENCH_DIAGNOSTICS");
		const std::string_view diagnosticsText = configuredDiagnostics ? configuredDiagnostics : "0";
		if (diagnosticsText != "0" && diagnosticsText != "1")
			throw std::runtime_error("MONO_WEATHER_GPU_BENCH_DIAGNOSTICS must be 0 or 1");
		diagnostics = diagnosticsText == "1";
		const auto camera =
			ray_consumer_bench::Setting("MONO_WEATHER_GPU_BENCH_CAMERA", std::string_view("ground"));
		if (camera != "ground" && camera != "sky")
			throw std::runtime_error("MONO_WEATHER_GPU_BENCH_CAMERA must be ground or sky");
		sky = camera == "sky";
		width = BenchmarkExtent("MONO_WEATHER_GPU_BENCH_WIDTH", width, 3840);
		height = BenchmarkExtent("MONO_WEATHER_GPU_BENCH_HEIGHT", height, 2160);
		shadowResolution =
			BenchmarkExtent("MONO_WEATHER_GPU_BENCH_SHADOW_RESOLUTION", shadowResolution, 2048);
		phaseFrames = BenchmarkExtent("MONO_WEATHER_GPU_BENCH_FRAMES", phaseFrames, 4096);
		viewCount = BenchmarkExtent("MONO_WEATHER_GPU_BENCH_VIEWS", viewCount, 2);
		thickness = BenchmarkExtent("MONO_WEATHER_GPU_BENCH_THICKNESS", thickness, 65536);
		initialTick = BenchmarkTick("MONO_WEATHER_GPU_BENCH_TICK", initialTick, phaseFrames);
		if (shadowResolution < 32 || !std::has_single_bit(shadowResolution))
			throw std::runtime_error(
				"MONO_WEATHER_GPU_BENCH_SHADOW_RESOLUTION must be a power of two in 32..2048"
			);
	} catch (const std::runtime_error &refusal) {
		std::cerr << "weather-gpu configuration refused: " << refusal.what() << '\n';
		std::exit(EXIT_FAILURE);
	}
	testing::BenchGpuPacing budget;
	budget.Begin();
	if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
	struct VideoLifetime {
		~VideoLifetime() {
			SDL_QuitSubSystem(SDL_INIT_VIDEO);
		}
	} video;
	render::Renderer renderer;
	if (!renderer.Initialise(nullptr)) throw std::runtime_error(SDL_GetError());
	renderer.SetProfiling(render::ProfilingTier::Full);
	render::SceneTarget target{width, height};
	render::View view;
	view.World = 928;
	view.WorldName = core::Name("weather.benchmark.world");
	view.Target = &target;
	view.CameraFrame = core::CFrame::LookAt({0, 400, 800}, {0, sky ? 1200.0f : 0.0f, -400});
	view.Camera.FarPlane = 32768;
	view.Camera.MaxImageWidth = width;
	view.Camera.MaxImageHeight = height;
	view.OverrideLighting = true;
	view.Lighting.Direction = {-.3f, -1, -.2f};
	view.Lighting.Direct = {1, .95f, .9f};
	view.Lighting.Ambient = {.1f, .13f, .16f};
	view.Lighting.OutdoorAmbient = {.2f, .25f, .3f};
	scene::DrawInstance ground;
	ground.Source = 1;
	ground.Frame.Position = {0, -2, 0};
	ground.HalfExtent = {4096, 2, 4096};
	ground.Tint = {.4f, .5f, .4f};
	ground.CastShadow = false;
	std::vector<scene::DrawInstance> receivers{ground};
	if (scenario == "complex") {
		for (uint32_t index = 0; index < 64; ++index) {
			auto receiver = ground;
			receiver.Source = index + 2;
			receiver.HalfExtent = {24, 20 + float(index % 5) * 10, 24};
			receiver.Frame.Position = {
				float(index % 8) * 80 - 280, receiver.HalfExtent.Y, float(index / 8) * 80 - 280
			};
			receivers.push_back(receiver);
		}
	}
	if (scenario == "busy") {
		for (uint32_t index = 0; index < 16; ++index) {
			auto receiver = ground;
			receiver.Source = index + 2;
			receiver.HalfExtent = {24, 20 + float(index % 5) * 10, 24};
			receiver.Frame.Position = {
				float(index % 4) * 160 - 240, receiver.HalfExtent.Y, float(index / 4) * 160 - 240
			};
			receivers.push_back(receiver);
		}
	}
	if (scenario == "empty") {
		// A near occluder keeps an active resident field and shadow map while
		// every view ray ends below the cloud layer before it can integrate it.
		auto occluder = ground;
		occluder.Source = 1000;
		occluder.Frame = view.CameraFrame;
		occluder.Frame.Position = view.CameraFrame.PointToWorldSpace({0, 0, -.25f});
		occluder.HalfExtent = {100, 100, .01f};
		receivers.push_back(occluder);
	}
	view.Instances = receivers;
	auto &environment = view.Lighting.EnvironmentState;
	environment.HasClouds = true;
	environment.HasWeatherCompute = true;
	environment.HasWeatherClock = true;
	environment.Weather.Coverage = .8f;
	environment.Weather.ThicknessMetres = float(thickness);
	environment.Weather.VapourMixingRatio = .025f;
	environment.Weather.ShadowsEnabled = true;
	environment.Weather.ShadowResolution = shadowResolution;
	environment.Weather.ShadowCascades = 1;
	if (scenario == "complex") {
		environment.Weather.ShadowCascades = 4;
		environment.CloudVolume.Steps = 64;
	}
	if (scenario == "busy") {
		environment.Weather.ShadowCascades = 2;
		environment.CloudVolume.Steps = 32;
	}
	environment.Weather.Enabled = scenario != "inactive";
	environment.Weather.ShadowDistanceMetres = 1024;
	environment.Clock.Tick = initialTick;
	environment.CloudLayer.Cover = 1;
	environment.CloudLayer.Density = 1;
	environment.CloudVolume.Shader = static_cast<scene::CloudComputeShader>(profileIndex);
	const auto compiled = weather::Compile(environment.Weather);
	if (!compiled) throw std::runtime_error("weather benchmark descriptor refused");
	environment.Clock.WindQ20 = compiled->Definition.WindQ20;
	render::OverlayImage overlay;
	auto *device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
	std::array<WeatherPhase, 4> phases;
	phases[0].Name = "cold";
	phases[0].Role = "first_submission";
	phases[0].TailEvidenceInsufficient = true;
	phases[1].Name = "same_tick_maintenance";
	phases[1].Role = "bounded_residency_maintenance";
	phases[1].TailEvidenceInsufficient = true;
	phases[2].Name = "same_tick_reuse";
	phases[2].Role = "strict_reuse_after_admission";
	phases[3].Name = "advancing_ticks";
	phases[3].Role = "changing_tick_work";
	// WeatherResidency.cpp/.hpp production bounds are 2048 refinements / 128 per frame = 16 frames,
	// plus 512 classification pages / 8 per frame = 64 frames. Ninety-six
	// fixed-tick submissions cover the 80-frame bound with a 16-frame reserve.
	for (size_t index = 0; index < phases.size(); ++index) {
		auto &phase = phases[index];
		const uint32_t reservedFrames = index == 0 ? 1 : index == 1 ? MAINTENANCE_FRAMES : phaseFrames;
		phase.RecordingSamples.reserve(reservedFrames);
		phase.CompletionSamples.reserve(reservedFrames);
		for (auto &timing : phase.Timings)
			timing.Nanoseconds.reserve(reservedFrames);
	}
	render::RenderCounterReader work(renderer);
	render::RenderPassTimes times(renderer);
	WeatherPhase *previousSubmission = nullptr;
	const auto collect = [&] {
		if (!times.Update() || !previousSubmission) return;
		const auto &completed = times.Gpu();
		for (size_t index = 0; index < WEATHER_PASSES.size(); ++index) {
			const auto found = completed.find(core::Name(WEATHER_PASSES[index]).Id());
			if (found == completed.end()) continue;
			previousSubmission->Timings[index].Microseconds += found->second * 1000;
			++previousSubmission->Timings[index].Samples;
			previousSubmission->Timings[index].Nanoseconds.push_back(uint64_t(found->second * 1.0e6));
		}
	};
	render::SceneTarget otherTarget{width, height};
	std::array<render::View, 2> views;
	uint64_t presentationOrdinal = 0;
	struct RestoreLiveClock {
		~RestoreLiveClock() {
			render::test_support::WeatherPresentationClock.Disarm();
		}
	} restoreLiveClock;
	const auto submit = [&](WeatherPhase *phase) {
		budget.Begin();
		// Presentation continues while the semantic weather tick stays fixed.
		render::test_support::WeatherPresentationClock.Arm(
			int64_t(++presentationOrdinal * 1'000'000'000 / 60)
		);
		std::array<double, DISPATCH_COUNTERS.size()> counterBefore{};
		const auto observerBefore = std::chrono::steady_clock::now();
		if (phase) counterBefore = ReadCounters(work, DISPATCH_COUNTERS);
		views.fill(view);
		views[1].Target = &otherTarget;
		views[1].Slot = 1;
		views[1].Lighting.EnvironmentState.Weather.ShadowStrength *= .5f;
		const auto start = std::chrono::steady_clock::now();
		if (phase) phase->LastStarted = start;
		const auto result = renderer.Render(std::span(views).first(viewCount), overlay, nullptr, false);
		const auto recordingEnd = std::chrono::steady_clock::now();
		const auto nanoseconds =
			std::chrono::duration_cast<std::chrono::nanoseconds>(recordingEnd - start).count();
		std::array<double, DISPATCH_COUNTERS.size()> counterAfter{};
		const auto observerAfter = std::chrono::steady_clock::now();
		if (phase) counterAfter = ReadCounters(work, DISPATCH_COUNTERS);
		const auto observerEnd = std::chrono::steady_clock::now();
		if (!result.Submitted) throw std::runtime_error("weather benchmark submission refused");
		if (renderer.DroppedProfileMarks())
			throw std::runtime_error("weather benchmark GPU timestamp marks dropped");
		collect();
		if (phase) {
			phase->CounterObserverNanoseconds +=
				uint64_t(
					std::chrono::duration_cast<std::chrono::nanoseconds>(start - observerBefore).count()
				) +
				uint64_t(
					std::chrono::duration_cast<std::chrono::nanoseconds>(observerEnd - observerAfter).count()
				);
			WeatherPhase::CounterEvent event;
			event.Frame = phase->Frames;
			event.Tick = environment.Clock.Tick;
			bool changed = false;
			for (size_t index = 0; index < DISPATCH_COUNTERS.size(); ++index) {
				event.Deltas[index] = counterAfter[index] - counterBefore[index];
				changed = changed || event.Deltas[index] != 0;
			}
			if (changed) {
				++phase->CounterEventTotal;
				if (phase->CounterEventCount < phase->CounterEvents.size())
					phase->CounterEvents[phase->CounterEventCount++] = event;
				else
					++phase->CounterEventDropped;
			}
			phase->RecordingNanoseconds += nanoseconds;
			phase->RecordingSamples.push_back(uint64_t(nanoseconds));
			phase->SubmittedComputeDispatches += result.ComputeDispatches;
			++phase->Frames;
		}
		previousSubmission = phase;
	};
	if (budget.Percent && !SDL_WaitForGPUIdle(device)) throw std::runtime_error(SDL_GetError());
	budget.Complete();
	budget.Wait();
	phases[0].InitialHeap = renderer.MemoryStatistics();
	phases[0].Before = ReadCounters(work, WEATHER_WORK);
	phases[0].CpuBefore = core::HeapProfile::Totals();
	submit(&phases[0]);
	if (!SDL_WaitForGPUIdle(device)) throw std::runtime_error(SDL_GetError());
	phases[0].CompletionSamples.push_back(ray_consumer_bench::Elapsed(phases[0].LastStarted));
	phases[0].CpuAfter = core::HeapProfile::Totals();
	phases[0].FinalHeap = renderer.MemoryStatistics();
	phases[0].After = ReadCounters(work, WEATHER_WORK);
	budget.Complete();
	budget.Wait();
	for (size_t phaseIndex = 1; phaseIndex < phases.size(); ++phaseIndex) {
		auto &phase = phases[phaseIndex];
		phase.InitialHeap = renderer.MemoryStatistics();
		phase.Before = ReadCounters(work, WEATHER_WORK);
		phase.CpuBefore = core::HeapProfile::Totals();
		const uint32_t frames = phaseIndex == 1 ? MAINTENANCE_FRAMES : phaseFrames;
		for (uint32_t frame = 0; frame < frames; ++frame) {
			if (phaseIndex == 3) ++environment.Clock.Tick;
			// Settle the final transition on the existing last maintenance submission.
			if (phaseIndex == 1 && frame + 1 == frames) presentationOrdinal += 60;
			submit(&phase);
			if (!SDL_WaitForGPUIdle(device)) throw std::runtime_error(SDL_GetError());
			phase.CompletionSamples.push_back(ray_consumer_bench::Elapsed(phase.LastStarted));
			if (frame + 1 < frames) {
				budget.Complete();
				budget.Wait();
			}
		}
		if (phaseIndex == 1) {
			if ((scenario != "inactive" && work[RenderCounter::WeatherGenerations] == 0) ||
				work[RenderCounter::WeatherUnsettledGenerations] != 0)
				throw std::runtime_error("weather benchmark maintenance did not settle before strict reuse");
		}
		phase.FinalHeap = renderer.MemoryStatistics();
		phase.CpuAfter = core::HeapProfile::Totals();
		phase.After = ReadCounters(work, WEATHER_WORK);
		budget.Complete();
		budget.Wait();
	}
	// The final render collects the last completed query. It is excluded from
	// all recording/work/memory phase totals, and its own query is not sampled.
	submit(nullptr);
	if (budget.Percent && !SDL_WaitForGPUIdle(device)) throw std::runtime_error(SDL_GetError());
	budget.Complete();
	budget.Wait();
	std::ostringstream cohort;
	const auto properties = SDL_GetGPUDeviceProperties(device);
	cohort << "# weather-gpu-budget"
		   << render::bench::HookNames(
				  {render::RenderBoundary::PassGpu,
				   render::RenderBoundary::Weather,
				   render::RenderBoundary::WeatherShadow}
			  )
		   << " test.weather-presentation-clock";
	budget.Print(cohort);
	cohort << '\n';
	cohort << "weather-gpu backend=" << renderer.BackendName() << " device="
		   << std::quoted(SDL_GetStringProperty(properties, SDL_PROP_GPU_DEVICE_NAME_STRING, "unavailable"))
		   << " resolution=" << width << 'x' << height << " scenario=" << scenario
		   << " fixture_epoch=weather_presentation_ordinal_v1 presentation_ordinal_hz=60"
		   << " final_maintenance_settle_seconds=1 fixture_clock_update_outside_timing=1"
		   << " phase_frames=" << phaseFrames << " views=" << viewCount
		   << " layers=1 opaque_receivers=" << receivers.size()
		   << " page_budget=" << environment.Weather.MaximumResidentBricks
		   << " lod=" << environment.Weather.MaximumLod
		   << " cell_size_metres=" << environment.Weather.CellSizeMetres
		   << " thickness_metres=" << environment.Weather.ThicknessMetres
		   << " camera=" << (sky ? "sky" : "ground") << " cloud_steps=" << environment.CloudVolume.Steps
		   << " profile=" << profile << " tick_rate=" << environment.Weather.TickRate
		   << " shadow_resolution=" << environment.Weather.ShadowResolution
		   << " shadow_cascades=" << environment.Weather.ShadowCascades << " initial_tick=" << initialTick
		   << " field_dispatch_cells_per_generation=";
	const auto ratioPrecision = cohort.precision();
	cohort << std::setprecision(std::numeric_limits<double>::max_digits10);
	const double fieldGenerations = PhaseWork(phases[0], RenderCounter::WeatherFieldDispatches);
	if (fieldGenerations > 0)
		cohort << PhaseWork(phases[0], RenderCounter::WeatherGeneratedCells) / fieldGenerations;
	else
		cohort << "unavailable";
	cohort << " resident_pages_per_summary=";
	const double summaries = PhaseWork(phases[0], RenderCounter::WeatherSummaryDispatches);
	if (summaries > 0)
		cohort << PhaseWork(phases[0], RenderCounter::WeatherResidentBricks) / summaries;
	else
		cohort << "unavailable";
	cohort.precision(ratioPrecision);
	cohort << " completed_device_timestamps=" << renderer.Timed()
		   << " history_timing=publication_marker reconstruct_timing=temporal_upsample_history_copies"
		   << " maintenance_refinements=2048 refinement_budget_per_frame=128"
		   << " maintenance_classification_pages=512 classification_budget_per_frame=8"
		   << " maintenance_refinement_frame_bound=16 maintenance_classification_frame_bound=64"
		   << " maintenance_bound_sum=80 maintenance_phase_frames=" << MAINTENANCE_FRAMES
		   << " maintenance_reserve_frames=16\n";
	for (const auto &phase : phases)
		PrintPhase(phase, cohort);
	if (!SDL_WaitForGPUIdle(device)) throw std::runtime_error(SDL_GetError());
	const bool valid = ValidateWeatherPhases(phases, scenario == "inactive", scenario);
	if (diagnostics || !valid) PrintCounterEvents(phases, cohort);
	renderer.Shutdown();
	if (!valid) {
		std::cerr << cohort.str();
		std::exit(EXIT_FAILURE);
	}
	ray_consumer_bench::RetainCompletedReport("weather-gpu/" + std::string(scenario), cohort.str());
}
