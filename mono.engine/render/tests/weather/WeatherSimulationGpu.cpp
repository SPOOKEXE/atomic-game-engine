#include "weather/WeatherSimulationGpu.hpp"

#include "../RenderFixture.hpp"
#include "resources/GpuHeap.hpp"
#include "resources/ShaderBinary.hpp"

#include <engine/resources/Shaders.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>

TEST_SUITE_ID("engine.render.weathersimulationgpu")
TEST_DEPENDS("engine.weather.simulation")
TEST_DEPENDS("engine.weather.checkpoint")

namespace {
	using namespace engine;
	using namespace engine::render;

	// A fresh evolve pipeline and simulation state on a shared headless renderer.
	struct SimulationDevice {
		SDL_GPUDevice *Device = nullptr;
		SDL_GPUComputePipeline *Pipeline = nullptr;
		WeatherSimulationGpu State;
		// The most dispatches in one submission since the caller last cleared it.
		uint32_t LargestSubmission = 0;

		explicit SimulationDevice(test::FixtureDevice &fixture) {
			Device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
			const auto binary = ShaderBinaryFor(Device);
			std::ifstream file(resources::Shader("weather-evolve.comp", binary.Form), std::ios::binary);
			const std::vector<char> bytes{
				std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()
			};
			REQUIRE_FALSE(bytes.empty());
			SDL_GPUComputePipelineCreateInfo info{};
			info.code = reinterpret_cast<const Uint8 *>(bytes.data());
			info.code_size = bytes.size();
			info.entrypoint = binary.EntryPoint;
			info.format = binary.Format;
			info.num_readonly_storage_buffers = 7;
			info.num_readwrite_storage_buffers = 6;
			info.num_uniform_buffers = 1;
			info.threadcount_x = 64;
			info.threadcount_y = 1;
			info.threadcount_z = 1;
			Pipeline = SDL_CreateGPUComputePipeline(Device, &info);
			REQUIRE(Pipeline);
		}

		~SimulationDevice() {
			ReleaseWeatherSimulationGpu(Device, State);
			if (Pipeline) SDL_ReleaseGPUComputePipeline(Device, Pipeline);
		}

		bool Finish() {
			bool accepted = false;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
			while (State.Fence && std::chrono::steady_clock::now() < deadline) {
				LargestSubmission = std::max(LargestSubmission, State.LastSubmittedDispatches);
				accepted |= PollWeatherSimulationGpu(Device, Pipeline, State);
				if (State.Fence) SDL_Delay(1);
			}
			REQUIRE_FALSE(State.Fence);
			return accepted;
		}

		std::vector<std::byte> Read(SDL_GPUBuffer *buffer, uint32_t bytes) {
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
			info.size = bytes;
			const auto releaseTransfer = [this](SDL_GPUTransferBuffer *buffer) {
				gpu::ReleaseTransferBuffer(Device, buffer);
			};
			std::unique_ptr<SDL_GPUTransferBuffer, decltype(releaseTransfer)> transfer(
				gpu::CreateTransferBuffer(Device, &info), releaseTransfer
			);
			REQUIRE(transfer);
			auto *command = SDL_AcquireGPUCommandBuffer(Device);
			REQUIRE(command);
			auto *copy = SDL_BeginGPUCopyPass(command);
			REQUIRE(copy);
			const SDL_GPUBufferRegion source{buffer, 0, bytes};
			const SDL_GPUTransferBufferLocation destination{transfer.get(), 0};
			SDL_DownloadFromGPUBuffer(copy, &source, &destination);
			SDL_EndGPUCopyPass(copy);
			const auto releaseFence = [this](SDL_GPUFence *fence) { SDL_ReleaseGPUFence(Device, fence); };
			std::unique_ptr<SDL_GPUFence, decltype(releaseFence)> fence(
				SDL_SubmitGPUCommandBufferAndAcquireFence(command), releaseFence
			);
			REQUIRE(fence);
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			while (!SDL_QueryGPUFence(Device, fence.get()) && std::chrono::steady_clock::now() < deadline)
				SDL_Delay(1);
			REQUIRE(SDL_QueryGPUFence(Device, fence.get()));
			const void *mapped = SDL_MapGPUTransferBuffer(Device, transfer.get(), false);
			REQUIRE(mapped);
			std::vector<std::byte> result(bytes);
			std::memcpy(result.data(), mapped, bytes);
			SDL_UnmapGPUTransferBuffer(Device, transfer.get());
			return result;
		}
	};

