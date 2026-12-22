#pragma once

// Pushing whole bodies from a force field, such as water or wind.
//
// A field works out one force and one torque for everything that moves as one,
// so it asks what a part belongs to (`MovingBodyOf`), adds up its own forces, and
// gives the change of motion back (`PushBody`). Call both between ticks'
// `physics.simulation` runs, where `scene.gravity` adds weight.
//
// **A push does not wake anything.** A field pushes every tick, and waking resets
// the clock a still body falls asleep by. `BodyMotion.hpp` has the impulses that
// wake.
//
// @tier L8 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <optional>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {
	// Everything welded to a part, as one body, at the start of a tick.
	struct MovingBody {
		// The part the others follow; the part itself when nothing is welded to it.
		ecs::Entity Root;
		// Kilograms.
		float Mass = 0.0f;
		// The centre of mass, in world metres.
		core::Vector3 Centre;
		// The inverse inertia tensor about `Centre` in world axes: xx, yy, zz, xy,
		// xz, yz. Zero for a body that cannot turn.
		float InverseInertia[6] = {};
		// The velocity of `Centre` and the spin, gravity of this tick included
		// when its system has run.
		//@{
		core::Vector3 Linear{};
		core::Vector3 Angular{};
		//@}

		// The spin an angular impulse about `Centre` adds.
		[[nodiscard]] core::Vector3 SpinFrom(const core::Vector3 &impulse) const;
	};

	// The body `part` moves with. Nothing for one that is asleep, static, held by
	// something that cannot move, a character's root or parked this tick.
	//
	// Welds count from the first step after they are made, as the last step found
	// them.
	[[nodiscard]] std::optional<MovingBody> MovingBodyOf(const ecs::Store &store, ecs::Entity part);

	// Adds a velocity of the centre of mass and a spin to every part of `body`.
	// Refuses values that are not finite.
	bool PushBody(
		ecs::Store &store, const MovingBody &body, const core::Vector3 &linear, const core::Vector3 &angular
	);
}
