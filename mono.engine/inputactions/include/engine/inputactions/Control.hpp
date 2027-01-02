#pragma once

// The controls a binding can name, as stable text paths.
//
//     keyboard/space              the key the layout calls Space
//     keyboard/scancode/w         the key where a US keyboard has W
//     mouse/button/primary        mouse/delta   mouse/wheel/y
//     gamepad/button/south        gamepad/stick/left   gamepad/trigger/right
//     joystick/button/3           a raw joystick's own number, never a guess
//     touch/primary/position
//     pen/tip        pen/pressure     pen/tilt/x
//     virtual/<definition>/<instance>/<field>
//
// A path is what files, profiles and scripts carry. Inside the process it is a
// `ControlId`, which is never saved.
//
// **Up is positive** on every stick and on a two-axis composite, which is the
// other way round from the raw `ControllerState`. Pointer motion and positions
// stay in window pixels with Y down, and so does the way a pen leans.
//
// @tier L8 · shared

#include <engine/core/Name.hpp>
#include <engine/inputactions/Value.hpp>
#include <engine/scene/characters/Input.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace engine::inputactions {

	// What produced a control's value.
	//
	// @since v0.28
	enum class DeviceKind : uint8_t {
		Keyboard,
		Mouse,
		Touch,
		// A pad the platform has a mapping for, so its buttons have meanings.
		Gamepad,
		// A stick, wheel or unmapped pad, whose controls are only numbered.
		Joystick,
		// A pressure-sensitive pen on a tablet or a screen.
		Pen,
		// A source a script, a test or a bridge publishes.
		Virtual,
		// Not a kind. The count.
		Count,
	};

	// The name a device kind has in files and scripts.
	std::string_view Describe(DeviceKind kind);

	// The kind a name spells, or `Count`.
	DeviceKind DeviceKindFromName(std::string_view name);

	// A control, inside this process. Zero is none.
	//
	// @since v0.28
	struct ControlId {
		// A catalogue row plus one, or a virtual path's interned name with the top
		// bit set.
		uint32_t Value = 0;

		// Whether this names a control.
		bool IsValid() const {
			return Value != 0;
		}

		// Whether this is a `virtual/` path.
		bool IsVirtual() const {
			return (Value & 0x80000000u) != 0;
		}

		// Whether two ids name one control.
		bool operator==(const ControlId &) const = default;
	};

	// Where a catalogue control's value is held on its device.
	//
	// @since v0.28
	enum class ControlStorage : uint8_t {
		// One bit of `DeviceLevels::Digital`.
		Digital,
		// One float of `DeviceLevels::Analog`.
		Analog,
		// Two floats of `DeviceLevels::Analog`.
		AnalogPair,
		// One float of `DeviceLevels::Relative`, summed until it is sampled.
		Relative,
		// Two floats of `DeviceLevels::Relative`.
		RelativePair,
	};

	// What the catalogue knows about one physical control.
	//
	// @since v0.28
	struct ControlDescription {
		// The canonical path.
		std::string Path;
		// What a person reads: "Space", "Left Stick".
		std::string Display;
		// Which device kind has it.
		DeviceKind Device = DeviceKind::Keyboard;
		// The value it produces.
		ValueKind Kind = ValueKind::Boolean;
		// Where the value is held, and from which index.
		//@{
		ControlStorage Storage = ControlStorage::Digital;
		uint8_t Index = 0;
		//@}

		// Whether the value is motion since the last sample rather than a level.
		bool IsRelative() const {
			return Storage == ControlStorage::Relative || Storage == ControlStorage::RelativePair;
		}
	};

	// Bounds on what a path may be.
	//@{
	inline constexpr size_t MAXIMUM_PATH_BYTES = 256;
	inline constexpr size_t MAXIMUM_NAME_BYTES = 64;
	inline constexpr size_t MAXIMUM_JOYSTICK_BUTTONS = 32;
	inline constexpr size_t MAXIMUM_JOYSTICK_AXES = 16;
	inline constexpr size_t MAXIMUM_JOYSTICK_HATS = 4;
	//@}

	// The mouse buttons a binding can name, side buttons included.
	//
	// @since v0.28
	enum class PointerButton : uint8_t {
		Primary,
		Secondary,
		Middle,
		Back,
		Forward,
		// Not a button. The count.
		Count,
	};

	// Whether text can name an action, a context, a definition or a field: one to
	// `MAXIMUM_NAME_BYTES` bytes of UTF-8 with no control character and no `/`.
	bool IsValidName(std::string_view name);

	// The control a path names. A `virtual/` path keeps its case and needs no
	// device to exist yet; every other path is matched without regard to case.
	//
	// @return An invalid id for a path that names nothing.
	ControlId FindControl(std::string_view path);

	// The canonical path, or empty for an invalid id.
	std::string PathOf(ControlId control);

	// The `virtual/<definition>/<instance>/<field>` control. Invalid when a part
	// is not a valid name.
	ControlId VirtualControl(std::string_view definition, std::string_view instance, std::string_view field);

	// The row of a physical control, or null for a virtual or invalid one.
	const ControlDescription *DescriptionOf(ControlId control);

	// Every physical control, in one fixed order.
	std::span<const ControlDescription> Controls();

	// The id of a row of `Controls()`.
	ControlId ControlAt(size_t index);

	// What a person reads for a control: "Space", "Left Stick", or a virtual
	// control's instance and field.
	std::string DisplayOf(ControlId control);

	// The digital controls of a pen, in the catalogue's order.
	//
	// @since v0.28
	enum class PenButton : uint8_t {
		// The end that draws, and the other one.
		//@{
		Tip,
		Eraser,
		//@}
		// The buttons on the barrel, of which this is the first.
		Barrel,
		// Whether the pen is over the surface, touching or not.
		Near = Barrel + 5,
		// Not a button. The count.
		Count,
	};

	// The control of a pen's button, or none.
	ControlId PenControl(PenButton button);

	// Shorthands for the controls engine code names itself.
	//@{
	ControlId KeyControl(scene::KeyCode key);
	ControlId ScancodeControl(scene::KeyCode key);
	ControlId PointerControl(PointerButton button);
	ControlId GamepadControl(scene::ControllerButton button);
	//@}
}
