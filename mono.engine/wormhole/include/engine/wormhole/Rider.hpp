#pragma once

// Throat riders: a body's reference point moving on the wormhole surface.
//
// A rider is parked out of physics while it is inside the lens bounds and moves
// with the same chord step light uses, carrying its speed, so a body goes where
// the image showed it would. Substeps come from the throat's feature length,
// never from frame time: a fast body through a 1 mm throat takes as many
// substeps as it needs and cannot skip the throat. This file reports the
// events traversal needs (w crossing 0, leaving the lens) and leaves the
// authority protocol and the mouth transform to the caller.
//
// @tier L2 · shared

#include <engine/wormhole/March.hpp>
#include <engine/wormhole/Shape.hpp>

#include <optional>

namespace engine::wormhole {

	// A body's reference point on the surface and its speed along it.
	struct WormholeRider {
		SurfaceState State;
		double Speed = 0.0;
	};

	// What one AdvanceRider call did.
	struct RiderStep {
		// w after the step. Its sign is the side with authority.
		double W = 0.0;
		// w changed sign during the step (the authority boundary).
		bool CrossedCentre = false;
		// Seconds into the step at the crossing, linear within the substep.
		double CrossingSeconds = 0.0;
		// The rider is out of the lens on a flat sheet; unpark it with the fields below.
		bool Left = false;
		MouthSide LeftSide = MouthSide::A;
		Double3 Position;
		Double3 Velocity;
		// Seconds of the step not used, because the rider left early.
		double RemainingSeconds = 0.0;
		int Substeps = 0;
		// A step failed; the rider has not moved past it. One whose substep cap ran
		// out is not lost: it got less far, and the next call goes on from there.
		bool Lost = false;
	};

	// Starts a rider from a 3D position and velocity on one side. Empty when the
	// velocity is normal to the surface there.
	std::optional<WormholeRider>
	EnterRider(const WormholeShape &shape, MouthSide side, Double3 position, Double3 velocity);
	// Advances a rider by `seconds`. MarchSettings bound the substep length;
	// MaximumSteps caps substeps per call. A rider with zero speed does not move.
	RiderStep AdvanceRider(
		const WormholeShape &shape,
		double lensRadius,
		WormholeRider &rider,
		double seconds,
		const MarchSettings &settings
	);
	// Re-seats a rider after a live parameter change: w keeps its fraction of the
	// depth, the point settles onto the new surface in XYZ only (so w stays put),
	// and the direction is re-projected with the speed kept. False when it cannot settle.
	bool RescaleRider(WormholeRider &rider, const WormholeShape &from, const WormholeShape &to);

}
