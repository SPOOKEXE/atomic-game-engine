#pragma once

// The client played as another device: `--device phone-notch`.
//
// The window takes the device's logical size, the interface its safe area, and
// scripts are told it has the device's input kinds. On a device with a touch
// screen and no mouse, this machine's mouse is a finger.
//
// @client

#include <engine/gui/Layout.hpp>
#include <engine/scene/characters/Device.hpp>

#include <SDL3/SDL_events.h>

#include <client/DevicePresets.hpp>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace client {

	// What this process emulates. `Preset` zero is this machine itself.
	struct EmulatedDevice {
		// Index into `DevicePresets()`.
		size_t Preset = 0;
		// Held sideways. Only a phone or a tablet turns.
		bool Landscape = false;
		// The mouse standing in for fingers.
		TouchDrag Mouse;
		// Whether the left button is down on that finger.
		bool MouseHeld = false;

		// The selected preset.
		const DevicePreset &Selected() const;

		// Whether a device other than this machine is emulated.
		bool Active() const;

		// Whether scripts are told of this input kind. True for everything while
		// nothing is emulated.
		bool Offers(engine::scene::DeviceInput input) const;

		// The canvas in logical pixels, as the device is held.
		glm::vec2 Size() const;

		// The safe area for a canvas of this shape. A window a person resized
		// past square reads as the device turned.
		engine::gui::DisplayInsets SafeArea(float width, float height) const;

		// The device facts a world is told about.
		engine::scene::DeviceProfile Profile() const;

		// Selects a preset by id.
		//
		// @param id        A `DevicePreset::Id`; `panel` emulates nothing.
		// @param landscape Held sideways.
		// @param failure   Why it was refused.
		// @return Whether the device was taken. A headset is refused: the client
		//         has no tracked pose to give it.
		bool Select(std::string_view id, bool landscape, std::string &failure);

		// Takes one host event the emulated device would not have sent.
		//
		// The mouse becomes finger events when the device has a touch screen and
		// no mouse; with Ctrl held a press is a pinch. Keys are dropped on a
		// device with no keyboard, unless a text box has the keyboard, where they
		// stand in for the on-screen one.
		//
		// @param event   The event as SDL delivered it.
		// @param width   Window size in logical pixels.
		// @param height  Window size in logical pixels.
		// @param typing  Whether a text box has the keyboard.
		// @param fingers Gains the finger events to handle instead.
		// @return Whether the event is taken and must not reach game input.
		bool
		Take(const SDL_Event &event, float width, float height, bool typing, std::vector<SDL_Event> &fingers);
	};
}
