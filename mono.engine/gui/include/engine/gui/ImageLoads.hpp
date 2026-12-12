#pragma once

// Which of a world's interface images this machine can draw.
//
// The pixels live in a client's texture table, which `gui` is below and cannot
// ask. So the table is asked from above: whoever owns the textures hands
// `RefreshLoadedImages` a predicate, and `ImageLabel.IsLoaded` reads the answer
// back from the world. A headless server owns no textures, never calls it, and
// truthfully reports that nothing is loaded.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>

#include <cstdint>
#include <functional>
#include <unordered_set>

namespace engine::ecs {
	class Store;
}

namespace engine::gui {

	// The loaded images of one world, as a resource.
	//
	// Derived and viewer-local: never saved and never replicated.
	//
	// @since v0.27
	struct LoadedImages {
		// `core::Name::Id` of every image a `Picture` names and the host holds.
		std::unordered_set<uint32_t> Names;

		// The inputs `Names` was built from, so a still interface costs one
		// comparison. See `RefreshLoadedImages`.
		//@{
		uint64_t PictureChanges = 0;
		uint64_t PictureMembers = 0;
		uint64_t ContentRevision = 0;
		//@}
	};

	// Brings a world's `LoadedImages` up to date with the host's textures.
	//
	// Does nothing while no `Picture` and no texture changed since the last call.
	//
	// @param store           The world.
	// @param contentRevision A number that moves whenever the host gains, loses or
	//        replaces a texture. Must not be zero.
	// @param held            Whether the host can draw this image now.
	// @return Whether the images were asked about again.
	// @since v0.27
	bool RefreshLoadedImages(
		ecs::Store &store, uint64_t contentRevision, const std::function<bool(core::Name)> &held
	);

	// Whether this machine holds an image named in this world.
	//
	// @param store The world.
	// @param image The content name.
	// @return False for an invalid name and for one no `Picture` asks for.
	// @since v0.27
	bool IsImageLoaded(const ecs::Store &store, core::Name image);
}
