#include "weather/WeatherGpu.hpp"

#include "RenderTypes.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/GpuHeap.hpp"
#include "weather/WeatherFallback.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <span>

namespace engine::render {
	glm::uvec2 WeatherRayExtent(uint32_t width, uint32_t height) {
		const uint64_t pixels = uint64_t(width) * height;
		if (pixels <= WEATHER_RAY_BUDGET) return {width, height};
		const double scale = std::sqrt(double(WEATHER_RAY_BUDGET) / double(pixels));
		return {
			std::max(1u, static_cast<uint32_t>(std::floor(width * scale))),
			std::max(1u, static_cast<uint32_t>(std::floor(height * scale)))
		};
	}

	WeatherLook WeatherLookOf(const scene::Environment &environment, const scene::WeatherCompute &controls) {
		constexpr scene::CloudCompute defaults{};
		const auto &cloud = environment.CloudVolume;
		const auto &layer = environment.CloudLayer;
		WeatherLook look;
		look.Profile = static_cast<uint32_t>(cloud.Shader);
		const float base = controls.BaseHeightMetres * cloud.Height / defaults.Height;
		const float thickness =
			controls.ThicknessMetres * std::max(cloud.Thickness, 0.001f) / defaults.Thickness;
		const float scale = controls.ThicknessMetres / thickness;
		look.Vertical = {scale, controls.BaseHeightMetres - base * scale, base, base + thickness};
		const float period = std::max(cloud.CellSize, 0.001f) / defaults.CellSize;
		look.Texture.x = period;
		look.Texture.y = cloud.Detail / defaults.Detail;
		// The texture's octaves sit at multiples of 0.05 cells whose least
		// common multiple is 840 of them, and its lattice repeats every 1024
		// noise cells (weather-profile.glsl), so this length wraps every octave.
		const double wrap = 1024.0 * 840.0 * 0.05 * double(controls.CellSizeMetres) * double(period);
		const double length = std::hypot(double(layer.WindDirection.X), double(layer.WindDirection.Y));
		if (length > 0 && std::isfinite(length) && wrap > 0 && std::isfinite(environment.CloudTime)) {
			const double travel = double(layer.WindSpeed) * environment.CloudTime / length;
			look.Texture.z = float(std::fmod(double(layer.WindDirection.X) * travel, wrap));
			look.Texture.w = float(std::fmod(double(layer.WindDirection.Y) * travel, wrap));
		}
		look.SeedKey = (cloud.Seed - defaults.Seed) * 0x9e3779b9u;
		look.Scattering = cloud.Scattering;
		return look;
	}

	void ApplyWeatherLook(WeatherRayUniforms &uniforms, const WeatherLook &look) {
		uniforms.ImageExtent.z = look.Profile;
		uniforms.Vertical = look.Vertical;
		uniforms.Texture = look.Texture;
		uniforms.LookKeys = {look.SeedKey, std::bit_cast<uint32_t>(look.Scattering), 0, 0};
	}

	glm::vec4 WeatherHorizontalSpan(const scene::WeatherCompute &controls, const glm::vec3 &centre) {
		if (scene::PresentsHorizon(controls)) {
			const float reach = controls.HorizonDistanceMetres;
			return {centre.x - reach, centre.z - reach, centre.x + reach, centre.z + reach};
		}
		return {
			-controls.ExtentMetres.X * .5f,
			-controls.ExtentMetres.Z * .5f,
			controls.ExtentMetres.X * .5f,
			controls.ExtentMetres.Z * .5f
		};
	}

	std::optional<WeatherGpuGrid> WeatherGridOf(const scene::WeatherCompute &controls) {
		if (!weather::Compile(controls) || controls.MaximumResidentBricks == 0) return std::nullopt;
		WeatherGpuGrid grid;
		const double cell = controls.CellSizeMetres;
		const auto coordinate = [cell](double metres) -> std::optional<int32_t> {
			const double value = std::floor(metres / cell);
			if (value < INT32_MIN || value > INT32_MAX) return std::nullopt;
			return static_cast<int32_t>(value);
		};
		const auto x = coordinate(-double(controls.ExtentMetres.X) * .5);
		const auto y = coordinate(controls.BaseHeightMetres);
		const auto z = coordinate(-double(controls.ExtentMetres.Z) * .5);
		if (!x || !y || !z) return std::nullopt;
		grid.Origin = {*x, *y, *z};
		const double spans[3]{controls.ExtentMetres.X, controls.ThicknessMetres, controls.ExtentMetres.Z};
		const uint32_t maximumBricks = std::min(controls.MaximumResidentBricks, WEATHER_MAX_BRICKS);
		for (uint32_t attempt = 0; attempt < 31; ++attempt) {
			uint64_t cells = 1;
			uint64_t bricks = 1;
			for (uint32_t axis = 0; axis < 3; ++axis) {
				const double count = std::ceil(spans[axis] / (cell * grid.Stride));
				if (!(count >= 1 && count <= INT32_MAX)) return std::nullopt;
				grid.Dimensions[axis] = static_cast<uint32_t>(count);
				grid.BrickDimensions[axis] = (grid.Dimensions[axis] + 7) / 8;
				cells = std::min(uint64_t(WEATHER_MAX_CELLS) + 1, cells * grid.Dimensions[axis]);
				bricks = std::min(uint64_t(WEATHER_MAX_BRICKS) + 1, bricks * grid.BrickDimensions[axis]);
				const int64_t last = int64_t(
										 axis == 0	 ? *x
										 : axis == 1 ? *y
													 : *z
									 ) +
									 int64_t(grid.Dimensions[axis] - 1) * grid.Stride;
				if (last > INT32_MAX) return std::nullopt;
			}
			if (cells <= WEATHER_MAX_CELLS && bricks <= maximumBricks) {
				grid.CellCount = static_cast<uint32_t>(cells);
				grid.BrickCount = static_cast<uint32_t>(bricks);
				return grid;
			}
			grid.Stride *= 2;
		}
		return std::nullopt;
	}

