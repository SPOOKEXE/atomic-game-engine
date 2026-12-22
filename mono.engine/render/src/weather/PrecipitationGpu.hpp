#pragma once

// The camera-local precipitation map: what `weather-precipitation.comp` writes round a weather
// particle field and `gpu-particle-field.comp` reads at each particle. The map samples the analytic
// field, or the resident solver cells of a stateful weather, so no CPU query feeds the particles.

#include "weather/WeatherGpu.hpp"

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/vec4.hpp>

#include <cstdint>
#include <optional>

namespace engine::render {
	// Most columns a side, the heights, and the bytes of one node.
	inline constexpr uint32_t PRECIPITATION_MAP_COLUMNS = 16;
	inline constexpr uint32_t PRECIPITATION_MAP_HEIGHTS = 4;
	inline constexpr uint32_t PRECIPITATION_NODE_BYTES = 32;
	inline constexpr uint32_t PRECIPITATION_MAP_BYTES = PRECIPITATION_MAP_COLUMNS *
														PRECIPITATION_MAP_COLUMNS *
														PRECIPITATION_MAP_HEIGHTS * PRECIPITATION_NODE_BYTES;

	// `WeatherFallModel` flags, as weather-precipitation.glsl names them.
	inline constexpr uint32_t WEATHER_FALL_STATEFUL = 1;
	inline constexpr uint32_t WEATHER_FALL_SIMULATED_HAIL = 2;
	inline constexpr uint32_t WEATHER_FALL_PERIODIC_X = 4;
	inline constexpr uint32_t WEATHER_FALL_PERIODIC_Z = 8;

	// `PrecipitationMap` in weather-precipitation-map.glsl.
	struct PrecipitationMapLayout {
		glm::vec4 Origin{};
		glm::vec4 Shape{};
	};

	// What `weather-precipitation.comp` reads: the field, `WeatherFallModel`, the map and its columns.
	struct PrecipitationMapUniforms {
		WeatherGpuUniforms Field{};
		glm::vec4 Scales{};
		glm::vec4 Wind{};
		glm::vec4 Air{};
		glm::vec4 Levels[2]{};
		glm::vec4 Layer{};
		glm::vec4 Hail{};
		glm::uvec4 Grid{};
		glm::ivec4 Origin{};
		PrecipitationMapLayout Map{};
		glm::ivec4 Column{};
	};
	static_assert(sizeof(PrecipitationMapUniforms) == sizeof(WeatherGpuUniforms) + 12 * sizeof(glm::vec4));

	struct PrecipitationMapPlan {
		PrecipitationMapUniforms Uniforms;
		// Published solver storage, all null for a procedural field. `Hail` is null too for a
		// definition that grows none.
		//@{
		SDL_GPUBuffer *Cells = nullptr;
		SDL_GPUBuffer *Rain = nullptr;
		SDL_GPUBuffer *Terrain = nullptr;
		SDL_GPUBuffer *Hail = nullptr;
		//@}
		// Equal while the map would come out the same.
		uint64_t Signature = 0;
	};

	// Describes the authored precipitation and air of `environment` at its clock. `groundMetres` is
	// where precipitation ends. A stateful weather leaves the field empty for `UsePhysicalGrid`. Empty
	// without an enabled weather or with a procedural one that does not compile.
	[[nodiscard]] std::optional<PrecipitationMapUniforms>
	PrecipitationUniformsOf(const scene::Environment &environment, float groundMetres);
	// Points the model at a solver grid rather than the analytic field.
	void UsePhysicalGrid(PrecipitationMapUniforms &uniforms, const weather::SimulationDefinition &definition);
	// Lays the map over a box, columns on canonical cell centres. False outside the canonical range.
	[[nodiscard]] bool PlacePrecipitationMap(
		PrecipitationMapUniforms &uniforms, const core::CFrame &frame, core::Vector3 halfExtentMetres
	);
	// Everything above for one particle field. `physical` is the world's published solver owner, which
	// a stateful weather needs; without it there is nothing to fall yet.
	[[nodiscard]] std::optional<PrecipitationMapPlan> PlanPrecipitationMap(
		const scene::Environment &environment,
		const WeatherPhysicalOwner *physical,
		const core::CFrame &frame,
		core::Vector3 halfExtentMetres
	);
	// Fills `map`, which holds `PRECIPITATION_MAP_BYTES`. `unused` stands in for solver storage the
	// plan does not have: any buffer a compute shader may read.
	[[nodiscard]] bool RecordPrecipitationMap(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUBuffer *map,
		SDL_GPUBuffer *unused,
		const PrecipitationMapPlan &plan
	);
}
