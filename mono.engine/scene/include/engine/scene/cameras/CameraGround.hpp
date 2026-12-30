#pragma once

// What a camera's picture shows of the smooth ground.
//
// The ground a far camera sees is made chunk by chunk, so a picture can be drawn before all of
// it is there. A script that wants to move the eye to a far place puts a small `RenderCamera`
// there first and reads `GroundReady` on it: the chunks it brings are shared with every other
// view of the world.
//
// The host that draws writes it after each picture. Never saved or replicated.
//
// @tier L7 · shared

#include <engine/ecs/Entity.hpp>

#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// The smooth ground in the picture a camera drew last. Absent until a host drew one.
	// @since v0.28
	struct CameraGround {
		// Chunks shown, and those on their way.
		int32_t Chunks = 0;
		int32_t Waiting = 0;
		// Whether every chunk is as fine as the camera asks for.
		bool Whole = false;
		// Explicit padding, so a snapshot carries no unwritten bytes.
		uint8_t Reserved[3] = {};

		bool operator==(const CameraGround &) const = default;
	};

	// Notes what a camera's picture showed. Writes nothing when it is what is held already.
	void NoteCameraGround(ecs::Store &store, ecs::Entity camera, const CameraGround &shown);
}
