#include "weather/PrecipitationGpu.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/environment/WeatherCompute.hpp>
#include <engine/weather/Clock.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

namespace engine::render {
	namespace {
		uint64_t UniformsSignature(const PrecipitationMapUniforms &uniforms, uint64_t signature) {
			using Words = std::array<uint32_t, sizeof(PrecipitationMapUniforms) / sizeof(uint32_t)>;
			for (const uint32_t word : std::bit_cast<Words>(uniforms))
				signature = scene::MixSignature(signature, word);
			return signature;
		}
	}

	std::optional<PrecipitationMapUniforms>
	PrecipitationUniformsOf(const scene::Environment &environment, float groundMetres) {
		const auto &controls = environment.Weather;
		if (!environment.HasWeatherCompute || !controls.Enabled) return std::nullopt;
		PrecipitationMapUniforms uniforms;
		// A simulated weather is read from its solver's cells, so only a procedural one has a field.
		if (controls.Mode == scene::WeatherMode::Procedural) {
			const auto compiled = weather::Compile(controls);
			if (!compiled) return std::nullopt;
			const auto time = environment.HasWeatherClock
								  ? weather::WeatherTimeOf(environment.Clock)
								  : weather::ResolveTime(weather::InitialAnchor(compiled->Definition), 0);
			if (!time) return std::nullopt;
			// The channel names its own columns, so the field's resident grid stays empty.
			uniforms.Field = WeatherUniformsOf(compiled->Definition, *time, {});
		}
		const auto profile = WeatherEncodingOf(controls);
		uniforms.Scales = {
			profile.CellSizeMetres,
			profile.VapourKilogramsPerKilogram,
			profile.TemperatureAnomalyCelsius,
			profile.PressureAnomalyHectopascals
		};
		uniforms.Wind = {
			profile.WindScaleMetresPerSecond.X,
			profile.WindScaleMetresPerSecond.Y,
			profile.WindScaleMetresPerSecond.Z,
			profile.BasePressureHectopascals
		};
		uniforms.Air = {
			profile.BaseTemperatureCelsius,
			profile.TemperatureLapseCelsiusPerKilometre,
			static_cast<float>(profile.Sounding.Count),
			groundMetres
		};
		static_assert(scene::MAX_WEATHER_LEVELS == 4);
		for (uint32_t index = 0; index < profile.Sounding.Count; ++index) {
			const auto &level = profile.Sounding.Levels[index];
			uniforms.Levels[index / 2][index % 2 * 2] = level.AltitudeMetres;
			uniforms.Levels[index / 2][index % 2 * 2 + 1] = level.TemperatureCelsius;
		}
		uniforms.Layer = {
			controls.BaseHeightMetres,
			controls.ThicknessMetres,
			controls.PrecipitationRate,
			controls.RainEvaporation
		};
		uniforms.Hail = {controls.HailIntensity, 0.0f, 0.0f, 0.0f};
		return uniforms;
	}

	void
	UsePhysicalGrid(PrecipitationMapUniforms &uniforms, const weather::SimulationDefinition &definition) {
		const auto &grid = definition.Grid;
		uint32_t flags = WEATHER_FALL_STATEFUL;
		if (definition.Storm.HailIntensity > 0) flags |= WEATHER_FALL_SIMULATED_HAIL;
		if (grid.Boundaries[0] == weather::SolverBoundary::Periodic) flags |= WEATHER_FALL_PERIODIC_X;
		if (grid.Boundaries[2] == weather::SolverBoundary::Periodic) flags |= WEATHER_FALL_PERIODIC_Z;
		uniforms.Scales.x = grid.CellSizeMetres;
		uniforms.Hail.y = definition.RainFallSpeedMetresPerSecond;
		uniforms.Grid = {grid.Cells[0], grid.Cells[1], grid.Cells[2], flags};
		uniforms.Origin = {grid.Origin[0], grid.Origin[1], grid.Origin[2], 0};
	}

