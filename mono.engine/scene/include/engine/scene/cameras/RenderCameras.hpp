#pragma once

// A camera whose picture is a texture.
//
// A `RenderCamera` in the world draws what it sees into an image named by its
// `ContentId`. An `ImageLabel`, a `Decal` or a `Material` map that names it
// shows the picture. It draws on its own at `FPS` while `AutoRender` is on, and
// once for each `Render()` call either way. `RenderPass` children run their
// shaders over its picture alone.
//
// This module says what is asked for. `render::RenderCameras` draws it, so on a
// server a `RenderCamera` is data that replicates and costs no rendering.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct WorldLighting;

	// The prefix of every render camera's content name.
	inline constexpr std::string_view RENDER_CAMERA_PREFIX = "render-camera://";

	// When a `RenderCamera` draws and what it draws over.
	struct RenderCamera {
		// Pictures a second while `AutoRender` is on. Zero draws one every frame.
		float FPS = 30.0f;
		// Moves by one for each `Render()` call. A host draws once when it has
		// moved, so several calls in one frame cost one picture.
		uint32_t Requests = 0;
		// Whether the camera draws without being asked.
		bool AutoRender = true;
		// Whether the passes under `Lighting` run before the camera's own.
		bool WorldPasses = true;
		// Leaves a pixel nothing covers empty instead of drawing the sky there.
		bool TransparentBackground = false;
		// Explicit padding, so a snapshot carries no unwritten bytes.
		uint8_t Reserved = 0;
	};

	// The `RenderCamera` class id.
	ecs::ClassId RenderCameraClass();

	// The texture name a render camera's picture is published under, or an
	// invalid name for any other instance. It stays the same for the life of the
	// instance.
	core::Name RenderCameraContentName(const ecs::Store &store, ecs::Entity camera);

	// Whether a texture name is a render camera's, which no content host fetches.
	bool IsRenderCameraContent(std::string_view name);

	// Asks for one picture. False for anything but a `RenderCamera`.
	bool RequestCameraRender(ecs::Store &store, ecs::Entity camera);

	// Puts the passes this camera runs into `lighting`, which holds the world's:
	// the world's first unless `WorldPasses` is off, then its own by `Order`, at
	// most `MAX_RENDER_PASSES` together.
	void ResolveCameraPasses(const ecs::Store &store, ecs::Entity camera, WorldLighting &lighting);
}
