#pragma once

// The renderer's side of `scene::SurfaceWetness`.
//
// Each frame a host copies a world's wetness rows, queued strokes and drop
// lists to the renderer, and the renderer's last readings back to the world,
// beside its editable image and mesh uploads. The state images themselves are
// GPU-written and never streamed, so they are counted on their own budget
// line rather than in the texture table's.
//
// @tier L12 · client

#include <engine/core/Name.hpp>

#include <cstddef>
#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	class Renderer;

	// What every `SurfaceWetness` state image may hold together. A state past it
	// is refused and its part draws dry.
	inline constexpr uint64_t WETNESS_BUDGET_BYTES = uint64_t(64) * 1024u * 1024u;

	// The wetness budget line.
	struct SurfaceWetnessUsage {
		// Bytes of state images and drop buffers held now.
		uint64_t Bytes = 0;
		// State images held now.
		uint32_t States = 0;
		// States refused for want of room since the renderer started.
		uint32_t Refused = 0;
	};

	// Copies `owner`'s enabled `SurfaceWetness` rows, their new strokes and
	// changed drop lists to the renderer, publishes each instance's newest
	// reading to its `SurfaceWetnessReading`, and retires the states of rows
	// that are gone. Owner thread. Returns the rows copied.
	size_t SyncSurfaceWetness(Renderer &renderer, ecs::Store &store, core::Name owner);

	// The wetness budget line as it stands.
	SurfaceWetnessUsage SurfaceWetnessUsageOf(const Renderer &renderer);
}
