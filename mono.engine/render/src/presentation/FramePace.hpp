#pragma once

// How fast a renderer without a window may draw, when the environment says so.
//
// `MONO_FRAME_RATE` holds the most frames a second, and nothing or zero means no limit.
// Test programs set it for themselves and for every program they start (TestMain.cpp),
// so a suite leaves the device to whoever sits at the machine. Benchmarks do not.
//
// A frame that kept the device longer than its share is waited for and followed by a
// rest. When the program ends it says how long the longest frame took.

#include <engine/render/presentation/PresentationSchedule.hpp>

namespace engine::render {
	class FramePace {
	  public:
		using Duration = PresentationSchedule::Clock::duration;

		// Reads the environment.
		FramePace();

		bool Active() const {
			return Schedule.Rate() > 0;
		}
		// Whether the environment asked for no pace, as a run that measures time does. What
		// else spares the device is lifted with it.
		bool Lifted() const {
			return NoPace;
		}
		// Whether the device was busy for longer than a frame's share.
		bool Long(Duration waited) const;
		// Sleeps until the next frame is due, and longer after one that `waited` long.
		void Rest(Duration waited);
		// Notes what one frame took on the device.
		void Took(double milliseconds) const;

	  private:
		PresentationSchedule Schedule;
		bool NoPace = false;
	};
}
