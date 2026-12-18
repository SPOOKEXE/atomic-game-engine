#pragma once

// Whether a world registered to present (`RegisterClothSystem` and the soft
// body and strand systems with `present`) writes what its cloth, soft bodies
// and strands draw this step.
//
// A host that both simulates and draws a world, as the studio does for the
// authority of a Play session, may withhold that while nothing shows the
// world. It then steps as a server does: the same simulation, and no mesh,
// `Transform` or `Bounds` written for drawing, so nothing of it is published
// to replicas, which step and draw their own copies. Each withholding lasts a
// short lease of ticks, so a host that stops renewing it gets the pictures
// back without a call.
//
// @tier L9 · shared

#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::deform {

	// Ticks a withholding lasts unless renewed: half a second at 60 ticks.
	inline constexpr uint64_t PRESENTATION_LEASE_TICKS = 30;

	// With `withheld`, the world draws nothing for the next
	// `PRESENTATION_LEASE_TICKS` ticks; without, it draws again from its next
	// step. Safe from any thread.
	void WithholdPresentation(const ecs::Store &store, bool withheld);

	// Whether a system registered with `present` draws this step.
	bool Presents(const ecs::Store &store, bool present);

}
