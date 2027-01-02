// The precipitation channel on a real device: its map against the CPU queries it mirrors, and
// particles that follow the map.

#include "weather/PrecipitationGpu.hpp"

#include "../RenderFixture.hpp"
#include "resources/BuiltInShaders.hpp"
#include "resources/GpuHeap.hpp"
#include "resources/ShaderBinary.hpp"
#include "weather/GpuParticleFieldUniforms.hpp"
#include "weather/WeatherGpu.hpp"
#include "weather/WeatherSimulationGpu.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/weather/Clock.hpp>
#include <engine/weather/Consumers.hpp>
#include <engine/weather/Runtime.hpp>
#include <engine/weather/StatefulRuntime.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/gtx/quaternion.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <span>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.precipitationgpu")
TEST_DEPENDS("engine.weather.consumers")
TEST_DEPENDS("engine.weather.statefulruntime")
TEST_DEPENDS("engine.render.weathersimulationgpu")

namespace {
	using namespace engine;
	using namespace engine::render;
	using Catch::Approx;

	struct PipelineShape {
		uint32_t Samplers = 0;
		uint32_t Reads = 0;
		uint32_t Writes = 1;
		uint32_t Threads = 64;
	};

	// Compute pipelines and buffers on a shared headless renderer, released together.
	struct ComputeDevice {
		SDL_GPUDevice *Device = nullptr;
		std::vector<SDL_GPUComputePipeline *> Pipelines{};
		std::vector<SDL_GPUBuffer *> Buffers{};
		std::vector<SDL_GPUTexture *> Textures{};
		std::vector<SDL_GPUSampler *> Samplers{};

		explicit ComputeDevice(test::FixtureDevice &fixture)
			: Device(static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device)) {}

		~ComputeDevice() {
			for (auto *buffer : Buffers)
				gpu::ReleaseBuffer(Device, buffer);
			for (auto *texture : Textures)
				gpu::ReleaseTexture(Device, texture);
			for (auto *sampler : Samplers)
				SDL_ReleaseGPUSampler(Device, sampler);
			for (auto *pipeline : Pipelines)
				SDL_ReleaseGPUComputePipeline(Device, pipeline);
		}

		SDL_GPUComputePipeline *Pipeline(const char *name, const PipelineShape &shape) {
			const auto binary = ShaderBinaryFor(Device);
			const std::vector<uint8_t> bytes = BuiltInShaderCode(name);
			REQUIRE_FALSE(bytes.empty());
			SDL_GPUComputePipelineCreateInfo info{};
			info.code = bytes.data();
			info.code_size = bytes.size();
			info.format = binary.Format;
			info.entrypoint = binary.EntryPoint;
			info.num_samplers = shape.Samplers;
			info.num_readonly_storage_buffers = shape.Reads;
			info.num_readwrite_storage_buffers = shape.Writes;
			info.num_uniform_buffers = 1;
			info.threadcount_x = shape.Threads;
			info.threadcount_y = info.threadcount_z = 1;
			auto *pipeline = SDL_CreateGPUComputePipeline(Device, &info);
			REQUIRE(pipeline);
			Pipelines.push_back(pipeline);
			return pipeline;
		}

		SDL_GPUBuffer *Buffer(uint32_t bytes) {
			SDL_GPUBufferCreateInfo info{};
			info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
			info.size = bytes;
			auto *buffer = gpu::CreateBuffer(Device, &info);
			REQUIRE(buffer);
			Buffers.push_back(buffer);
			return buffer;
		}

		// Records with `record(command)`, submits and waits for the device.
		template <class Record> void Run(const Record &record) {
			auto *command = SDL_AcquireGPUCommandBuffer(Device);
			REQUIRE(command);
			record(command);
			const auto release = [this](SDL_GPUFence *fence) { SDL_ReleaseGPUFence(Device, fence); };
			std::unique_ptr<SDL_GPUFence, decltype(release)> fence(
				SDL_SubmitGPUCommandBufferAndAcquireFence(command), release
			);
			REQUIRE(fence);
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			while (!SDL_QueryGPUFence(Device, fence.get()) && std::chrono::steady_clock::now() < deadline)
				SDL_Delay(1);
			REQUIRE(SDL_QueryGPUFence(Device, fence.get()));
		}

