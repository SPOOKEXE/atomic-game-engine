#pragma once

// When the GPU frame graph needs a world drawn that nothing changed in.
//
// @tier L13 · client

#include <cstddef>
#include <cstdint>

namespace studio {

	// Studio keeps the picture of a still world and draws none, so a graph opened on one
	// would have no pass to show. It gets a short run of frames and then the world rests.
	class GpuGraphFrames {
	  public:
		// One frame in four is timed and the graph reads the last ten of those.
		static constexpr uint32_t FRAMES_ASKED = 60;

		// Called once a frame. Starts a run when the graph begins to record, changes what
		// it times or has another viewport in front of it.
		//
		// @return Whether to draw the world in this frame.
		bool Next(bool recording, bool precise, size_t viewport) {
			const Reading now{recording, precise, viewport};
			if (now != Last) {
				Last = now;
				FramesLeft = FRAMES_ASKED;
			}
			if (!recording || FramesLeft == 0) return false;
			FramesLeft--;
			return true;
		}

	  private:
		struct Reading {
			bool Recording = false;
			bool Precise = false;
			size_t Viewport = 0;

			bool operator==(const Reading &) const = default;
		};
		Reading Last;
		uint32_t FramesLeft = 0;
	};
}
