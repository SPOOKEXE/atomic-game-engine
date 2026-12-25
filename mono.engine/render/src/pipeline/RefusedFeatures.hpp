#pragma once

// What the world and the camera together refuse to be drawn with.

#include <engine/scene/content/RenderFeatures.hpp>

#include <cstdint>

namespace engine::render {

	// The feature bits a view is drawn without: those the camera refuses, and those
	// the world refuses and the camera does not ask for.
	//
	// @param world  The policy of the world the view shows.
	// @param camera The policy of the camera that looks.
	constexpr uint32_t
	RefusedRenderFeatures(scene::RenderFeaturePolicy world, scene::RenderFeaturePolicy camera) {
		return scene::ALL_RENDER_FEATURES &
			   ~scene::ApplyRenderFeaturePolicy(
				   scene::ApplyRenderFeaturePolicy(scene::ALL_RENDER_FEATURES, world), camera
			   );
	}
}
