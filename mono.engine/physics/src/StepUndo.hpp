#pragma once

// What a step that runs out of work puts back.
//
// A scheduled step moves bodies before it knows what the contacts will cost, so
// it notes where they stand as it begins. Out of work, the step is undone, the
// rest of the tick's physics is left out, and the world tries again later with
// fewer bodies a region. Nobody ever sees a half-solved step.
//
// Everything here follows from the world and the tick, so a replay leaves out
// the same ticks.
//
// @tier L8 · shared

#include "BodyTargets.hpp"

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/scene/Components.hpp>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace engine::physics {
	struct PhysicsScope;

	// What `FailPhysicsWork` throws.
	struct PhysicsWorkExhausted : std::runtime_error {
		using std::runtime_error::runtime_error;
	};

	// The longest a world waits before it tries again, in ticks.
	inline constexpr uint64_t MAXIMUM_RETRY_TICKS = 32;

	// A body as its step found it.
	struct BodyStart {
		ecs::Entity Body;
		scene::Motion Motion;
		core::CFrame Frame;
	};

	// One step's start, kept in `RigidSolverState`.
	struct StepStart {
		std::vector<BodyStart> Bodies;
		// The first this many moved already; the rest were woken by the step.
		size_t Awake = 0;
		std::vector<BodyTarget> Targets;
		// Whether the step has begun and not been published.
		bool Open = false;
	};

	// Notes where a root's moving bodies stand. Outside a scheduled tick nothing
	// can run out, so nothing is noted.
	void OpenStep(ecs::Store &store, const PhysicsScope &scope);

	// Adds the bodies the step has woken, before they are moved.
	void NoteWoken(ecs::Store &store, const PhysicsScope &scope);

	// Says the step is published and stands.
	void CloseStep(const PhysicsScope &scope);

	// Puts an open step's bodies back and forgets what it found out. Does nothing
	// when no step is open.
	//
	// @return Whether a step was open.
	bool UndoStep(ecs::Store &store, const PhysicsScope &scope);

	// Ends the tick's physics after `FailPhysicsWork`: undoes the open steps of
	// every root, clears the latch and says when to try again.
	void LeaveTick(ecs::Store &store, const char *failure);

	// Whether physics sits this tick out after `LeaveTick`.
	bool PhysicsHeld(const ecs::Store &store);

	// Leaves every body out of this tick's weight, for a tick that is held.
	void ParkEveryBody(ecs::Store &store);

	// Ends the wait once a tick's steps were all solved.
	void TickSolved(ecs::Store &store);
}
