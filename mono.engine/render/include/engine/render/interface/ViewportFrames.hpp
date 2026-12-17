#pragma once

// Rendering the miniature scenes owned by `ViewportFrame` elements.
//
// A viewport is not an image asset. Its texture is a scene target rewritten
// from the frame's own camera before the outer world is drawn. This object owns
// the small amount of frame-to-slot bookkeeping needed by both the client and
// Studio, so the two hosts cannot disagree about which texture belongs to an
// element.
//
// @tier L12 · client

#include <engine/ecs/Entity.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/interface/Overlay.hpp>
#include <engine/render/interface/ViewportFramePolicy.hpp>

#include <cstddef>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::gui {
	struct DrawList;
}

namespace engine::render {

	class Renderer;

	// The first of the 64 scene slots a host's viewport frames draw into when its
	// own views take slots from zero up: a game client's other worlds, captures
	// and screenshots do. They end where `RENDER_CAMERA_SLOT` begins.
	inline constexpr size_t VIEWPORT_FRAME_SLOT = 64;

	// Every `ViewportFrame` in one interface, rendered into scene slots.
	//
	// **A pass of its own rather than part of the interface pass**, because each
	// of these is a whole scene render with its own camera: they have to happen
	// before the interface that shows them is recorded, and the interface only
	// needs the texture that came out.
	class ViewportFrames {
	  public:
		// Renders the visible viewport commands into scene slots from firstSlot,
		// at most 64 of them, and only what changed. Returns how many slots from
		// firstSlot on are spoken for.
		// Ordinary content resolves under owner; named graph instances resolve
		// under worldOwner, which defaults to owner for scoped client content.
		size_t Render(
			Renderer &renderer,
			ecs::Store &store,
			const gui::DrawList &list,
			size_t firstSlot,
			core::Name owner = {},
			core::Name worldOwner = {}
		);

		// Resolves the texture produced by the most recent `Render`.
		InterfaceImage Resolve(ecs::Entity instance) const;

	  private:
		struct Entry {
			ecs::Entity Instance;
			size_t Slot = 0;
			void *Texture = nullptr;
			core::Vector2 UVMax{1.0f, 1.0f};
			uint32_t Width = 0;
			uint32_t Height = 0;
		};

		struct CachedViewport {
			ecs::Entity Instance;
			ViewportFrameCache Cache;
			uint64_t LastSeenGeneration = 0;
		};

		struct CachedTarget {
			size_t Slot = 0;
			ViewportFrameTargetOwner Owner;
			uint64_t LastSeenGeneration = 0;
		};

		std::vector<Entry> Entries;
		std::vector<CachedViewport> Cached;
		std::vector<CachedTarget> Targets;
		OverlayImage EmptyOverlay;
	};
}
