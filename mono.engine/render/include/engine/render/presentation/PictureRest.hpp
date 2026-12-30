#pragma once

// Tells whether a picture drawn earlier still shows what a new one would.
//
//     if (rest.Keeps(renderer, view, hook)) return;
//     rest.Begin(renderer);
//     ...Renderer::Render...
//     rest.End(renderer, view, hook);
//
// **A no may be wrong and a yes may not.** What nobody can tell the state of, such as
// particles on the device, counts as changed every time.
//
// @tier L12 · client

#include <cstdint>

namespace engine::render {
	class FrameOverlayHook;
	class Renderer;
	struct View;

	class PictureRest {
	  public:
		// The pictures drawn after the last change at least. A shadow map may follow a
		// frame late, and so may what was still on its way to the device.
		static constexpr uint32_t SETTLE = 4;
		// With mirrors, which take turns and show one another a picture later.
		static constexpr uint32_t SETTLE_MIRRORS = 16;

		// Whether the last picture may stay. Ask once for each one that is due.
		//
		// @param view    What would be drawn, complete, with its `Target`.
		// @param spatial What would draw the world's interface over it, or null. A change
		//                to that is seen once it was prepared, so a frame later.
		bool Keeps(const Renderer &renderer, const View &view, FrameOverlayHook *spatial);

		// Around the drawing, to learn which pictures of a `RenderCamera` the view shows.
		//@{
		void Begin(Renderer &renderer);
		void End(Renderer &renderer, const View &view, FrameOverlayHook *spatial);
		//@}

		// Forgets the last picture, which is not there any more or never came.
		void Forget() {
			*this = {};
		}

	  private:
		// What the last picture was drawn from, or zero.
		uint64_t Signature = 0;
		uint64_t Rows = 0;
		// The marks of the pictures it shows, and how often those were drawn by then.
		//@{
		uint64_t Shown = 0;
		uint64_t Pictures = 0;
		//@}
		uint32_t Settle = 0;
		// Whether a row or a pass of those moves on the clock, by what that was found for.
		//@{
		uint64_t ClockKey = 0;
		bool Clocked = true;
		//@}
	};
}
