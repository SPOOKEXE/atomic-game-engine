#pragma once

// A text instance's authored shaping, read once for the layout and the compile
// so both shape the same glyphs.
//
// @tier L7 · shared

#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/ShapedText.hpp>

namespace engine::gui::detail {

	// What `TextShapeRequest` needs from a `LabelShaping` row.
	struct ResolvedShaping {
		TextDirection Direction = TextDirection::Automatic;
		TextFeatures Features;
	};

	// The shaping an instance authored, or the defaults where it has no row.
	//
	// @param rightToLeft Whether the text shown is a right-to-left translation,
	//                    which an automatic direction then follows even when the
	//                    text starts with a Latin word or a number.
	inline ResolvedShaping ShapingOf(const ecs::Store &store, ecs::Entity instance, bool rightToLeft) {
		ResolvedShaping out;
		if (const LabelShaping *shaping = store.Get<LabelShaping>(instance); shaping != nullptr) {
			out.Direction = shaping->Direction;
			out.Features = ParseTextFeatures(shaping->OpenTypeFeatures);
		}
		if (rightToLeft && out.Direction == TextDirection::Automatic)
			out.Direction = TextDirection::RightToLeft;
		return out;
	}

	// How much wider than its room text may be before it breaks or counts as not
	// fitting. A box sized from the text's own width loses a little to rounding,
	// and without this its last word would wrap.
	inline constexpr float TEXT_WIDTH_SLACK = 0.05f;

	// Whether long text breaks onto further lines. Scaled text always does.
	inline bool WrapsText(const Label &label) {
		return label.Wrapped || label.Scaled;
	}
}
