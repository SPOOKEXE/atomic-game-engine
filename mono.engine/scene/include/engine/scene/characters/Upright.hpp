#pragma once

// Standing upright where up is not +Y: on the side of a round body, and on the wall or
// the ceiling that a `GravityController` makes the ground.
//
// **A body's own tilt is the memory of its up.** Nothing else is kept, so the authority
// and a client that predicts turn the same body the same way from the same pose.
//
// @tier L4 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>

namespace engine::scene {

	// A tilt this small, in radians, is left as it is: a body that stands still keeps the
	// very bytes of its turn while the pull under it differs by a rounding.
	inline constexpr float LEAST_TILT = 1.0e-4f;

	// The shortest turn that takes +Y to `up`, at the origin: the identity for +Y itself.
	// Straight down is half a turn about Z, so -Z stays ahead.
	//
	// @param up A unit direction.
	core::CFrame UprightOf(const core::Vector3 &up);

	// `value` as a body with this up says it, where +Y is up.
	inline core::Vector3 IntoUpright(const core::CFrame &upright, const core::Vector3 &value) {
		return upright.VectorToObjectSpace(value);
	}

	// The angle between the up of `frame` and `up`, in radians.
	float TiltFrom(const core::CFrame &frame, const core::Vector3 &up);

	// `frame` turned about its own place until its up is `up`, by the shortest way, so
	// its heading is carried along and never spun. A body on its head is rolled about
	// where it looks.
	//
	// @param frame   The body.
	// @param up      The up it wants, unit length.
	// @param maximum The most it turns, in radians.
	core::CFrame Uprighted(const core::CFrame &frame, const core::Vector3 &up, float maximum);

	// How far a character whose up is `angle` away turns in `seconds`: fast when it is far
	// off, and all of it once it is near, so that a walk round a ball never lags.
	//
	// @param angle   What `TiltFrom` gave, in radians.
	// @param seconds The step.
	// @return Radians, to hand to `Uprighted`.
	float UprightingStep(float angle, float seconds);

	// `frame` with its up at `up` at once and its heading kept as near as it can be.
	core::CFrame StoodUpright(const core::CFrame &frame, const core::Vector3 &up);
}
