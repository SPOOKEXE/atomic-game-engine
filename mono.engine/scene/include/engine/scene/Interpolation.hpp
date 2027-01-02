#pragma once

// The one system every presenting host runs and nothing else does.
//
// **Here rather than copied into each program, which is where it was.**
// `examples::LoadScene` installed a `CapturePrevious` and the studio needed the
// same five lines; a second copy of a system that writes a component is worse
// than a second copy of a helper, because the two can be installed into one
// world and then both write `PreviousTransform` with the second winning
// silently every tick. `Components.hpp` owns both types, so the loop over them
// belongs beside them.
//
// @tier L7 · shared

#include <engine/ecs/StoreFwd.hpp>

namespace engine::scene {

	// Copies every `Transform` into its `PreviousTransform`, and takes a character's limbs
	// from their root, see `CapturePreviousLimbs`.
	//
	// **Runs in `Phase::PreSimulation`, before anything moves.** Rendering
	// interpolates from here, so this has to be the position at the start of
	// *this* tick - capturing it afterwards would interpolate from a place
	// nothing was ever at, which reads as a scene that stutters at exactly one
	// frame of delay and is invisible in a screenshot.
	//
	// A plain function capturing nothing, so it is replayable from a recording
	// and reusable by a second world.
	//
	// @param store The world.
	void CapturePreviousTransforms(ecs::Store &store);

	// Collapses `PreviousTransform` onto `Transform` for anything that has been
	// through a hole since this host last drew it.
	//
	// **The other half of the crossing fix, and the half that crosses a
	// machine.** The wormhole crossing maps a body's `PreviousTransform`
	// through the throat so the frames between one tick and the next blend
	// inside the destination room. That is right and it is local: `PreviousTransform`
	// has no wire form, so a client receives a `Transform` that has jumped a
	// hundred units while holding a previous one from the room the body left,
	// and blends straight across the gap. At three frames to a tick the
	// character is drawn once or twice somewhere in between, which reads as a
	// body streaking across the world every time anybody walks through a portal.
	//
	// **A snap rather than a mapped blend, because a replica cannot map.** The
	// seam that carried the body is the authority's knowledge; what arrives here
	// is a position, and the honest thing to draw for a position that teleported
	// is the position. One tick of lost smoothing at the moment of a crossing is
	// invisible next to the streak it replaces. The limbs of a snapped root are
	// snapped with it, to the root's placement times their rest offset.
	//
	// **Nothing to send.** `scene::PortalTransit` already crosses the wire for
	// the camera's benefit, so this reads a serial that is already there rather
	// than adding a packet - which is what the "do we need a portal move packet"
	// question turned out to want.
	//
	// Runs in `Phase::PreRender` on whichever host is presenting, before the
	// draw list is built. Idempotent, and free on a world where nobody has
	// crossed anything: one integer compare per body that has ever been through
	// a hole, and nothing at all for every other row.
	//
	// @param store The world being drawn.
	// @return How many bodies were snapped.
	size_t SnapPortalTransit(ecs::Store &store);

	// While this lives, what this thread places is placed for the picture being made: it is
	// drawn where it was put, and not on its way there from the last tick.
	//
	// A script runtime opens it around `RenderStepped`. What scripts place on a tick is
	// still drawn between ticks, which is what keeps that smooth.
	class PlacingForPicture {
	  public:
		PlacingForPicture();
		~PlacingForPicture();
		PlacingForPicture(const PlacingForPicture &) = delete;
		PlacingForPicture &operator=(const PlacingForPicture &) = delete;

		// Whether one is open on this thread.
		static bool Open();

	  private:
		const bool Outer;
	};

	// Holds a world at its tick for a picture that is taken without a frame, as a
	// paused capture is: while this lives, what hangs on a part and is collected
	// stands where the tick has it, and not between it and the tick before.
	//
	// The frame's alpha is put back at the end, because a capture may compare the
	// world byte by byte before and after. Made and destroyed on the thread that
	// owns the world.
	class PictureAtTick {
	  public:
		explicit PictureAtTick(ecs::Store &store);
		~PictureAtTick();
		PictureAtTick(const PictureAtTick &) = delete;
		PictureAtTick &operator=(const PictureAtTick &) = delete;

	  private:
		ecs::Store &World;
		const float FrameDelta;
		const float Alpha;
	};
}
