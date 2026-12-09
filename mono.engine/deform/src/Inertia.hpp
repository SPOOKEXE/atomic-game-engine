#pragma once

// The inertia block (`scene::DeformInertia`) applied to a particle system:
// how much of its reference frame's motion the simulation feels.
//
// Once a step, with the frame's move since the last step:
//   - a teleport (further than TeleportDistance or turned more than
//     TeleportRotation) carries every particle along (Keep) or asks the caller
//     to start again (Reset);
//   - the part of the move past WorldSpeedLimit or WorldRotationLimit, then
//     1 - WorldInertia of what is left, is carried rigidly: positions and
//     previous positions both, so the cloth does not feel it;
//   - while rotation is carried, CentrifugalScale of the outward pull of the
//     turning frame is added per particle;
//   - 1 - LocalInertia of each animated place's own motion (a limb swinging
//     under the root) is carried by its particle.
//
// @tier L9 · shared

#include <engine/deform/ParticleSystem.hpp>
#include <engine/scene/deform/DeformCollider.hpp>

#include <optional>
#include <span>

namespace engine::deform::detail {

	enum class InertiaOutcome : uint8_t {
		// The move is felt (perhaps in part).
		Felt,
		// A teleport carried the particles along.
		Kept,
		// A teleport: the caller puts the particles back at rest.
		Reset,
	};

	// Applies the frame's move from `last` to `now` over `dt`, after the
	// step's anchors are set (their start points are carried too). `last` is
	// updated; `lastPlaces` (animated places at the last step, may be empty)
	// are carried with a Keep teleport. Sets `settings.MaxSpeed`. With `only`,
	// just those particles are carried (one region of several, each with its
	// own frame), and the others' accelerations are left as they are.
	InertiaOutcome ApplyInertia(
		ParticleSystem &system,
		const scene::DeformInertia &inertia,
		std::optional<CFrame> &last,
		const CFrame &now,
		float dt,
		std::span<Vector3> lastPlaces,
		Settings &settings,
		std::span<const uint32_t> only = {}
	);

	// Carries `1 - localInertia` of each particle's animated place's motion
	// relative to the frame (from `lastFrame` to `now`) by the particle.
	// `particles[k]` has places `lastPlaces[k]` and `places[k]`.
	void ApplyLocalInertia(
		ParticleSystem &system,
		float localInertia,
		const CFrame &lastFrame,
		const CFrame &now,
		std::span<const uint32_t> particles,
		std::span<const Vector3> lastPlaces,
		std::span<const Vector3> places
	);
}
