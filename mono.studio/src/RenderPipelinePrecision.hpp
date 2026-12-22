#pragma once

// The precision words an output offers, with the format each one gives and why a
// word cannot be used.
//
// @tier L13 · client

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/RenderGraph.hpp>

#include <functional>
#include <string>
#include <vector>

namespace studio {

	struct RenderPrecisionChoice {
		// What the document says: `unorm8`, `float11`.
		std::string Word;
		// What the output would be stored as. On a whole node, the first output that
		// takes the word.
		engine::graph::ResourceFormat Format = engine::graph::ResourceFormat::RGBA8;
		// Why not, or empty when the word can be used.
		std::string Refusal;
	};

	// Why a device cannot draw into a format, or empty.
	using RenderFormatCheck = std::function<std::string(engine::graph::ResourceFormat)>;

	// Every word with a format for this output, in the order of their width. Empty
	// for an output whose format is fixed.
	std::vector<RenderPrecisionChoice>
	RenderPrecisionChoices(const engine::graph::PortSpec &output, const RenderFormatCheck &device);

	// The words for a whole node, which every output that can take one gets.
	std::vector<RenderPrecisionChoice>
	RenderPrecisionChoices(const engine::graph::NodeKindSpec &pass, const RenderFormatCheck &device);

	// The setting that carries one output's precision: its own when the pass has
	// several outputs to choose for, else the node's. Empty when it is fixed.
	std::string
	RenderPrecisionSetting(const engine::graph::NodeKindSpec &pass, const engine::graph::PortSpec &output);
}
