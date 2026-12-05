#pragma once

// A gamepad's state as a world holds it: the standardized buttons and axes, one
// slot per pad, and the resource that carries all eight.
//
// **Its own header because these are value types a host copies around** and
// `Input.hpp` is the whole keyboard, pointer and touch surface. Studio's device
// emulator keeps a `ControllerSlot` per viewport panel, and naming one should
// not make every editor file recompile when a key or a touch field changes.
// `Input.hpp` includes this, so anything that reads input still sees both.
//
// @tier L7 · shared

#include <cstddef>
#include <cstdint>

namespace engine::scene {

	// The stable controller slots exposed as `Gamepad1` through `Gamepad8`.
	//
	// @since v0.21
	inline constexpr size_t MAX_CONTROLLERS = 8;

	// A standardized gamepad button, or the corresponding raw joystick button.
	//
	// @since v0.21
	enum class ControllerButton : uint8_t {
		A,
		B,
		X,
		Y,
		LeftShoulder,
		RightShoulder,
		LeftTrigger,
		RightTrigger,
		LeftStick,
		RightStick,
		Start,
		Select,
		DPadUp,
		DPadDown,
		DPadLeft,
		DPadRight,
		Count,
	};

	// A standardized gamepad axis, normalized to a float by the input adapter.
	//
	// @since v0.21
	enum class ControllerAxis : uint8_t {
		LeftX,
		LeftY,
		RightX,
		RightY,
		LeftTrigger,
		RightTrigger,
		Count,
	};

	// One connected gamepad or raw joystick, normalized for a world.
	//
	// @since v0.21
	struct ControllerSlot {
		// Current, previous and tick-latched standardized button bits.
		//@{
		uint32_t Buttons = 0;
		uint32_t PreviousButtons = 0;
		uint32_t PressedButtons = 0;
		//@}

		// Current and previous normalized axis values.
		//@{
		float Axes[static_cast<size_t>(ControllerAxis::Count)] = {};
		float PreviousAxes[static_cast<size_t>(ControllerAxis::Count)] = {};
		//@}

		// Current and previous connection state.
		//@{
		bool Connected = false;
		bool PreviousConnected = false;
		//@}

		// Whether SDL recognized this as a standardized gamepad.
		bool Mapped = false;

		// Keeps the serialized layout explicitly initialized.
		uint8_t Reserved = 0;

		// Reports whether a button is currently held.
		bool IsDown(ControllerButton button) const {
			return (Buttons & (1u << static_cast<uint8_t>(button))) != 0;
		}

		// Reports a button's up-to-down edge in this frame.
		bool WasPressed(ControllerButton button) const {
			const uint32_t bit = 1u << static_cast<uint8_t>(button);
			return (Buttons & bit) != 0 && (PreviousButtons & bit) == 0;
		}

		// Reports a button's down-to-up edge in this frame.
		bool WasReleased(ControllerButton button) const {
			const uint32_t bit = 1u << static_cast<uint8_t>(button);
			return (Buttons & bit) == 0 && (PreviousButtons & bit) != 0;
		}
	};

	// Controller input is separate from `InputState` so its addition does not
	// rewrite the established keyboard and pointer save layout.
	//
	// @since v0.21
	struct ControllerState {
		// Stable Gamepad1 through Gamepad8 slots.
		ControllerSlot Slots[MAX_CONTROLLERS];

		// Retains button presses until the simulation tick consumes them.
		void LatchPresses() {
			for (ControllerSlot &slot : Slots) {
				slot.PressedButtons |= slot.Buttons & ~slot.PreviousButtons;
			}
		}

		// Clears every retained button press after a simulation tick.
		void ConsumeTaps() {
			for (ControllerSlot &slot : Slots) {
				slot.PressedButtons = 0;
			}
		}

		// Reports whether at least one controller slot is connected.
		bool AnyConnected() const {
			for (const ControllerSlot &slot : Slots) {
				if (slot.Connected) {
					return true;
				}
			}
			return false;
		}

		// Reports whether a connection, button or axis changed this frame.
		bool HasFrameEvents() const {
			for (const ControllerSlot &slot : Slots) {
				if (slot.Connected != slot.PreviousConnected || slot.Buttons != slot.PreviousButtons) {
					return true;
				}
				for (size_t axis = 0; axis < static_cast<size_t>(ControllerAxis::Count); axis++) {
					if (slot.Axes[axis] != slot.PreviousAxes[axis]) {
						return true;
					}
				}
			}
			return false;
		}
	};
}
