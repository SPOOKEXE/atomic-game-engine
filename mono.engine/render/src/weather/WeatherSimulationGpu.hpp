#pragma once

// Private resident FP32 solver adapter. Checkpoint decode is transient; no CPU physical mirror survives
// upload.
#include "diagnostics/VulkanTimestamps.hpp"

#include <engine/weather/Checkpoint.hpp>
#include <engine/weather/Simulation.hpp>

#include <SDL3/SDL_gpu.h>

#include <memory>
#include <optional>

namespace engine::render {
	// Seven read and six write buffers at sets 0 and 1, the last ones for storm dynamics. Terrain is
	// immutable within a generation; full precision cells, falling water and hail publish together after
	// diagnostic validation.
	struct alignas(16) SimulationGpuUniforms {
		std::array<uint32_t, 4> Grid{};
		std::array<uint32_t, 4> Boundaries{};
		std::array<float, 4> Integration{};
		std::array<float, 4> Phase{};
		std::array<float, 4> Thermal{};
		std::array<float, 4> Precipitation{};
		std::array<float, 4> Acceleration{};
		std::array<float, 4> Sources{};
		std::array<float, 4> OpenVelocity{};
		std::array<float, 4> WindRelaxation{};
		std::array<float, 4> InflowScalars{};
		std::array<float, 4> InflowVelocity{};
		std::array<float, 4> EncodingScalar{};
		std::array<float, 4> EncodingBackground{};
		std::array<float, 4> EncodingWind{};
		std::array<int32_t, 4> Origin{};
	};
	static_assert(sizeof(SimulationGpuUniforms) == 256);

	// The device shows nothing else while a submission runs, so a submission is limited by its work: a
	// dispatch costs as much as `SIMULATION_DISPATCH_WORK` cells beside its own. On an RTX 4090 at 2.55 GHz
	// a full one takes 1.4 ms on a grid of 576 cells and 0.6 ms on one of 65,536, and three to five times
	// as long while the card sleeps.
	//@{
	constexpr uint32_t SIMULATION_DISPATCH_WORK = 32'768;
	constexpr uint64_t SIMULATION_SUBMISSION_WORK = 14'000'000;
	//@}
	// Submissions a client's transition may take, one a frame, before it publishes what it has reached.
	constexpr uint32_t SIMULATION_TRANSITION_SUBMISSIONS = 64;

	// A transition that is being recorded over one or more submissions, and where its next dispatch is.
	// Frames drawn meanwhile read the published buffers, which no dispatch of it writes.
	struct WeatherSimulationRun {
		weather::SimulationDefinition Definition;
		std::vector<weather::SimulationForcing> ForcingHistory;
		std::vector<float> GroundHeights;
		weather::EncodingProfile Profile;
		std::array<float, 11> Encoding{};
		uint64_t TerrainSignature = 0;
		// Whether it starts from a checkpoint, whose terrain is in the staging buffer.
		bool FromCheckpoint = false;
		uint64_t FirstTick = 0;
		uint64_t TargetTick = 0;
		// Substeps of every tick, and the first storm row of every tick and of the target.
		//@{
		std::vector<uint32_t> Substeps;
		std::vector<int32_t> StormFrames;
		//@}
		// The next dispatch: its tick and substep, and its place in the substep or, outside the ticks,
		// in what opens and closes a transition.
		//@{
		uint64_t Tick = 0;
		uint32_t Substep = 0;
		uint32_t Step = 0;
		bool Opened = false;
		bool Finished = false;
		//@}
		// The working buffer with the cells reached so far, or `PUBLISHED`.
		static constexpr uint32_t PUBLISHED = 2;
		uint32_t Current = PUBLISHED;
	};

