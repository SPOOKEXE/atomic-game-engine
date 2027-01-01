#pragma once

// Same-world wormhole traversal: throat riders, doorway frames and cameras.
//
// How it fits together is in `docs/engine/WORMHOLES.md`. Everything moving goes through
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
// A camera arm through a stand-in asks its host to cast the far piece in the
// far world (`AskWormholeArm`, `ServeWormholeFarCasts`).
//
// Streamed worlds: a rider that would come out where the cells around the far
// mouth are not loaded waits in the throat until they are.
//
// Observers: the authority publishes each body rider as `scene::WormholeRiding`;
// a replica adopts one for a body it predicts (simulates, owns through
// `NetworkOwner`, or drives as its local character) and has no rider for.
// A replica that simulates nothing predicts its own character through a
// throat with `StepPredictedThroat` and `CapturePredictedThroat`, the same
// rules without a store write, reconciled from the riding
// (`AdoptPredictedThroat`).
//
// @tier L8 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/portals/WormholeRider.hpp>

#include <cstddef>
#include <functional>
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
	// PreRender, after the camera is placed. An eye that comes out of a
	// cross-world mouth is in the far world, which `scene::EyeWorld` names until
	// it is back. A free eye away there meets only the mouth it left by.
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
		// Whether the arm comes out of the far mouth. False when it ends
		// inside the throat.
		bool Exits = false;
		// Where it comes out. For a cross-world pair this is the stand-in's
		// place, which is the far mouth's in the far world's coordinates.
		core::Vector3 ExitPosition;
		// Which way it is heading there, unit length.
		core::Vector3 ExitDirection;
		// How much of the arm is left past `ExitPosition`, in metres.
		float ExitLength = 0.0f;
		// The world the far piece is in when it leaves through a stand-in;
		// invalid when the far mouth is in this world.
		core::Name ExitWorld;
		// For a far piece in `ExitWorld`: how far along it the far world's
		// first solid surface is, from the host's last answer
		// (`AskWormholeArm`). Empty when it is clear, or not answered yet.
		std::optional<float> FarDistance;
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
	// `ExitLength`. An arm leaving through a stand-in names `ExitWorld`; its
	// far part is in that world, so this world cannot cast it.
	//
	// @return Empty when the arm enters no mouth, or when there are none.
	std::optional<WormholeArm>
	TraceWormholeArm(const ecs::Store &store, const core::Vector3 &from, const core::Vector3 &to);

	// `TraceWormholeArm`, and for an arm leaving through a stand-in, asks for
	// its far piece to be cast in the far world (`scene::WormholeFarCasts`,
	// one ask per stand-in, the latest kept) and fills `FarDistance` from the
	// last answer for that stand-in. The answer is a frame old, so it is
	// carried to this frame's piece as the plane of the surface it found:
	// a wall the arm sweeps across keeps its distance right as the arm turns.
	// What `workspace:GetWormholeArm` calls.
	std::optional<WormholeArm>
	AskWormholeArm(ecs::Store &store, const core::Vector3 &from, const core::Vector3 &to);

	// Answers and clears `store`'s asked far casts, for a host that holds the
	// far worlds, between frames and outside every tick. `cast` fills a
	// cast's answer in its far world (`RaycastWormholeFarCast`) and returns
	// false when that world is not here; such a cast gets no answer.
	//
	// @return How many casts were answered.
	size_t
	ServeWormholeFarCasts(ecs::Store &store, const std::function<bool(scene::WormholeFarCast &cast)> &cast);

	// Casts `cast`'s piece in `far`, the world it names, and fills its
	// answer: the first collider that is not a trigger (`CanCollide` false)
	// and not tagged `IgnorePoppercam`, which is what the default camera
	// looks through in its own world.
	void RaycastWormholeFarCast(const ecs::Store &far, scene::WormholeFarCast &cast);

	// One predicted step of a riding character, by the rule `wormhole.ride`
	// steps a character rider on the authority: `move` (world, read in the
	// entry chart) steers it at its length times `walkSpeed`, and no move
	// stands it still. A rider that would leave through a stand-in is held
	// inside the throat, as the authority holds it for the handoff, so a
	// prediction never crosses worlds. On leaving through a mouth of this
	// world, `frame` is placed through it, turned by the trip, and `linear` is
	// the mapped velocity. While riding, `frame` is the throat projection with
	// its rotation kept and `linear` the projection's velocity.
	// Nothing in the store is written.
	//
	// @return The crossing's map when it left this step, composed onto a
	//         body's `scene::PortalTransit::Frame` as the authority composes
	//         it (`map * frame`); empty otherwise.
	std::optional<core::CFrame> StepPredictedThroat(
		const ecs::Store &store,
		scene::PredictedThroat &throat,
		core::CFrame &frame,
		core::Vector3 &linear,
		const core::Vector3 &move,
		float walkSpeed,
		double seconds
	);

	// After the caller's own step moved a predicted character from `before` to
	// `frame` over `seconds` at `linear`: a step whose segment entered a mouth
	// makes it a rider there, carried for the rest of `seconds`, as the
	// authority captures a character. Nothing enters through a stand-in.
	// Does nothing while already riding.
	//
	// @return The crossing's map when the rest of the step already took it out
	//         of the far mouth (a thin throat); empty otherwise.
	std::optional<core::CFrame> CapturePredictedThroat(
		const ecs::Store &store,
		scene::PredictedThroat &throat,
		const core::CFrame &before,
		core::CFrame &frame,
		core::Vector3 &linear,
		double seconds
	);

	// Takes the authority's published riding of a predicted character as its
	// throat state, so a replay from the authority's pose continues through
	// the throat from where the authority is. `placed` is that pose.
	//
	// @return False, with `throat` not riding, when the pair is not in this world.
	bool AdoptPredictedThroat(
		const ecs::Store &store,
		scene::PredictedThroat &throat,
		const scene::WormholeRiding &riding,
		const core::CFrame &placed
	);

	// How far a predicted character at `fromPosition` is from a replay of it
	// at `toPosition`, as a vector at `toPosition`. Two poses in one throat on
	// either side of its centre project through different mouths, so they are
	// compared in one side's chart and the difference is turned into the
	// other's; a replay that lands a hair across the centre is then a hair, not
	// the distance between the mouths. Any other two poses are their difference.
	core::Vector3 PredictedThroatDifference(
		const ecs::Store &store,
		const scene::PredictedThroat &from,
		const core::Vector3 &fromPosition,
		const scene::PredictedThroat &to,
		const core::Vector3 &toPosition
	);

	// Installs `wormhole.frames` (`PlaceWormholeFrames`), `wormhole.ride`
	// (`StepWormholeRiders`) and `wormhole.camera` (`TraverseWormholeCameras`).
	void RegisterWormholeSystems(ecs::Scheduler &scheduler);

	// Installs `wormhole.camera` (`TraverseWormholeCameras`) alone, unless the
	// scheduler already has it. A replica that simulates nothing still moves its
	// own camera, so it installs this one; `RegisterWormholeSystems` uses it too.
	void RegisterWormholeCameraSystem(ecs::Scheduler &scheduler);
}
