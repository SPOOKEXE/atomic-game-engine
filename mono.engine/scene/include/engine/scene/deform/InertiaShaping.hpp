#pragma once

// The inertia block (`DeformInertia`) turned into motion: how much of a
// deformable's reference frame's movement over one step its simulation is
// carried through rigidly, and so does not feel, whether the step was a
// teleport, and the outward pull a carried turn adds back. Spring chains read
// it here and cloth and strands read it in `deform`, so every simulated thing
// means the same by each property.
//
//     const InertiaMotion motion = ShapeInertia(row, last, now, dt);
//     if (motion.Teleported) ...   // Keep: every point through motion.Delta
//     // each substep, from `from` to `to` of the way through the step, on a
//     // particle's position and previous position alike:
//     p = CarryPoint(motion, p, from, to);
//     previous = previous - CentrifugalAt(motion, p, to) * h * h;
//
// The reference frame is the caller's: a spring chain's root bone, a strand's
// parent, a cloth's body. What is carried over the step is a translation and
// a turn about the frame's origin:
//
//   - past WorldSpeedLimit (studs a second) and WorldRotationLimit (degrees a
//     second) the excess of the frame's motion is carried, so a body that
//     moves faster than that drags its cloth along rather than flinging it;
//   - of what remains, the share 1 - WorldInertia is carried too.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/deform/DeformCollider.hpp>

namespace engine::scene {

	// One step's motion of a reference frame, shaped by an inertia block.
	struct InertiaMotion {
		// The frame's whole motion over the step: now * last^-1, which
		// carries a point fixed to the frame from where it was to where it is.
		core::CFrame Delta;
		// The frame's origin at the step's start and end.
		core::Vector3 From;
		core::Vector3 To;
		// What is carried over the whole step: a translation, and a turn of
		// CarriedAngle radians about Axis through the frame's origin.
		core::Vector3 CarriedTranslation;
		core::Vector3 Axis{0.0f, 1.0f, 0.0f};
		float CarriedAngle = 0.0f;
		// The carried turn in radians a second, and the share of its outward
		// pull added back (CentrifugalScale).
		float CarriedSpin = 0.0f;
		float CentrifugalScale = 0.0f;
		// The frame moved further than TeleportDistance or turned further than
		// TeleportRotation. The caller applies TeleportMode: Keep moves
		// everything by Delta and Reset starts again, either way instead of the
		// carry above; None carries as for any move.
		bool Teleported = false;
	};

	// The motion of a frame from `last` to `now` over `dt` seconds, shaped by
	// `inertia`.
	InertiaMotion
	ShapeInertia(const DeformInertia &inertia, const core::CFrame &last, const core::CFrame &now, float dt);

	// Whether `motion` carries or pulls anything at all.
	bool Carries(const InertiaMotion &motion);

	// `point` carried through the part of the step from `from` to `to` (0 to
	// 1 of the way through it). Carrying over every substep in turn carries
	// over the whole step.
	core::Vector3 CarryPoint(const InertiaMotion &motion, const core::Vector3 &point, float from, float to);

	// The outward acceleration the carried turn gives a particle at `point`,
	// `at` of the way through the step: CentrifugalScale * spin^2 times its
	// offset from the axis.
	core::Vector3 CentrifugalAt(const InertiaMotion &motion, const core::Vector3 &point, float at);

	// Moves `previous` toward `position` so the particle moves no faster than
	// `limit` studs a second over a substep of `h` seconds; 0 is no limit.
	void LimitParticleSpeed(const core::Vector3 &position, core::Vector3 &previous, float limit, float h);
}