		// A transfer buffer holding `bytes`, or room for that many when `data` is null.
		auto Transfer(const void *data, uint32_t bytes) {
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = data ? SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD : SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
			info.size = bytes;
			const auto release = [this](SDL_GPUTransferBuffer *transfer) {
				gpu::ReleaseTransferBuffer(Device, transfer);
			};
			std::unique_ptr<SDL_GPUTransferBuffer, decltype(release)> transfer(
				gpu::CreateTransferBuffer(Device, &info), release
			);
			REQUIRE(transfer);
			if (data) {
				void *mapped = SDL_MapGPUTransferBuffer(Device, transfer.get(), false);
				REQUIRE(mapped);
				std::memcpy(mapped, data, bytes);
				SDL_UnmapGPUTransferBuffer(Device, transfer.get());
			}
			return transfer;
		}

		SDL_GPUBuffer *Upload(std::span<const std::byte> bytes) {
			const auto size = static_cast<uint32_t>(bytes.size());
			auto *buffer = Buffer(size);
			const auto transfer = Transfer(bytes.data(), size);
			Run([&](SDL_GPUCommandBuffer *command) {
				auto *copy = SDL_BeginGPUCopyPass(command);
				REQUIRE(copy);
				const SDL_GPUTransferBufferLocation source{transfer.get(), 0};
				const SDL_GPUBufferRegion target{buffer, 0, size};
				SDL_UploadToGPUBuffer(copy, &source, &target, false);
				SDL_EndGPUCopyPass(copy);
			});
			return buffer;
		}

		std::vector<glm::vec4> Read(SDL_GPUBuffer *buffer, uint32_t rows) {
			const uint32_t bytes = rows * sizeof(glm::vec4);
			const auto transfer = Transfer(nullptr, bytes);
			Run([&](SDL_GPUCommandBuffer *command) {
				auto *copy = SDL_BeginGPUCopyPass(command);
				REQUIRE(copy);
				const SDL_GPUBufferRegion source{buffer, 0, bytes};
				const SDL_GPUTransferBufferLocation target{transfer.get(), 0};
				SDL_DownloadFromGPUBuffer(copy, &source, &target);
				SDL_EndGPUCopyPass(copy);
			});
			const void *mapped = SDL_MapGPUTransferBuffer(Device, transfer.get(), false);
			REQUIRE(mapped);
			std::vector<glm::vec4> result(rows);
			std::memcpy(result.data(), mapped, bytes);
			SDL_UnmapGPUTransferBuffer(Device, transfer.get());
			return result;
		}
	};

	scene::Environment EnvironmentOf(const scene::WeatherCompute &controls, uint64_t tick) {
		scene::Environment environment;
		environment.HasWeatherCompute = true;
		environment.HasWeatherClock = true;
		environment.Weather = controls;
		const auto compiled = weather::Compile(controls);
		REQUIRE(compiled);
		const auto time = weather::ResolveTime(weather::InitialAnchor(compiled->Definition), tick);
		REQUIRE(time);
		environment.Clock.Tick = environment.Clock.AnchorTick = tick;
		environment.Clock.PhaseTick = time->PhaseTick;
		environment.Clock.DisplacementQ8 = time->DisplacementQ8;
		environment.Clock.DefinitionRevision = controls.DefinitionRevision;
		return environment;
	}

	// How many nodes of one comparison had each thing, so a test can insist it met them all.
	struct Coverage {
		uint32_t Dry = 0;
		uint32_t Liquid = 0;
		uint32_t Snow = 0;
		uint32_t Hail = 0;
		uint32_t Refused = 0;
	};

	// Fills the map `plan` describes and compares every node with `reference(position)`, skipping
	// positions the reference refuses.
	template <class Reference>
	Coverage CompareMap(
		ComputeDevice &gpu,
		SDL_GPUComputePipeline *pipeline,
		const PrecipitationMapPlan &plan,
		const Reference &reference
	) {
		auto *map = gpu.Buffer(PRECIPITATION_MAP_BYTES);
		auto *unused = gpu.Buffer(16);
		gpu.Run([&](SDL_GPUCommandBuffer *command) {
			REQUIRE(RecordPrecipitationMap(command, pipeline, map, unused, plan));
		});
		const auto &layout = plan.Uniforms.Map;
		const auto columns = static_cast<uint32_t>(layout.Shape.x);
		const auto heights = static_cast<uint32_t>(layout.Shape.y);
		REQUIRE(columns <= PRECIPITATION_MAP_COLUMNS);
		const auto rows = gpu.Read(map, columns * columns * heights * 2);
		Coverage coverage;
		for (uint32_t node = 0; node < columns * columns * heights; ++node) {
			const core::Vector3 position{
				layout.Origin.x + static_cast<float>(node % columns) * layout.Origin.w,
				layout.Origin.y + static_cast<float>(node / (columns * columns)) * layout.Shape.z,
				layout.Origin.z + static_cast<float>(node / columns % columns) * layout.Origin.w
			};
			const std::optional<weather::ConsumerSample> expected = reference(position);
			if (!expected) {
				++coverage.Refused;
				continue;
			}
			const auto &falling = expected->Precipitation;
			const auto &wind = expected->Air.WindMetresPerSecond;
			const glm::vec4 rates = rows[node * 2], flow = rows[node * 2 + 1];
			CAPTURE(node, position.X, position.Y, position.Z);
			const float total = falling.LiquidMillimetresPerHour + falling.SnowMillimetresPerHour +
								falling.HailMillimetresPerHour;
			const float margin = 0.001f + total * 0.002f;
			CHECK(rates.x == Approx(falling.LiquidMillimetresPerHour).margin(margin));
			CHECK(rates.y == Approx(falling.SnowMillimetresPerHour).margin(margin));
			CHECK(rates.z == Approx(falling.HailMillimetresPerHour).margin(margin));
			if (falling.HailMillimetresPerHour > margin)
				CHECK(rates.w / rates.z == Approx(falling.HailDiameterMetres).epsilon(0.002));
			CHECK(flow.x == Approx(wind.X).margin(0.002));
			CHECK(flow.y == Approx(wind.Y).margin(0.002));
			CHECK(flow.z == Approx(wind.Z).margin(0.002));
			coverage.Dry += total == 0;
			coverage.Liquid += falling.LiquidMillimetresPerHour > 0.1f;
			coverage.Snow += falling.SnowMillimetresPerHour > 0.1f;
			coverage.Hail += falling.HailMillimetresPerHour > 0.1f;
		}
		return coverage;
	}
}

