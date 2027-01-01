#pragma once

// Tells whether a picture drawn earlier still shows what a new one would.
//
//     rows.Follow(renderer, view, everyRest);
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
#include <memory>
#include <span>

namespace engine::render {
	class FrameOverlayHook;
	class PictureRest;
	class Renderer;
	struct View;

	// Which rows of a world changed, looked up once for all the pictures drawn of it.
	//
	// A part that moves counts for the pictures that show it where it was or where it is, or
	// its shadow, and for no other.
	class PictureRows {
	  public:
		PictureRows();
		PictureRows(const PictureRows &) = delete;
		PictureRows &operator=(const PictureRows &) = delete;
		~PictureRows();

		// Takes up the rows of this frame and tells every picture. To be called in each frame
		// that draws one of them, before the first, with the same pictures: one that is not due
		// has to hear of a part that passes through meanwhile.
		//
		// @param view What the pictures have in common: the rows, whose they are and their bones.
		void Follow(const Renderer &renderer, const View &view, std::span<PictureRest *const> pictures);

	  private:
		struct State;
		std::unique_ptr<State> Held;
	};

	// Remembers what the last picture was drawn from, and says whether it may stay. One for each
	// picture that is kept.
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
		friend class PictureRows;
		// Where the last picture was drawn from, and what reaches into it from outside.
		struct Sight;

		// What the last picture was drawn from beside the rows, or zero.
		uint64_t Signature = 0;
		std::shared_ptr<const Sight> Last;
		// Whether a row changed for it since.
		bool Stale = false;
		// The marks of the pictures it shows, and how often those were drawn by then.
		//@{
		uint64_t Shown = 0;
		uint64_t Pictures = 0;
		//@}
		uint32_t Settle = 0;
		// Whether a pass or a group of those moves on the clock, by what that was found for.
		//@{
		uint64_t ClockKey = 0;
		bool Clocked = true;
		//@}
	};
}
