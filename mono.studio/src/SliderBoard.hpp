#pragma once

// A dense board of sliders made from a style's table of fields: the name lies inside the bar and
// the number at its end, groups stand in as many columns as fit, and each has a Reset.
//
// @tier L12 · client

#include <engine/scene/materials/StyleFields.hpp>

#include <functional>
#include <span>
#include <string_view>

namespace studio {
	// One bar. Ctrl and a click types a number, the right button brings `usual` back.
	//
	// @return Whether the value changed.
	bool BarSlider(
		const char *id,
		std::string_view label,
		float &value,
		float least,
		float most,
		float usual,
		const char *format,
		std::string_view help
	);
	// A row of the same height with one of a few words, and one with a colour.
	//@{
	bool BarChoice(
		const char *id, std::string_view label, float &value, std::string_view options, std::string_view help
	);
	bool BarColour(const char *id, std::string_view label, float *value, float most, std::string_view help);
	//@}
	// A small switch that is filled while it is on.
	bool BarChip(const char *label, bool on, std::string_view help = {});

	struct SliderBoard {
		std::span<const engine::scene::StyleField> Fields;
		float *Values = nullptr;
		// What Reset and the right button bring back.
		const float *Usual = nullptr;
		// Fields it leaves out answer false.
		std::function<bool(const engine::scene::StyleField &)> Shows = {};
		// Draws more rows at the end of a group.
		std::function<void(std::string_view group)> More = {};
	};
	// @return Whether a value changed.
	bool DrawSliderBoard(const SliderBoard &board);
}
