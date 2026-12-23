#pragma once

// The layers of a frame, as the pipeline panel shows them: a caption under every
// canvas node saying which layer it draws in, and the tab that edits them.
//
// `graph::FrameLayers` holds the rules. This only shows them.
//
// @tier L13 · client

#include <engine/angview/DrawList.hpp>
#include <engine/angview/View.hpp>
#include <engine/graph/FrameLayers.hpp>

#include <string>
#include <studio/RenderPipelineGraph.hpp>
#include <unordered_map>

namespace studio {

	// Canvas node id to its caption.
	using RenderLayerCaptions = std::unordered_map<std::string, std::string>;

	// `post`, `post  hidden`, or for an effect `post  before tonemap`. Empty for a
	// frame without layers.
	RenderLayerCaptions
	RenderLayersOf(const engine::graph::PipelineDocument &document, const RenderPipelineNames &names);

	// Where an effect stands in its layer: `start`, `end`, `before tonemap`.
	std::string RenderEffectPlaceLabel(const engine::graph::EffectPlace &place);

	// Adds the captions to a canvas drawing, one under each node.
	void PaintRenderLayers(
		engine::angview::DrawList &list,
		const engine::angview::Layout &layout,
		const engine::angview::View &view,
		const RenderLayerCaptions &captions
	);
}