	bool PlacePrecipitationMap(
		PrecipitationMapUniforms &uniforms, const core::CFrame &frame, core::Vector3 halfExtentMetres
	) {
		const float cell = uniforms.Scales.x;
		// Half extents of the upright box round the turned one.
		const auto reachAlong = [&](core::Vector3 axis) {
			const auto local = frame.VectorToObjectSpace(axis);
			return std::abs(local.X) * halfExtentMetres.X + std::abs(local.Y) * halfExtentMetres.Y +
				   std::abs(local.Z) * halfExtentMetres.Z;
		};
		const float reach = std::max(reachAlong({1, 0, 0}), reachAlong({0, 0, 1}));
		const float height = reachAlong({0, 1, 0});
		// One node of slack each side holds the half cell to a centre and the rounding to the stride.
		const double cells = 2.0 * reach / cell + 1.0;
		const double stride = std::max(1.0, std::ceil(cells / (PRECIPITATION_MAP_COLUMNS - 2)));
		const auto columns = static_cast<uint32_t>(std::ceil(cells / stride)) + 2;
		const auto first = [&](float centre) {
			const double column = std::floor((static_cast<double>(centre) - reach) / cell - 0.5);
			return std::floor(column / stride) * stride;
		};
		const double firstX = first(frame.Position.X), firstZ = first(frame.Position.Z);
		const double last = std::max(firstX, firstZ) + stride * columns;
		if (!std::isfinite(last) || std::min(firstX, firstZ) < INT32_MIN || last > INT32_MAX) return false;
		const auto centreOf = [&](double column) { return static_cast<float>((column + 0.5) * cell); };
		uniforms.Map.Origin = {
			centreOf(firstX), frame.Position.Y - height, centreOf(firstZ), static_cast<float>(stride * cell)
		};
		uniforms.Map.Shape = {
			static_cast<float>(columns),
			static_cast<float>(PRECIPITATION_MAP_HEIGHTS),
			std::max(2.0f * height / (PRECIPITATION_MAP_HEIGHTS - 1), 0.001f),
			0.0f
		};
		uniforms.Column = {
			static_cast<int32_t>(firstX), static_cast<int32_t>(firstZ), static_cast<int32_t>(stride), 0
		};
		return true;
	}

	std::optional<PrecipitationMapPlan> PlanPrecipitationMap(
		const scene::Environment &environment,
		const WeatherPhysicalOwner *physical,
		const core::CFrame &frame,
		core::Vector3 halfExtentMetres
	) {
		ENGINE_PROFILE_CAT("precipitation map plan", core::ProfileCategory::Weather);
		// Roofs and the ground end a particle's path on their own, so the map has no floor.
		const auto uniforms = PrecipitationUniformsOf(environment, -1.0e9f);
		if (!uniforms) return std::nullopt;
		PrecipitationMapPlan plan;
		plan.Uniforms = *uniforms;
		uint64_t storage = 1;
		if (environment.Weather.Mode == scene::WeatherMode::Stateful) {
			if (physical == nullptr || !physical->Physical.Published) return std::nullopt;
			const auto &solver = physical->Physical;
			plan.Cells = solver.PublishedCells;
			plan.Rain = solver.PublishedRain;
			plan.Terrain = solver.PublishedTerrain;
			if (solver.Definition.Storm.HailIntensity > 0) plan.Hail = solver.PublishedHail;
			UsePhysicalGrid(plan.Uniforms, solver.Definition);
			// Every accepted solver step publishes another buffer or another tick.
			storage = scene::MixSignature(reinterpret_cast<uintptr_t>(solver.PublishedCells), solver.Tick);
		}
		if (!PlacePrecipitationMap(plan.Uniforms, frame, halfExtentMetres)) return std::nullopt;
		plan.Signature = UniformsSignature(plan.Uniforms, storage);
		return plan;
	}

	bool RecordPrecipitationMap(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUBuffer *map,
		SDL_GPUBuffer *unused,
		const PrecipitationMapPlan &plan
	) {
		if (command == nullptr || pipeline == nullptr || map == nullptr || unused == nullptr) return false;
		SDL_GPUStorageBufferReadWriteBinding output{};
		output.buffer = map;
		auto *pass = SDL_BeginGPUComputePass(command, nullptr, 0, &output, 1);
		if (pass == nullptr) return false;
		SDL_BindGPUComputePipeline(pass, pipeline);
		const auto bound = [&](SDL_GPUBuffer *buffer) { return buffer != nullptr ? buffer : unused; };
		const std::array inputs{bound(plan.Cells), bound(plan.Rain), bound(plan.Terrain), bound(plan.Hail)};
		SDL_BindGPUComputeStorageBuffers(pass, 0, inputs.data(), static_cast<uint32_t>(inputs.size()));
		SDL_PushGPUComputeUniformData(command, 0, &plan.Uniforms, sizeof(plan.Uniforms));
		const auto &shape = plan.Uniforms.Map.Shape;
		const auto nodes = static_cast<uint32_t>(shape.x * shape.x * shape.y);
		SDL_DispatchGPUCompute(pass, (nodes + 63) / 64, 1, 1);
		SDL_EndGPUComputePass(pass);
		return true;
	}
}