	weather::SimulationState Snapshot(weather::SolverBoundary horizontal, bool terrain) {
		weather::SimulationDefinition definition;
		definition.Grid.Cells = {4, 4, 4};
		definition.Grid.CellSizeMetres = 8;
		definition.Grid.Boundaries = {
			horizontal, weather::SolverBoundary::GroundOpen, weather::SolverBoundary::Periodic
		};
		definition.MaximumVelocityMetresPerSecond = 8;
		definition.MaximumPressureGradientPascalsPerMetre = 0;
		definition.DiffusionSquareMetresPerSecond = 0;
		definition.BuoyancyMetresPerSecondSquaredPerCelsius = 0;
		definition.PhaseRelaxationPerSecond = 0;
		definition.PrecipitationPerSecond = .5f;
		definition.RainFallSpeedMetresPerSecond = 2;
		definition.GroundVapourFluxKilogramsPerSquareMetreSecond = .0004f;
		definition.ProjectionIterations = 256;
		weather::SolverCell initial;
		initial.VapourKilogramsPerKilogram = .005f;
		initial.CondensateKilogramsPerCubicMetre = .004f;
		initial.VelocityMetresPerSecond = horizontal == weather::SolverBoundary::Closed
											  ? std::array<float, 3>{0, 0, 0}
											  : std::array<float, 3>{1, 0, 0};
		weather::SimulationForcing forcing;
		forcing.Inflow = initial;
		forcing.OpenVelocityMetresPerSecond = initial.VelocityMetresPerSecond;
		std::vector<float> heights(16, weather::NO_TERRAIN_HEIGHT);
		if (terrain)
			for (uint32_t z = 0; z < 4; ++z) {
				heights[4 * z] = 8;
				heights[1 + 4 * z] = 0;
				heights[3 + 4 * z] = 24;
			}
		auto state = weather::CreateSimulation(definition, initial, forcing, heights);
		REQUIRE(state);
		for (size_t index = 0; index < state->Cells.size(); ++index)
			if (!(weather::SimulationCellFlags(*state, index) & 1) && (index / 4) % 4 == 3)
				state->FallingCondensateKilogramsPerCubicMetre[index] = .02f;
		state->Budget.InitialWaterKilograms = weather::SimulationWaterKilograms(*state);
		REQUIRE(weather::ValidateSimulation(*state));
		return *state;
	}

