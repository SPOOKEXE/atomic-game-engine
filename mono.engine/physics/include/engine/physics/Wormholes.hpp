#pragma once

// Same-world wormhole traversal: throat riders, doorway frames and cameras.
//
// `docs/system-plans/wormholes.md`, phase 4. Everything moving goes through
// the same rule: a reference point whose tick or frame segment enters a
// mouth's capture region (`wormhole::CaptureDistance`) becomes a rider. A
// simulated body is parked out of physics and carries its speed; a character
// root is parked and steered by its move input; a part moved by a script or
// tween, and a free or scripted camera, move by what their owner writes; a
// camera following a subject marches its arm from the subject. A rider leaves
// once it is on a flat sheet outside the capture region, placed through the
// mouth with mapped velocity and orientation.
//
// Moving mouths: a mouth's velocity over the tick comes from its
// `PreviousTransform`. A body's velocity is taken relative to the entry mouth
// and given the exit mouth's on release, vB = uB + R (vA - uA) and
// wB = omegaB + R (wA - omegaA); a segment is captured against the mouth where it
// was at the tick's start, so a moving mouth sweeps up what it passes.
//
// Charts: side A is mouth A's frame, side B is mouth B's frame reflected by
// `wormhole::ChartReflection` (`scene::WormholeRider`). The w = 0 crossing is recorded in
// `scene::WormholeCrossingLog` as Offer, Commit past a band of a quarter of the
// depth, or Cancel when the rider returns first.
//
// Cross-world pairs (`scene::Wormhole::DestinationWorld`): nothing is captured
// through the stand-in mouth and no frame is built around it, and a rider that
// reaches the stand-in's flat sheet is held at the edge of the throat rather
// than released here; `script`'s wormhole transfer seals it (`Sealed`, no
// longer stepped) and the far world's server continues it from that state.
//
// Observers: the authority publishes each body rider as `scene::WormholeRiding`;
// a replica adopts one for a body it predicts (simulates, owns through
// `NetworkOwner`, or drives as its local character) and has no rider for.
//
// @tier L8 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/portals/WormholeRider.hpp>

#include <cstddef>
#include <optional>

namespace engine::physics {

	// Keeps a frame of static boxes around every doorway mouth's opening, in
	// both worlds, and removes frames whose mouth is gone. PreSimulation.
	//
	// @return Frame boxes alive after the call.
	size_t PlaceWormholeFrames(ecs::Store &store);

	// Advances every body and kinematic rider by one tick, then captures
	// bodies and parts whose tick segment entered a mouth, then publishes the
	// ridings. PostSimulation, after the solver, so the segment is where the
	// tick really went.
	//
	// @return Riders alive after the call.
	size_t StepWormholeRiders(ecs::Store &store);

	// Carries the active camera through any mouth its frame's motion or its
	// follow arm enters, so an eye walking or flying through has no pop.
	// PreRender, after the camera is placed.
	//
	// @return Whether the camera is inside a throat after the call.
	bool TraverseWormholeCameras(ecs::Store &store);

	// Moves a free eye by `wanted` read relative to `ride.Written`, through any
	// mouth the move enters, and returns the pose to draw from: the throat
	// projection with the entry chart's rotation while riding, the far side's
	// pose once out. The owner stores the result as its own pose, so its next
	// move is relative to it. The first call, and a move longer than a cut,
	// only records `wanted`. No crossing log: an editor eye holds no authority.
	core::CFrame RideFreeEye(const ecs::Store &store, scene::FreeEyeRide &ride, const core::CFrame &wanted);

	// Where a straight camera arm goes once it enters a mouth.
	//
	// @since v0.26
	struct WormholeArm {
		// How far along the arm it enters the mouth, in metres.
		float EntryDistance = 0.0f;
		// Whether the arm comes out of a mouth this world owns. False when the
		// arm ends inside the throat, or leaves through another world's mouth.
		bool Exits = false;
		// Where it comes out.
		core::Vector3 ExitPosition;
		// Which way it is heading there, unit length.
		core::Vector3 ExitDirection;
		// How much of the arm is left past `ExitPosition`, in metres.
		float ExitLength = 0.0f;
	};

	// Follows a camera arm from `from` to `to` through the first mouth it
	// enters, the way `TraverseWormholeCameras` carries a following eye: the
	// arm's length past the entry is marched through the throat and what is
	// left continues from the far mouth. A camera script casts the near part
	// before `EntryDistance` and the far part from `ExitPosition` along
	// `ExitDirection`, so a wall behind the entry mouth is not in the way and
	// one past the exit mouth is. The arm length that reaches a point
	// `distance` past the exit is `EntryDistance + throat + distance`, where
	// the throat is the arm's whole length less `EntryDistance` and
	// `ExitLength`.
	//
	// @return Empty when the arm enters no mouth, or when there are none.
	std::optional<WormholeArm>
	TraceWormholeArm(const ecs::Store &store, const core::Vector3 &from, const core::Vector3 &to);

	// Installs the three systems above.
	void RegisterWormholeSystems(ecs::Scheduler &scheduler);
}