// Storm cells, a sounding, a cold pool, a front, evaporation and hail at once, then a plain layer whose
// cell size is no power of two.
static void CheckProceduralMap(test::FixtureDevice &fixture) {
	ComputeDevice gpu(fixture);
	auto *pipeline = gpu.Pipeline("weather-precipitation.comp", {.Reads = 4});
	const auto compare = [&](const scene::WeatherCompute &controls,
							 uint64_t tick,
							 core::Vector3 centre,
							 core::Vector3 halfExtent) {
		const auto environment = EnvironmentOf(controls, tick);
		const auto plan = PlanPrecipitationMap(environment, nullptr, core::CFrame(centre), halfExtent);
		REQUIRE(plan);
		const auto compiled = weather::Compile(controls);
		const auto time = weather::WeatherTimeOf(environment.Clock);
		REQUIRE(time);
		return CompareMap(gpu, pipeline, *plan, [&](core::Vector3 position) {
			return weather::SampleConsumers(*compiled, *time, controls, position, -1.0e9f);
		});
	};

	scene::WeatherCompute storm;
	storm.CellSizeMetres = 128;
	storm.BaseHeightMetres = 1024;
	storm.ThicknessMetres = 10240;
	storm.CondensateScale = 0.005f;
	storm.SoundingLevels = 4;
	storm.CellStrength = 1;
	storm.ColdPoolCelsius = 8;
	storm.FrontDropCelsius = 7;
	storm.FrontHeadingDegrees = 30;
	storm.PrecipitationRate = 60;
	storm.HailIntensity = 0.8f;
	storm.RainEvaporation = 1;
	const auto compiled = weather::Compile(storm);
	REQUIRE(compiled);
	uint32_t heaviest = 0;
	uint64_t tick = 0;
	core::Vector3 core;
	for (uint64_t at = 0; at < 65536; at += 8192) {
		const auto time = weather::ResolveTime(weather::InitialAnchor(compiled->Definition), at);
		REQUIRE(time);
		for (int32_t z = 0; z < 256; z += 8)
			for (int32_t x = 0; x < 256; x += 8) {
				const uint32_t code = weather::PrecipitationCode(compiled->Definition, *time, x, z);
				if (code <= heaviest) continue;
				heaviest = code;
				tick = at;
				core = {(static_cast<float>(x) + 0.5f) * 128, 5000, (static_cast<float>(z) + 0.5f) * 128};
			}
	}
	REQUIRE(heaviest > 128);
	// Wide enough to reach from the heaviest rain out of the cell, from the ground to over the top.
	const auto storms = compare(storm, tick, core, {6000, 5000, 6000});
	CHECK(storms.Refused == 0);
	CHECK(storms.Dry > 100);
	CHECK(storms.Liquid > 10);
	CHECK(storms.Snow > 10);
	CHECK(storms.Hail > 10);

	scene::WeatherCompute plain;
	plain.CellSizeMetres = 50;
	plain.BaseHeightMetres = 400;
	plain.ThicknessMetres = 1600;
	plain.BaseTemperatureCelsius = 4;
	plain.PrecipitationRate = 8;
	plain.IceFraction = 0.6f;
	plain.HailIntensity = 0.5f;
	plain.WindMetresPerSecond = {3, 6, -2};
	const auto mixed = compare(plain, 777, {-310, 900, 4021}, {64, 1100, 64});
	CHECK(mixed.Refused == 0);
	CHECK(mixed.Dry > 0);
	CHECK(mixed.Liquid > 10);
	CHECK(mixed.Snow > 10);
	CHECK(mixed.Hail > 10);

	// The map is worth filling again only when the weather moved on or another column came into reach.
	const auto signature = [&](const scene::WeatherCompute &controls, uint64_t at, core::Vector3 centre) {
		const auto plan =
			PlanPrecipitationMap(EnvironmentOf(controls, at), nullptr, core::CFrame(centre), {64, 32, 64});
		REQUIRE(plan);
		return plan->Signature;
	};
	const auto settled = signature(plain, 777, {0, 900, 0});
	CHECK(signature(plain, 777, {1, 900, 1}) == settled);
	CHECK(signature(plain, 778, {0, 900, 0}) != settled);
	CHECK(signature(plain, 777, {50, 900, 0}) != settled);
	plain.PrecipitationRate = 9;
	CHECK(signature(plain, 777, {0, 900, 0}) != settled);
}

