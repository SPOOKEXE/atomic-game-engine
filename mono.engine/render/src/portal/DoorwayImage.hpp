#pragma once

// The renderer's own images of what stands behind a doorway. `DoorwayPictures`
// holds their handles; the wormholes node samples them.
//
// @tier L12 · client

#include <engine/core/Name.hpp>
#include <engine/graph/PipelineDocument.hpp>

#include <cstdint>
#include <optional>
#include <string>

namespace engine::render {
	class Renderer;

	// The pipeline a doorway picture is drawn with: the whole world, sky and fog
	// included, before the display encodes it. And its capture node.
	core::Name DoorwayPipeline();
	core::Name DoorwayCaptureNode();
	bool InstallDoorwayPipeline(Renderer &renderer);

	// `document` with one node more, which hands its picture to a doorway: the
	// light its `shader-lenses` writes, or else what its `tonemap` reads. A frame
	// that already has a node called `DoorwayCaptureNode` chose for itself.
	//
	// @param reason Filled when the frame has none of these.
	std::optional<graph::PipelineDocument> DoorwayDocument(
		const graph::PipelineDocument &document, const graph::PipelineSet *library, std::string &reason
	);

	// A new image, empty until a view with this `View::DoorwayImage` is drawn.
	uint64_t AddDoorwayImage(Renderer &renderer);
	void DropDoorwayImage(Renderer &renderer, uint64_t handle);
	// Whether a view has written it.
	bool DoorwayImageReady(const Renderer &renderer, uint64_t handle);
}
