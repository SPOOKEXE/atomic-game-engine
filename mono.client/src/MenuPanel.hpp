#pragma once

// The one look of the pages the ESC menu has.
//
// @tier L13 · client

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace engine::render {
	class OverlayImage;
}

namespace client {

	// Draws a title, a list with one row picked, and a line of help. Rows that do not
	// fit scroll so that the picked one is always seen.
	//
	// @param width In pixels of the overlay's font at scale one.
	// @param notes Said under the rows, broken into lines. What does not fit is left out.
	void DrawMenuPanel(
		engine::render::OverlayImage &image,
		std::string_view title,
		std::span<const std::string> rows,
		size_t selected,
		std::string_view footer,
		int width,
		std::span<const std::string> notes = {}
	);
}
