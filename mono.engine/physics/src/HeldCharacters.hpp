#pragma once

// Carries seated characters and puts held ones back on their feet.
//
// `scene::CharacterHold` says a character is carried and `scene::Seat` by what.
// Physics carries it, because the seat's part has moved only once the step is
// over, and finds it a place to stand, because that takes queries.
//
// @tier L8 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/spatial/LayerMask.hpp>

#include <cstddef>
#include <optional>
#include <span>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// How to look for a place to stand.
	//
	// @since v0.27
	struct StandingSearch {
		// The middle of the capsule to start from. Only its heading is kept.
		core::CFrame From;

		// What the way there may pass through but nobody may stand in, such as the
		// car somebody gets out of. Sorted by id.
		std::span<const ecs::Entity> Through;

		// What does not count at all, such as the character's own limbs. Sorted by
		// id.
		std::span<const ecs::Entity> Ignore;

		// The height over `From` to try first, in metres: what it takes to have the
		// feet on the ground when `From` is lower than a standing middle.
		float Lift = 0.0f;

		// Which way it stands, unit length.
		core::Vector3 Up{0.0f, 1.0f, 0.0f};

		// Whether to look beside `From` before above it: all round at one height,
		// out to just clear of `Through`, before the next height up.
		bool Aside = false;
	};

	// The nearest place the capsule of `root` fits upright, within about four
	// metres of `search.From`, or twelve beside a wide vehicle, and with nothing
	// solid between the two, as the capsule's middle. The capsule is the one it
	// has when nothing holds it.
	//
	// @return Nothing when there is no room, or the world was never prepared.
	std::optional<core::CFrame>
	FindStandingFrame(const ecs::Store &store, ecs::Entity root, const StandingSearch &search);

	// Where `root` gets up from lying at `from`: the nearest place it fits, with its
	// feet on the ground under it. `mask` is what it stands on, and `ignore`
	// what does not count, sorted by id. `up` is which way it stands.
	std::optional<core::CFrame> FindGetUpFrame(
		const ecs::Store &store,
		ecs::Entity root,
		const core::CFrame &from,
		const spatial::LayerMask &mask,
		std::span<const ecs::Entity> ignore,
		const core::Vector3 &up
	);

	// Puts every seated character where its seat is, at its speed. After a step.
	//
	// @return How many were placed.
	size_t CarrySeated(ecs::Store &store);

	// Lets go of every character whose seat no longer has it, beside the seat and
	// at its speed, and of one whose ragdoll is gone. One with nowhere to stand
	// stays held and is tried again.
	//
	// @return How many were let go.
	size_t ReleaseHeldCharacters(ecs::Store &store);
}
