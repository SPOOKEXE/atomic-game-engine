#pragma once

// How fast the own time of one body runs.
//
// `TimeField` says how fast time runs at a place. This is what a body made of it for the tick
// under way: one rate for the whole body, and one for all that is welded to it, taken at its
// centre. Gravity, loads, the solver, the sweep, sleep and the character controller read it here
// and never ask the field themselves, or two of them would work with two rates.
//
// **`Motion` stays the speed seen in the world.** A body at rate r moves at r times its own
// speed, so its motion is multiplied by the new rate over the old one when its rate changes.
// Seen from the world it weighs 1/r of what it weighs: a push of the world changes `Motion` by
// r over the mass, and gravity, which pulls for r of each second, by r twice.
//
// **At zero a body is held**: its motion is zero, it stands like something anchored, and the
// speed it will go on with waits in the row. What strikes it changes that speed.
//
// Only an awake body whose rate is not one has a row. `physics::SyncBodyRates` writes them, once
// a tick before gravity, and nobody else does. A world where time is even has none.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Components.hpp>

#include <array>
#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// The fastest a blow makes a held body go on, and the fastest a body leaves slow time when
	// it came into it slower: metres per second, and radians per second.
	inline constexpr float MAXIMUM_KEPT_SPEED = 200.0f;

	struct BodyRate {
		// The body's own speed while it is held, and zero otherwise: what it goes on with.
		//@{
		core::Vector3 HeldLinear;
		core::Vector3 HeldAngular;
		//@}
		// Own seconds in one second of the world, 0 to `MAXIMUM_TIME_RATE`. Zero is held, and
		// nothing between zero and `STILL_TIME_RATE` occurs.
		float Rate = 1.0f;
		// Whether it keeps its momentum when its time speeds up again. A volume it was in last
		// tick may say no, and by then it may be outside that volume.
		bool KeepsPush = true;
		// Explicit padding.
		std::array<uint8_t, 3> Reserved{};

		bool Held() const {
			return Rate == 0.0f;
		}
	};

	// The rate of a body this tick. One for a body without a row.
	float BodyRateOf(const ecs::Store &store, ecs::Entity body);

	// Whether any body of the world has a row. Cheap enough to ask before a walk.
	bool AnyBodyRate(const ecs::Store &store);

	// What a body's row and motion become when its rate changes, without a store: for a walk
	// that has both in its hands. `rate` is used as it is.
	void TurnRate(Motion &motion, BodyRate &row, float rate, bool keepsPush);

	// Gives a body that has a `Motion` another rate and turns its motion with it. Makes the
	// row, and takes it away again at one.
	//
	// @param keepsPush Whether what it was pushed by here leaves with it at full.
	void SetBodyRate(ecs::Store &store, ecs::Entity body, float rate, bool keepsPush = true);

	// A body's speed in its own seconds: what it would move at in even time. For a held one
	// what it goes on with.
	Motion OwnMotionOf(const ecs::Store &store, ecs::Entity body);

	// Adds to the speed a held body goes on with, up to `MAXIMUM_KEPT_SPEED`. False for one that
	// is not held, which takes a blow in its `Motion`.
	bool
	PushHeld(ecs::Store &store, ecs::Entity body, const core::Vector3 &linear, const core::Vector3 &angular);

	// The component. Called by the scene's own registration.
	void RegisterBodyRateComponent();
}
