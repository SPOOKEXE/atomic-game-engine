#pragma once

// How much of a frame the baking of impostors may take. The device's own clock only runs for
// the profiler, so this goes by how long whole frames last: it bakes more a frame as long as
// that makes them no longer, as where they wait for the screen, and less when it does.
//
// @tier L12 · client

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace engine::render {
	// Rows of views a frame may draw at most.
	inline constexpr uint32_t IMPOSTOR_FRAME_ROWS = 4;

	class ImpostorPace {
	  public:
		// Says how long the last frame lasted, once for each frame that bakes. The unit is the
		// caller's own.
		void Note(double lasted) {
			Lasted[Seen++] = lasted;
			if (Seen < Lasted.size()) return;
			Seen = 0;
			// A frame is held up by much else, and the one after it is short to make up for
			// that, so the middle one of a few speaks for them.
			std::ranges::nth_element(Lasted, Lasted.begin() + Lasted.size() / 2);
			const double middle = Lasted[Lasted.size() / 2];
			if (Quiet > 0.0 && middle > Quiet * SLOWER) {
				if (Allowed > 1) Rest = REST;
				Allowed = std::max(Allowed / 2, 1u);
			} else if (Rest > 0) {
				--Rest;
			} else {
				Allowed = std::min(Allowed + 1, IMPOSTOR_FRAME_ROWS);
				if (Quiet <= 0.0) Quiet = middle;
				return;
			}
			// What a frame takes by itself changes with the scene. That only shows while next
			// to nothing is baked, or the baking would pass for the scene.
			if (Allowed == 1) Quiet += (middle - Quiet) * 0.5;
		}

		// Rows the next frame may draw.
		uint32_t Rows() const {
			return Allowed;
		}

	  private:
		// Lots of frames that pass before more is tried again after it was too much.
		static constexpr uint32_t REST = 8;
		// How much longer than by itself a frame may last.
		static constexpr double SLOWER = 1.2;

		// The frames that are judged together.
		std::array<double, 8> Lasted{};
		double Quiet = 0.0;
		size_t Seen = 0;
		uint32_t Rest = 0, Allowed = 1;
	};
}
