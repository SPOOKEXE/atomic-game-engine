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
	inline ResolvedShaping ShapingOf(const ecs::Store &store, ecs::Entity instance) {
		ResolvedShaping out;
		if (const LabelShaping *shaping = store.Get<LabelShaping>(instance); shaping != nullptr) {
			out.Direction = shaping->Direction;
			out.Features = ParseTextFeatures(shaping->OpenTypeFeatures);
		}
		return out;
	}
}
