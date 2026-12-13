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
}
