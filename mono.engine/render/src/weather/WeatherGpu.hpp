#pragma once

// Private packed weather ABI. Canonical samples remain owned by Engine::weather;
// the graph owns the resident field and its conservative brick summaries.

#include "SceneDepth.hpp"
#include "pipeline/GraphHistory.hpp"
#include "presentation/GpuCommandIdentity.hpp"
#include "weather/WeatherGpuClock.hpp"
#include "weather/WeatherLook.hpp"
#include "weather/WeatherResidency.hpp"
#include "weather/WeatherShadows.hpp"
#include "weather/WeatherSimulationGpu.hpp"

#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/weather/Weather.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace engine::render {
	inline constexpr uint32_t WEATHER_MAX_CELLS = 262144;
	inline constexpr uint32_t WEATHER_MAX_BRICKS = 512;
	inline constexpr uint32_t WEATHER_BRICK_EDGE = 8;

	struct WeatherGpuGrid {
		weather::CellCoordinate Origin;
		glm::uvec3 Dimensions{};
		uint32_t Stride = 1;
		glm::uvec3 BrickDimensions{};
		uint32_t CellCount = 0;
		uint32_t BrickCount = 0;
	};

	// Integer lanes are explicit so SPIR-V and translated MSL consume identical words.
	struct WeatherGpuUniforms {
		glm::uvec4 Grid;
		glm::ivec4 Origin;
		glm::uvec4 Identity;
		glm::uvec4 Shape;
		glm::uvec4 Moisture;
		glm::ivec4 Dynamics;
		glm::ivec4 Wind;
		glm::uvec4 Time;
		glm::uvec4 Phase;
		glm::uvec4 Bricks;
		glm::ivec4 Thermodynamics;
		// The sounding, storm cells, cold pool and front, packed as `WeatherField` documents.
		glm::ivec4 Levels[4];
		glm::ivec4 Sounding;
		glm::uvec4 Storm;
		glm::ivec4 Front;
		glm::ivec4 FrontBand;
	};
	static_assert(sizeof(WeatherGpuUniforms) == 304);

	// The horizontal span clouds are drawn over, in world metres, as minimum X, minimum
	// Z, maximum X and maximum Z: the authored extent, or for a horizon layer
	// (`scene::PresentsHorizon`) twice the horizon distance centred on `centre`.
	glm::vec4 WeatherHorizontalSpan(const scene::WeatherCompute &controls, const glm::vec3 &centre);

	// Cloud rays one integration may march: a half-resolution 1280 by 720 view.
	inline constexpr uint64_t WEATHER_RAY_BUDGET = 640 * 360;

	// The part of a `width` by `height` cloud target the integrator marches:
	// all of it within the budget, otherwise the largest corner of the same
	// aspect that fits. Larger windows march the same number of rays, and the
	// reconstruction upsamples from fewer of them, so cloud cost stops growing
	// with window size.
	glm::uvec2 WeatherRayExtent(uint32_t width, uint32_t height);

	struct WeatherRayUniforms {
		PassUnclip ClipToEye;
		glm::vec4 Eye;
		glm::vec4 Minimum;
		glm::vec4 Maximum;
		glm::vec4 ColourExtinction;
		glm::vec4 Sun;
		glm::vec4 SunColour;
		glm::vec4 Ambient;
		glm::uvec4 Quality;
		WeatherGpuUniforms Field;
		// Active hardware-depth rectangle. Zero uses the complete bound texture.
		// z is the `CloudComputeShader` presentation profile.
		glm::uvec4 ImageExtent{};
		// The cloud shadow map's lighting state, so each cloud sample is lit by
		// the sun transmittance the shadow pass already cached. Zero cascades
		// (no shadow map this frame) leaves every sample fully lit.
		WeatherShadowLightingUniforms SunShadow{};
		// The baked density box (`WeatherBake`): canonical cell origin and cell
		// size, then the voxel counts in use and the cells in the height of a
		// voxel, zero when the march must not read it.
		glm::vec4 BakeOrigin{};
		glm::vec4 BakeVoxels{};
		// Clipmap levels (`WeatherBake::Detail`), finest first: origin in the
		// level's own voxels and its voxel size, then the voxel counts in use
		// and 1 when in use.
		glm::vec4 DetailOrigin[3]{};
		glm::vec4 DetailVoxels[3]{};
		// x: the frame's place in the temporal jitter sequence, zero for none.
		// Non-zero moves each ray inside its pixel and reseeds its step
		// offset every frame, so the temporal pass accumulates a filtered
		// image instead of the same one aliased sample per pixel.
		glm::uvec4 Frame{};
		// The drawing cloud's `WeatherLook`. The march reads the field along
		// the view ray mapped to canonical height by `Vertical`; `Texture` and
		// `LookKeys.x` (the seed key) shape the sub-cell texture. `LookKeys.y` holds the
		// bits of how far light spreads through the cloud.
		glm::vec4 Vertical{1.0f, 0.0f, 0.0f, 0.0f};
		glm::vec4 Texture{1.0f, 1.0f, 0.0f, 0.0f};
		glm::uvec4 LookKeys{};
	};
	static_assert(sizeof(WeatherRayUniforms) == 816);

	// Writes `look` into the march uniforms, profile included.
	void ApplyWeatherLook(WeatherRayUniforms &uniforms, const WeatherLook &look);

	// Raw density baked from a world's field into a 3D texture covering the
	// cloud band, one voxel per canonical cell. A layer with more cells in its
	// height than the texture has rows takes several cells to a row instead, so
	// the box always holds the whole height. The march reads one filtered
	// texel per sample here instead of decoding eight field corners, which is
	// almost all of its cost. Samples outside the box read the field directly.
	struct WeatherBake {
		// The most voxels the texture holds; a box may use fewer.
		static constexpr glm::uvec3 CAPACITY{512, 64, 512};
		// The rows a new texture starts with. A taller box doubles them until it fits.
		static constexpr uint32_t LEAST_ROWS = 16;
		SDL_GPUTexture *Texture = nullptr;
		// The rows `Texture` has.
		uint32_t Rows = 0;
		// Clipmap levels: finished density around the camera, smooth across
		// cells and with the preset's sub-cell detail baked in, so near clouds
		// show more than the field's 64 m cells. Level 0 has four voxels per
		// cell (about 4 km across); each next level doubles the voxel and the
		// span, so the last is one voxel per cell (about 16 km), smooth where
		// `Texture`'s trilinear shows the cells as blocks. Farther samples read
		// `Texture`. See `weather-detail.comp`.
		static constexpr size_t DETAIL_LEVELS = 3;
		static constexpr glm::uvec3 DETAIL_CAPACITY{256, 64, 256};
		static constexpr float DETAIL_PER_CELL = 4.0f;
		std::array<SDL_GPUTexture *, DETAIL_LEVELS> Detail{};
		// What `Texture` and each `Detail` level hold, so a march whose bake
		// inputs did not change keeps them. See `PrepareWeatherBake`.
		GraphHistoryGeneration Contents;
		std::array<GraphHistoryGeneration, DETAIL_LEVELS> DetailContents{};

		void Commit(const void *command) {
			Contents.Commit(command);
			for (auto &level : DetailContents)
				level.Commit(command);
		}
		void Discard(const void *command) {
			for (auto *content : {&Contents, &DetailContents[0], &DetailContents[1], &DetailContents[2]})
				if (content->Pending &&
					(!command || content->PendingCommand == GpuCommandIdentity(command))) {
					// Cycling may have selected unwritten backing before cancellation.
					content->Ready = false;
					content->Discard(command);
				}
		}
	};
	static_assert(WeatherBake::DETAIL_LEVELS == 3);

	// The box a bake covers for a march with `uniforms`: the cloud band from
	// `Minimum` to `Maximum`, in whole canonical cells, centred on the eye when
	// the band is wider than the texture. Fills `BakeOrigin` and `BakeVoxels`,
	// and `DetailOrigin` and `DetailVoxels` for each clipmap level: the layer
	// around the eye, inside the coarse box. A level too short for the layer
	// holds the part of its height nearest the eye.
	void PlanWeatherBake(WeatherRayUniforms &uniforms);

	struct LightUniforms;
	struct LocalShadowUniforms;

	// The view's local lights as the cloud march reads them. Null lights leave
	// the clouds to the sun and sky, and a null atlas leaves the lights unshadowed.
	struct WeatherLocalLights {
		const LightUniforms *Lights = nullptr;
		const LocalShadowUniforms *Shadows = nullptr;
		SDL_GPUTextureSamplerBinding Atlas{};
	};

	// Whether any light in `lights` reaches the layer `environment`'s cloud draws.
	[[nodiscard]] bool
	LocalLightsReachClouds(const LightUniforms &lights, const scene::Environment &environment);

	struct WeatherGpuLighting {
		glm::vec4 Direction;
		glm::vec4 Direct;
		glm::vec4 Ambient;
	};
	[[nodiscard]] WeatherGpuLighting WeatherLightingOf(const scene::WorldLighting &lighting);

	struct WeatherGpuWorldView {
		uint64_t World = 0;
		WeatherResidencyView Demand;
	};

	struct WeatherGpuInputs {
		WeatherGpuUniforms Uniforms;
		weather::CompiledWeather Compiled;
		weather::WeatherTime Time;
		bool Stateful = false;
	};

	struct WeatherPhysicalOwner {
		uint64_t World = 0;
		uint64_t RecipeSignature = 0;
		WeatherSimulationGpu Physical;
		uint64_t CheckpointSignature = 0;
		uint64_t EncodingSignature = 0;
		uint64_t PhysicalRecipeSignature = 0;
		uint64_t PendingPhysicalRecipeSignature = 0;
		uint64_t PendingEncodingSignature = 0;
		uint64_t PendingCheckpointSignature = 0;
		bool CatchupPending = false;
		uint64_t PendingStageSignature = 0;
		std::optional<uint64_t> RefusedStageSignature;
		std::optional<weather::SimulationDefinition> ExpectedDefinition;
	};

	struct WeatherGpuGeneration {
		uint64_t World = 0;
		core::Name Pipeline;
		WeatherGpuClock Clock;
		SDL_GPUBuffer *Cells = nullptr;
		SDL_GPUBuffer *Summaries = nullptr;
		SDL_GPUBuffer *Pages = nullptr;
		SDL_GPUBuffer *PreviousPages = nullptr;
		uint32_t FieldWords = 0;
		float TransitionAlpha = 1.0f;
		uint32_t PreviousPageCount = 0;
		GraphHistoryGeneration Residency;
		// The map of the view being recorded, and those of views that are lit another way.
		// The graph image `weather-shadow` is always the first one's.
		//@{
		WeatherShadowCache Shadows;
		std::vector<WeatherShadowCache> OtherShadows;
		//@}
		WeatherBake Bake;
		WeatherResidencyCache Topology;
		// Stable private world ownership shares one solver transaction across graph pipelines.
		WeatherPhysicalOwner *PhysicalOwner = nullptr;
		std::optional<WeatherGpuInputs> RenderInputs;
		std::optional<WeatherGpuInputs> PendingRenderInputs;

		const WeatherGpuInputs *InputsFor(const void *command) const {
			if (Field.Pending && Field.PendingCommand == GpuCommandIdentity(command) && PendingRenderInputs)
				return &*PendingRenderInputs;
			return RenderInputs ? &*RenderInputs : nullptr;
		}
		GraphHistoryGeneration Field;
		GraphHistoryGeneration Summary;
	};

	[[nodiscard]] std::optional<WeatherGpuGrid> WeatherGridOf(const scene::WeatherCompute &controls);
	[[nodiscard]] std::optional<WeatherGpuGrid>
	WeatherSimulationGridOf(const scene::WeatherCompute &controls);
	[[nodiscard]] std::optional<WeatherGpuGrid>
	WeatherSimulationGridOf(const weather::SimulationDefinition &definition);
	[[nodiscard]] weather::EncodingProfile WeatherEncodingOf(const scene::WeatherCompute &controls);
	[[nodiscard]] WeatherGpuUniforms WeatherUniformsOf(
		const weather::WeatherDefinition &definition,
		const weather::WeatherTime &time,
		const WeatherGpuGrid &grid
	);
	[[nodiscard]] uint64_t WeatherSignature(const WeatherGpuUniforms &uniforms);
	[[nodiscard]] uint64_t WeatherEncodingSignature(const weather::EncodingProfile &profile);
	[[nodiscard]] uint64_t WeatherPhysicalSignature(
		const scene::Environment &environment, core::Name simulationLayer = {}, uint32_t terrainRevision = 0
	);
	[[nodiscard]] bool RecordWeatherPages(
		SDL_GPUDevice *device,
		SDL_GPUCommandBuffer *command,
		SDL_GPUBuffer *pages,
		std::span<const glm::ivec4> keys
	);
	[[nodiscard]] bool RecordWeatherField(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUBuffer *cells,
		SDL_GPUBuffer *pages,
		const WeatherGpuUniforms &uniforms,
		uint64_t physicalBytes = 0,
		SDL_GPUBuffer *clock = nullptr
	);
	[[nodiscard]] bool
	RecordWeatherEmptyField(SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, SDL_GPUBuffer *cells);
	[[nodiscard]] bool RecordWeatherSummary(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUBuffer *cells,
		SDL_GPUBuffer *pages,
		SDL_GPUBuffer *summaries,
		const WeatherGpuUniforms &uniforms,
		SDL_GPUBuffer *clock = nullptr
	);
	// The sampler every weather texture read goes through: the baked density,
	// its clipmap levels and the cloud shadow map. Linear, because the march's
	// cubic B-spline is built from hardware trilinear fetches and the shadow
	// atlas insets its cascades by half a texel for bilinear taps; a nearest
	// sampler shows the voxels and shadow texels as blocks and stripes. Clamped,
	// so no read wraps across the box or into the next cascade.
	[[nodiscard]] SDL_GPUSamplerCreateInfo WeatherSamplerInfo();
	// `sampler` must be made from `WeatherSamplerInfo`.
	[[nodiscard]] bool RecordWeatherRays(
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
		SDL_GPUBuffer *clock = nullptr,
		SDL_GPUTexture *sunShadow = nullptr,
		SDL_GPUTexture *baked = nullptr,
		std::span<SDL_GPUTexture *const> detail = {},
		const WeatherLocalLights &local = {}
	);
	// Writes the box `uniforms.BakeOrigin`/`BakeVoxels` describe into `baked`.
	[[nodiscard]] bool RecordWeatherBake(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUBuffer *cells,
		SDL_GPUBuffer *summaries,
		SDL_GPUBuffer *pages,
		SDL_GPUBuffer *previousPages,
		SDL_GPUTexture *baked,
		const WeatherRayUniforms &uniforms,
		SDL_GPUBuffer *clock = nullptr
	);
	// Writes clipmap `level` (`uniforms.DetailOrigin`/`DetailVoxels`) into
	// `detail` from the coarse bake `baked`, read through `sampler`, which
	// must be made from `WeatherSamplerInfo`.
	[[nodiscard]] bool RecordWeatherDetail(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUTexture *baked,
		SDL_GPUTexture *detail,
		SDL_GPUSampler *sampler,
		const WeatherRayUniforms &uniforms,
		size_t level
	);
	// Records every clipmap level of `bake` with `pipeline` (null skips them),
	// switching off in `uniforms` each level that could not be recorded.
	// Returns the dispatches recorded.
	size_t RecordWeatherDetails(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		const WeatherBake &bake,
		SDL_GPUSampler *sampler,
		WeatherRayUniforms &uniforms
	);
	// Bakes the box and the clipmap levels `PlanWeatherBake` placed in
	// `uniforms`, or keeps what `bake` already holds from the same inputs: the
	// field moves once per weather tick, and the frames between read the same
	// density. `fieldSignature` names the contents of the field buffers and the
	// clock the bake reads, zero for always baking. Switches off in `uniforms`
	// what could not be baked. Returns the dispatches recorded.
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
	);
	// The `fieldSignature` of `PrepareWeatherBake` for a generation's field read
	// on `command`: its field, residency and summary contents, and the clock
	// sample (`inputs.Time` at `sourceTick`) its clock buffer holds.
	[[nodiscard]] uint64_t WeatherBakeFieldSignature(
		const WeatherGpuGeneration &generation,
		const WeatherGpuInputs &inputs,
		uint64_t sourceTick,
		const void *command
	);
	// Makes the bake textures if they are missing, or taller if the box that
	// `PlanWeatherBake` put in `uniforms` has more rows than they do. They never
	// shrink, so views of layers of different heights can share one bake. False
	// when the device refuses.
	[[nodiscard]] bool
	EnsureWeatherBake(SDL_GPUDevice *device, WeatherBake &bake, const WeatherRayUniforms &uniforms);
	void ReleaseWeatherBake(SDL_GPUDevice *device, WeatherBake &bake);
}
