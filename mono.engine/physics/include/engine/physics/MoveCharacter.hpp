#pragma once

// The one movement primitive a character has: an upright capsule swept through
// the world's colliders. Upright is along `CharacterMoveParams::Up`.
//
// **Mechanism, never policy.** `MoveCharacter` is handed a velocity and a time
// and answers where the capsule ends up: it slides along what it meets, steps
// up a ledge no taller than `StepHeight`, stays on walkable ground within
// `GroundSnapDistance` and reports what it touched. Ground steeper than
// `MaxSlopeAngle` is a wall going up and a slide coming down. Between steep faces
// that leave no steep way down, as in a ditch, the capsule stands, so it can walk
// along and jump instead of falling for good. How fast a character wants to go,
// whether it jumps and which state it is in are the bound Luau controller's
// (`CharacterController.Motor` and `States`), which call this through `ctx:Move`.
//
// **Pure.** It reads the store and writes nothing, so the authority, a client
// predicting its own character against its replica's colliders and a test all
// get the same answer for the same rows. The two writes a move implies, pushing
// a dynamic body it walked into and committing the result, belong to the
// authority's commit (`PushCharacterContacts`).
//
// @tier L8 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct Collider;
}

namespace engine::physics {

	// How many collision planes one move resolves before it stops. Three is a
	// corner between two walls and a floor. A slide down ground made of small
	// triangles meets a few more.
	inline constexpr size_t MAXIMUM_CHARACTER_SLIDES = 5;

	// How many hits one move reports. Further hits are still resolved, only not
	// listed.
	inline constexpr size_t MAXIMUM_CHARACTER_HITS = 8;

	// The skin a move keeps between the capsule and what it stops against, as
	// a fraction of the capsule's radius.
	inline constexpr float CHARACTER_SKIN_FRACTION = 0.1f;

	// What a move is allowed to do, from the humanoid's tuning.
	struct CharacterMoveParams {
		// The tallest ledge the capsule climbs without jumping, in metres.
		float StepHeight = 1.0f;

		// The steepest walkable surface, in degrees from level. Anything steeper
		// is a wall going up and a slide coming down.
		float MaxSlopeAngle = 53.13f;

		// How far below the feet walkable ground is still stood on, in metres.
		// Not applied while the capsule rises, so a jump leaves the ground.
		float GroundSnapDistance = 0.5f;

		// How far above the ground the capsule is held, in metres
		// (`scene::HoverOf`). The gap is as solid to the move as the capsule: the
		// body walks, climbs and lands as one standing on its feet there. Less
		// than zero lets the capsule's lower end sink in.
		float Hover = 0.0f;

		// The `Hover` the last step stood at. One that stood higher is let down
		// onto the same ground.
		float StoodHover = 0.0f;

		// The support the capsule stood on at the start of the move, or null
		// while airborne. Its velocity at the contact (linear plus angular about
		// its centre) carries the capsule, so a moving platform is ridden, and
		// a capsule with one snaps down onto ground within `GroundSnapDistance`.
		ecs::Entity GroundEntity;

		// Whether the support's carry is added. A step that moves twice rides
		// the support on its first move only.
		bool CarrySupport = true;

		// Which way the capsule stands, unit length. Every height, slope and step
		// of the move is measured along it, so a wall is a floor to a capsule
		// whose up points out of it.
		core::Vector3 Up{0.0f, 1.0f, 0.0f};
	};

	// One surface a move ran into.
	struct CharacterHit {
		// What was hit.
		ecs::Entity Entity;

		// The surface normal, pointing back at the capsule.
		core::Vector3 Normal;

		// Whether `Entity` carries an enabled `Climbable` affordance.
		bool Climbable = false;
	};

	// Where a move ended and what it found there.
	struct CharacterMoveResult {
		// The capsule's new pose. Rotation is the start's, turned by the
		// support's yaw when it rides one.
		core::CFrame Frame;

		// The requested velocity with every part that drove into a surface taken
		// out, and with the fall removed on landing. Relative to the support.
		core::Vector3 Velocity;

		// The support's velocity at the contact that carried the capsule.
		core::Vector3 SupportVelocity;

		// The ground under the feet at the end of the move. In the air it is the
		// steep face the capsule slides down, or the move's `Up` when it touches none.
		core::Vector3 GroundNormal{0.0f, 1.0f, 0.0f};

		// The ground's entity, or null when airborne.
		ecs::Entity GroundEntity;

		// The blocking surfaces met, earliest first, at most
		// `MAXIMUM_CHARACTER_HITS`.
		std::array<CharacterHit, MAXIMUM_CHARACTER_HITS> Hits{};

		// How many of `Hits` are filled.
		size_t HitCount = 0;

		// How many slide iterations the move used.
		uint32_t Slides = 0;

		// Whether walkable ground is under the feet, or steep faces that hold the
		// capsule between them.
		bool Grounded = false;

		// Whether the move climbed a ledge.
		bool Stepped = false;

		// False when the world had no collision index or a candidate gather
		// overflowed, so the answer may have missed a surface.
		bool Complete = true;
	};

	// Sweeps an upright capsule by `velocity * seconds` plus the support's
	// carry, sliding, stepping and snapping as the header describes.
	//
	// `body` is the capsule's own entity and is never its own obstacle; other
	// colliders are filtered by `collider`'s layer and mask, and triggers are
	// passed through. A collider that is not a capsule is moved as the upright
	// capsule round it: radius the larger of `Extent.X` and `Extent.Z`, reaching
	// `Extent.Y` above and below the centre.
	//
	// @param store    The world, read only.
	// @param body     The moving body.
	// @param collider Its collider.
	// @param frame    Its pose at the start of the move.
	// @param velocity The requested velocity, in metres per second.
	// @param seconds  How long it moves for. Zero still probes the ground.
	// @param params   Step, slope, snap and support.
	// @return The resolved pose, velocity, ground facts and hits.
	CharacterMoveResult MoveCharacter(
		const ecs::Store &store,
		ecs::Entity body,
		const scene::Collider &collider,
		const core::CFrame &frame,
		const core::Vector3 &velocity,
		float seconds,
		const CharacterMoveParams &params
	);

	// The largest speed change one character push gives a dynamic body, in
	// metres per second. Bounded so a crowd walking into a crate cannot launch
	// it.
	inline constexpr float MAXIMUM_CHARACTER_PUSH_SPEED = 4.0f;

	// The authority's half of a move: gives each dynamic body the move hit a
	// speed change along the part of `push` that drove into it, capped at
	// `MAXIMUM_CHARACTER_PUSH_SPEED` and shared by mass against a fixed
	// character weight. Each body is pushed once, in hit order.
	//
	// @param store  The world.
	// @param result What `MoveCharacter` reported.
	// @param push   The velocity the character drove with before it was
	//               resolved.
	// @return How many bodies were pushed.
	size_t
	PushCharacterContacts(ecs::Store &store, const CharacterMoveResult &result, const core::Vector3 &push);
}
