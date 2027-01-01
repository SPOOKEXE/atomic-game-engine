#pragma once

// A way down of its own, for one part, model or character.
//
// A `GravityController` pulls the thing it is under, and everything welded to it, its own
// way instead of the world's. A character under one stands with its feet that way: it walks
// on walls and ceilings, and turns over smoothly when the way changes.
//
// Which bodies it reaches is worked out once a tick and kept on them as `OwnGravity`.
// Nobody else writes one. What the pull is, is `WeightOf` in `Gravity.hpp`.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// The strongest pull a controller gives, in metres per second squared.
	inline constexpr float MAXIMUM_CONTROLLED_GRAVITY = 1'000.0f;

	// Pulls the body it is under its own way, instead of the way of the world.
	struct GravityController {
		// A part to fall towards, wherever it goes. Before `Direction` when it names one.
		ecs::Entity Target;
		// The way down in the world. Of any length: only its way counts. Zero is the world's
		// own way down.
		core::Vector3 Direction;
		// Metres per second squared. Zero floats, and still says which way up is.
		float Strength = 9.81f;
		bool Enabled = true;
		// Explicit padding.
		std::array<uint8_t, 7> Reserved{};
	};

	// On each body that a controller reaches. Derived, and made anew on every machine.
	struct OwnGravity {
		// Null for one tick after the controller let go.
		ecs::Entity Controller;
		// What last pulled the body while it was awake, so that one asleep is woken when
		// that changes.
		core::Vector3 Pull;
		// Explicit padding.
		float Reserved = 0.0f;
	};

	// Finds what each controller reaches. The nearest one above a part has it. Costs nothing
	// in a world without one.
	//
	// Runs once a tick as `scene.gravity-controllers`. A client calls it before it predicts.
	void SyncGravityControllers(ecs::Store &store);

	// The components and the class. Called by the scene's own registration.
	//@{
	void RegisterGravityControllerComponents();
	void RegisterGravityControllerClass();
	//@}
}
