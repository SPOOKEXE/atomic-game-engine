#pragma once

// Rendering the pictures `scene::RenderCamera` instances ask for.
//
// Each due camera draws the displayed world from its own place into a scene
// slot, with its own `RenderPass` children run over it, and the result becomes
// the texture its `ContentId` names. A picture that would come out the same is kept, see
// `PictureRest`. The client and Studio share this object so both draw a camera at the same
// moments.
//
//     Cameras.Render(renderer, store, {view, lighting, extent, seconds, owners, hook});
//
// @tier L12 · client

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/render/presentation/PictureRest.hpp>
#include <engine/render/presentation/WorldView.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	class Renderer;

	// The first scene slot render cameras draw into, past every slot a window,
	// a panel, a viewport frame or a stereo eye uses.
	inline constexpr size_t RENDER_CAMERA_SLOT = 128;

	// The most render cameras one world draws. Later ones wait for a free place.
	inline constexpr size_t MAX_RENDER_CAMERAS = 16;

	// The most pictures drawn in one frame. The cameras that waited longest go
	// first, so more cameras than this share the rate.
	inline constexpr size_t MAX_RENDER_CAMERA_DRAWS = 4;

	// What one frame gives its render cameras.
	struct RenderCameraFrame {
		// The displayed view. Its rows, particles and fields are drawn again
		// from each camera; its eye, highlights, adornments and grid are not.
		const View &Displayed;
		// The displayed world's lighting, with its passes.
		const scene::WorldLighting &Lighting;
		// The displayed size in pixels, for a camera that names no size.
		core::Vector2 Extent;
		// A host clock in seconds that `FPS` is measured on.
		double Seconds = 0.0;
		// The namespaces the pictures are published under, one or two.
		std::span<const core::Name> Owners;
		// Draws the world's SurfaceGuis and billboards, or null.
		FrameOverlayHook *Spatial = nullptr;
	};

	// The render cameras of one displayed world at a time.
	class RenderCameras {
	  public:
		// Two sets alive at once, such as Studio's one per world, take slots
		// `MAX_RENDER_CAMERAS` apart.
		explicit RenderCameras(size_t firstSlot = RENDER_CAMERA_SLOT) : FirstSlot(firstSlot) {}

		// Draws every due camera and publishes its picture. Call before the main
		// frame, with the world presented and the store entered. Returns how many
		// were drawn; a world with no `RenderCamera` costs one count. Each camera
		// drawn, and the world's active one, is told how much smooth ground it shows.
		size_t Render(Renderer &renderer, ecs::Store &store, const RenderCameraFrame &frame);

		// Drops every picture, for a world that is going away.
		void Clear(Renderer &renderer);

	  private:
		struct Entry {
			ecs::Entity Instance;
			core::Name Content;
			size_t Slot = 0;
			// When the next automatic picture is due.
			double Next = 0.0;
			// When the last one was drawn, so the longest waiting goes first.
			double Last = 0.0;
			uint32_t Requests = 0;
			uint64_t Sequence = 0;
			PictureRest Rest;
			bool Drawn = false;
			bool Seen = false;
		};

		void Release(Renderer &renderer, const Entry &entry) const;

		size_t FirstSlot = RENDER_CAMERA_SLOT;
		uint64_t World = 0;
		bool WarnedFull = false;
		std::vector<core::Name> Owners;
		std::vector<Entry> Entries;
		PictureRows Rows;
		// Reused by each camera in turn.
		std::unique_ptr<WorldCameraFrame> Scene;
	};

	// The size a render camera draws at: its `ImageSize` when both sides are set
	// and `displayed` otherwise, fitted inside `MaxImageSize` keeping its shape.
	SceneTarget RenderCameraTarget(const scene::Camera &lens, const core::Vector2 &displayed);
}