	// Every storm feature at once in the middle of a shower: sounding, cells, front, evaporation and hail
	// over uneven ground, with rain, cloud and stones already falling.
	weather::SimulationState StormSnapshot() {
		weather::SimulationDefinition definition;
		definition.Grid.Cells = {8, 12, 6};
		definition.Grid.Origin = {-4, 0, -3};
		definition.Grid.CellSizeMetres = 500;
		definition.Grid.Boundaries = {
			weather::SolverBoundary::Open,
			weather::SolverBoundary::GroundOpen,
			weather::SolverBoundary::Periodic
		};
		definition.TickRate = 2;
		definition.MaximumVelocityMetresPerSecond = 64;
		definition.PrecipitationPerSecond = .002f;
		definition.ProjectionIterations = 256;
		auto &storm = definition.Storm;
		storm.Enabled = storm.WindFromLevels = true;
		storm.SurfacePressurePascals = 100000;
		storm.LevelCount = 3;
		storm.Levels[0] = {0, 26, .015f, {-4, 2}};
		storm.Levels[1] = {1500, 15, .01f, {3, 2}};
		storm.Levels[2] = {7000, -21, .001f, {9, 1}};
		storm.CellStrength = 1;
		storm.CellSpacingMetres = 2000;
		storm.CellLifetimeSeconds = 600;
		storm.CellUpdraftMetresPerSecond = 16;
		storm.FrontDropCelsius = 6;
		storm.FrontHeadingDegrees = 20;
		storm.FrontSpeedMetresPerSecond = 8;
		storm.FrontWidthMetres = 1500;
		storm.RainEvaporation = storm.HailIntensity = 1;
		weather::SimulationForcing forcing;
		forcing.WindTargetMetresPerSecond = {3, 0, 1};
		forcing.WindRelaxationPerSecond = .001f;
		std::vector<float> heights(48, weather::NO_TERRAIN_HEIGHT);
		heights[18] = 0;
		heights[19] = 700;
		auto state = weather::CreateSimulation(definition, {}, forcing, heights);
		REQUIRE(state);
		for (size_t index = 0; index < state->Cells.size(); ++index) {
			if (weather::SimulationCellFlags(*state, index) & 1) continue;
			const size_t x = index % 8, y = (index / 8) % 12;
			if (x < 3 || x > 5) continue;
			state->FallingCondensateKilogramsPerCubicMetre[index] = y < 8 ? .001f : 0;
			state->Cells[index].TemperatureCelsius += y > 2 ? 2.0f : 0.0f;
			if (y < 3) continue;
			state->Cells[index].CondensateKilogramsPerCubicMetre = .002f;
			state->Cells[index].VelocityMetresPerSecond[1] = y == 11 ? 0 : 6;
			state->HailKilogramsPerCubicMetre[index] = .0002f;
			state->HailStonesPerCubicMetre[index] = y % 2 ? .05f : .4f;
		}
		state->Budget.InitialWaterKilograms = weather::SimulationWaterKilograms(*state);
		state->Budget.InitialEnthalpyJoules = weather::SimulationEnthalpyJoules(*state);
		// Settles the painted gusts on the host, so the comparison starts from a solved state.
		while (weather::MakeStormFrame(definition, forcing, state->Tick, heights).Triggers.empty() ||
			   state->Tick < 4)
			REQUIRE(weather::StepSimulation(*state) == weather::SimulationStatus::Success);
		return *state;
	}

