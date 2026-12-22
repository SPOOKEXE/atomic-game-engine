#pragma once

// The renderer's own images of what stands behind a doorway. `DoorwayPictures`
// holds their handles; the wormholes node samples them.
//
// @tier L12 · client

#include <engine/core/Name.hpp>

#include <cstdint>

namespace engine::render {
	class Renderer;

	// The pipeline a doorway picture is drawn with: the whole world, sky and fog
	// included, before the display encodes it. And its capture node.
	core::Name DoorwayPipeline();
	core::Name DoorwayCaptureNode();
	bool InstallDoorwayPipeline(Renderer &renderer);

	// A new image, empty until a view with this `View::DoorwayImage` is drawn.
	uint64_t AddDoorwayImage(Renderer &renderer);
	void DropDoorwayImage(Renderer &renderer, uint64_t handle);
	// Whether a view has written it.
	bool DoorwayImageReady(const Renderer &renderer, uint64_t handle);
}