	struct WeatherSimulationGpu {
		SDL_GPUBuffer *PublishedCells = nullptr;
		SDL_GPUBuffer *WorkingCells[2]{};
		SDL_GPUBuffer *ForcedCells = nullptr;
		SDL_GPUBuffer *ProjectedCells = nullptr;
		SDL_GPUBuffer *Scratch[2]{};
		SDL_GPUBuffer *Diagnostics = nullptr;
		SDL_GPUBuffer *PublishedPacked = nullptr;
		SDL_GPUBuffer *StagingPacked = nullptr;
		SDL_GPUBuffer *PublishedTerrain = nullptr;
		SDL_GPUBuffer *StagingTerrain = nullptr;
		SDL_GPUBuffer *PublishedRain = nullptr;
		SDL_GPUBuffer *WorkingRain[2]{};
		// Hail mass and stone count per cell, one element each until a definition grows hail.
		//@{
		SDL_GPUBuffer *PublishedHail = nullptr;
		SDL_GPUBuffer *WorkingHail[2]{};
		uint32_t HailBytes = 0;
		//@}
		// `AppendStormFrame` rows of every tick in one transaction, kept at the largest size used.
		SDL_GPUBuffer *StormFrames = nullptr;
		uint32_t StormFrameBytes = 0;
		SDL_GPUTransferBuffer *Readback = nullptr;
		SDL_GPUFence *Fence = nullptr;
		weather::SimulationDefinition Definition;
		std::vector<weather::SimulationForcing> ForcingHistory;
		// Column terrain heights, which storm triggers stand on.
		std::vector<float> GroundHeights;
		uint64_t Tick = 0;
		uint64_t TerrainSignature = 0;
		uint32_t CellCount = 0;
		bool Published = false;
		std::optional<WeatherSimulationRun> Run;
		// The clock at the last bounded transition, the ticks that one took and how many in a row took
		// longer than the clock did.
		//@{
		uint64_t StagedClock = 0;
		uint64_t StagedTicks = 0;
		uint32_t SlowTransitions = 0;
		bool SlowReported = false;
		//@}
		std::unique_ptr<VulkanTimestamps> Timings;
		uint32_t TimingSlot = VulkanTimestamps::NO_SLOT;
		bool TimingAttempted = false;
		uint32_t LastSubmittedDispatches = 0;
		uint64_t Submissions = 0;
		std::array<float, 11> PublishedEncoding{};
	};
	// Submits the first part of a transition to `targetTick`. Separate commands own a pending transition,
	// one at a time. Poll until its fence is gone: a poll submits the next part and publishes the last.
	//
	// `boundReplayTarget` is a client's call, which asks for its clock whatever that is. The transition
	// then ends early at `maximumReplayTicks`, or after `SIMULATION_TRANSITION_SUBMISSIONS` and at least one
	// tick, and never behind what is published. With nothing published it is the checkpoint alone.
	[[nodiscard]] bool StageWeatherSimulationGpu(
		SDL_GPUDevice *device,
		SDL_GPUComputePipeline *pipeline,
		WeatherSimulationGpu &state,
		uint64_t targetTick,
		const weather::EncodingProfile &profile,
		std::span<const std::byte> checkpoint = {},
		uint32_t maximumReplayTicks = 128,
		const weather::SimulationDefinition *expectedDefinition = nullptr,
		bool boundReplayTarget = false
	);
	// Returns true only after a completed and validated transition. Never waits for GPU completion.
	[[nodiscard]] bool PollWeatherSimulationGpu(
		SDL_GPUDevice *device, SDL_GPUComputePipeline *pipeline, WeatherSimulationGpu &state
	);
	void ReleaseWeatherSimulationGpu(SDL_GPUDevice *device, WeatherSimulationGpu &state);
	// Appends one tick's storm frame in the layout `weather-evolve.comp` reads and returns its first row, or
	// -1 without storm dynamics. `Origin[3]` of the tick's uniforms carries that row.
	[[nodiscard]] int32_t AppendStormFrame(
		std::vector<std::array<float, 4>> &rows,
		const weather::SimulationDefinition &definition,
		const weather::SimulationForcing &forcing,
		uint64_t tick,
		std::span<const float> groundHeightMetres,
		const weather::EncodingProfile &profile
	);
	[[nodiscard]] SimulationGpuUniforms SimulationUniforms(
		const weather::SimulationDefinition &definition,
		const weather::SimulationForcing &forcing,
		uint32_t phase,
		float seconds,
		const weather::EncodingProfile &profile,
		int32_t stormFrame = -1
	);
}