	void ComparePhysical(SimulationDevice &gpu, const weather::SimulationState &expected) {
		const auto cells =
			gpu.Read(gpu.State.PublishedCells, uint32_t(expected.Cells.size() * sizeof(weather::SolverCell)));
		const auto rain = gpu.Read(gpu.State.PublishedRain, uint32_t(expected.Cells.size() * sizeof(float)));
		const auto masks =
			gpu.Read(gpu.State.PublishedTerrain, uint32_t(expected.Cells.size() * sizeof(uint32_t)));
		const auto packed = gpu.Read(gpu.State.PublishedPacked, uint32_t(expected.Cells.size() * 8));
		std::vector<std::byte> hail;
		if (!expected.HailKilogramsPerCubicMetre.empty())
			hail = gpu.Read(gpu.State.PublishedHail, uint32_t(expected.Cells.size() * 2 * sizeof(float)));
		weather::EncodingProfile profile;
		profile.CellSizeMetres = expected.Definition.Grid.CellSizeMetres;
		const auto referenceCodes = weather::PackSimulation(expected, profile);
		REQUIRE(referenceCodes);
		double water = 0;
		for (size_t index = 0; index < expected.Cells.size(); ++index) {
			INFO("cell=" << index);
			weather::SolverCell actual;
			std::memcpy(&actual, cells.data() + index * sizeof(actual), sizeof(actual));
			CHECK(
				std::abs(
					actual.VapourKilogramsPerKilogram - expected.Cells[index].VapourKilogramsPerKilogram
				) <= .000002f
			);
			CHECK(
				std::abs(
					actual.CondensateKilogramsPerCubicMetre -
					expected.Cells[index].CondensateKilogramsPerCubicMetre
				) <= .000002f
			);
			CHECK(std::abs(actual.TemperatureCelsius - expected.Cells[index].TemperatureCelsius) <= .005f);
			CHECK(
				std::abs(
					actual.AtmosphericPressurePascals - expected.Cells[index].AtmosphericPressurePascals
				) <= .1f
			);
			for (size_t axis = 0; axis < 3; ++axis)
				CHECK(
					std::abs(
						actual.VelocityMetresPerSecond[axis] -
						expected.Cells[index].VelocityMetresPerSecond[axis]
					) <= .002f
				);
			CHECK(
				std::abs(
					actual.ProjectionPressurePascals - expected.Cells[index].ProjectionPressurePascals
				) <= .5f
			);
			if (!expected.HailKilogramsPerCubicMetre.empty()) {
				std::array<float, 2> actualHail{};
				std::memcpy(&actualHail, hail.data() + index * sizeof(actualHail), sizeof(actualHail));
				const float mass = expected.HailKilogramsPerCubicMetre[index];
				const float stones = expected.HailStonesPerCubicMetre[index];
				CHECK(std::abs(actualHail[0] - mass) <= .000002f);
				CHECK(std::abs(actualHail[1] - stones) <= .001f * stones + .0001f);
				if (!(weather::SimulationCellFlags(expected, index) & 1)) water += actualHail[0];
			}
			float actualRain;
			uint32_t actualMask;
			std::memcpy(&actualRain, rain.data() + index * sizeof(float), sizeof(float));
			std::memcpy(&actualMask, masks.data() + index * sizeof(uint32_t), sizeof(uint32_t));
			CHECK(std::abs(actualRain - expected.FallingCondensateKilogramsPerCubicMetre[index]) <= .000002f);
			CHECK(actualMask == weather::SimulationCellFlags(expected, index));
			if (!(actualMask & 1))
				water +=
					(actual.VapourKilogramsPerKilogram * expected.Definition.DryAirKilogramsPerCubicMetre +
					 actual.CondensateKilogramsPerCubicMetre + actualRain);
			for (size_t lane = 0; lane < 8; ++lane) {
				const auto code = std::to_integer<uint8_t>(packed[index * 8 + lane]);
				const int tolerance = actualMask & 1 ? 0 : 1;
				CHECK(std::abs(int(code) - int((*referenceCodes)[index].Codes[lane])) <= tolerance);
				if (lane == 1 || (lane >= 3 && lane <= 6)) CHECK(code != 255);
			}
		}
		const double size = expected.Definition.Grid.CellSizeMetres;
		water *= size * size * size;
		const double referenceWater = weather::SimulationWaterKilograms(expected);
		CHECK(std::abs(water - referenceWater) <= std::max(.0001, referenceWater * .00002));
	}
}

TEST_CASE(
	"stateful GPU uniforms carry falling speed and ground flux without changing cell ABI",
	"[render][weather-stateful]"
) {
	weather::SimulationDefinition definition;
	definition.RainFallSpeedMetresPerSecond = 7;
	definition.GroundVapourFluxKilogramsPerSquareMetreSecond = .002f;
	const auto uniforms = SimulationUniforms(definition, {}, 4, .05f, {});
	CHECK(uniforms.Precipitation[3] == 7);
	CHECK(uniforms.Sources[2] == .002f);
	CHECK(sizeof(weather::SolverCell) == 32);
	CHECK(sizeof(SimulationGpuUniforms) == 256);
}

