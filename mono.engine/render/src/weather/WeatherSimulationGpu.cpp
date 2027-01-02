#include "weather/WeatherSimulationGpu.hpp"

#include "diagnostics/GpuTransfers.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/core/GpuFrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/weather/Simulation.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace engine::render {
	namespace {
		uint64_t TerrainSignature(const weather::SimulationState &state) {
			uint64_t signature = 14695981039346656037ull;
			for (float height : state.GroundHeightMetres) {
				const uint32_t word = std::bit_cast<uint32_t>(height);
				for (uint32_t shift = 0; shift < 32; shift += 8)
					signature = (signature ^ ((word >> shift) & 255)) * 1099511628211ull;
			}
			for (uint8_t mask : state.SolidMask)
				signature = (signature ^ mask) * 1099511628211ull;
			return signature;
		}

		SDL_GPUBuffer *Buffer(SDL_GPUDevice *device, uint32_t bytes) {
			SDL_GPUBufferCreateInfo info{};
			info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
			info.size = bytes;
			auto *buffer = gpu::CreateBuffer(device, &info);
			if (buffer) Count(RenderCounter::WeatherStatefulAllocatedBytes, bytes);
			return buffer;
		}

		bool Allocate(SDL_GPUDevice *device, WeatherSimulationGpu &state, uint32_t count) {
			state.CellCount = count;
			state.PublishedCells = Buffer(device, count * 32);
			for (auto &buffer : state.WorkingCells)
				buffer = Buffer(device, count * 32);
			state.ForcedCells = Buffer(device, count * 32);
			state.ProjectedCells = Buffer(device, count * 32);
			for (auto &buffer : state.Scratch)
				buffer = Buffer(device, count * 16);
			state.Diagnostics = Buffer(device, count * 32);
			state.PublishedPacked = Buffer(device, count * 8);
			state.StagingPacked = Buffer(device, count * 8);
			state.PublishedTerrain = Buffer(device, count * 4);
			state.StagingTerrain = Buffer(device, count * 4);
			state.PublishedRain = Buffer(device, count * 4);
			for (auto &buffer : state.WorkingRain)
				buffer = Buffer(device, count * 4);
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
			info.size = ((count + 63) / 64) * 32;
			state.Readback = gpu::CreateTransferBuffer(device, &info);
			if (state.Readback) Count(RenderCounter::WeatherStatefulAllocatedBytes, info.size);
			return state.PublishedCells && state.WorkingCells[0] && state.WorkingCells[1] &&
				   state.ForcedCells && state.ProjectedCells && state.Scratch[0] && state.Scratch[1] &&
				   state.Diagnostics && state.PublishedPacked && state.StagingPacked && state.Readback &&
				   state.PublishedTerrain && state.StagingTerrain && state.PublishedRain &&
				   state.WorkingRain[0] && state.WorkingRain[1];
		}

		// Sizes the hail and storm buffers for one transaction. A growing hail buffer drops its contents,
		// which happens only when a checkpoint that carries hail replaces a definition without any.
		bool AllocateStorm(
			SDL_GPUDevice *device,
			WeatherSimulationGpu &state,
			const weather::SimulationDefinition &definition,
			size_t frameBytes
		) {
			const uint32_t hailBytes = definition.Storm.HailIntensity > 0 ? state.CellCount * 8 : 16;
			if (state.HailBytes < hailBytes) {
				state.HailBytes = hailBytes;
				for (auto **buffer : {&state.PublishedHail, &state.WorkingHail[0], &state.WorkingHail[1]}) {
					gpu::ReleaseBuffer(device, *buffer);
					*buffer = Buffer(device, hailBytes);
				}
			}
			const uint32_t stormBytes =
				std::bit_ceil(static_cast<uint32_t>(std::max<size_t>(16, frameBytes)));
			if (state.StormFrameBytes < stormBytes) {
				state.StormFrameBytes = stormBytes;
				gpu::ReleaseBuffer(device, state.StormFrames);
				state.StormFrames = Buffer(device, stormBytes);
			}
			// Forgetting a size makes the next transaction try that buffer again.
			if (!state.PublishedHail || !state.WorkingHail[0] || !state.WorkingHail[1]) state.HailBytes = 0;
			if (!state.StormFrames) state.StormFrameBytes = 0;
			return state.HailBytes > 0 && state.StormFrameBytes > 0;
		}

		bool Upload(
			SDL_GPUDevice *device,
			SDL_GPUCommandBuffer *command,
			SDL_GPUBuffer *buffer,
			std::span<const std::byte> bytes
		) {
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			info.size = static_cast<uint32_t>(bytes.size());
			auto *transfer = gpu::CreateTransferBuffer(device, &info);
			if (!transfer) return false;
			void *mapped = SDL_MapGPUTransferBuffer(device, transfer, false);
			if (!mapped) {
				gpu::ReleaseTransferBuffer(device, transfer);
				return false;
			}
			std::memcpy(mapped, bytes.data(), bytes.size());
			SDL_UnmapGPUTransferBuffer(device, transfer);
			auto *pass = SDL_BeginGPUCopyPass(command);
			if (!pass) {
				gpu::ReleaseTransferBuffer(device, transfer);
				return false;
			}
			const SDL_GPUTransferBufferLocation source{transfer, 0};
			const SDL_GPUBufferRegion destination{buffer, 0, info.size};
			gpu::UploadBuffer(pass, &source, &destination, false, "weather simulation");
			SDL_EndGPUCopyPass(pass);
			gpu::ReleaseTransferBuffer(device, transfer);
			Count(RenderCounter::WeatherStatefulUploadBytes, info.size);
			return true;
		}

		bool Dispatch(
			SDL_GPUCommandBuffer *command,
			SDL_GPUComputePipeline *pipeline,
			WeatherSimulationGpu &state,
			const SimulationGpuUniforms &uniforms,
			SDL_GPUBuffer *inputCells,
			SDL_GPUBuffer *projectedCells,
			SDL_GPUBuffer *inputScratch,
			SDL_GPUBuffer *outputCells,
			SDL_GPUBuffer *outputScratch,
			SDL_GPUBuffer *terrain,
			SDL_GPUBuffer *inputRain,
			SDL_GPUBuffer *outputRain,
			SDL_GPUBuffer *inputHail,
			SDL_GPUBuffer *outputHail
		) {
			SDL_GPUBuffer *outputBuffers[]{
				outputCells, outputScratch, state.StagingPacked, state.Diagnostics, outputRain, outputHail
			};
			SDL_GPUStorageBufferReadWriteBinding outputs[std::size(outputBuffers)]{};
			for (size_t index = 0; index < std::size(outputs); ++index) {
				outputs[index].buffer = outputBuffers[index];
				outputs[index].cycle = false;
			}
			auto *pass = SDL_BeginGPUComputePass(
				command, nullptr, 0, outputs, static_cast<Uint32>(std::size(outputs))
			);
			if (!pass) return false;
			SDL_BindGPUComputePipeline(pass, pipeline);
			SDL_GPUBuffer *inputs[]{
				inputCells, projectedCells, inputScratch, terrain, inputRain, inputHail, state.StormFrames
			};
			SDL_BindGPUComputeStorageBuffers(pass, 0, inputs, static_cast<Uint32>(std::size(inputs)));
			SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof(uniforms));
			const uint32_t workItems = uniforms.Grid[3] == 7 ? (state.CellCount + 63) / 64 : state.CellCount;
			const uint32_t groups = (workItems + 63) / 64;
			SDL_DispatchGPUCompute(pass, groups, 1, 1);
			SDL_EndGPUComputePass(pass);
			Count(RenderCounter::WeatherStatefulDispatches, 1);
			Count(RenderCounter::WeatherStatefulWorkgroups, groups);
			return true;
		}

		bool ValidProfile(const weather::EncodingProfile &profile) {
			const float positive[]{
				profile.CellSizeMetres,
				profile.CondensateKilogramsPerCubicMetre,
				profile.VapourKilogramsPerKilogram,
				profile.TemperatureAnomalyCelsius,
				profile.PressureAnomalyHectopascals,
				profile.WindScaleMetresPerSecond.X,
				profile.WindScaleMetresPerSecond.Y,
				profile.WindScaleMetresPerSecond.Z
			};
			for (float scalar : positive)
				if (!std::isfinite(scalar) || scalar < 0.000001f || scalar > 4096) return false;
			return std::isfinite(profile.BaseTemperatureCelsius) && profile.BaseTemperatureCelsius >= -100 &&
				   profile.BaseTemperatureCelsius <= 100 && std::isfinite(profile.BasePressureHectopascals) &&
				   profile.BasePressureHectopascals >= 10 && profile.BasePressureHectopascals <= 2000 &&
				   std::isfinite(profile.TemperatureLapseCelsiusPerKilometre) &&
				   profile.TemperatureLapseCelsiusPerKilometre >= 0 &&
				   profile.TemperatureLapseCelsiusPerKilometre <= 20;
		}

		void CollectTimings(WeatherSimulationGpu &state) {
			if (!state.Timings) return;
			for (uint32_t slot = 0; slot < VulkanTimestamps::SLOTS; ++slot) {
				double times[VulkanTimestamps::MARKS]{};
				uint32_t count = 0;
				if (!state.Timings->Collect(slot, times, count) || count < 2) continue;
				const float milliseconds =
					static_cast<float>(VulkanTimestamps::Between(times, 0, 1) / 1000000.0);
				core::GpuFrameGraph::Report("gpu weather stateful submission", milliseconds);
				core::Metrics::SetGauge("render.weather.stateful.gpu_milliseconds", milliseconds);
			}
		}

		const weather::SimulationForcing &
		ForcingAt(const std::vector<weather::SimulationForcing> &history, uint64_t tick) {
			const auto found = std::upper_bound(
				history.begin(), history.end(), tick, [](uint64_t wanted, const auto &forcing) {
					return wanted < forcing.Tick;
				}
			);
			return *std::prev(found);
		}

		// What one dispatch adds to a submission.
		uint64_t DispatchWork(uint64_t cells) {
			return SIMULATION_DISPATCH_WORK + cells;
		}

		// Records the next dispatch of the run and moves it on. A run is one fixed row of dispatches, so
		// where submissions cut it changes nothing in what it computes.
		bool RecordStep(
			SDL_GPUCommandBuffer *command, SDL_GPUComputePipeline *pipeline, WeatherSimulationGpu &state
		) {
			WeatherSimulationRun &run = *state.Run;
			const uint32_t iterations = run.Definition.ProjectionIterations;
			const bool ticking = run.Opened && run.Tick < run.TargetTick;
			const uint64_t index = run.Tick - run.FirstTick;
			const uint32_t next = run.Current == 0 ? 1 : 0;
			const bool published = run.Current == WeatherSimulationRun::PUBLISHED;
			SDL_GPUBuffer *current = published ? state.PublishedCells : state.WorkingCells[run.Current];
			// Forces, divergence, the projection, its gradient, then transport and phase change.
			uint32_t phase = 0;
			SDL_GPUBuffer *cells = current, *projected = state.PublishedCells, *output = state.ForcedCells;
			uint32_t scratch = 0;
			float seconds = 1;
			if (ticking) {
				seconds = 1.0f / (static_cast<float>(run.Definition.TickRate) * run.Substeps[index]);
				if (run.Step == 1) {
					phase = 1;
					scratch = 1;
				} else if (run.Step >= 2 && run.Step < 2 + iterations) {
					phase = 2;
					scratch = run.Step & 1;
				} else if (run.Step >= 2 + iterations) {
					phase = run.Step == 2 + iterations ? 3 : 4;
					scratch = iterations & 1;
				}
				if (phase >= 1 && phase <= 3) cells = state.ForcedCells;
				if (phase == 1 || phase == 2 || phase == 4) output = state.WorkingCells[next];
				if (phase == 3) output = state.ProjectedCells;
				if (phase == 4) projected = state.ProjectedCells;
			} else {
				// Diagnostics start empty. At the end the cells are packed and the diagnostics gathered.
				phase = !run.Opened ? 6 : run.Step == 0 ? 5 : 7;
			}
			if (!Dispatch(
					command,
					pipeline,
					state,
					SimulationUniforms(
						run.Definition,
						ForcingAt(run.ForcingHistory, run.Tick),
						phase,
						seconds,
						run.Profile,
						run.StormFrames[index]
					),
					cells,
					projected,
					state.Scratch[scratch],
					output,
					state.Scratch[scratch ^ 1],
					run.FromCheckpoint ? state.StagingTerrain : state.PublishedTerrain,
					published ? state.PublishedRain : state.WorkingRain[run.Current],
					state.WorkingRain[next],
					published ? state.PublishedHail : state.WorkingHail[run.Current],
					state.WorkingHail[next]
				))
				return false;
			if (!run.Opened) {
				run.Opened = true;
				return true;
			}
			++run.Step;
			if (!ticking) {
				run.Finished = run.Step == 2;
				return true;
			}
			if (phase != 4) return true;
			run.Step = 0;
			run.Current = next;
			if (++run.Substep < run.Substeps[index]) return true;
			run.Substep = 0;
			++run.Tick;
			return true;
		}

		// Submits as much of the run as one submission may hold. `upload` records what the first one brings.
		// Without a submission the run is dropped, and what is published stays.
		template <class Upload>
		bool SubmitRun(
			SDL_GPUDevice *device,
			SDL_GPUComputePipeline *pipeline,
			WeatherSimulationGpu &state,
			const Upload &upload
		) {
			state.LastSubmittedDispatches = 0;
			auto *command = pipeline ? SDL_AcquireGPUCommandBuffer(device) : nullptr;
			if (!command) {
				state.Run.reset();
				return false;
			}
			const auto cancel = [&] {
				if (state.Timings) state.Timings->Abandon(state.TimingSlot);
				SDL_CancelGPUCommandBuffer(command);
				state.Run.reset();
				return false;
			};
			state.TimingSlot = state.Timings ? state.Timings->Begin(command) : VulkanTimestamps::NO_SLOT;
			if (state.TimingSlot != VulkanTimestamps::NO_SLOT) (void)state.Timings->Mark(command);
			if (!upload(command)) return cancel();
			const uint64_t work = DispatchWork(state.CellCount);
			uint32_t dispatches = 0;
			while (!state.Run->Finished &&
				   (!dispatches || (dispatches + 1) * work <= SIMULATION_SUBMISSION_WORK)) {
				if (!RecordStep(command, pipeline, state)) return cancel();
				++dispatches;
			}
			const uint32_t diagnosticBytes = ((state.CellCount + 63) / 64) * 32;
			if (state.Run->Finished) {
				auto *pass = SDL_BeginGPUCopyPass(command);
				if (!pass) return cancel();
				const SDL_GPUBufferRegion source{state.Scratch[1], 0, diagnosticBytes};
				const SDL_GPUTransferBufferLocation destination{state.Readback, 0};
				gpu::DownloadBuffer(pass, &source, &destination, "weather diagnostics readback");
				SDL_EndGPUCopyPass(pass);
				Count(RenderCounter::WeatherStatefulReadbackBytes, diagnosticBytes);
			}
			if (state.TimingSlot != VulkanTimestamps::NO_SLOT) (void)state.Timings->Mark(command);
			state.Fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
			if (!state.Fence) {
				if (state.Timings) state.Timings->Abandon(state.TimingSlot);
				state.Run.reset();
				return false;
			}
			if (state.Timings) state.Timings->Submitted(state.TimingSlot);
			state.LastSubmittedDispatches = dispatches;
			++state.Submissions;
			Count(RenderCounter::WeatherStatefulQueueSubmissions, 1);
			return true;
		}

		// Whether a client's transitions take longer than the time they step. Checkpoints then carry it on,
		// and one line says so.
		void ReportPace(WeatherSimulationGpu &state, uint64_t clock) {
			const uint64_t behind = clock > state.Tick ? clock - state.Tick : 0;
			core::Metrics::SetGauge("render.weather.stateful.behind_ticks", static_cast<double>(behind));
			const bool slow = state.StagedTicks > 0 && clock > state.StagedClock + state.StagedTicks &&
							  behind > state.Definition.TickRate;
			state.SlowTransitions = slow ? state.SlowTransitions + 1 : 0;
			if (state.SlowTransitions < 3 || state.SlowReported) return;
			state.SlowReported = true;
			ENGINE_WARN(
				"weather '{}': this device steps it slower than its clock and is {} ticks behind; it follows "
				"the "
				"checkpoints",
				state.Definition.LayerName,
				behind
			);
		}
	}

	bool StageWeatherSimulationGpu(
		SDL_GPUDevice *device,
		SDL_GPUComputePipeline *pipeline,
		WeatherSimulationGpu &state,
		uint64_t targetTick,
		const weather::EncodingProfile &profile,
		std::span<const std::byte> checkpoint,
		uint32_t maximumReplayTicks,
		const weather::SimulationDefinition *expectedDefinition,
		bool boundReplayTarget
	) {
		ENGINE_PROFILE_CAT("weather resident evolution", core::ProfileCategory::Weather);
		state.LastSubmittedDispatches = 0;
		if (!device || !pipeline || state.Fence || !ValidProfile(profile)) return false;
		if (checkpoint.empty() && expectedDefinition && state.Definition != *expectedDefinition) return false;
		CollectTimings(state);
		const std::array<float, 11> encoding{
			profile.CellSizeMetres,
			profile.CondensateKilogramsPerCubicMetre,
			profile.VapourKilogramsPerKilogram,
			profile.TemperatureAnomalyCelsius,
			profile.PressureAnomalyHectopascals,
			profile.WindScaleMetresPerSecond.X,
			profile.WindScaleMetresPerSecond.Y,
			profile.WindScaleMetresPerSecond.Z,
			profile.BaseTemperatureCelsius,
			profile.BasePressureHectopascals,
			profile.TemperatureLapseCelsiusPerKilometre
		};
		if (state.Published && checkpoint.empty() && targetTick == state.Tick &&
			encoding == state.PublishedEncoding)
			return true;
		const uint64_t clock = targetTick;
		weather::SimulationState decoded;
		uint64_t tick = state.Tick;
		uint64_t terrainSignature = state.TerrainSignature;
		auto definition = state.Definition;
		auto history = state.ForcingHistory;
		if (!checkpoint.empty()) {
			if (!weather::DecodeCheckpoint(checkpoint, decoded)) return false;
			terrainSignature = TerrainSignature(decoded);
			if (state.Published && decoded.Definition.TerrainRevision == state.Definition.TerrainRevision &&
				terrainSignature != state.TerrainSignature)
				return false;
			definition = decoded.Definition;
			history = decoded.ForcingHistory;
			tick = decoded.Tick;
			if (state.CellCount && definition.Grid != state.Definition.Grid) return false;
		} else if (!state.Published)
			return false;
		if (expectedDefinition && definition != *expectedDefinition) return false;
		if (boundReplayTarget)
			targetTick = std::min(
				targetTick,
				state.Published ? tick + std::min<uint64_t>(maximumReplayTicks, UINT64_MAX - tick) : tick
			);
		if (targetTick < tick || targetTick - tick > maximumReplayTicks || maximumReplayTicks > 128)
			return false;
		const auto &groundHeights = checkpoint.empty() ? state.GroundHeights : decoded.GroundHeightMetres;
		const uint64_t cellCount = state.CellCount ? state.CellCount : decoded.Cells.size();
		// One frame per tick to run and one for the packed result.
		std::vector<std::array<float, 4>> stormRows;
		std::vector<int32_t> stormFrames;
		std::vector<uint32_t> substeps;
		uint64_t work = 0;
		for (uint64_t at = tick;; ++at) {
			const auto &forcing = ForcingAt(history, at);
			stormFrames.push_back(
				AppendStormFrame(stormRows, definition, forcing, at, groundHeights, profile)
			);
			if (at == targetTick) break;
			const auto count = weather::SimulationSubsteps(definition, forcing);
			if (!count) return false;
			work += uint64_t(*count) * (definition.ProjectionIterations + 4) * DispatchWork(cellCount);
			if (boundReplayTarget && at > tick &&
				work > SIMULATION_SUBMISSION_WORK * SIMULATION_TRANSITION_SUBMISSIONS) {
				targetTick = at;
				break;
			}
			substeps.push_back(*count);
		}
		// An old checkpoint that this transition cannot bring past the published tick would step the sky
		// back. The published cells are ahead of it, so they go on.
		if (targetTick < std::min(clock, state.Tick) && !checkpoint.empty() && state.Published &&
			definition == state.Definition)
			return StageWeatherSimulationGpu(
				device, pipeline, state, clock, profile, {}, maximumReplayTicks, expectedDefinition, true
			);
		const std::span stormBytes = std::as_bytes(std::span(stormRows));
		const uint64_t cellBytes = definition.Storm.HailIntensity > 0 ? 284 : 260;
		if (definition.MaximumStateBytes <
			cellCount * cellBytes + ((cellCount + 63) / 64) * 32 + stormBytes.size())
			return false;
		if (!state.CellCount && !Allocate(device, state, static_cast<uint32_t>(decoded.Cells.size()))) {
			ReleaseWeatherSimulationGpu(device, state);
			return false;
		}
		if (!AllocateStorm(device, state, definition, stormBytes.size())) return false;
		if (!state.Published) state.Definition = definition;
		if (!state.TimingAttempted) {
			state.TimingAttempted = true;
			state.Timings = std::make_unique<VulkanTimestamps>();
			(void)state.Timings->Probe(device);
			core::Metrics::SetGauge(
				"render.weather.stateful.gpu_timing_available", state.Timings->Ready() ? 1 : 0
			);
		}
		if (boundReplayTarget && state.Published) ReportPace(state, clock);
		state.StagedClock = clock;
		state.StagedTicks = targetTick - tick;
		WeatherSimulationRun run;
		run.Definition = std::move(definition);
		run.ForcingHistory = std::move(history);
		run.GroundHeights = groundHeights;
		run.Profile = profile;
		run.Encoding = encoding;
		run.TerrainSignature = terrainSignature;
		run.FromCheckpoint = !checkpoint.empty();
		run.FirstTick = run.Tick = tick;
		run.TargetTick = targetTick;
		run.Substeps = std::move(substeps);
		run.StormFrames = std::move(stormFrames);
		if (run.FromCheckpoint) run.Current = 0;
		state.Run = std::move(run);
		return SubmitRun(device, pipeline, state, [&](SDL_GPUCommandBuffer *command) {
			if (!stormBytes.empty() && !Upload(device, command, state.StormFrames, stormBytes)) return false;
			if (!state.Run->FromCheckpoint) return true;
			std::vector<uint32_t> flags(state.CellCount);
			for (uint32_t index = 0; index < state.CellCount; ++index)
				flags[index] = weather::SimulationCellFlags(decoded, index);
			if (!Upload(device, command, state.WorkingCells[0], std::as_bytes(std::span(decoded.Cells))) ||
				!Upload(
					device,
					command,
					state.WorkingRain[0],
					std::as_bytes(std::span(decoded.FallingCondensateKilogramsPerCubicMetre))
				) ||
				!Upload(device, command, state.StagingTerrain, std::as_bytes(std::span(flags))))
				return false;
			if (state.Run->Definition.Storm.HailIntensity <= 0) return true;
			std::vector<std::array<float, 2>> hail(state.CellCount);
			for (uint32_t index = 0; index < state.CellCount; ++index)
				hail[index] = {
					decoded.HailKilogramsPerCubicMetre[index], decoded.HailStonesPerCubicMetre[index]
				};
			return Upload(device, command, state.WorkingHail[0], std::as_bytes(std::span(hail)));
		});
	}

	bool PollWeatherSimulationGpu(
		SDL_GPUDevice *device, SDL_GPUComputePipeline *pipeline, WeatherSimulationGpu &state
	) {
		CollectTimings(state);
		if (!device || !state.Fence || !SDL_QueryGPUFence(device, state.Fence)) return false;
		SDL_ReleaseGPUFence(device, state.Fence);
		state.Fence = nullptr;
		if (!state.Run->Finished) {
			(void)SubmitRun(device, pipeline, state, [](SDL_GPUCommandBuffer *) { return true; });
			return false;
		}
		WeatherSimulationRun run = std::move(*state.Run);
		state.Run.reset();
		const auto *diagnostics =
			static_cast<const float *>(SDL_MapGPUTransferBuffer(device, state.Readback, false));
		if (!diagnostics) return false;
		bool valid = true;
		for (uint32_t index = 0; index < (state.CellCount + 63) / 64; ++index) {
			const float *row = diagnostics + index * 8;
			for (size_t lane = 0; lane < 8; ++lane)
				valid &= std::isfinite(row[lane]);
			valid &= row[6] == 1;
		}
		SDL_UnmapGPUTransferBuffer(device, state.Readback);
		if (!valid) {
			Count(RenderCounter::WeatherStatefulRefused, 1);
			return false;
		}
		if (run.Current != WeatherSimulationRun::PUBLISHED) {
			std::swap(state.PublishedCells, state.WorkingCells[run.Current]);
			std::swap(state.PublishedRain, state.WorkingRain[run.Current]);
			std::swap(state.PublishedHail, state.WorkingHail[run.Current]);
		}
		if (run.FromCheckpoint) std::swap(state.PublishedTerrain, state.StagingTerrain);
		state.TerrainSignature = run.TerrainSignature;
		std::swap(state.PublishedPacked, state.StagingPacked);
		state.Definition = std::move(run.Definition);
		state.ForcingHistory = std::move(run.ForcingHistory);
		state.GroundHeights = std::move(run.GroundHeights);
		state.Tick = run.TargetTick;
		state.Published = true;
		state.PublishedEncoding = run.Encoding;
		Count(RenderCounter::WeatherStatefulPublished, 1);
		return true;
	}

	void ReleaseWeatherSimulationGpu(SDL_GPUDevice *device, WeatherSimulationGpu &state) {
		if (!device) return;
		if (state.Fence && state.Timings && state.Timings->Ready() &&
			!SDL_QueryGPUFence(device, state.Fence)) {
			// Native query pools cannot use SDL's deferred buffer destruction. Retirement waits only here.
			ENGINE_PROFILE_CAT("weather timestamp retirement wait", core::ProfileCategory::Idle);
			(void)gpu::WaitForFences(device, true, &state.Fence, 1, "weather timestamp retirement");
		}
		if (state.Fence) SDL_ReleaseGPUFence(device, state.Fence);
		gpu::ReleaseBuffer(device, state.PublishedCells);
		for (auto *buffer : state.WorkingCells)
			gpu::ReleaseBuffer(device, buffer);
		gpu::ReleaseBuffer(device, state.ForcedCells);
		gpu::ReleaseBuffer(device, state.ProjectedCells);
		for (auto *buffer : state.Scratch)
			gpu::ReleaseBuffer(device, buffer);
		gpu::ReleaseBuffer(device, state.Diagnostics);
		gpu::ReleaseBuffer(device, state.PublishedPacked);
		gpu::ReleaseBuffer(device, state.StagingPacked);
		gpu::ReleaseBuffer(device, state.PublishedTerrain);
		gpu::ReleaseBuffer(device, state.StagingTerrain);
		gpu::ReleaseBuffer(device, state.PublishedRain);
		for (auto *buffer : state.WorkingRain)
			gpu::ReleaseBuffer(device, buffer);
		gpu::ReleaseBuffer(device, state.PublishedHail);
		for (auto *buffer : state.WorkingHail)
			gpu::ReleaseBuffer(device, buffer);
		gpu::ReleaseBuffer(device, state.StormFrames);
		gpu::ReleaseTransferBuffer(device, state.Readback);
		state = {};
	}

	int32_t AppendStormFrame(
		std::vector<std::array<float, 4>> &rows,
		const weather::SimulationDefinition &definition,
		const weather::SimulationForcing &forcing,
		uint64_t tick,
		std::span<const float> groundHeightMetres,
		const weather::EncodingProfile &profile
	) {
		if (!definition.Storm.Enabled) return -1;
		const auto first = static_cast<int32_t>(rows.size());
		const auto frame = weather::MakeStormFrame(definition, forcing, tick, groundHeightMetres);
		rows.push_back(
			{static_cast<float>(frame.Rows.size()),
			 static_cast<float>(frame.Triggers.size()),
			 definition.Storm.HailIntensity,
			 definition.Storm.RainEvaporation}
		);
		rows.push_back(
			{frame.TriggerRadiusMetres, frame.TriggerHeightMetres, frame.TriggerTemperatureCelsius, 0}
		);
		rows.push_back({frame.FrontCos, frame.FrontSin, frame.FrontDistanceMetres, frame.FrontWidthMetres});
		rows.push_back({frame.FrontDropCelsius, frame.FrontSpeedMetresPerSecond, 0, 0});
		for (size_t level = 0; level < frame.Rows.size(); ++level) {
			const auto &row = frame.Rows[level];
			const float altitude =
				(static_cast<float>(definition.Grid.Origin[1]) + static_cast<float>(level) + 0.5f) *
				profile.CellSizeMetres;
			rows.push_back(
				{row.TemperatureCelsius, row.VapourKilogramsPerKilogram, row.PressurePascals, row.FrontShare}
			);
			rows.push_back(
				{row.WindMetresPerSecond[0],
				 row.WindMetresPerSecond[1],
				 weather::EncodingBackgroundCelsius(profile, altitude),
				 0}
			);
		}
		for (const auto &trigger : frame.Triggers)
			rows.push_back({trigger.CentreX, trigger.BaseY, trigger.CentreZ, trigger.Amount});
		return first;
	}

	SimulationGpuUniforms SimulationUniforms(
		const weather::SimulationDefinition &definition,
		const weather::SimulationForcing &forcing,
		uint32_t phase,
		float seconds,
		const weather::EncodingProfile &profile,
		int32_t stormFrame
	) {
		SimulationGpuUniforms uniforms;
		uniforms.Grid = {definition.Grid.Cells[0], definition.Grid.Cells[1], definition.Grid.Cells[2], phase};
		uniforms.Boundaries = {
			static_cast<uint32_t>(definition.Grid.Boundaries[0]),
			static_cast<uint32_t>(definition.Grid.Boundaries[1]),
			static_cast<uint32_t>(definition.Grid.Boundaries[2]),
			definition.Grid.Cells[0] * definition.Grid.Cells[1] * definition.Grid.Cells[2]
		};
		uniforms.Integration = {
			seconds,
			definition.Grid.CellSizeMetres,
			definition.DryAirKilogramsPerCubicMetre,
			definition.DiffusionSquareMetresPerSecond
		};
		uniforms.Phase = {
			definition.ReferenceTemperatureCelsius,
			definition.SaturationVapourRatio,
			definition.SaturationSlopePerCelsius,
			definition.PhaseRelaxationPerSecond
		};
		uniforms.Thermal = {
			definition.LatentHeatJoulesPerKilogram,
			definition.HeatCapacityJoulesPerKilogramCelsius,
			definition.BuoyancyMetresPerSecondSquaredPerCelsius,
			definition.MaximumVelocityMetresPerSecond
		};
		uniforms.Precipitation = {
			definition.PrecipitationThresholdKilogramsPerCubicMetre,
			definition.PrecipitationPerSecond,
			definition.MaximumDivergencePerSecond,
			definition.RainFallSpeedMetresPerSecond
		};
		uniforms.Acceleration = {
			forcing.AccelerationMetresPerSecondSquared[0],
			forcing.AccelerationMetresPerSecondSquared[1],
			forcing.AccelerationMetresPerSecondSquared[2],
			forcing.CoolingCelsiusPerSecond
		};
		uniforms.WindRelaxation = {
			forcing.WindTargetMetresPerSecond[0],
			forcing.WindTargetMetresPerSecond[1],
			forcing.WindTargetMetresPerSecond[2],
			forcing.WindRelaxationPerSecond
		};
		uniforms.Sources = {
			forcing.VapourSourcePerSecond,
			forcing.CondensateSourceKilogramsPerCubicMetrePerSecond,
			definition.GroundVapourFluxKilogramsPerSquareMetreSecond,
			0
		};
		uniforms.OpenVelocity = {
			forcing.OpenVelocityMetresPerSecond[0],
			forcing.OpenVelocityMetresPerSecond[1],
			forcing.OpenVelocityMetresPerSecond[2],
			0
		};
		uniforms.InflowScalars = {
			forcing.Inflow.VapourKilogramsPerKilogram,
			forcing.Inflow.CondensateKilogramsPerCubicMetre,
			forcing.Inflow.TemperatureCelsius,
			forcing.Inflow.AtmosphericPressurePascals
		};
		uniforms.InflowVelocity = {
			forcing.Inflow.VelocityMetresPerSecond[0],
			forcing.Inflow.VelocityMetresPerSecond[1],
			forcing.Inflow.VelocityMetresPerSecond[2],
			forcing.Inflow.ProjectionPressurePascals
		};
		uniforms.EncodingScalar = {
			profile.CondensateKilogramsPerCubicMetre,
			profile.VapourKilogramsPerKilogram,
			profile.TemperatureAnomalyCelsius,
			profile.PressureAnomalyHectopascals
		};
		uniforms.EncodingBackground = {
			profile.BaseTemperatureCelsius,
			profile.BasePressureHectopascals,
			profile.TemperatureLapseCelsiusPerKilometre,
			profile.CellSizeMetres
		};
		uniforms.EncodingWind = {
			profile.WindScaleMetresPerSecond.X,
			profile.WindScaleMetresPerSecond.Y,
			profile.WindScaleMetresPerSecond.Z,
			0
		};
		uniforms.Origin = {
			definition.Grid.Origin[0], definition.Grid.Origin[1], definition.Grid.Origin[2], stormFrame
		};
		return uniforms;
	}
}
