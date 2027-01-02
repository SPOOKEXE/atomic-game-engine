#pragma once

// The frame a game names for a player who turns ray tracing off.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/StoreFwd.hpp>

namespace engine::scene {
	// `Lighting.RenderingFallback`: what draws this world without rays, by name, when the player
	// turned them off or the device cannot trace. An empty name leaves it to the engine.
	//
	// It is not checked here, for a frame is a document of the universe and not of a world:
	// `render::DrawnWorldFrame` passes over one that traces rays itself.
	//
	// @since v0.29
	struct RenderingFallbackSettings {
		core::Name Profile;
	};

	// `Lighting.RenderingFallback`, or an empty name when the game names none.
	//
	// @param store The world.
	core::Name RenderingFallbackOf(const ecs::Store &store);

	// Registered with the scene's own components and classes.
	//@{
	void RegisterRenderingFallbackComponent();
	void RegisterRenderingFallbackProperty(ecs::ClassId lighting);
	//@}
}