// A resident solver grid with painted cells over uneven ground, with and without simulated hail.
static void CheckStatefulMap(test::FixtureDevice &fixture) {
	ComputeDevice gpu(fixture);
	auto *pipeline = gpu.Pipeline("weather-precipitation.comp", {.Reads = 4});
	auto *evolve = gpu.Pipeline("weather-evolve.comp", {.Reads = 7, .Writes = 6});
	scene::RegisterSceneComponents();
	weather::RegisterWeatherRuntimeComponents();
	weather::RegisterStatefulWeatherComponents();
	for (const bool hail : {true, false}) {
		CAPTURE(hail);
		ecs::Store store(hail ? "precipitation.hail" : "precipitation.plain");
		const auto provider = store.Create("weather");
		scene::WeatherCompute controls;
		controls.Mode = scene::WeatherMode::Stateful;
		controls.CellSizeMetres = 64;
		controls.BaseHeightMetres = 0;
		controls.ThicknessMetres = 640;
		controls.ExtentMetres = {512, 640, 512};
		controls.PrecipitationRate = 10;
		controls.BoundaryX = hail ? scene::WeatherBoundary::Periodic : scene::WeatherBoundary::Open;
		controls.SoundingLevels = hail ? 4 : 0;
		controls.HailIntensity = hail ? 1.0f : 0.0f;
		store.Set(provider, controls);
		store.SetResource(
			weather::WeatherGroundQuery{[](const ecs::Store &,
										   std::span<const weather::WeatherGroundProbe> probes,
										   std::span<std::optional<float>> heights) {
				for (size_t index = 0; index < probes.size(); ++index)
					heights[index] = probes[index].Origin.X > 100 ? 130.0f : 0.0f;
			}}
		);
		store.AdvanceTick(0);
		weather::UpdateWeatherClocks(store);
		weather::UpdateStatefulWeather(store);
		auto *state = store.GetMutable<weather::StatefulWeatherState>(provider);
		REQUIRE(state);
		auto &simulation = state->Simulation;
		REQUIRE(simulation.Cells.size() == 640);
		CHECK(simulation.HailKilogramsPerCubicMetre.empty() == !hail);
		uint32_t solid = 0;
		for (size_t index = 0; index < simulation.Cells.size(); ++index) {
			if (weather::SimulationCellFlags(simulation, index) & 1) {
				++solid;
				continue;
			}
			const auto unit = [&](uint32_t salt) {
				return static_cast<float>(weather::Hash(static_cast<uint32_t>(index) * 8 + salt) & 65535) /
					   65535.0f;
			};
			auto &cell = simulation.Cells[index];
			// Cold above and warm below, so some of the snow melts on its way.
			cell.TemperatureCelsius = 8 - static_cast<float>(index / 8 % 10) * 3 + unit(0) * 4;
			cell.VelocityMetresPerSecond = {unit(1) * 12 - 6, unit(2) * 8 - 4, unit(3) * 12 - 6};
			simulation.FallingCondensateKilogramsPerCubicMetre[index] =
				unit(4) < 0.4f ? 0.0f : unit(5) * 0.001f;
			if (!hail || unit(6) < 0.4f) continue;
			simulation.HailKilogramsPerCubicMetre[index] = unit(7) * 0.0005f;
			simulation.HailStonesPerCubicMetre[index] = 0.05f + unit(5) * 4;
		}
		REQUIRE(solid > 0);
		simulation.Budget.InitialWaterKilograms = weather::SimulationWaterKilograms(simulation);
		simulation.Budget.InitialEnthalpyJoules = weather::SimulationEnthalpyJoules(simulation);
		REQUIRE(weather::PublishStatefulCheckpoint(store, provider));
		const auto checkpoint = store.Get<weather::StatefulWeatherCheckpoint>(provider)->Bytes;

		scene::Environment environment;
		environment.HasWeatherCompute = environment.HasWeatherClock = true;
		environment.Weather = controls;
		environment.Clock = *store.Get<scene::WeatherClock>(provider);
		WeatherPhysicalOwner owner;
		const core::Vector3 centre{0, 340, 0}, halfExtent{320, 345, 320};
		CHECK_FALSE(PlanPrecipitationMap(environment, &owner, core::CFrame(centre), halfExtent));
		auto &physical = owner.Physical;
		REQUIRE(StageWeatherSimulationGpu(
			gpu.Device, evolve, physical, simulation.Tick, WeatherEncodingOf(controls), checkpoint
		));
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (physical.Fence && std::chrono::steady_clock::now() < deadline) {
			(void)PollWeatherSimulationGpu(gpu.Device, evolve, physical);
			SDL_Delay(1);
		}
		REQUIRE(physical.Published);
		const auto plan = PlanPrecipitationMap(environment, &owner, core::CFrame(centre), halfExtent);
		REQUIRE(plan);
		CHECK((plan->Hail != nullptr) == hail);
		const auto coverage = CompareMap(gpu, pipeline, *plan, [&](core::Vector3 position) {
			// The map covers the air only, so it has no floor of its own.
			return weather::QueryStatefulWeather(store, provider, position, -1.0e9f);
		});
		CHECK(coverage.Refused > 0);
		CHECK(coverage.Dry > 10);
		CHECK(coverage.Liquid > 10);
		CHECK(coverage.Snow > 10);
		CHECK((coverage.Hail > 10) == hail);

		// The clock runs between solver ticks and the resident cells do not.
		environment.Clock.PhaseTick += 5;
		CHECK(
			PlanPrecipitationMap(environment, &owner, core::CFrame(centre), halfExtent)->Signature ==
			plan->Signature
		);
		ReleaseWeatherSimulationGpu(gpu.Device, physical);
	}
}

