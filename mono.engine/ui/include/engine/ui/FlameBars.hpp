#pragma once

// Paints a laid out flame graph: the profilers' bars, of whatever they stand for.
//
// @tier L12 · client

#include <engine/core/FrameGraph.hpp>

#include <cstdint>
#include <functional>
#include <span>
#include <string_view>

namespace engine::ui {

	// One bar of a flame graph, in fractions of the graph's width.
	//
	// @since v0.28
	struct FlameBar {
		// Index into the tree it came from.
		uint32_t Node = 0;
		uint32_t Depth = 0;
		float Left = 0.0f;
		float Width = 0.0f;
	};

	// Draws the bars over the width that is left and takes their height.
	//
	// @param bars    Fractions of the width, parents before children.
	// @param label   The name of a bar's node, borrowed for the call.
	// @param colour  The fill of a bar's node, light enough for black text.
	// @return The bar under the cursor, or null.
	const FlameBar *DrawFlameBars(
		std::span<const FlameBar> bars,
		const std::function<std::string_view(uint32_t node)> &label,
		const std::function<unsigned int(uint32_t node)> &colour
	);

	// The fill of each system's bars, by `ProfileCategory`: hues spread round the accent, so
	// that a system has one colour in every graph.
	//
	// @param accent Packed, as `AccentColour` gives it.
	// @return Borrowed until this thread asks for another accent.
	// @since v0.28
	std::span<const unsigned int> SystemPalette(unsigned int accent);
}
