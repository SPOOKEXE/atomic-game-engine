#pragma once

// The renderer's side of `scene::WaterBody`.
//
// Each frame a host hands over a world's water beside its wetness and editable
// uploads. The `water-surface` node draws it over the lit scene and the
// `water-underwater` node tints what an eye below the surface sees, for every
// view of that world. The waves come from `engine::water::CompileWater`, at the
// moment the picture shows, so a boat drawn between two ticks sits in the wave
// drawn between them.
//
// @tier L12 · client

#include <engine/core/Name.hpp>

#include <cstddef>

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	class Renderer;

	// Copies `owner`'s water to the renderer, under the name its views carry in
	// `View::WorldName`. Owner thread, after the world was
	// presented: `WorldTime::Alpha` says how far the picture is between two ticks.
	//
	// @return The bodies copied.
	size_t SyncWater(Renderer &renderer, ecs::Store &store, core::Name owner);

	// Whether the last `SyncWater` of `owner` changed what its views show, which
	// a host adds to its damage. False for a world without water and for one
	// whose clock stands still.
	[[nodiscard]] bool WaterMoving(const Renderer &renderer, core::Name owner);
	// The same for a host with several panels: whether the picture in target `slot` is older
	// than the water. One world in two panels moves for the first that syncs it, and the second
	// would not be drawn.
	[[nodiscard]] bool WaterMoving(const Renderer &renderer, core::Name owner, size_t slot);
}