	std::optional<WeatherGpuGrid> WeatherSimulationGridOf(const scene::WeatherCompute &controls) {
		scene::WeatherCompute physicalControls = controls;
		physicalControls.Paused = false;
		physicalControls.TimeScale = 1;
		const auto definition =
			weather::MakeSimulationDefinition(physicalControls, std::string(controls.LayerName.Text()));
		if (!definition) return std::nullopt;
		return WeatherSimulationGridOf(*definition);
	}

	std::optional<WeatherGpuGrid> WeatherSimulationGridOf(const weather::SimulationDefinition &definition) {
		if (!std::isfinite(definition.Grid.CellSizeMetres) || definition.Grid.CellSizeMetres <= 0)
			return std::nullopt;
		for (uint32_t extent : definition.Grid.Cells)
			if (!extent || extent > 128) return std::nullopt;
		if (uint64_t(definition.Grid.Cells[0]) * definition.Grid.Cells[1] * definition.Grid.Cells[2] > 65536)
			return std::nullopt;
		WeatherGpuGrid grid;
		grid.Origin = {definition.Grid.Origin[0], definition.Grid.Origin[1], definition.Grid.Origin[2]};
		grid.Dimensions = {definition.Grid.Cells[0], definition.Grid.Cells[1], definition.Grid.Cells[2]};
		grid.Stride = 1;
		grid.BrickDimensions = (grid.Dimensions + glm::uvec3(7)) / glm::uvec3(8);
		grid.CellCount = grid.Dimensions.x * grid.Dimensions.y * grid.Dimensions.z;
		grid.BrickCount = grid.BrickDimensions.x * grid.BrickDimensions.y * grid.BrickDimensions.z;
		if (grid.CellCount > WEATHER_MAX_CELLS || grid.BrickCount > WEATHER_MAX_BRICKS) return std::nullopt;
		return grid;
	}

	weather::EncodingProfile WeatherEncodingOf(const scene::WeatherCompute &controls) {
		weather::EncodingProfile profile;
		profile.CellSizeMetres = controls.CellSizeMetres;
		profile.CondensateKilogramsPerCubicMetre = controls.CondensateScale;
		profile.VapourKilogramsPerKilogram = controls.VapourScale;
		profile.BaseTemperatureCelsius = controls.BaseTemperatureCelsius;
		profile.BasePressureHectopascals = controls.BasePressureHectopascals;
		profile.TemperatureLapseCelsiusPerKilometre = controls.TemperatureLapseCelsiusPerKilometre;
		profile.Sounding = scene::SoundingOf(controls);
		return profile;
	}

	WeatherGpuLighting WeatherLightingOf(const scene::WorldLighting &lighting) {
		WeatherGpuLighting result;
		const auto &direction = lighting.Direction;
		const float length =
			std::sqrt(direction.X * direction.X + direction.Y * direction.Y + direction.Z * direction.Z);
		result.Direction =
			length > 0 && std::isfinite(length)
				? glm::vec4{direction.X / length, direction.Y / length, direction.Z / length, 0}
				: glm::vec4{0, -1, 0, 0};
		result.Direct = {lighting.Direct.R, lighting.Direct.G, lighting.Direct.B, 0};
		// The cloud volume receives the base ambient and the average hemispheric sky
		// contribution, from the sky above it rather than what is left below it.
		const auto &sky = lighting.EnvironmentState.SkyAmbientAboveCloud.value_or(lighting.OutdoorAmbient);
		result.Ambient = {
			lighting.Ambient.R + sky.R * .5f,
			lighting.Ambient.G + sky.G * .5f,
			lighting.Ambient.B + sky.B * .5f,
			0
		};
		return result;
	}