// Rain on one side of a map, hail in one corner and nothing at all on the other side.
static void CheckParticlesFollowMap(test::FixtureDevice &fixture) {
	constexpr uint32_t PARTICLES = 8192, SPLASHES = 1024, COLUMNS = 4, HEIGHTS = 2;
	constexpr float STONE = 0.04f;
	ComputeDevice gpu(fixture);
	auto *pipeline =
		gpu.Pipeline("gpu-particle-field.comp", {.Samplers = 1, .Reads = 2, .Writes = 2, .Threads = 256});

	// Columns at -48, -16, 16 and 48 metres. Everything west of -16 rains half the bound, its south side
	// hails the whole bound, and everything east of 16 is dry with the wind the other way.
	std::vector<glm::vec4> nodes;
	for (uint32_t node = 0; node < COLUMNS * COLUMNS * HEIGHTS; ++node) {
		const bool west = node % COLUMNS < 2, south = node / COLUMNS % COLUMNS >= 2;
		const glm::vec4 rain{10, 0, 0, 0}, stones{0, 0, 20, 20 * STONE};
		nodes.push_back(west ? (south ? stones : rain) : glm::vec4{});
		nodes.push_back(west ? glm::vec4{5, 0, 0, 0} : glm::vec4{-7, 0, 2, 0});
	}
	const weather::PrecipitationEmission emission{.BoundMillimetresPerHour = 20, .Hail = true};
	const core::Vector3 half{48, 24, 48};
	const auto field = weather::BuildPrecipitationParticles(emission, half);
	REQUIRE(field);
	std::vector<glm::vec4> samples;
	std::array<uint32_t, 3> layers{};
	for (const auto &spawn : field->SpawnSamples) {
		++layers[spawn.Layer];
		samples.push_back({spawn.Position.X, spawn.Position.Y, spawn.Position.Z, spawn.Lifetime});
		samples.push_back({spawn.Velocity.X, spawn.Velocity.Y, spawn.Velocity.Z, 0});
		std::memcpy(&samples.back().w, &spawn.Layer, sizeof(spawn.Layer));
	}
	auto *map = gpu.Upload(std::as_bytes(std::span(nodes)));
	auto *paths = gpu.Upload(std::as_bytes(std::span(samples)));
	auto *states = gpu.Buffer(PARTICLES * 32);
	const std::vector<glm::vec4> noSplashes(1 + SPLASHES * 2);
	auto *splashes = gpu.Upload(std::as_bytes(std::span(noSplashes)));

	// An exposure map of level ground at the bottom of the field, seen from 50 m above its centre.
	SDL_GPUTextureCreateInfo textureInfo{};
	textureInfo.type = SDL_GPU_TEXTURETYPE_2D;
	textureInfo.format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
	textureInfo.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
	textureInfo.width = textureInfo.height = textureInfo.layer_count_or_depth = textureInfo.num_levels = 1;
	auto *texture = gpu::CreateTexture(gpu.Device, &textureInfo);
	REQUIRE(texture);
	gpu.Textures.push_back(texture);
	const SDL_GPUSamplerCreateInfo samplerInfo{};
	auto *sampler = SDL_CreateGPUSampler(gpu.Device, &samplerInfo);
	REQUIRE(sampler);
	gpu.Samplers.push_back(sampler);
	const auto groundAt = [&](float height) {
		const float ground = (50 - height) / 100;
		const auto groundTransfer = gpu.Transfer(&ground, sizeof(ground));
		gpu.Run([&](SDL_GPUCommandBuffer *command) {
			auto *copy = SDL_BeginGPUCopyPass(command);
			REQUIRE(copy);
			SDL_GPUTextureTransferInfo source{};
			source.transfer_buffer = groundTransfer.get();
			SDL_GPUTextureRegion target{};
			target.texture = texture;
			target.w = target.h = target.d = 1;
			SDL_UploadToGPUTexture(copy, &source, &target, false);
			SDL_EndGPUCopyPass(copy);
		});
	};
	groundAt(-half.Y);

	GpuParticleFieldUniforms uniforms;
	uniforms.CentreDelta = {0, 0, 0, 0};
	uniforms.Bounds = {half.X, half.Y, half.Z, 0};
	uniforms.Control = {PARTICLES, field->Seed, 1, 7};
	uniforms.Samples = {static_cast<uint32_t>(field->SpawnSamples.size()), PARTICLES_WEATHER_MAP, 0, 0};
	uniforms.RainMap = {
		glm::vec4{1.0f / 64, 0, 0, 0}, glm::vec4{0, 0, 1.0f / 64, 0}, glm::vec4{0, -0.01f, 0, 0.5f}
	};
	uniforms.RainState = {0, 0, 1, 0.01f};
	uniforms.Splash = {static_cast<float>(SPLASHES), 40, 0, 0};
	uniforms.Local.Map.Origin = {-48, -half.Y, -48, 32};
	uniforms.Local.Map.Shape = {COLUMNS, HEIGHTS, 2 * half.Y, 0};
	uniforms.Local.Rates = {20, 1, 20, 0};
	uniforms.Local.Paths = {layers[0], layers[0] + layers[1], 0, 1};
	const auto step = [&] {
		gpu.Run([&](SDL_GPUCommandBuffer *command) {
			std::array<SDL_GPUStorageBufferReadWriteBinding, 2> outputs{};
			outputs[0].buffer = states;
			outputs[1].buffer = splashes;
			auto *pass = SDL_BeginGPUComputePass(command, nullptr, 0, outputs.data(), 2);
			REQUIRE(pass);
			SDL_BindGPUComputePipeline(pass, pipeline);
			const SDL_GPUTextureSamplerBinding exposure{texture, sampler};
			SDL_BindGPUComputeSamplers(pass, 0, &exposure, 1);
			const std::array inputs{paths, map};
			SDL_BindGPUComputeStorageBuffers(pass, 0, inputs.data(), 2);
			SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof(uniforms));
			SDL_DispatchGPUCompute(pass, PARTICLES / 256, 1, 1);
			SDL_EndGPUComputePass(pass);
		});
	};
	step();
	uniforms.CentreDelta.w = 1.0f / 30;
	uniforms.Control.z = 0;
	uniforms.Splash.w = 16;
	for (uint32_t frame = 0; frame < 60; ++frame) {
		uniforms.Splash.z = static_cast<float>(frame + 1) / 30;
		step();
	}

	const auto particles = gpu.Read(states, PARTICLES * 2);
	uint32_t rained = 0, raining = 0, hailed = 0, hailing = 0, dry = 0;
	for (uint32_t index = 0; index < PARTICLES; ++index) {
		const glm::vec4 position = particles[index * 2], velocity = particles[index * 2 + 1];
		const auto layer = static_cast<uint32_t>(position.w);
		CAPTURE(index, position.x, position.y, position.z, position.w, velocity.x, velocity.y, velocity.z);
		REQUIRE(std::abs(position.x) <= half.X);
		REQUIRE(std::abs(position.z) <= half.Z);
		REQUIRE(layer <= 3);
		if (position.x > 16) {
			++dry;
			CHECK(layer == 3);
		} else if (position.x < -16 && position.z < -16) {
			++rained;
			CHECK((layer == 0 || layer == 3));
			if (layer != 0) continue;
			++raining;
			CHECK(velocity.x == Approx(5).margin(0.001));
			CHECK(velocity.y == Approx(-weather::TERMINAL_METRES_PER_SECOND[0]).margin(0.001));
		} else if (position.x < -16 && position.z > 16) {
			++hailed;
			CHECK(layer == 2);
			++hailing;
			CHECK(velocity.x == Approx(5).margin(0.001));
			// Stones fall and are drawn by the size that falls here.
			CHECK(velocity.y == Approx(-weather::HailFallSpeed(STONE)).margin(0.001));
			CHECK(position.w - 2 == Approx(STONE * 1.8f / 0.045f * 0.25f).margin(0.0001));
		}
	}
	CHECK(dry > 500);
	CHECK(hailing > 300);
	CHECK(hailing == hailed);
	// Half the bound falls, so half the particles show it.
	REQUIRE(rained > 300);
	CHECK(static_cast<float>(raining) / static_cast<float>(rained) == Approx(0.5f).margin(0.08));

	// Splashes land on the ground where it rains and nowhere else.
	const auto landed = gpu.Read(splashes, 1 + SPLASHES * 2);
	uint32_t count = 0;
	std::memcpy(&count, &landed[0].x, sizeof(count));
	CHECK(count > 100);
	REQUIRE(count <= SPLASHES);
	for (uint32_t index = 0; index < count; ++index) {
		const glm::vec4 at = landed[1 + index * 2];
		CHECK(at.x < 16);
		CHECK(at.z < 16);
		CHECK(at.y == Approx(-half.Y).margin(0.001));
	}

	// Under the clouds of a planet it falls the same all over the field, along the way down there, with a
	// field that lies on its side, over ground halfway up in it.
	constexpr float GROUND = -4, WENT = 8;
	groundAt(GROUND);
	const glm::quat turn = glm::rotation(glm::vec3{0, 1, 0}, glm::normalize(glm::vec3{0.8f, -0.3f, 0.5f}));
	const auto turned = [&](glm::vec4 row) { return glm::vec4{turn * glm::vec3{row}, row.w}; };
	uniforms.CentreDelta.w = 0;
	uniforms.Rotation = {turn.x, turn.y, turn.z, turn.w};
	uniforms.Control.z = 1;
	uniforms.RainMap = {
		turned({1.0f / 64, 0, 0, 0}), turned({0, 0, 1.0f / 64, 0}), turned({0, -0.01f, 0, 0.5f})
	};
	uniforms.Local.Map.Origin = {5, 10, 0, 0};
	uniforms.Local.Map.Shape = {0, 0, 0, 1};
	uniforms.Splash = {static_cast<float>(SPLASHES), 12, 3, 0};
	uniforms.Samples.z = std::bit_cast<uint32_t>(20.0f);
	uniforms.Samples.w = std::bit_cast<uint32_t>(-5.0f);
	auto *freshSplashes = gpu.Upload(std::as_bytes(std::span(noSplashes)));
	splashes = freshSplashes;
	step();
	uniforms.CentreDelta.w = 1.0f / 30;
	uniforms.Control.z = 0;
	uniforms.Splash.w = 16;
	const glm::vec3 middle = turn * glm::vec3{WENT, 0, 0};
	for (uint32_t frame = 0; frame < 60; ++frame) {
		uniforms.Splash.z = 3 + static_cast<float>(frame + 1) / 30;
		if (frame == 50) {
			// The eye has walked on. The splashes stay where they were told to be.
			uniforms.CentreDelta = {middle, uniforms.CentreDelta.w};
			uniforms.Samples.z = std::bit_cast<uint32_t>(20.0f - WENT);
		}
		step();
	}
	const auto fallen = gpu.Read(states, PARTICLES * 2);
	std::array<uint32_t, 4> kinds{};
	std::array<uint32_t, 4> heights{};
	uint32_t low = 0, high = 0;
	std::vector<std::pair<int, int>> places;
	uint32_t above = 0;
	for (uint32_t index = 0; index < PARTICLES; ++index) {
		const glm::vec4 row = fallen[index * 2];
		const glm::vec3 at = glm::inverse(turn) * (glm::vec3{row} - middle);
		const glm::vec3 velocity = glm::inverse(turn) * glm::vec3{fallen[index * 2 + 1]};
		const auto layer = static_cast<uint32_t>(row.w);
		REQUIRE(layer <= 3);
		CAPTURE(index, at.x, at.y, at.z, layer, velocity.x, velocity.y, velocity.z);
		REQUIRE(std::abs(at.x) <= half.X + 0.01f);
		REQUIRE(std::abs(at.y) <= half.Y + 0.01f);
		REQUIRE(std::abs(at.z) <= half.Z + 0.01f);
		++kinds[layer];
		places.push_back({int(std::lround(at.x * 20)), int(std::lround(at.z * 20))});
		if (at.y > GROUND + 0.01f) ++above;
		if (layer > 1) continue;
		CHECK(at.y > GROUND - 0.01f);
		++heights[size_t(std::clamp((at.y - GROUND) / (half.Y - GROUND) * 4.0f, 0.0f, 3.0f))];
		if (at.x > half.X - WENT) ++(at.y < GROUND + (half.Y - GROUND) * 0.5f ? low : high);
		CHECK(std::hypot(velocity.x, velocity.z) < 1.0f);
		CHECK(velocity.y == Approx(-weather::TERMINAL_METRES_PER_SECOND[layer]).margin(0.01));
	}
	CHECK(float(kinds[0]) / float(above) == Approx(0.25f).margin(0.03));
	CHECK(float(kinds[1]) / float(above) == Approx(0.5f).margin(0.03));
	CHECK(kinds[2] == 0);
	// As much at every height, also where the box has just come to: no sheets that come down together.
	for (const uint32_t at : heights)
		CHECK(float(at) / float(kinds[0] + kinds[1]) == Approx(0.25f).margin(0.05));
	CHECK(low + high > 200);
	CHECK(float(low) / float(low + high) == Approx(0.5f).margin(0.15));
	// Nor in as many columns as there are paths.
	const size_t out = places.size();
	std::ranges::sort(places);
	places.erase(std::ranges::unique(places).begin(), places.end());
	CHECK(out > 2'000);
	CHECK(places.size() > out * 9 / 10);
	const auto struck = gpu.Read(splashes, 1 + SPLASHES * 2);
	std::memcpy(&count, &struck[0].x, sizeof(count));
	CHECK(count > 50);
	uint32_t near = 0;
	REQUIRE(count <= SPLASHES);
	for (uint32_t index = 0; index < count; ++index) {
		const glm::vec3 at = glm::inverse(turn) * glm::vec3{struck[1 + index * 2]};
		CHECK(std::hypot(at.x - 20, at.z + 5) <= 12.01f);
		if (std::hypot(at.x - 20, at.z + 5) < 8.5f) ++near;
		CHECK(at.y == Approx(GROUND).margin(0.01));
	}
	// Half the disc has most of them: they get fewer towards its rim.
	CHECK(near > (count - near) * 2);
}

TEST_CASE("the precipitation channel answers as the CPU does and moves the particles", "[weather][gpu][.]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	CheckProceduralMap(fixture);
	CheckStatefulMap(fixture);
	CheckParticlesFollowMap(fixture);
}
