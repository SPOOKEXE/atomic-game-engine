#pragma once

#include <engine/control/Surface.hpp>
#include <engine/input/Translate.hpp>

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
	};
}
