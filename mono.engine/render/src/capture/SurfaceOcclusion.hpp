#pragma once

// How many pixels each mirror pane covered in a view, measured on the GPU and
// read back frames later, so a mirror nothing can see stops paying for a capture.
//
// The main view draws every mirror pane in its mirror pass, depth-tested
// against the finished scene. An occlusion query around each pane's draws
// counts the samples that passed. The counts arrive a few frames late, the way
// the GPU timers do, and are never waited for. A root capture is only ever
// sampled by that pane in that view, so a pane that covered nothing may skip
// its capture, under the wake-up rules `SkipOccludedCapture` states.

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <cstdint>
#include <vector>

struct SDL_GPUCommandBuffer;

namespace engine::render {

	class VulkanTimestamps;

	// What one view last measured of one mirror pane, and where the eye and the
	// pane were when it did.
	struct SurfaceSighting {
		// The frame the measurement was recorded in; zero for never.
		uint64_t Frame = 0;
		uint64_t Pixels = 0;
		core::CFrame Eye;
		core::Vector3 Centre;
		core::Vector3 Normal;
	};

	// How long a zero-pixel measurement may stand in for the present, in frames.
	inline constexpr uint64_t OCCLUSION_MAX_AGE_FRAMES = 8;

	// How long a skipped capture may go without a fresh render, in seconds.
	inline constexpr double OCCLUSION_REFRESH_SECONDS = 0.5;

	// How far the eye or the pane may move, in studs, and turn, as the cosine
	// of an angle, before a zero-pixel measurement no longer counts.
	inline constexpr float OCCLUSION_MOVE_STUDS = 0.25f;
	inline constexpr float OCCLUSION_TURN_COSINE = 0.99939f; // two degrees

	// Whether a root mirror capture may be skipped because its pane covered no
	// pixels when last measured. Conservative: it is not skipped unless the
	// measurement is recent, the eye and the pane have barely moved since it
	// was taken (so a camera cut or teleport recaptures at once), and the
	// capture last rendered within OCCLUSION_REFRESH_SECONDS.
	bool SkipOccludedCapture(
		const SurfaceSighting &seen,
		uint64_t frame,
		double secondsSinceCapture,
		const core::CFrame &eye,
		const core::Vector3 &centre,
		const core::Vector3 &normal
	);

	// GPU occlusion queries around mirror panes, through the Vulkan access the
	// GPU timers already have. Unavailable off Vulkan, where nothing is skipped.
	class SurfaceOcclusion {
	  public:
		static constexpr uint32_t POOLS = 4;
		static constexpr uint32_t QUERIES = 2u * scene::MAX_SURFACES;

		~SurfaceOcclusion();

		// Creates the query pools. False leaves occlusion off.
		bool Probe(const VulkanTimestamps &vulkan);
		void Shutdown(bool resourcesRetired = true);
		bool Ready() const {
			return Pools[0] != nullptr;
		}

		// Reads every finished pool into the sightings without waiting.
		void Collect();

		// Starts one view's measurements in a free pool, resetting it on
		// `command`, which must be outside a render pass. False when there is
		// no free pool, and then `Open` measures nothing until `End`.
		bool Begin(SDL_GPUCommandBuffer *command, uint32_t viewport, uint64_t frame, const core::CFrame &eye);

		// Brackets one pane's draws, inside the render pass, and returns the
		// query to `Close`, or QUERIES when nothing is being measured.
		uint32_t Open(
			SDL_GPUCommandBuffer *command,
			int16_t surface,
			const core::Vector3 &centre,
			const core::Vector3 &normal
		);
		void Close(SDL_GPUCommandBuffer *command, uint32_t query);

		// Ends the view's measurements; its pool is read back once finished.
		void End();

		// The latest measurement of `surface` in `viewport`, or null.
		const SurfaceSighting *Sighting(uint32_t viewport, int16_t surface) const;

	  private:
		struct Pool {
			bool InFlight = false;
			uint32_t Viewport = 0;
			uint64_t Frame = 0;
			core::CFrame Eye;
			std::vector<int16_t> Surfaces;
			std::vector<core::Vector3> Centres;
			std::vector<core::Vector3> Normals;
		};

		void *Device = nullptr;
		void *Pools[POOLS]{};
		Pool State[POOLS];
		uint32_t Active = POOLS;
		uint64_t LatestFrame = 0;
		std::vector<std::vector<SurfaceSighting>> Sightings;
		const VulkanTimestamps *Vulkan = nullptr;

		void *DestroyQueryPool = nullptr;
		void *CmdResetQueryPool = nullptr;
		void *CmdBeginQuery = nullptr;
		void *CmdEndQuery = nullptr;
		void *GetQueryPoolResults = nullptr;
	};
}
