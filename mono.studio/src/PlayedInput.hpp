#pragma once

#include <engine/control/DeviceBridge.hpp>
#include <engine/control/Surface.hpp>
#include <engine/input/Automation.hpp>
#include <engine/input/Rumble.hpp>
#include <engine/input/Translate.hpp>
#include <engine/inputactions/Device.hpp>
#include <engine/world/World.hpp>

#include <client/ScriptInput.hpp>
#include <span>
#include <vector>

struct SDL_Gamepad;
struct SDL_Joystick;

namespace studio {

	// SDL device ownership and translation for Studio Play. Kept behind Editor's
	// private boundary so the already-large public Editor type does not expose
	// platform input collaborators.
	struct PlayedInputAdapter {
		engine::input::Translator Translator;
		std::vector<SDL_Gamepad *> Gamepads;
		std::vector<SDL_Joystick *> Joysticks;
		engine::input::RumbleOutput Rumble;

		// The emulated fingers' samples since `FingerViewport`'s interface was last
		// routed, in that device's canvas pixels.
		//@{
		std::vector<engine::input::PrimaryPointerSample> Fingers;
		size_t FingerViewport = ~size_t{0};
		//@}

		// `emulate_touch` fingers waiting for the next frame, and the taps to lift
		// on the one after.
		//@{
		std::vector<engine::control::TouchAutomationEvent> PendingTouches;
		std::vector<engine::control::TouchAutomationEvent> PendingLifts;
		//@}

		// What `AutomationService` scripts of the played world do. A translator of
		// their own, so that their pointer is in the panel's canvas pixels, nothing of
		// it reaches Studio's interface, and letting go of it leaves the person's keys
		// alone.
		//@{
		engine::input::Translator Scripted;
		engine::input::AutomationDriver Automation;
		engine::world::WorldId AutomatedWorld;
		client::ScriptInputNotice ScriptNotice;
		// Whether a script moved the pointer last, and not the person.
		bool ScriptedPointer = false;
		// Programs outside the engine that feed the played world's virtual devices.
		engine::control::DeviceBridge Devices;
		//@}

		// What the person did this frame except with the mouse, which was over another
		// panel. Their buttons still come up. Valid until the next call.
		std::span<const engine::inputactions::PhysicalEvent> EventsWithoutPointer();
		std::vector<engine::inputactions::PhysicalEvent> OffPanel;
	};
}