// Stateful GPU terrain falling water and boundary evolution agree with CPU.
static void CheckEvolutionMatchesCpu(test::FixtureDevice &fixture) {
	for (auto boundary : {
			 weather::SolverBoundary::Periodic, weather::SolverBoundary::Closed, weather::SolverBoundary::Open
		 }) {
		CAPTURE(boundary);
		SimulationDevice gpu{fixture};
		auto expected = Snapshot(boundary, true);
		const auto checkpoint = weather::EncodeCheckpoint(expected);
		REQUIRE(checkpoint);
		weather::EncodingProfile profile;
		profile.CellSizeMetres = expected.Definition.Grid.CellSizeMetres;
		REQUIRE(StageWeatherSimulationGpu(
			gpu.Device, gpu.Pipeline, gpu.State, 0, profile, *checkpoint, 128, &expected.Definition
		));
		CHECK_FALSE(gpu.State.Published);
		REQUIRE(gpu.Finish());
		ComparePhysical(gpu, expected);
		for (uint64_t tick = 1; tick <= 4; ++tick) {
			REQUIRE(weather::StepSimulation(expected) == weather::SimulationStatus::Success);
			REQUIRE(StageWeatherSimulationGpu(
				gpu.Device, gpu.Pipeline, gpu.State, tick, profile, {}, 128, &expected.Definition
			));
			REQUIRE(gpu.Finish());
			ComparePhysical(gpu, expected);
		}
		CHECK(expected.Budget.PrecipitationWaterKilograms > 0);
		const auto submissions = gpu.State.LastSubmittedDispatches;
		CHECK(submissions > 0);
		REQUIRE(StageWeatherSimulationGpu(
			gpu.Device, gpu.Pipeline, gpu.State, 4, profile, {}, 128, &expected.Definition
		));
		CHECK_FALSE(gpu.State.Fence);
		CHECK(gpu.State.LastSubmittedDispatches == 0);
	}
}

// Stateful GPU storm dynamics, with every feature on, agree with CPU and change the outcome.
static void CheckStormMatchesCpu(test::FixtureDevice &fixture) {
	SimulationDevice gpu{fixture};
	auto expected = StormSnapshot();
	const auto checkpoint = weather::EncodeCheckpoint(expected);
	REQUIRE(checkpoint);
	weather::EncodingProfile profile;
	profile.CellSizeMetres = expected.Definition.Grid.CellSizeMetres;
	REQUIRE(StageWeatherSimulationGpu(
		gpu.Device, gpu.Pipeline, gpu.State, expected.Tick, profile, *checkpoint, 128, &expected.Definition
	));
	REQUIRE(gpu.Finish());
	ComparePhysical(gpu, expected);
	const auto start = expected;
	// One tick at a time, then several in one transaction, whose later ticks read later storm frames.
	for (uint32_t ticks : {1u, 1u, 6u}) {
		for (uint32_t tick = 0; tick < ticks; ++tick)
			REQUIRE(weather::StepSimulation(expected) == weather::SimulationStatus::Success);
		REQUIRE(StageWeatherSimulationGpu(
			gpu.Device, gpu.Pipeline, gpu.State, expected.Tick, profile, {}, 128, &expected.Definition
		));
		REQUIRE(gpu.Finish());
		ComparePhysical(gpu, expected);
	}
	CHECK(expected.Budget.TriggerEnthalpyJoules > start.Budget.TriggerEnthalpyJoules);
	CHECK(expected.Budget.PrecipitationWaterKilograms > start.Budget.PrecipitationWaterKilograms);
	CHECK(expected.HailKilogramsPerCubicMetre != start.HailKilogramsPerCubicMetre);

	// A definition without hail or storms can follow on the same resident grid.
	auto calm = expected.Definition;
	calm.Storm = {};
	++calm.WorldEpoch;
	auto quiet = weather::CreateSimulation(calm, {}, {}, expected.GroundHeightMetres);
	REQUIRE(quiet);
	const auto replacement = weather::EncodeCheckpoint(*quiet);
	REQUIRE(replacement);
	REQUIRE(weather::StepSimulation(*quiet) == weather::SimulationStatus::Success);
	REQUIRE(
		StageWeatherSimulationGpu(gpu.Device, gpu.Pipeline, gpu.State, 1, profile, *replacement, 128, &calm)
	);
	REQUIRE(gpu.Finish());
	ComparePhysical(gpu, *quiet);
}

