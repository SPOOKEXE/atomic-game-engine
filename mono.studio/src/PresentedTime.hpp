#pragma once

// How much time each world's picture has to be moved on by.
//
// The panels are drawn in turn, one a frame, so a world shown beside another is
// presented every other frame. Told the length of one frame each time, whatever a
// client keeps by those lengths ran at half speed and jumped once it was far behind:
// the interpolation of what the server sent, and the scripts on `RenderStepped`.

#include <engine/world/World.hpp>

#include <algorithm>
#include <cstdint>
#include <unordered_map>

namespace studio {
	// The most a world is moved on by at once, unless one frame took longer.
	inline constexpr float PRESENTED_MOST_SECONDS = 0.25f;

	class PresentedTime {
	  public:
		// Begins a frame of `seconds`.
		void Begin(float seconds) {
			Frame = std::max(seconds, 0.0f);
			Now += Frame;
		}

		// Seconds since `world` was last asked for: one frame for a new world, and
		// nothing for the second time in a frame.
		float Take(engine::world::WorldId world) {
			const auto [last, fresh] = Last.try_emplace(world.Index, Now);
			if (fresh) return Frame;
			const float owed = static_cast<float>(Now - last->second);
			last->second = Now;
			return std::min(owed, std::max(Frame, PRESENTED_MOST_SECONDS));
		}

	  private:
		double Now = 0.0;
		float Frame = 0.0f;
		std::unordered_map<uint32_t, double> Last;
	};
}
