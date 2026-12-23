#pragma once

// Paints a laid out script flame graph.

#include <functional>
#include <span>
#include <string_view>
#include <studio/BreakpointView.hpp>

namespace studio {

	// Draws the bars over the width that is left and takes their height.
	//
	// @param bars    Fractions of the width, parents before children.
	// @param label   The name of a bar's node, borrowed for the call.
	// @param colour  The fill of a bar's node.
	// @return The bar under the cursor, or null.
	const FlameBar *DrawFlameBars(
		std::span<const FlameBar> bars,
		const std::function<std::string_view(uint32_t node)> &label,
		const std::function<unsigned int(uint32_t node)> &colour
	);
}