	WeatherGpuUniforms WeatherUniformsOf(
		const weather::WeatherDefinition &definition,
		const weather::WeatherTime &time,
		const WeatherGpuGrid &grid
	) {
		WeatherGpuUniforms uniforms{
			.Grid = {grid.Dimensions, grid.CellCount},
			.Origin = {grid.Origin.X, grid.Origin.Y, grid.Origin.Z, int32_t(grid.Stride)},
			.Identity = {definition.Seed, definition.LayerKey, definition.Revision, definition.Version},
			.Shape =
				{uint32_t(definition.BaseCell),
				 definition.ThicknessCells,
				 definition.FeatureShift,
				 definition.Coverage},
			.Moisture =
				{definition.Vapour,
				 definition.TemperatureVariation,
				 definition.PressureVariation,
				 definition.Turbulence},
			.Dynamics =
				{definition.Shear,
				 definition.Lift,
				 int32_t(definition.FrontContrast),
				 int32_t(definition.Growth)},
			.Wind =
				{definition.WindCodes[0],
				 definition.WindCodes[1],
				 definition.WindCodes[2],
				 int32_t(definition.Ice)},
			.Time = {time.DisplacementQ8[0], time.DisplacementQ8[1], time.DisplacementQ8[2], time.Revision},
			.Phase = {uint32_t(time.PhaseTick), uint32_t(time.PhaseTick >> 32), 0, 0},
			.Bricks = {grid.BrickDimensions, grid.BrickCount},
			.Thermodynamics =
				{definition.SaturationBase,
				 definition.SaturationLapseQ8,
				 int32_t(definition.TemperatureSaturationQ8),
				 0},
			.Levels = {},
			.Sounding =
				{int32_t(definition.LevelCount), 0, definition.IceCell, int32_t(definition.IceSpanCells)},
			.Storm =
				{definition.CellStrength,
				 definition.CellShift,
				 definition.CellLifetimeShift,
				 definition.CellUpdraft | definition.CellInflow << 8 | definition.ColdPool << 16 |
					 definition.ColdPoolGust << 24},
			.Front =
				{definition.FrontCosQ8,
				 definition.FrontSinQ8,
				 definition.FrontOffsetQ8,
				 int32_t(definition.FrontSpeedQ20)},
			.FrontBand = {
				int32_t(definition.FrontStepQ8),
				definition.FrontDrop,
				int32_t(definition.FrontGust),
				int32_t(definition.ColdPoolCells)
			},
		};
		uint32_t saturations = 0;
		for (uint32_t index = 0; index < definition.LevelCount; ++index) {
			const auto &level = definition.Levels[index];
			const uint32_t codes = uint32_t(level.Wind[0] + 127) | uint32_t(level.Wind[1] + 127) << 8 |
								   uint32_t(level.Wind[2] + 127) << 16 | level.Vapour << 24;
			uniforms.Levels[index] = {level.Cell, level.DriftQ16[0], level.DriftQ16[1], int32_t(codes)};
			saturations |= level.Saturation << (8 * index);
		}
		uniforms.Sounding.y = int32_t(saturations);
		return uniforms;
	}

	uint64_t WeatherSignature(const WeatherGpuUniforms &uniforms) {
		uint64_t signature = 1;
		for (const auto byte : std::as_bytes(std::span(&uniforms, 1)))
			signature = scene::MixSignature(signature, std::to_integer<uint8_t>(byte));
		return signature;
	}

