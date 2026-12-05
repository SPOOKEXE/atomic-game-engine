#pragma once

// Identity and status of the depth a rendered viewport retains for spatial
// queries, as a frame's result reports it.
//
// **Its own header because `FrameResult` carries these by value** and
// `SceneCapture.hpp` brings the whole scene component set with it. Every
// host that reads a frame result, Studio's editor among them, would otherwise
// recompile on any scene component change.
//
// @tier L12 · client

#include <engine/core/types/CFrame.hpp>

#include <glm/mat4x4.hpp>

#include <cstdint>

namespace engine::render {

	// Identifies depth retained for one rendered viewport and store incarnation.
	struct SpatialDepthFrameKey {
		// Renderer incarnation, store incarnation, viewport slot and frame sequence.
		//@{
		uint64_t Renderer = 0;
		uint64_t World = 0;
		uint64_t Viewport = 0;
		uint64_t Frame = 0;
		//@}
		// Compares every identity field.
		bool operator==(const SpatialDepthFrameKey &) const = default;
	};

	// Copied projection and extent of a retained spatial depth frame.
	struct SpatialDepthFrameInfo {
		// Frame identity and the host's corresponding GUI snapshot sequence.
		//@{
		SpatialDepthFrameKey Key;
		uint64_t SnapshotSequence = 0;
		//@}
		// Actual raster camera and projection, effective geometry eye and depth extent.
		//@{
		glm::mat4 ViewProjection{1.0f};
		core::CFrame CameraFrame;
		core::CFrame GeometryFrame;
		uint32_t Width = 0;
		uint32_t Height = 0;
		//@}
	};

	// Availability of a retained spatial depth frame.
	enum class SpatialDepthFrameStatus : uint8_t { Pending, Ready, Unknown };

	// Provenance of the GUI snapshot for this selected color frame.
	enum class SpatialSnapshotStatus : uint8_t {
		// No snapshot was requested.
		NotRequested,
		// No new image was produced; keep the previous displayed snapshot.
		Unchanged,
		// The output graph cannot prove the GUI and depth mapping.
		Unsupported,
		// A supported capture or retention failed.
		Unavailable,
		// The snapshot and any required depth belong to this frame.
		Ready
	};

	// State of one nonblocking spatial depth readback.
	enum class SpatialDepthReadbackStatus : uint8_t { Pending, Ready, Cancelled, Failed, Unknown };
	// Result of polling one retained spatial depth sample.
	struct SpatialDepthReadbackResult {
		// Completion status, source frame and normalized device depth.
		//@{
		SpatialDepthReadbackStatus Status = SpatialDepthReadbackStatus::Unknown;
		SpatialDepthFrameKey Frame;
		float Depth = 0.0f;
		//@}
	};
}
