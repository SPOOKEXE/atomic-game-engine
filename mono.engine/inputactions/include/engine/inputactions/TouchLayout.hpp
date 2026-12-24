#pragma once

// The buttons and sticks a map puts on a touch screen, and where they are.
//
//     "touch": [
//       {"name": "Fire", "action": "Fire", "anchor": [1, 1], "offset": [-200, -60],
//        "size": 70, "large": {"offset": [-280, -130], "size": 110}}]
//
// A row is a control of the virtual device `virtual/TouchControls/Main`, so an action
// reads it through a binding like any other. `PlaceTouchControl` says where a screen
// has each one: the game, Studio's preview and the tests all ask it.
//
// Lengths are in points, the unit a `ScreenGui` is laid out in, with Y down.
//
// @tier L8 · shared

#include <engine/core/types/Vector2.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::inputactions {

	// The virtual device the controls belong to.
	//@{
	inline constexpr std::string_view TOUCH_DEFINITION = "TouchControls";
	inline constexpr std::string_view TOUCH_INSTANCE = "Main";
	//@}

	// The `ScreenGui` that shows them, in the player's `PlayerGui`. A button there is
	// `<name>Button` and a stick `<name>Base` and `<name>Knob`.
	inline constexpr std::string_view TOUCH_GUI = "TouchGui";

	// Rows one map may have.
	inline constexpr size_t MAXIMUM_TOUCH_CONTROLS = 24;
	// Buttons `ContextActionService` may add to them.
	inline constexpr size_t MAXIMUM_CONTEXT_BUTTONS = 7;
	// How long an icon's address may be.
	inline constexpr size_t MAXIMUM_ICON_BYTES = 512;
	// No finger has to hit less than this, whatever is drawn.
	inline constexpr float MINIMUM_TOUCH_TARGET = 44.0f;
	// The short side of a screen, over which it is a tablet's.
	inline constexpr float LARGE_TOUCH_SCREEN = 500.0f;

	// What a control on the screen does.
	//
	// @since v0.28
	enum class TouchControlKind : uint8_t {
		// Held while a finger is on it.
		Button,
		// Follows a thumb: a `Vector2`, up positive.
		Stick,
		// Not a kind. The count.
		Count,
	};

	// The name a kind has in files and scripts.
	std::string_view Describe(TouchControlKind kind);

	// A part of a screen, as fractions of it.
	//
	// @since v0.28
	struct TouchArea {
		// Its upper left corner, and its size.
		//@{
		core::Vector2 Low;
		core::Vector2 Size{1.0f, 1.0f};
		//@}

		// Whether two are the same.
		bool operator==(const TouchArea &) const = default;
	};

	// Where a control is on one sort of screen. What is not said is as it is on the
	// others.
	//
	// @since v0.28
	struct TouchPlacement {
		// The point of the safe area it keeps to, as a fraction of it.
		std::optional<core::Vector2> Anchor;
		// Its centre from there.
		std::optional<core::Vector2> Offset;
		// How wide and high it is.
		std::optional<float> Size;
		// Where a thumb brings a stick up. Without one the stick stays in its place.
		std::optional<TouchArea> Area;

		// Whether nothing is said.
		bool Empty() const {
			return !Anchor && !Offset && !Size && !Area;
		}

		// Whether two are the same.
		bool operator==(const TouchPlacement &) const = default;
	};

	// One control of the screen, as an author writes it.
	//
	// @since v0.28
	struct TouchControlDefinition {
		// The field it is on the virtual device.
		std::string Name;
		// What it does.
		TouchControlKind Kind = TouchControlKind::Button;
		// The action it asks for, or empty for one that only bindings and scripts read. It
		// is on the screen while that action is live.
		std::string Action;
		// What it says, and the picture it shows instead.
		//@{
		std::string Label;
		std::string Icon;
		//@}
		// Where it is, then what a tablet and an upright screen change, in that order.
		//@{
		TouchPlacement Place;
		TouchPlacement Large;
		TouchPlacement Portrait;
		//@}
		// Takes away the control an earlier layer has by this name.
		bool Hidden = false;

		// Whether two are the same.
		bool operator==(const TouchControlDefinition &) const = default;
	};

	// The control path of a row.
	std::string TouchControlPath(std::string_view name);

	// The screen controls are placed on.
	//
	// @since v0.28
	struct TouchScreen {
		// The part nothing covers, and all of it.
		//@{
		core::Vector2 Low;
		core::Vector2 Size;
		core::Vector2 WholeLow;
		core::Vector2 WholeSize;
		//@}
		// What the player asked for: everything larger, and left and right changed over.
		//@{
		float Scale = 1.0f;
		bool Mirrored = false;
		//@}

		// Whether two are the same.
		bool operator==(const TouchScreen &) const = default;
	};

	// Where one control is.
	//
	// @since v0.28
	struct PlacedTouchControl {
		// Its centre, on the screen.
		core::Vector2 Centre;
		// How wide and high it is drawn.
		float Size = 0.0f;
		// The part of the screen a thumb brings it up in, on the screen, when it is a stick
		// that has one.
		//@{
		core::Vector2 AreaLow;
		core::Vector2 AreaHigh;
		bool HasArea = false;
		//@}
		// Whether it was moved inward, or made smaller, to fit.
		bool Moved = false;

		// How far a stick's thumb goes from the centre for all of it.
		float Radius() const {
			return Size * 0.5f;
		}
		// Whether a finger here hits it. A stick with an area is hit anywhere in that.
		bool Hit(const core::Vector2 &point, TouchControlKind kind) const;
	};

	// Whether a screen is a tablet's, and whether it is held upright.
	//@{
	bool IsLargeTouchScreen(const TouchScreen &screen);
	bool IsUprightTouchScreen(const TouchScreen &screen);
	//@}

	// What a control says of a screen, its exceptions laid over the rest.
	TouchPlacement PlacementOn(const TouchControlDefinition &control, const TouchScreen &screen);

	// Places one control on a screen, moved inward until it fits.
	PlacedTouchControl PlaceTouchControl(const TouchControlDefinition &control, const TouchScreen &screen);

	// The place of the `ContextActionService` button number `index`, from zero, around
	// the engine's jump button.
	TouchControlDefinition ContextButtonPlace(size_t index);

	// Whether two placed controls cover each other. A stick's area does not count.
	bool TouchControlsOverlap(const PlacedTouchControl &left, const PlacedTouchControl &right);
}
