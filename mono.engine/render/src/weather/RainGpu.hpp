#pragma once

// The renderer's rain state: one exposure map per world, and a state image per
// `SurfaceWetness`.
//
// The exposure map is the scene's casters drawn depth-only along the rain's
// fall over a box round the eye, refreshed every `RAIN_MAP_INTERVAL_FRAMES`
// frames while it rains; surfaces sample it through `engine/rain`. A world
// also keeps the history of a fully exposed surface with no state of its own,
// stepped on the CPU with `scene::StepWetness`, which is what `RainFilm` and
// `RainFlood` hand such surfaces.
//
// A wetness entry is keyed by the content owner and the part's entity. The
// host copies its authored row, strokes and drops in with
// `SyncSurfaceWetness`; the `surface-wetness` node steps its image on the GPU
// and reads it back now and then for `GetWetness`. The images are written by
// the GPU and never streamed, so they sit outside the texture table on their
// own budget line, `WETNESS_BUDGET_BYTES`.
//
// @tier L12 · client

#include "../pipeline/TargetPipelines.hpp"

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::render {
	// The exposure map's side in texels.
	inline constexpr uint32_t RAIN_MAP_RESOLUTION = 1024;
	// Frames between redraws of the exposure map while it rains.
	inline constexpr uint64_t RAIN_MAP_INTERVAL_FRAMES = 4;
	// Seconds between readbacks of one state image, and the readbacks a frame
	// may land or start among all of them.
	inline constexpr double WETNESS_READBACK_SECONDS = 0.5;
	inline constexpr uint32_t WETNESS_READBACKS_PER_FRAME = 4;
	// Strokes one update applies; later ones wait for the next frame.
	inline constexpr uint32_t WETNESS_STROKES_PER_FRAME = 16;
	// The drop grid's cells per UDIM tile side, for `SetDrops`.
	inline constexpr uint32_t WETNESS_DROP_CELLS = 16;
	// Splashes alive at once; the ring overwrites the oldest.
	inline constexpr uint32_t RAIN_SPLASH_CAPACITY = 32768;
	// Splashes a square metre a second at 10 mm/h, and how far round the rain's
	// centre they land. Fewer than the drops landing, which would be thousands;
	// enough that open ground reads as rained on.
	inline constexpr float RAIN_SPLASHES_PER_SQUARE_METRE = 60.0f;
	inline constexpr float RAIN_SPLASH_RADIUS_METRES = 12.0f;

	// One world's rain: its exposure map and the exposed-surface history.
	struct RainWorld {
		SDL_GPUTexture *Depth = nullptr;
		// World to map clip x, y and depth along the fall, as `engine/rain` reads them.
		std::array<glm::vec4, 3> Rows{};
		glm::mat4 ViewProjection{1.0f};
		float DepthUnitsPerMetre = 0.0f;
		// Whether `Depth` holds a drawn map.
		bool Valid = false;
		uint64_t DrawnFrame = 0;
		core::Vector3 Centre;
		core::Vector3 Direction{0.0f, -1.0f, 0.0f};
		float Extent = 0.0f;
		// This frame's rain: the fall direction and the rate over 10 mm/h.
		core::Vector3 Falling{0.0f, -1.0f, 0.0f};
		float Rate = 0.0f;
		// A fully exposed surface with no `SurfaceWetness`: film and standing water.
		scene::WetnessState Exposed;
		uint64_t SteppedFrame = 0;
		double SteppedSeconds = -1.0;
	};

	// One part's `SurfaceWetness` on the GPU.
	struct WetnessEntry {
		scene::SurfaceWetness Settings;
		// The `SurfaceWetness` instance, where readings are published.
		ecs::Entity Instance = ecs::NULL_ENTITY;
		// The last stroke serial taken from the instance, and those not yet applied.
		uint32_t TakenStroke = 0;
		std::vector<scene::WetnessStroke> Pending;
		// The instance's drop list and the revision it came with; `Uploaded` is
		// what the image's drop layers hold.
		std::vector<scene::WetnessDrop> Drops;
		uint64_t DropsRevision = 0;
		uint64_t Uploaded = UINT64_MAX;

		SDL_GPUTexture *State = nullptr;
		uint32_t Width = 0;
		uint32_t Height = 0;
		uint32_t Layers = 0;
		bool Reset = true;
		SDL_GPUBuffer *DropRows = nullptr;
		SDL_GPUBuffer *DropBins = nullptr;
		uint32_t DropRowBytes = 0;
		uint32_t DropBinBytes = 0;
		uint64_t Bytes = 0;

		// The last step, on the renderer's animation clock.
		double SteppedSeconds = -1.0;
		uint64_t SteppedFrame = 0;

		// An outstanding readback of layer 0 and when the last one started.
		SDL_GPUTransferBuffer *Download = nullptr;
		SDL_GPUFence *Fence = nullptr;
		uint32_t DownloadWidth = 0;
		uint32_t DownloadHeight = 0;
		double ReadSeconds = -1.0;
		// The latest reading, and whether the host has published it.
		scene::SurfaceWetnessReading Reading;
		bool ReadingPublished = true;

		// The sync pass that last saw the instance.
		uint64_t Seen = 0;
	};

	// Which `SurfaceWetness` an entry is: the content owner and the part.
	struct WetnessKey {
		uint32_t Owner = 0;
		uint64_t Part = 0;
		bool operator==(const WetnessKey &) const = default;
	};

	struct WetnessKeyHash {
		size_t operator()(const WetnessKey &key) const {
			return std::hash<uint64_t>{}(key.Part * 0x9E3779B97F4A7C15ull ^ key.Owner);
		}
	};

	// Everything above, owned by the renderer and released with its device.
	struct RainResources {
		SDL_GPUDevice *Device = nullptr;
		std::unordered_map<uint64_t, RainWorld> Worlds;
		std::unordered_map<WetnessKey, WetnessEntry, WetnessKeyHash> Wetness;
		// Moves whenever an entry appears or goes, so slot lookups refresh.
		uint64_t Generation = 1;
		// Sync passes so far, per owner, for retiring entries a world dropped.
		std::unordered_map<uint32_t, uint64_t> SyncPasses;
		// The budget line: bytes held, and states refused for want of room.
		uint64_t Bytes = 0;
		uint32_t Refused = 0;
		// One inputs image per state size, shared by every update of that size.
		std::unordered_map<uint64_t, SDL_GPUTexture *> Scratch;
		SDL_GPUGraphicsPipeline *Unwrap = nullptr;
		SDL_GPUComputePipeline *Update = nullptr;
		SDL_GPUComputePipeline *Resolve = nullptr;
		bool PipelinesTried = false;
		// The splash ring weather particles write where rain lands, and the
		// pipelines that draw it into a display and an HDR target.
		SDL_GPUBuffer *Splashes = nullptr;
		std::array<TargetPipeline, 2> Splash{};
		std::array<bool, 2> SplashTried{};

		RainResources() = default;
		RainResources(const RainResources &) = delete;
		RainResources &operator=(const RainResources &) = delete;
		~RainResources();

		// The entry for a part, or null.
		const WetnessEntry *Find(core::Name owner, uint64_t part) const;
		// The splash ring, made and cleared on first use; null if it could not be.
		SDL_GPUBuffer *EnsureSplashes(SDL_GPUCommandBuffer *command);

		// Releases an entry's GPU objects and takes its bytes off the line.
		void Release(WetnessEntry &entry);
	};

	// The ortho rows and matrix of an exposure map of side `extent` metres
	// round `centre`, looking along `direction`, with its depth range
	// `extent` either side. The centre snaps to the map's texels so a moving
	// eye does not crawl the map's edges across a roof.
	struct RainMapPlacement {
		std::array<glm::vec4, 3> Rows{};
		glm::mat4 ViewProjection{1.0f};
		float DepthUnitsPerMetre = 0.0f;
		core::Vector3 Centre;
	};
	RainMapPlacement
	PlaceRainMap(core::Vector3 eye, core::Vector3 direction, float extent, uint32_t resolution);

	// The splash pipeline over `rain-splash.vert` and `rain-splash.frag`:
	// premultiplied over a colour target of `format`, depth tested against
	// the scene and never written. The caller keeps the shaders.
	TargetPipeline MakeSplashPipeline(
		TargetPipelines &pipelines,
		SDL_GPUShader *vertex,
		SDL_GPUShader *fragment,
		SDL_GPUTextureFormat format,
		SDL_GPUTextureFormat depthFormat
	);

	// Steps a world's exposed-surface history to `seconds` once per frame.
	void StepExposedSurface(RainWorld &world, float rate, double seconds, uint64_t frame);

	// The cells and indices `wetness-drops.comp` reads for a drop list: one
	// {first, count} pair per cell of a `columns` by `rows` grid over the
	// image, then the drop indices each names. A drop lands in every cell its
	// radius and one texel of `texelUv` reach.
	std::vector<uint32_t> BinWetnessDrops(
		std::span<const scene::WetnessDrop> drops,
		uint32_t tiles,
		uint32_t columns,
		uint32_t rows,
		float texelUv
	);

	// Film, soak and drop means and the grid `GetWetness` samples, from one
	// RGBA16F layer of `width` by `height` texels; texels marked uncovered
	// (a negative clock) are left out.
	scene::SurfaceWetnessReading
	ReduceWetness(std::span<const uint16_t> halves, uint32_t width, uint32_t height, uint32_t tiles);
}