	uint64_t WeatherEncodingSignature(const weather::EncodingProfile &profile) {
		uint64_t signature = 1;
		for (float value :
			 {profile.CellSizeMetres,
			  profile.CondensateKilogramsPerCubicMetre,
			  profile.VapourKilogramsPerKilogram,
			  profile.TemperatureAnomalyCelsius,
			  profile.PressureAnomalyHectopascals,
			  profile.WindScaleMetresPerSecond.X,
			  profile.WindScaleMetresPerSecond.Y,
			  profile.WindScaleMetresPerSecond.Z,
			  profile.BaseTemperatureCelsius,
			  profile.BasePressureHectopascals,
			  profile.TemperatureLapseCelsiusPerKilometre})
			signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(value));
		// Only the temperature of a level decodes cells; its wind and vapour are already in them.
		for (uint32_t index = 0; index < profile.Sounding.Count; ++index)
			for (float value :
				 {profile.Sounding.Levels[index].AltitudeMetres,
				  profile.Sounding.Levels[index].TemperatureCelsius})
				signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(value));
		return signature;
	}

	uint64_t WeatherPhysicalSignature(
		const scene::Environment &environment, core::Name simulationLayer, uint32_t terrainRevision
	) {
		const auto &controls = environment.Weather;
		// Match MakeSimulationDefinition's static inputs without allocating its owned strings
		// during graph lookups. Revision and wind select checkpoint/forcing updates, not storage.
		uint64_t signature = scene::MixSignature(environment.CloudProvider.Id, weather::Hash(controls.Seed));
		for (unsigned char byte : controls.LayerName.Text())
			signature = scene::MixSignature(signature, byte);
		for (unsigned char byte : simulationLayer.Text())
			signature = scene::MixSignature(signature, byte);
		signature = scene::MixSignature(signature, terrainRevision);
		for (uint64_t value :
			 {uint64_t(controls.AlgorithmVersion),
			  uint64_t(controls.TickRate),
			  uint64_t(controls.FeatureCells),
			  uint64_t(controls.TerrainRevision),
			  uint64_t(controls.BoundaryX),
			  uint64_t(controls.BoundaryZ),
			  uint64_t(controls.TopBoundary),
			  environment.Clock.Epoch})
			signature = scene::MixSignature(signature, value);
		for (float value :
			 {controls.CellSizeMetres,
			  controls.BaseHeightMetres,
			  controls.ThicknessMetres,
			  controls.ExtentMetres.X,
			  controls.ExtentMetres.Z,
			  controls.Coverage,
			  controls.CondensateScale,
			  controls.VapourMixingRatio,
			  controls.VapourScale,
			  controls.BaseTemperatureCelsius,
			  controls.BasePressureHectopascals,
			  controls.TemperatureLapseCelsiusPerKilometre,
			  controls.TemperatureVariationCelsius,
			  controls.PressureVariationHectopascals,
			  controls.TurbulenceMetresPerSecond,
			  controls.ShearMetresPerSecond,
			  controls.LiftMetresPerSecond,
			  controls.FrontContrast,
			  controls.GrowthRate,
			  controls.PrecipitationRate,
			  controls.GroundVapourFluxKilogramsPerSquareMetreSecond,
			  controls.RainFallSpeedMetresPerSecond,
			  controls.CellStrength,
			  controls.CellSpacingMetres,
			  controls.CellLifetimeSeconds,
			  controls.CellUpdraftMetresPerSecond,
			  controls.FrontDropCelsius,
			  controls.FrontHeadingDegrees,
			  controls.FrontOffsetMetres,
			  controls.FrontSpeedMetresPerSecond,
			  controls.FrontWidthMetres,
			  controls.RainEvaporation,
			  controls.HailIntensity})
			signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(value));
		const auto sounding = scene::SoundingOf(controls);
		for (uint32_t index = 0; index < sounding.Count; ++index)
			for (float value :
				 {sounding.Levels[index].AltitudeMetres,
				  sounding.Levels[index].TemperatureCelsius,
				  sounding.Levels[index].VapourMixingRatio,
				  sounding.Levels[index].WindMetresPerSecond.X,
				  sounding.Levels[index].WindMetresPerSecond.Z})
				signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(value));
		return signature;
	}

	bool RecordWeatherPages(
		SDL_GPUDevice *device,
		SDL_GPUCommandBuffer *command,
		SDL_GPUBuffer *pages,
		std::span<const glm::ivec4> keys
	) {
		ENGINE_PROFILE_CAT("weather residency upload", core::ProfileCategory::Weather);
		ENGINE_DELTA("render.weather.residency.upload");
		if (!device || !command || !pages || keys.empty() || keys.size() > WEATHER_MAX_BRICKS) return false;
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		info.size = static_cast<uint32_t>(keys.size_bytes());
		auto *transfer = gpu::CreateTransferBuffer(device, &info);
		if (!transfer) return false;
		void *mapped = SDL_MapGPUTransferBuffer(device, transfer, false);
		if (!mapped) {
			gpu::ReleaseTransferBuffer(device, transfer);
			return false;
		}
		std::memcpy(mapped, keys.data(), keys.size_bytes());
		SDL_UnmapGPUTransferBuffer(device, transfer);
		auto *pass = SDL_BeginGPUCopyPass(command);
		if (!pass) {
			gpu::ReleaseTransferBuffer(device, transfer);
			return false;
		}
		const SDL_GPUTransferBufferLocation source{transfer, 0};
		const SDL_GPUBufferRegion destination{pages, 0, info.size};
		gpu::UploadBuffer(pass, &source, &destination, true, "weather pages");
		SDL_EndGPUCopyPass(pass);
		gpu::ReleaseTransferBuffer(device, transfer);
		Count(RenderCounter::WeatherPageUploadBytes, info.size);
		Count(RenderCounter::WeatherPageUploads, 1);
		return true;
	}

	bool RecordWeatherEmptyField(SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, SDL_GPUBuffer *cells) {
		ENGINE_PROFILE_CAT("weather empty binding initialization", core::ProfileCategory::Weather);
		if (!device || !command || !cells) return false;
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		info.size = 8;
		auto *transfer = gpu::CreateTransferBuffer(device, &info);
		if (!transfer) return false;
		void *mapped = SDL_MapGPUTransferBuffer(device, transfer, false);
		if (!mapped) {
			gpu::ReleaseTransferBuffer(device, transfer);
			return false;
		}
		const std::array<uint32_t, 2> neutral{0x7f007f00u, 0x007f7f7fu};
		std::memcpy(mapped, neutral.data(), sizeof(neutral));
		SDL_UnmapGPUTransferBuffer(device, transfer);
		auto *copy = SDL_BeginGPUCopyPass(command);
		if (!copy) {
			gpu::ReleaseTransferBuffer(device, transfer);
			return false;
		}
		const SDL_GPUTransferBufferLocation source{transfer, 0};
		const SDL_GPUBufferRegion destination{cells, 0, 8};
		gpu::UploadBuffer(copy, &source, &destination, true, "weather cells");
		SDL_EndGPUCopyPass(copy);
		gpu::ReleaseTransferBuffer(device, transfer);
		Count(RenderCounter::WeatherEmptyBindingInitializedBytes, 8);
		return true;
	}

	bool RecordWeatherField(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUBuffer *cells,
		SDL_GPUBuffer *pages,
		const WeatherGpuUniforms &uniforms,
		uint64_t physicalBytes,
		SDL_GPUBuffer *clock
	) {
		ENGINE_PROFILE_CAT("weather field generation", core::ProfileCategory::Weather);
		if (!command || !pipeline || !cells || !pages || uniforms.Grid.w == 0) return false;
		SDL_GPUStorageBufferReadWriteBinding output{};
		output.buffer = cells;
		output.cycle = true;
		auto *pass = SDL_BeginGPUComputePass(command, nullptr, 0, &output, 1);
		if (!pass) return false;
		SDL_BindGPUComputePipeline(pass, pipeline);
		const std::array<SDL_GPUBuffer *, 2> inputs{pages, clock ? clock : pages};
		SDL_BindGPUComputeStorageBuffers(pass, 0, inputs.data(), static_cast<uint32_t>(inputs.size()));
		auto resolved = uniforms;
		if (clock && resolved.Phase.z != UINT32_MAX) {
			resolved.Time = {};
			resolved.Phase = {0, 0, 1, resolved.Phase.w};
		}
		SDL_PushGPUComputeUniformData(command, 0, &resolved, sizeof(resolved));
		SDL_DispatchGPUCompute(pass, (uniforms.Grid.w + 63) / 64, 1, 1);
		SDL_EndGPUComputePass(pass);
		Count(RenderCounter::WeatherGeneratedCells, uniforms.Grid.w);
		Count(
			RenderCounter::WeatherGeneratedBytes,
			physicalBytes ? physicalBytes : uint64_t(uniforms.Grid.w) * weather::ENCODED_CELL_BYTES
		);
		Count(RenderCounter::WeatherFieldDispatches, 1);
		return true;
	}

	bool RecordWeatherSummary(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUBuffer *cells,
		SDL_GPUBuffer *pages,
		SDL_GPUBuffer *summaries,
		const WeatherGpuUniforms &uniforms,
		SDL_GPUBuffer *clock
	) {
		ENGINE_PROFILE_CAT("weather brick summary", core::ProfileCategory::Weather);
		if (!command || !pipeline || !cells || !pages || !summaries || uniforms.Bricks.w == 0) return false;
		SDL_GPUStorageBufferReadWriteBinding output{};
		output.buffer = summaries;
		output.cycle = true;
		auto *pass = SDL_BeginGPUComputePass(command, nullptr, 0, &output, 1);
		if (!pass) return false;
		SDL_BindGPUComputePipeline(pass, pipeline);
		const std::array<SDL_GPUBuffer *, 3> inputs{cells, pages, clock ? clock : pages};
		SDL_BindGPUComputeStorageBuffers(pass, 0, inputs.data(), static_cast<uint32_t>(inputs.size()));
		auto resolved = uniforms;
		if (clock && resolved.Phase.z != UINT32_MAX) {
			resolved.Time = {};
			resolved.Phase = {0, 0, 1, resolved.Phase.w};
		}
		SDL_PushGPUComputeUniformData(command, 0, &resolved, sizeof(resolved));
		// One 64-lane workgroup reduces each complete or partial page in weather-summary.comp.
		SDL_DispatchGPUCompute(pass, uniforms.Bricks.w, 1, 1);
		SDL_EndGPUComputePass(pass);
		Count(RenderCounter::WeatherSummaryDispatches, 1);
		Count(RenderCounter::WeatherResidentBricks, uniforms.Bricks.w);
		return true;
	}

	bool RecordWeatherRays(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUBuffer *cells,
		SDL_GPUBuffer *summaries,
		SDL_GPUBuffer *pages,
		SDL_GPUBuffer *previousPages,
		SDL_GPUTexture *depth,
		SDL_GPUTexture *destination,
		SDL_GPUTexture *cloudDepth,
		SDL_GPUSampler *sampler,
		uint32_t width,
		uint32_t height,
		const WeatherRayUniforms &uniforms,
		SDL_GPUBuffer *clock,
		SDL_GPUTexture *sunShadow,
		SDL_GPUTexture *baked,
		std::span<SDL_GPUTexture *const> detail,
		const WeatherLocalLights &local
	) {
		ENGINE_PROFILE_CAT("weather volume rays", core::ProfileCategory::Weather);
		if (!command || !pipeline || !cells || !summaries || !pages || !previousPages || !depth ||
			!destination || !cloudDepth || !sampler || !baked || !width || !height || depth == destination ||
			depth == cloudDepth || destination == cloudDepth)
			return false;
		std::array<SDL_GPUStorageTextureReadWriteBinding, 2> output{};
		output[0].texture = destination;
		output[1].texture = cloudDepth;
		for (auto &binding : output)
			binding.cycle = true;
		auto *pass = SDL_BeginGPUComputePass(command, output.data(), uint32_t(output.size()), nullptr, 0);
		if (!pass) return false;
		SDL_BindGPUComputePipeline(pass, pipeline);
		// Without a shadow map the depth image stands in and zero cascades
		// make the shader ignore it.
		auto resolved = uniforms;
		// The bake texture fills the 3D bindings even when `BakeVoxels.w` is
		// zero and the march reads the field everywhere; a clipmap level
		// without its texture is switched off.
		SDL_GPUTextureSamplerBinding images[4 + WeatherBake::DETAIL_LEVELS]{
			{depth, sampler}, {sunShadow ? sunShadow : depth, sampler}, {baked, sampler}
		};
		for (size_t level = 0; level < WeatherBake::DETAIL_LEVELS; ++level) {
			SDL_GPUTexture *texture = level < detail.size() ? detail[level] : nullptr;
			if (!texture) resolved.DetailVoxels[level] = {};
			images[3 + level] = {texture ? texture : baked, sampler};
		}
		// The depth image stands in for a missing atlas, which `Atlas.x` then hides.
		const bool shadowed = local.Shadows != nullptr && local.Atlas.texture != nullptr;
		images[3 + WeatherBake::DETAIL_LEVELS] =
			shadowed ? local.Atlas : SDL_GPUTextureSamplerBinding{depth, sampler};
		SDL_BindGPUComputeSamplers(pass, 0, images, uint32_t(std::size(images)));
		SDL_GPUBuffer *buffers[5]{cells, summaries, pages, previousPages, clock ? clock : pages};
		SDL_BindGPUComputeStorageBuffers(pass, 0, buffers, 5);
		if (!sunShadow) resolved.SunShadow = {};
		if (clock && resolved.Field.Phase.z != UINT32_MAX) {
			resolved.Field.Time = {};
			resolved.Field.Phase = {0, 0, 1, resolved.Field.Phase.w};
		}
		SDL_PushGPUComputeUniformData(command, 0, &resolved, sizeof(resolved));
		const LightUniforms lights = local.Lights != nullptr ? *local.Lights : LightUniforms{};
		const LocalShadowUniforms shadows = shadowed ? *local.Shadows : LocalShadowUniforms{};
		SDL_PushGPUComputeUniformData(command, 1, &lights, sizeof(lights));
		SDL_PushGPUComputeUniformData(command, 2, &shadows, sizeof(shadows));
		SDL_DispatchGPUCompute(pass, (width + 7) / 8, (height + 7) / 8, 1);
		SDL_EndGPUComputePass(pass);
		Count(RenderCounter::WeatherRayDispatches, 1);
		Count(RenderCounter::WeatherRayPixels, uint64_t(width) * height);
		return true;
	}

	bool LocalLightsReachClouds(const LightUniforms &lights, const scene::Environment &environment) {
		if (!VisibleWeatherMedium(environment)) return false;
		const WeatherLook look = WeatherLookOf(environment, environment.Weather);
		for (int index = 0; index < int(lights.Count.x); ++index) {
			const glm::vec4 &light = lights.Position[index];
			if (light.w > 0 && light.y + light.w > look.Vertical.z && light.y - light.w < look.Vertical.w)
				return true;
		}
		return false;
	}

	SDL_GPUSamplerCreateInfo WeatherSamplerInfo() {
		SDL_GPUSamplerCreateInfo sampler{};
		sampler.min_filter = SDL_GPU_FILTER_LINEAR;
		sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
		sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
		sampler.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		sampler.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		return sampler;
	}

	void PlanWeatherBake(WeatherRayUniforms &uniforms) {
		const float cell = uniforms.Minimum.w;
		uniforms.BakeOrigin = {};
		uniforms.BakeVoxels = {};
		for (size_t level = 0; level < WeatherBake::DETAIL_LEVELS; ++level) {
			uniforms.DetailOrigin[level] = {};
			uniforms.DetailVoxels[level] = {};
		}
		if (!(cell > 0.0f)) return;
		// Two voxels of margin past the layer: the cubic B-spline the march and
		// the clipmap levels read reaches 1.5 voxels past its sample, and every
		// tap must land on baked data, or the layer's top and bottom (the
		// outline of every distant cloud) would fall back to blocky trilinear.
		constexpr float MARGIN = 2.0f;
		const glm::vec3 capacity(WeatherBake::CAPACITY);
		const glm::vec3 bottom = glm::floor(glm::vec3(uniforms.Minimum) / cell);
		const glm::vec3 top = glm::ceil(glm::vec3(uniforms.Maximum) / cell);
		// Cells to a voxel: one, except in the height of a layer that would not fit.
		const float rowCells =
			std::max(std::ceil((top.y - bottom.y) / (capacity.y - 2.0f * MARGIN - 1.0f)), 1.0f);
		const glm::vec3 stride(1.0f, rowCells, 1.0f);
		const glm::vec3 minimum = bottom - MARGIN * stride;
		const glm::vec3 maximum = minimum + (glm::ceil((top - bottom) / stride) + 2.0f * MARGIN) * stride;
		glm::vec3 counts = glm::min((maximum - minimum) / stride + 1.0f, capacity);
		glm::vec3 origin = minimum;
		// A band wider than the texture is baked around the eye, at the
		// canonical height the march reads it from.
		glm::vec3 canonicalEye(uniforms.Eye);
		canonicalEye.y = canonicalEye.y * uniforms.Vertical.x + uniforms.Vertical.y;
		const glm::vec3 eye = glm::floor(canonicalEye / cell);
		for (const int axis : {0, 2})
			if (maximum[axis] - minimum[axis] + 1.0f > capacity[axis])
				origin[axis] = glm::clamp(
					eye[axis] - std::floor(capacity[axis] * 0.5f),
					minimum[axis],
					maximum[axis] - capacity[axis] + 1.0f
				);
		uniforms.BakeOrigin = glm::vec4(origin, cell);
		uniforms.BakeVoxels = glm::vec4(counts, rowCells);

		// Each clipmap level, in its own voxels: the layer's height range
		// around the eye, clamped inside the coarse box so every voxel centre
		// has coarse data. Level k's voxel is 2^k times level 0's.
		const glm::vec3 detailCapacity(WeatherBake::DETAIL_CAPACITY);
		for (size_t level = 0; level < WeatherBake::DETAIL_LEVELS; ++level) {
			const float per = WeatherBake::DETAIL_PER_CELL / float(1u << level);
			const float voxel = cell / per;
			const glm::vec3 coarseLow = glm::ceil(origin * per);
			const glm::vec3 coarseHigh = glm::floor((origin + (counts - 1.0f) * stride) * per - 0.5f);
			// The centre snaps to a quarter of the level's span, so the box moves
			// in steps rather than every frame, and eyes close together (a view
			// and the virtual eye of a portal looking into it) share one box.
			const glm::vec3 step = glm::floor(detailCapacity * 0.25f);
			const glm::vec3 centre = glm::floor(canonicalEye / voxel / step + 0.5f) * step;
			glm::vec3 low = centre - glm::floor(detailCapacity * 0.5f);
			const float layerLow = std::floor(uniforms.Minimum.y / voxel) - 1.0f;
			const float layerHigh = std::ceil(uniforms.Maximum.y / voxel) + 1.0f;
			low.y = std::max(std::min(low.y, layerHigh - detailCapacity.y + 1.0f), layerLow);
			glm::vec3 high = low + detailCapacity - 1.0f;
			high.y = std::min(high.y, layerHigh);
			low = glm::max(low, coarseLow);
			high = glm::min(high, coarseHigh);
			if (glm::any(glm::greaterThan(low, high))) continue;
			uniforms.DetailOrigin[level] = glm::vec4(low, voxel);
			uniforms.DetailVoxels[level] = glm::vec4(high - low + 1.0f, 1.0f);
		}
	}

	bool EnsureWeatherBake(SDL_GPUDevice *device, WeatherBake &bake, const WeatherRayUniforms &uniforms) {
		const auto make = [&](glm::uvec3 size) {
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_3D;
			info.format = SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
			info.width = size.x;
			info.height = size.y;
			info.layer_count_or_depth = size.z;
			info.num_levels = 1;
			return gpu::CreateTexture(device, &info);
		};
		uint32_t rows = std::max(bake.Rows, WeatherBake::LEAST_ROWS);
		while (float(rows) < uniforms.BakeVoxels.y && rows < WeatherBake::CAPACITY.y)
			rows *= 2;
		if (bake.Texture && bake.Rows < rows) {
			gpu::ReleaseTexture(device, bake.Texture);
			bake.Texture = nullptr;
		}
		// New textures hold nothing yet.
		if (!bake.Texture || std::ranges::find(bake.Detail, nullptr) != bake.Detail.end()) {
			bake.Contents = {};
			bake.DetailContents = {};
		}
		if (!bake.Texture) bake.Texture = make({WeatherBake::CAPACITY.x, rows, WeatherBake::CAPACITY.z});
		bake.Rows = bake.Texture ? rows : 0;
		bool made = bake.Texture != nullptr;
		for (auto &detail : bake.Detail) {
			if (!detail) detail = make(WeatherBake::DETAIL_CAPACITY);
			made = made && detail != nullptr;
		}
		return made;
	}

	void ReleaseWeatherBake(SDL_GPUDevice *device, WeatherBake &bake) {
		if (bake.Texture) gpu::ReleaseTexture(device, bake.Texture);
		for (auto &detail : bake.Detail) {
			if (detail) gpu::ReleaseTexture(device, detail);
			detail = nullptr;
		}
		bake.Texture = nullptr;
		bake.Rows = 0;
		bake.Contents = {};
		bake.DetailContents = {};
	}

	bool RecordWeatherDetail(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUTexture *baked,
		SDL_GPUTexture *detail,
		SDL_GPUSampler *sampler,
		const WeatherRayUniforms &uniforms,
		size_t level
	) {
		ENGINE_PROFILE_CAT("weather detail bake", core::ProfileCategory::Weather);
		if (!command || !pipeline || !baked || !detail || !sampler || level >= WeatherBake::DETAIL_LEVELS ||
			uniforms.BakeVoxels.w == 0.0f || uniforms.DetailVoxels[level].w == 0.0f)
			return false;
		SDL_GPUStorageTextureReadWriteBinding output{};
		output.texture = detail;
		output.cycle = true;
		auto *pass = SDL_BeginGPUComputePass(command, &output, 1, nullptr, 0);
		if (!pass) return false;
		SDL_BindGPUComputePipeline(pass, pipeline);
		const SDL_GPUTextureSamplerBinding coarse{baked, sampler};
		SDL_BindGPUComputeSamplers(pass, 0, &coarse, 1);
		// Matches `Detail` in weather-detail.comp.
		const std::array<glm::vec4, 7> block{
			uniforms.BakeOrigin,
			uniforms.BakeVoxels,
			uniforms.DetailOrigin[level],
			uniforms.DetailVoxels[level],
			glm::vec4(uniforms.Minimum.y, uniforms.Maximum.y, float(uniforms.ImageExtent.z), 0.0f),
			uniforms.Texture,
			glm::vec4(std::bit_cast<float>(uniforms.LookKeys.x), 0.0f, 0.0f, 0.0f)
		};
		SDL_PushGPUComputeUniformData(command, 0, block.data(), sizeof(block));
		const auto voxels = glm::uvec3(uniforms.DetailVoxels[level]);
		SDL_DispatchGPUCompute(pass, (voxels.x + 7) / 8, (voxels.z + 7) / 8, 1);
		SDL_EndGPUComputePass(pass);
		Count(RenderCounter::WeatherDetailDispatches, 1);
		return true;
	}

	size_t RecordWeatherDetails(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		const WeatherBake &bake,
		SDL_GPUSampler *sampler,
		WeatherRayUniforms &uniforms
	) {
		size_t recorded = 0;
		for (size_t level = 0; level < WeatherBake::DETAIL_LEVELS; ++level) {
			if (pipeline && RecordWeatherDetail(
								command, pipeline, bake.Texture, bake.Detail[level], sampler, uniforms, level
							))
				++recorded;
			else
				uniforms.DetailVoxels[level] = {};
		}
		return recorded;
	}

	namespace {
		// Whether `contents` hold `signature` for a read recorded on `command`.
		// A write still pending on another command may already have cycled the
		// texture, so it never certifies the older contents.
		bool BakeHolds(const GraphHistoryGeneration &contents, uint64_t signature, const void *command) {
			if (contents.Pending && contents.PendingCommand != GpuCommandIdentity(command)) return false;
			return contents.Matches(signature, command);
		}

		uint64_t MixVector(uint64_t signature, const glm::vec4 &vector) {
			for (int lane = 0; lane < 4; ++lane)
				signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(vector[lane]));
			return signature;
		}
	}

	uint64_t WeatherBakeFieldSignature(
		const WeatherGpuGeneration &generation,
		const WeatherGpuInputs &inputs,
		uint64_t sourceTick,
		const void *command
	) {
		uint64_t signature = scene::MixSignature(1, generation.Field.SignatureFor(command));
		signature = scene::MixSignature(signature, generation.Residency.SignatureFor(command));
		signature = scene::MixSignature(signature, generation.Summary.SignatureFor(command));
		signature = scene::MixSignature(signature, sourceTick);
		const auto &time = inputs.Time;
		for (const uint64_t word : {time.Tick, time.PhaseTick})
			signature = scene::MixSignature(signature, word);
		for (const auto &words : {time.DisplacementQ8, time.DisplacementRemainderQ12})
			for (const uint32_t word : words)
				signature = scene::MixSignature(signature, word);
		signature = scene::MixSignature(signature, time.PhaseFractionQ16);
		signature = scene::MixSignature(signature, time.Revision);
		return scene::MixSignature(signature, inputs.Stateful ? 1u : 0u);
	}

	size_t PrepareWeatherBake(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *bakePipeline,
		SDL_GPUComputePipeline *detailPipeline,
		SDL_GPUBuffer *cells,
		SDL_GPUBuffer *summaries,
		SDL_GPUBuffer *pages,
		SDL_GPUBuffer *previousPages,
		WeatherBake &bake,
		SDL_GPUSampler *sampler,
		WeatherRayUniforms &uniforms,
		SDL_GPUBuffer *clock,
		uint64_t fieldSignature
	) {
		size_t dispatches = 0;
		// Every input the bake shader reads: the field, its buffers and clock, the
		// cell size and the box. It takes exact cells, so neither the pages an LOD
		// transition leaves nor how far the transition has come is among them, and
		// the bake follows the weather tick whatever the frame rate.
		uint64_t bakeSignature = scene::MixSignature(fieldSignature, WeatherSignature(uniforms.Field));
		for (const void *buffer :
			 {static_cast<const void *>(cells),
			  static_cast<const void *>(summaries),
			  static_cast<const void *>(pages),
			  static_cast<const void *>(clock)})
			bakeSignature = scene::MixSignature(bakeSignature, std::bit_cast<uintptr_t>(buffer));
		bakeSignature = scene::MixSignature(bakeSignature, std::bit_cast<uint32_t>(uniforms.Minimum.w));
		bakeSignature = MixVector(MixVector(bakeSignature, uniforms.BakeOrigin), uniforms.BakeVoxels);
		const bool cached = fieldSignature != 0;
		if (cached && uniforms.BakeVoxels.w != 0.0f && BakeHolds(bake.Contents, bakeSignature, command)) {
			// Kept: fewer `WeatherBakeDispatches` than marches shows it.
		} else if (bakePipeline && RecordWeatherBake(
									   command,
									   bakePipeline,
									   cells,
									   summaries,
									   pages,
									   previousPages,
									   bake.Texture,
									   uniforms,
									   clock
								   )) {
			++dispatches;
			bake.Contents.Stage(cached ? bakeSignature : 0, command);
		} else {
			uniforms.BakeVoxels = {};
			bake.Contents.Ready = false;
			bake.Contents.Discard();
		}
		for (size_t level = 0; level < WeatherBake::DETAIL_LEVELS; ++level) {
			auto &contents = bake.DetailContents[level];
			// The coarse bake it samples and every word of its uniform block.
			uint64_t signature = MixVector(bakeSignature, uniforms.DetailOrigin[level]);
			signature = MixVector(signature, uniforms.DetailVoxels[level]);
			signature = MixVector(
				signature,
				glm::vec4(uniforms.Minimum.y, uniforms.Maximum.y, float(uniforms.ImageExtent.z), 0.0f)
			);
			signature = MixVector(signature, uniforms.Texture);
			signature = scene::MixSignature(signature, uniforms.LookKeys.x);
			if (cached && uniforms.BakeVoxels.w != 0.0f && uniforms.DetailVoxels[level].w != 0.0f &&
				detailPipeline && BakeHolds(contents, signature, command))
				continue;
			if (detailPipeline &&
				RecordWeatherDetail(
					command, detailPipeline, bake.Texture, bake.Detail[level], sampler, uniforms, level
				)) {
				++dispatches;
				contents.Stage(cached ? signature : 0, command);
			} else {
				uniforms.DetailVoxels[level] = {};
			}
		}
		return dispatches;
	}

	bool RecordWeatherBake(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUBuffer *cells,
		SDL_GPUBuffer *summaries,
		SDL_GPUBuffer *pages,
		SDL_GPUBuffer *previousPages,
		SDL_GPUTexture *baked,
		const WeatherRayUniforms &uniforms,
		SDL_GPUBuffer *clock
	) {
		ENGINE_PROFILE_CAT("weather density bake", core::ProfileCategory::Weather);
		ENGINE_DELTA("render.weather.density.bake");
		if (!command || !pipeline || !cells || !summaries || !pages || !previousPages || !baked ||
			uniforms.BakeVoxels.w == 0.0f)
			return false;
		SDL_GPUStorageTextureReadWriteBinding output{};
		output.texture = baked;
		output.cycle = true;
		auto *pass = SDL_BeginGPUComputePass(command, &output, 1, nullptr, 0);
		if (!pass) return false;
		SDL_BindGPUComputePipeline(pass, pipeline);
		SDL_GPUBuffer *buffers[5]{cells, summaries, pages, previousPages, clock ? clock : pages};
		SDL_BindGPUComputeStorageBuffers(pass, 0, buffers, 5);
		auto resolved = uniforms;
		if (clock && resolved.Field.Phase.z != UINT32_MAX) {
			resolved.Field.Time = {};
			resolved.Field.Phase = {0, 0, 1, resolved.Field.Phase.w};
		}
		SDL_PushGPUComputeUniformData(command, 0, &resolved, sizeof(resolved));
		const auto voxels = glm::uvec3(uniforms.BakeVoxels);
		SDL_DispatchGPUCompute(pass, (voxels.x + 7) / 8, (voxels.z + 7) / 8, 1);
		SDL_EndGPUComputePass(pass);
		Count(RenderCounter::WeatherBakeDispatches, 1);
		return true;
	}
}
