#pragma once

// The small picture of a file in the content store, as a background task reads it.
// `Thumbnails.cpp` says where the pixels come from and how much of it is done at once.
//
// @tier L12 · client

#include <engine/assets/Texture.hpp>
#include <engine/parallel/Tasks.hpp>

#include <string>
#include <studio/Preview.hpp>

namespace engine::assets {
	struct LocalPaths;
}

namespace studio {
	struct ThumbnailPicture {
		// `Ready` with pixels, or why there are none.
		PreviewState State = PreviewState::Unavailable;
		engine::assets::TextureData Pixels;
	};

	// Finds, reads, decodes and scales one.
	// @threadsafe
	ThumbnailPicture ReadThumbnail(const engine::assets::LocalPaths &paths, const std::string &name);

	struct ThumbnailReading {
		std::string Name;
		engine::parallel::Arrival<ThumbnailPicture> Picture;
	};
}
