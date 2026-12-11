#pragma once

// How big a world is, as the person looking at it means it.
//
// @tier L7 · shared

#include <cstddef>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// How many instances a world holds as its scene, the number a person is
	// shown for "how big is this world".
	//
	// **Every instance outside a `TransientComponent` subtree.** What a viewer
	// made for itself, Studio's plugin tree under `PluginGuiService` and the
	// viewport cameras, follows the viewer between worlds and is never saved,
	// so counting it would move a scene's number when a different scene is
	// opened. Each surface that shows a per-world count asks this, so the
	// Studio Worlds panel and `world_list` say the same number.
	//
	// The total is a column count; only the transient subtrees are walked.
	//
	// @param store The world, on its owning thread.
	// @return The count.
	// @since v0.26
	size_t CountSceneInstances(ecs::Store &store);
}
