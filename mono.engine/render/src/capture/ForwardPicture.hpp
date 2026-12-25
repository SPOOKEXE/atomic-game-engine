#pragma once

// Pictures the shared passes over a draw list need described: which image, which
// part of it and through which camera.

#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/scene/cameras/ActiveCamera.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>

namespace engine::render {

	// The picture whose rows an `InstanceMask` marks.
	struct MaskedPicture {
		// The depth the rows were drawn against, the size of the whole image.
		RendererAccess::Impl::NamedTexture Depth;
		// The picture's part of it.
		SDL_Rect Area{};
		glm::mat4 ViewProjection{1.0f};
		// `SurfaceView::TagFilter`, or zero for every row.
		uint64_t TagFilter = 0;
		// Its place among the looks `PrepareTerrainPictures` was given, or none for the
		// view itself.
		std::optional<size_t> GroundLook{};
		// Marks all of a row that is part of the way through appearing, and not only
		// the pixels it shows. An outline drawn round the mask wants that.
		bool Whole = false;
	};

	// One picture the forward shaders draw besides the view itself: a mirror's, or a
	// face of a wormhole's cube.
	struct ForwardPicture {
		MaskedPicture Rows;
		RendererAccess::Impl::NamedTexture Colour;
		// What a distance or an angle to a surface is measured from.
		scene::Viewer Viewer;
	};
}
