#pragma once

// Where a frame looks into itself, as the pipeline canvas shows it: an arc from a
// node back to itself for each source of inner views it takes, with how deep it
// goes and what each level costs.
//
// @tier L13 · client

#include <engine/angview/DrawList.hpp>
#include <engine/angview/View.hpp>
#include <engine/graph/Recursion.hpp>

#include <string>
#include <studio/RenderPipelineTrace.hpp>
#include <vector>

namespace studio {

	struct RenderRecursionEdge {
		engine::graph::RecursionSource Source = engine::graph::RecursionSource::Mirror;
		engine::graph::RecursionSettings Settings;
		// The flat node that takes the pictures.
		engine::core::Name Node;
	};

	// The inner views one canvas node takes, with those of the nodes inside it when
	// it is a composite. Mirrors and doorways are always there; portals and cameras
	// only when the node states something about them, since every frame may meet one.
	std::vector<RenderRecursionEdge>
	RenderRecursionEdges(const RenderPipelineTrace &trace, const std::string &node);

	// `mirror  2 deep  0.5x  1.5 MP  Inner`
	std::string RenderRecursionLabel(const RenderRecursionEdge &edge);

	// Adds the arcs to a canvas drawing, one above another over each node.
	void PaintRenderRecursion(
		engine::angview::DrawList &list,
		const engine::angview::Layout &layout,
		const engine::angview::View &view,
		const RenderPipelineTrace &trace
	);
}