// Everything a transition publishes, to compare two ways to the same tick bit for bit.
static std::vector<std::byte> PublishedBytes(SimulationDevice &gpu) {
	const uint32_t cells = gpu.State.CellCount;
	auto bytes = gpu.Read(gpu.State.PublishedCells, cells * 32);
	for (const auto &part :
		 {gpu.Read(gpu.State.PublishedRain, cells * 4),
		  gpu.Read(gpu.State.PublishedPacked, cells * 8),
		  gpu.Read(gpu.State.PublishedHail, gpu.State.HailBytes)})
		bytes.insert(bytes.end(), part.begin(), part.end());
	return bytes;
}

// A client that is 128 ticks behind, and a tick whose projection alone is more than one submission:
// no submission passes the limit, and the cells are those of one tick at a time.
static void CheckLongTransitionsAreCut(test::FixtureDevice &fixture) {
	struct Way {
		uint32_t Iterations, Ticks;
	};
	for (const Way way : {Way{128, 128}, Way{4096, 2}}) {
		CAPTURE(way.Iterations);
		auto start = StormSnapshot();
		start.Definition.ProjectionIterations = way.Iterations;
		const auto checkpoint = weather::EncodeCheckpoint(start);
		REQUIRE(checkpoint);
		weather::EncodingProfile profile;
		profile.CellSizeMetres = start.Definition.Grid.CellSizeMetres;
		const uint64_t end = start.Tick + way.Ticks;
		const auto stage = [&](SimulationDevice &gpu, uint64_t target, std::span<const std::byte> from) {
			return StageWeatherSimulationGpu(
				gpu.Device, gpu.Pipeline, gpu.State, target, profile, from, 128, &start.Definition, true
			);
		};
		SimulationDevice late{fixture}, steady{fixture};
		// The checkpoint shows at once. What follows it is worked off behind it.
		REQUIRE(stage(late, end, *checkpoint));
		REQUIRE(late.Finish());
		CHECK(late.State.Tick == start.Tick);
		REQUIRE(stage(steady, start.Tick, *checkpoint));
		REQUIRE(steady.Finish());

		const auto shown = PublishedBytes(late);
		const uint64_t before = late.State.Submissions;
		REQUIRE(stage(late, end, {}));
		CHECK(late.State.Run->TargetTick == end);
		CHECK_FALSE(late.State.Run->Finished);
		CHECK(PublishedBytes(late) == shown);
		late.LargestSubmission = 0;
		REQUIRE(late.Finish());
		CHECK(late.State.Tick == end);
		const uint64_t work = SIMULATION_DISPATCH_WORK + late.State.CellCount;
		CHECK(late.LargestSubmission * work <= SIMULATION_SUBMISSION_WORK);
		// It is cut no finer than it has to be.
		const uint64_t dispatches = uint64_t(way.Ticks) * (way.Iterations + 4) + 3;
		const uint64_t whole = SIMULATION_SUBMISSION_WORK / work;
		CHECK(late.State.Submissions - before == (dispatches + whole - 1) / whole);

		for (uint64_t tick = start.Tick + 1; tick <= end; ++tick) {
			REQUIRE(stage(steady, tick, {}));
			REQUIRE(steady.Finish());
		}
		CHECK(PublishedBytes(late) == PublishedBytes(steady));
	}
}

