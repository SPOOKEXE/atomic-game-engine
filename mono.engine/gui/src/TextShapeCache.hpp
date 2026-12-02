#pragma once

// Shaped text remembered between layouts and compiles.
//
// A layout measures every label and a compile reshapes every visible one, and
// dragging one node or panning a NodeCanvas redoes both without changing a
// word: the canvas transform scales the shaped result rather than reshaping
// it. Unstyled runs are therefore looked up by everything that decides their
// shape before HarfBuzz is asked again.

#include <engine/gui/ShapedText.hpp>

namespace engine::gui::detail {

	// `LayoutText` with no style spans, answered from a per-thread cache keyed by
	// the text, the request, the box and the font package. The cache is bounded
	// and forgets everything when it fills or the package changes.
	ShapedText LayoutTextCached(
		const FontPackage &package,
		const TextShapeRequest &request,
		float width,
		bool wrapped,
		TextTruncate truncate,
		float lineHeight
	);

	// `ShapeText(...).Advance`, or zero when shaping refuses, from the same
	// kind of cache. What a layout measures a label by.
	float ShapedAdvanceCached(const FontPackage &package, const TextShapeRequest &request);
}
