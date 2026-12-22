#pragma once

// Finds the channels of every node image that repeat each other or never change.
//
// A generator writes one value into red, green and blue with an opaque alpha, and most
// filters keep it that way. A host that stores intermediates can then keep one or two
// channels instead of four. The answer holds for every pixel `EvaluateWith` can produce for
// the document, whatever its sources contain.
//
//     std::vector<core::ChannelLayout> layouts;
//     imagegraph::ChannelLayouts(document, plan, sources, layouts);
//
// @tier L9 · shared

#include <engine/core/ChannelLayout.hpp>
#include <engine/imagegraph/Document.hpp>

#include <span>
#include <vector>

namespace engine::imagegraph {

	// Writes one layout per document node, in document order.
	//
	// @param document A document with its inputs resolved.
	// @param plan     The document's compiled plan.
	// @param sources  Layouts of the source nodes' imported pixels, indexed by document node.
	//                 Empty when nothing is known about them.
	// @param out      Cleared, then filled.
	void ChannelLayouts(
		const Document &document,
		const Plan &plan,
		std::span<const core::ChannelLayout> sources,
		std::vector<core::ChannelLayout> &out
	);

	// The layout of the tile a mesh reading node rasterizes; four channels for other nodes.
	core::ChannelLayout MeshTileLayout(const Operation &operation);
}