// A transition with more work than its share of frames publishes what it reaches, and a checkpoint it could
// only bring to before the published tick does not take the sky back.
static void CheckSlowTransitionsPublishWhatTheyReach(test::FixtureDevice &fixture) {
	SimulationDevice gpu{fixture};
	// As many cells as a grid may have, so that a transition holds few ticks.
	weather::SimulationDefinition definition;
	definition.Grid.Cells = {64, 16, 64};
	definition.Grid.CellSizeMetres = 64;
	definition.MaximumVelocityMetresPerSecond = 8;
	const auto state = weather::CreateSimulation(definition, {}, {});
	REQUIRE(state);
	const auto old = weather::EncodeCheckpoint(*state);
	REQUIRE(old);
	weather::EncodingProfile profile;
	profile.CellSizeMetres = definition.Grid.CellSizeMetres;
	const auto stage = [&](uint64_t target, std::span<const std::byte> from) {
		return StageWeatherSimulationGpu(
			gpu.Device, gpu.Pipeline, gpu.State, target, profile, from, 128, &definition, true
		);
	};
	REQUIRE(stage(state->Tick, *old));
	REQUIRE(gpu.Finish());
	const uint64_t clock = state->Tick + 100;
	const uint64_t before = gpu.State.Submissions;
	REQUIRE(stage(clock, {}));
	REQUIRE(gpu.Finish());
	const uint64_t reached = gpu.State.Tick;
	CHECK(reached > state->Tick);
	CHECK(reached < clock);
	CHECK(gpu.State.Submissions - before <= SIMULATION_TRANSITION_SUBMISSIONS + 1);

	REQUIRE(stage(clock + 1, {}));
	REQUIRE(gpu.Finish());
	const uint64_t twice = gpu.State.Tick;
	CHECK(twice > reached);
	REQUIRE(stage(clock + 2, *old));
	CHECK(gpu.State.Run->FirstTick == twice);
	CHECK_FALSE(gpu.State.Run->FromCheckpoint);
	REQUIRE(gpu.Finish());

	// One from the present is taken, though it is a jump.
	auto present = weather::CreateSimulation(definition, {}, {});
	REQUIRE(present);
	present->Tick = clock;
	present->ForcingHistory.front().Tick = clock;
	const auto fresh = weather::EncodeCheckpoint(*present);
	REQUIRE(fresh);
	REQUIRE(stage(clock + 3, *fresh));
	CHECK(gpu.State.Run->FirstTick == clock);
	REQUIRE(gpu.Finish());
	CHECK(gpu.State.Tick == clock + 3);
}

// Stateful GPU Escape top transports upward moisture with a closed lower face.
static void CheckEscapeTopTransportsMoisture(test::FixtureDevice &fixture) {
	SimulationDevice gpu{fixture};
	auto expected = Snapshot(weather::SolverBoundary::Open, false);
	auto forcing = expected.ForcingHistory.back();
	forcing.OpenVelocityMetresPerSecond[1] = 1;
	forcing.AccelerationMetresPerSecondSquared[1] = .25f;
	forcing.Inflow.VapourKilogramsPerKilogram = 0;
	forcing.Inflow.CondensateKilogramsPerCubicMetre = 0;
	REQUIRE(weather::AddSimulationForcing(expected, forcing));
	const auto checkpoint = weather::EncodeCheckpoint(expected);
	REQUIRE(checkpoint);
	weather::EncodingProfile profile;
	profile.CellSizeMetres = expected.Definition.Grid.CellSizeMetres;
	REQUIRE(StageWeatherSimulationGpu(
		gpu.Device, gpu.Pipeline, gpu.State, 0, profile, *checkpoint, 128, &expected.Definition
	));
	REQUIRE(gpu.Finish());
	const double initialWater = weather::SimulationWaterKilograms(expected);
	for (uint64_t tick = 1; tick <= 4; ++tick) {
		REQUIRE(weather::StepSimulation(expected) == weather::SimulationStatus::Success);
		REQUIRE(StageWeatherSimulationGpu(
			gpu.Device, gpu.Pipeline, gpu.State, tick, profile, {}, 128, &expected.Definition
		));
		REQUIRE(gpu.Finish());
		ComparePhysical(gpu, expected);
	}
	float upwardTopFlow = 0;
	for (uint32_t z = 0; z < 4; ++z)
		for (uint32_t x = 0; x < 4; ++x)
			upwardTopFlow += expected.Cells[x + 4 * (3 + 4 * z)].VelocityMetresPerSecond[1];
	CHECK(upwardTopFlow > 0);
	CHECK(expected.Budget.BoundaryWaterKilograms < 0);
	CHECK(weather::SimulationWaterKilograms(expected) < initialWater);
}

