#pragma once

// The rivers of round bodies on the device, near the eyes that see them.
//
// A worker lays the rivers round an eye out in a window of the ground, `water::LayRivers`, and another
// one before the eye gets to its edge. In a window they are the rivers of flat water, so their
// cross-sections, their pieces and how one runs into another are what a flat world has, and
// `water-river-round.vert` bends them over the ball.
//
// @tier L12 · client

#include "RoundSea.hpp"
#include "WaterGpu.hpp"

#include <engine/parallel/Tasks.hpp>
#include <engine/water/RoundRivers.hpp>

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace engine::render {
	// What one view draws rivers with: what `DrawSurfaces` takes for flat water, in the window.
	struct RiverView {
		WaterSet *Set = nullptr;
		WaterViewRow View;
		RoundWaterRows Rows;
		WaterSight Sight;
		WaterSeen Seen;
		WaterWakes Wakes{};
	};

	class RiverWindows {
	  public:
		explicit RiverWindows(WaterResources &water) : Water(water) {}
		RiverWindows(const RiverWindows &) = delete;
		RiverWindows &operator=(const RiverWindows &) = delete;
		~RiverWindows();

		// The rivers that a view sees, or none.
		//
		// @param command Null inside a pass. Then no window is asked for and nothing new gets to the
		//                device.
		// @param wakes   Of the world, `count` of them.
		std::optional<RiverView> ViewOf(
			SDL_GPUCommandBuffer *command,
			const RoundSeas &seas,
			const RoundSeaView &view,
			const WaterWakes &wakes,
			uint32_t count,
			uint64_t frame
		);
		// The river that an eye is in or over. Nothing outside one, or while its window is on its way.
		[[nodiscard]] std::optional<water::RiverSpot>
		SpotAt(const RoundSeas &seas, const core::Vector3 &eye) const;
		// Whether a window is on its way.
		[[nodiscard]] bool Arriving() const;
		// Lets go of what no view asked for in a while.
		void Sweep(uint64_t frame);

	  private:
		struct Laid {
			water::RiverWindow Window;
			// One river body, whose channels are those of the window.
			WaterSet Set;
		};
		struct Ground {
			// Its land and its sea are what the rivers depend on.
			water::RoundWater::Ball Ball;
			std::unique_ptr<Laid> Shown, Next;
			std::atomic<bool> Done{false};
			uint64_t Seen = 0;
			// Last, so that its task ends before what it writes to.
			parallel::TaskScope Scope{
				"planet rivers", parallel::TaskLane::Background, core::ProfileCategory::Terrain
			};
		};

		WaterResources &Water;
		std::vector<std::unique_ptr<Ground>> Grounds;
	};
}
