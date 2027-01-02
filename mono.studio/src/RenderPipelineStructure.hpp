#pragma once

// Edits that move nodes between a document and a subgraph it uses.
//
// @tier L13 · client

#include <engine/ang/Graph.hpp>
#include <engine/graph/PipelineDocument.hpp>

#include <span>
#include <string>
#include <studio/RenderPipelineCatalogue.hpp>
#include <studio/RenderPipelineGraph.hpp>
#include <unordered_map>
#include <vector>

namespace studio::render_pipeline {

	// Makes every composite of `graph` in a set bind the ports and set the parameters
	// it has now. A line of one that was removed goes with it. A composite wired for an
	// older version is brought to this one first.
	//
	// @param set    Holds `graph` as it is now.
	// @param before The set that held it as the renames found it.
	void RebindCallers(
		engine::graph::PipelineSet &set,
		const engine::graph::PipelineSet &before,
		engine::core::Name graph,
		const RenderPipelineBoundaryRenames &renames
	);

	// Moves nodes of a canvas into a new subgraph and puts one composite of it where
	// they were. Its ports are the wires that cross the selection, named after their
	// resources, so the frame runs the same nodes on the same resources.
	//
	// @param canvas    The canvas, which is left alone.
	// @param basis     The document it was loaded from.
	// @param selection Canvas node ids.
	// @param name      The subgraph's name, which no document has yet, and the
	//                  composite's.
	// @param set       The set `basis` belongs to. Gets the subgraph on success.
	// @param document  The document with the composite.
	// @return False with `error` when one subgraph cannot stand for the selection.
	bool MakeSubsystem(
		const engine::ang::Graph &canvas,
		const engine::graph::PipelineDocument &basis,
		std::span<const std::string> selection,
		engine::core::Name name,
		engine::graph::PipelineSet &set,
		engine::graph::PipelineDocument &document,
		std::string &error
	);

	// Replaces a composite with its subgraph's own nodes, under the names they run
	// as. Composites inside it stay composites.
	//
	// @param composite The composite's node name in `document`.
	bool ExpandComposite(
		const engine::graph::PipelineDocument &source,
		const engine::graph::PipelineSet &set,
		engine::core::Name composite,
		engine::graph::PipelineDocument &document,
		std::string &error
	);
}