// Rejected stateful GPU trials retain published cells rain and terrain.
static void CheckRejectedTrialsRetainPublished(test::FixtureDevice &fixture) {
	SimulationDevice gpu{fixture};
	auto original = Snapshot(weather::SolverBoundary::Periodic, false);
	const auto checkpoint = weather::EncodeCheckpoint(original);
	REQUIRE(checkpoint);
	weather::EncodingProfile profile;
	profile.CellSizeMetres = 8;
	REQUIRE(StageWeatherSimulationGpu(gpu.Device, gpu.Pipeline, gpu.State, 0, profile, *checkpoint));
	REQUIRE(gpu.Finish());
	const auto cells = gpu.Read(gpu.State.PublishedCells, 64 * 32);
	const auto rain = gpu.Read(gpu.State.PublishedRain, 64 * 4);
	const auto terrain = gpu.Read(gpu.State.PublishedTerrain, 64 * 4);
	weather::SolverCell geometryInitial;
	weather::SimulationForcing geometryForcing;
	geometryForcing.Inflow = geometryInitial;
	const std::array<float, 16> replacementHeights{4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4};
	const auto sameRevisionTerrain =
		weather::CreateSimulation(original.Definition, geometryInitial, geometryForcing, replacementHeights);
	REQUIRE(sameRevisionTerrain);
	const auto sameRevisionCheckpoint = weather::EncodeCheckpoint(*sameRevisionTerrain);
	REQUIRE(sameRevisionCheckpoint);
	CHECK_FALSE(
		StageWeatherSimulationGpu(gpu.Device, gpu.Pipeline, gpu.State, 0, profile, *sameRevisionCheckpoint)
	);
	CHECK_FALSE(gpu.State.Fence);
	auto definition = original.Definition;
	definition.MaximumVelocityMetresPerSecond = .01f;
	definition.TerrainRevision++;
	weather::SolverCell initial;
	initial.VapourKilogramsPerKilogram = .005f;
	initial.CondensateKilogramsPerCubicMetre = .004f;
	weather::SimulationForcing forcing;
	forcing.AccelerationMetresPerSecondSquared[0] = 256;
	forcing.Inflow = initial;
	const std::array<float, 16> heights{4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4};
	const auto trial = weather::CreateSimulation(definition, initial, forcing, heights);
	REQUIRE(trial);
	const auto trialCheckpoint = weather::EncodeCheckpoint(*trial);
	REQUIRE(trialCheckpoint);
	REQUIRE(StageWeatherSimulationGpu(
		gpu.Device, gpu.Pipeline, gpu.State, 1, profile, *trialCheckpoint, 128, &definition
	));
	CHECK_FALSE(gpu.Finish());
	CHECK(gpu.State.Tick == 0);
	CHECK(gpu.State.Definition == original.Definition);
	CHECK(gpu.Read(gpu.State.PublishedCells, 64 * 32) == cells);
	CHECK(gpu.Read(gpu.State.PublishedRain, 64 * 4) == rain);
	CHECK(gpu.Read(gpu.State.PublishedTerrain, 64 * 4) == terrain);
	CHECK_FALSE(StageWeatherSimulationGpu(
		gpu.Device, gpu.Pipeline, gpu.State, 1, profile, *checkpoint, 128, &definition
	));
	CHECK_FALSE(gpu.State.Fence);
}

TEST_CASE(
	"stateful GPU evolution agrees with CPU and keeps published state", "[render][gpu][weather-stateful][.]"
) {
	test::FixtureDevice fixture;
	fixture.Initialise();
	CheckEvolutionMatchesCpu(fixture);
	CheckStormMatchesCpu(fixture);
	CheckEscapeTopTransportsMoisture(fixture);
	CheckRejectedTrialsRetainPublished(fixture);
}

TEST_CASE(
	"stateful GPU transitions are cut into submissions of bounded work", "[render][gpu][weather-stateful][.]"
) {
	test::FixtureDevice fixture;
	fixture.Initialise();
	CheckLongTransitionsAreCut(fixture);
	CheckSlowTransitionsPublishWhatTheyReach(fixture);
}
