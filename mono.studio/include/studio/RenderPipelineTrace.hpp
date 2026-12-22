#pragma once

// arch-waiver public-header: forward studio API. `RenderPipelineGraph.hpp` names
// these types.

// Where the nodes of a canvas are in the frame that runs.
//
// The renderer knows flat nodes only. A canvas shows composites, and may show a
// subgraph several composites deep, so a canvas node stands for one flat node, or
// for every flat node inside it.
//
// @tier L13 · client

#include <engine/ang/Graph.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/RenderGraph.hpp>

#include <map>
#include <span>
#include <string>
#include <string_view>
#include <studio/RenderPipelineCatalogue.hpp>
#include <unordered_map>
#include <utility>
#include <vector>

namespace studio {

	struct RenderPipelineNames;

	// Where a canvas's nodes are in the flat frame that runs.
	struct RenderPipelineTrace {
		// The whole frame. A subgraph with no frame around it runs alone, its inputs
		// as external resources.
		engine::graph::RenderGraph Graph;
		engine::graph::CompiledGraph Compiled;
		// Flat node name id to where it was written, for sums over the whole frame.
		std::unordered_map<uint32_t, engine::graph::PipelineExpansion::Source> Sources;
		// Canvas node id to its nodes in `Graph`, in the order they run.
		std::unordered_map<std::string, std::vector<engine::graph::NodeId>> Nodes;
		// Canvas node id and output port to the resource it writes.
		std::map<std::pair<std::string, std::string>, engine::graph::ResourceId> Outputs;

		// The resource of an output, with the format its precision gives, or null.
		const engine::graph::ResourceDesc *Output(const std::string &node, std::string_view port) const;
	};

	// Follows a canvas into a frame.
	//
	// @param frame     The document that runs.
	// @param path      The composites opened on the way to the canvas, outermost
	//                  first. Empty when the canvas shows `frame`.
	// @param shown     The document the canvas shows.
	// @param names     What saving the canvas called its nodes.
	// @param catalogue The set the documents belong to.
	// @param error     Why the frame does not run, on refusal.
	bool TraceRenderPipeline(
		const engine::graph::PipelineDocument &frame,
		std::span<const engine::core::Name> path,
		const engine::graph::PipelineDocument &shown,
		const engine::ang::Graph &canvas,
		const RenderPipelineNames &names,
		const RenderPipelineCatalogue &catalogue,
		RenderPipelineTrace &trace,
		std::string &error
	);
}
