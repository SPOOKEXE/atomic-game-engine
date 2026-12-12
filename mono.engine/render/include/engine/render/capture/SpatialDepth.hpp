#pragma once

// Spatial depth readback on a renderer.
//
// Reads single depth pixels from a retained scene frame, named by the
// `SpatialDepthFrameKey` its `FrameResult` carries. Queries complete on the
// device and are taken later.
//
//     if (render::SpatialDepthStatus(renderer, key) == render::SpatialDepthFrameStatus::Ready) {
//         const uint64_t token = render::QueueSpatialDepth(renderer, key, x, y);
//         ...later frames...
//         const auto result = render::TakeSpatialDepth(renderer, key, token);
//     }
//
// @tier L12 · client

#include <engine/render/capture/SpatialDepthFrame.hpp>

#include <cstdint>
#include <optional>

namespace engine::render {

	class Renderer;

	// Checks whether a recorded frame's spatial depth is ready for a query.
	SpatialDepthFrameStatus SpatialDepthStatus(Renderer &renderer, SpatialDepthFrameKey frame);
	// Returns projection and extent only while this frame remains retained.
	std::optional<SpatialDepthFrameInfo> SpatialDepthInfo(Renderer &renderer, SpatialDepthFrameKey frame);
	// Queues one pixel of the matching retained frame, or returns zero on refusal.
	uint64_t QueueSpatialDepth(Renderer &renderer, SpatialDepthFrameKey frame, uint32_t x, uint32_t y);
	// Takes a completed query; pending queries remain owned by the renderer.
	SpatialDepthReadbackResult
	TakeSpatialDepth(Renderer &renderer, SpatialDepthFrameKey frame, uint64_t token);
	// Cancels one query. Its resources retire when its fence completes.
	bool CancelSpatialDepth(Renderer &renderer, SpatialDepthFrameKey frame, uint64_t token);
}
