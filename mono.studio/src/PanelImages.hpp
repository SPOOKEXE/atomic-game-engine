#pragma once

// When a viewport panel's images are made anew and when they are given back.
//
// Every image of a view is as large as the view, some dozens of them. A
// splitter dragged by a pixel a frame would remake all of them each frame, and
// a panel behind another tab would keep all of its own.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <studio/Viewports.hpp>
#include <vector>

namespace studio {
	// How far a panel's picture may be off its size while a button is held. It is
	// drawn to scale meanwhile, with a thin border on two sides.
	inline constexpr uint32_t VIEWPORT_DRAG_STEP_PIXELS = 16;
	// How long a panel has to be out of sight before its images go.
	inline constexpr double VIEWPORT_IDLE_SECONDS = 5.0;

	class PanelImages {
	  public:
		// The size to draw panel `index` in: its own, or while it is `dragged` the
		// one it had until it is a step away.
		ViewportTargetSize SizeFor(size_t index, ViewportTargetSize panel, bool dragged) {
			ViewportTargetSize &held = At(index).Size;
			const auto near = [](uint32_t a, uint32_t b) {
				return std::max(a, b) - std::min(a, b) < VIEWPORT_DRAG_STEP_PIXELS;
			};
			if (!dragged || !near(held.Width, panel.Width) || !near(held.Height, panel.Height)) held = panel;
			return held;
		}

		// Whether panel `index` has been out of sight for long enough at `seconds`.
		// Goes on saying so until `Gave` is told that its images are gone.
		bool IsIdle(size_t index, bool shown, double seconds) {
			Panel &panel = At(index);
			if (shown) {
				panel.ShownSeconds = seconds;
				panel.Holds = true;
				return false;
			}
			return panel.Holds && seconds - panel.ShownSeconds >= VIEWPORT_IDLE_SECONDS;
		}

		void Gave(size_t index) {
			At(index).Holds = false;
		}

	  private:
		struct Panel {
			ViewportTargetSize Size;
			double ShownSeconds = 0.0;
			// Whether it was in sight since its images were last given back.
			bool Holds = false;
		};
		std::vector<Panel> Panels;

		Panel &At(size_t index) {
			if (Panels.size() <= index) Panels.resize(index + 1);
			return Panels[index];
		}
	};
}
