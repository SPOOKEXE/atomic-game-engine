#pragma once

// The half of a character controller that needs a query.
//
// **`scene` may not link this module** - `scene/AGENTS.md` refuses the edge in
// that direction - so `scene::Humanoid::Grounded` is a flag `scene::
// StepCharacters` reads and never computes. Somebody with a broad phase has to
// write it, and until now that somebody was a static function in
// `mono.client/src/Scene.cpp`: a server hosting the same world had no grounding
// at all, so a character on a dedicated server could never jump.
//
// This is the same split `replication::DistancePriority` already makes - the
// arithmetic in the shared module, the query in whatever can run one - put in
// the one module that can see both `scene` and a grid. One implementation, and
// a client, a server and the studio all install it with one call.
//
// @tier L8 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <optional>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::scene {
	struct Collider;
	struct Humanoid;
	struct IntentCommand;
	struct Motion;
}

namespace engine::physics {

	// Writes `scene::Humanoid::Grounded` for every enabled humanoid.
	//
	// A downward ray from just inside the feet to just below them. **Starting
	// inside rather than at the surface**, because a ray that begins exactly on
	// a face is a coin flip about whether it hits it - and the coin lands
	// differently on two machines, which is a desync arriving through a
	// character controller.
	//
	// The humanoid's own body is rejected by comparing against the nearest hit
	// rather than by excluding it from the query, because `Raycast` filters by
	// layer and not by entity. That is right for the case that matters - a
	// humanoid standing on itself - and a character rig's limbs are on no layer
	// at all, so they are never candidates.
	//
	// @param store The world.
	// @return How many humanoids were tested.
	size_t GroundCharacters(ecs::Store &store);

	// Gives a body back to the simulation when its humanoid wants to move.
	//
	// **The half of a character controller that a sleeping body breaks.**
	// `physics::Publish` takes `scene::Motion` off a body the solver has put to
	// rest - the archetype move is what sleeping *is* here - and until now the
	// only thing that ever gave it back was a contact with an awake neighbour.
	// A character standing still therefore settled, lost its velocity column,
	// and could never be walked again: `scene::StepCharacters` had a perfectly
	// good move direction and nowhere to write it.
	//
	// Only characters with something to do are woken, because a still character
	// is exactly the body sleeping exists for.
	//
	// @param store The world.
	// @return How many were asleep and are not any more.
	size_t WakeMovingCharacters(ecs::Store &store);

	// Installs waking, grounding, stepping, portal crossing and posing, in that
	// order across phases.
	//
	// **Five passes and one call, because none of them is useful alone.** A
	// host that installed the step without the wake would have characters that
	// walk until they stand still and then never again; without the ground
	// query, ones that walk and cannot jump; without the pose, ones whose limbs
	// stayed where they spawned; without the crossing, ones that walk into a
	// portal and stop against it. The grouping is what stops a host getting four
	// of five right.
	//
	// **What is deliberately not here is the input.** A client's control script
	// writes the local player's intent and a host with a keyboard installs the
	// system that applies it; a dedicated server has no keyboard.
	//
	// @param scheduler The world's scheduler.
	void RegisterCharacterSystems(ecs::Scheduler &scheduler);

	// Removes the part of a character's commanded velocity that points into
	// something solid. Pushing into a part with an enabled Climbable affordance
	// turns that push into upward speed and marks the body with
	// `scene::ClimbingAffordance` while it climbs.
	//
	// **Composed into `character.control` after `scene::StepCharacters`**, which
	// is where it has to be: that pass writes the walk as an intent rather than
	// a force, so a wall has to be taken out of the intent before the integrator
	// acts on it. The solver alone cannot, because its answer is position
	// correction capped at 3 m/s and a default `WalkSpeed` is 16.
	//
	// Exposed for the suites rather than for a caller to sequence - the
	// registration above already puts it in the right place.
	//
	// @param store The world.
	// @return How many characters had a direction removed.
	size_t ClipCharacterVelocity(ecs::Store &store);

	// One tick of one character's own motion, for a pose that is not a row's:
	// gravity, the ground test, `scene::DriveHumanoid`'s walk, jump and turn,
	// the ground, kerb and wall clipping `ClipCharacterVelocity` applies, and
	// the integration. The same pieces in the same order as the authority's
	// `scene.gravity`, `character.control` and `IntegrateMotion` give a
	// simulated body, so a client predicting its own character falls, lands,
	// jumps and stops at walls the way the authority will.
	//
	// What it cannot reproduce is the contact solver; a body is put on the
	// ground by the snap instead, a tick later than the solver would.
	//
	// @param store    The world whose static index and `scene::Gravity` are asked.
	// @param body     The body, never its own obstacle.
	// @param collider The body's collider.
	// @param humanoid The humanoid driving it; `Grounded` and `MoveDirection` are written.
	// @param command  The intent this tick acts on, as `scene::CommandOf` gives the authority.
	// @param facing   What `scene::FacingOf` answered for this body.
	// @param delta    The tick's length, in seconds.
	// @param frame    The body's pose, advanced.
	// @param motion   The body's velocity, advanced.
	void StepCharacterAlone(
		ecs::Store &store,
		ecs::Entity body,
		const scene::Collider &collider,
		scene::Humanoid &humanoid,
		const scene::IntentCommand &command,
		const std::optional<core::Vector3> &facing,
		float delta,
		core::CFrame &frame,
		scene::Motion &motion
	);
}
