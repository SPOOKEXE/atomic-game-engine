#pragma once

// The modifiers an element carries itself: their properties, and the one value
// layout and paint both work out of them.

#include <engine/ecs/Classes.hpp>
#include <engine/gui/Components.hpp>

#include <algorithm>
#include <span>

namespace engine::gui::detail {

	// The radius `ElementModifiers` gives an element of `size`.
	//
	// @param scale What authored pixels are multiplied by, `Resolved::Scale`.
	inline float OwnCornerRadius(const ElementModifiers &own, core::Vector2 size, float scale) {
		const float shorter = std::min(size.X, size.Y);
		if (own.Corners == CornerMode::Pill) return shorter * 0.5f;
		return own.Round.Radius.Scale * shorter + own.Round.Radius.Offset * scale;
	}

	// Declares, documents and groups the properties of `ElementModifiers`, and
	// says which of them each mode uses.
	//
	// @param element The class every element derives from.
	// @param texts   The classes that hold text.
	void DeclareModifierProperties(ecs::ClassId element, std::span<const ecs::ClassId> texts);
}
