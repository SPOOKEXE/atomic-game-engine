#include "Axis.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/input/Automation.hpp>
#include <engine/input/Translate.hpp>

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace engine::input {

	namespace {
		using scene::InputAutomationEvent;
		using scene::InputAutomationKind;
		using scene::InputAutomationState;
		using scene::KeyCode;

		// The ids emulated devices report. SDL counts its own up from one.
		//@{
		constexpr SDL_JoystickID AUTOMATION_PAD = 0x5EED2000;
		constexpr SDL_TouchID AUTOMATION_TOUCH = 0x5EED0002;
		constexpr SDL_FingerID AUTOMATION_FINGER = 0x5EED2000;
		//@}

		// The keycode each engine key is translated from, found by asking the
		// translation itself, so that there is one table.
		SDL_Keycode KeycodeOf(KeyCode key) {
			static const auto KEYS = [] {
				std::array<SDL_Keycode, static_cast<size_t>(KeyCode::KeyboardCount)> keys{};
				const auto learn = [&](SDL_Keycode code) {
					const auto index = static_cast<size_t>(KeyOf(code));
					if (index != 0 && index < keys.size() && keys[index] == SDLK_UNKNOWN) keys[index] = code;
				};
				for (SDL_Keycode code = 1; code < 128; code++)
					learn(code);
				for (int code = 0; code < SDL_SCANCODE_COUNT; code++)
					learn(SDL_SCANCODE_TO_KEYCODE(static_cast<SDL_Keycode>(code)));
				return keys;
			}();
			const auto index = static_cast<size_t>(key);
			return index < KEYS.size() ? KEYS[index] : SDLK_UNKNOWN;
		}

		SDL_Keymod ModifiersOf(const InputAutomationEvent &input) {
			SDL_Keymod modifiers = SDL_KMOD_NONE;
			for (const std::string &name : input.Modifiers) {
				if (name == "shift") modifiers = static_cast<SDL_Keymod>(modifiers | SDL_KMOD_SHIFT);
				if (name == "control") modifiers = static_cast<SDL_Keymod>(modifiers | SDL_KMOD_CTRL);
				if (name == "alt") modifiers = static_cast<SDL_Keymod>(modifiers | SDL_KMOD_ALT);
				if (name == "gui") modifiers = static_cast<SDL_Keymod>(modifiers | SDL_KMOD_GUI);
			}
			return modifiers;
		}

		int16_t AxisOf(float value, bool trigger) {
			// The translator takes the dead zone off, so it is put on here and a script
			// reads the number it asked for.
			const float wanted = std::clamp(value, trigger ? 0.0f : -1.0f, 1.0f);
			if (wanted == 0.0f) return 0;
			const float raw =
				trigger ? wanted
						: std::copysign(AXIS_DEADZONE + std::abs(wanted) * (1.0f - AXIS_DEADZONE), wanted);
			return static_cast<int16_t>(std::lround(raw * 32767.0f));
		}

		uint8_t PadButtonOf(KeyCode code) {
			switch (code) {
			case KeyCode::ButtonA:
				return SDL_GAMEPAD_BUTTON_SOUTH;
			case KeyCode::ButtonB:
				return SDL_GAMEPAD_BUTTON_EAST;
			case KeyCode::ButtonX:
				return SDL_GAMEPAD_BUTTON_WEST;
			case KeyCode::ButtonY:
				return SDL_GAMEPAD_BUTTON_NORTH;
			case KeyCode::ButtonL1:
				return SDL_GAMEPAD_BUTTON_LEFT_SHOULDER;
			case KeyCode::ButtonR1:
				return SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER;
			case KeyCode::ButtonL3:
				return SDL_GAMEPAD_BUTTON_LEFT_STICK;
			case KeyCode::ButtonR3:
				return SDL_GAMEPAD_BUTTON_RIGHT_STICK;
			case KeyCode::ButtonStart:
				return SDL_GAMEPAD_BUTTON_START;
			case KeyCode::ButtonSelect:
				return SDL_GAMEPAD_BUTTON_BACK;
			case KeyCode::DPadUp:
				return SDL_GAMEPAD_BUTTON_DPAD_UP;
			case KeyCode::DPadDown:
				return SDL_GAMEPAD_BUTTON_DPAD_DOWN;
			case KeyCode::DPadLeft:
				return SDL_GAMEPAD_BUTTON_DPAD_LEFT;
			case KeyCode::DPadRight:
				return SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
			default:
				return SDL_GAMEPAD_BUTTON_COUNT;
			}
		}
	}

	bool KnowsKey(std::string_view name) {
		const std::string text(name);
		return SDL_GetKeyFromName(text.c_str()) != SDLK_UNKNOWN ||
			   SDL_GetScancodeFromName(text.c_str()) != SDL_SCANCODE_UNKNOWN;
	}

	bool BuildAutomationEvent(
		const InputAutomationEvent &input,
		const AutomationSurface &surface,
		core::Vector2 &pointer,
		SDL_Event &event
	) {
		event = {};
		event.common.timestamp = SDL_GetTicksNS();
		switch (input.Kind) {
		case InputAutomationKind::MouseMove: {
			core::Vector2 to{input.X, input.Y};
			event.type = SDL_EVENT_MOUSE_MOTION;
			event.motion.windowID = surface.Window;
			if (input.Relative) {
				// The motion is whole even where the pointer meets the edge.
				event.motion.xrel = input.X;
				event.motion.yrel = input.Y;
				to = {
					std::clamp(pointer.X + input.X, 0.0f, std::max(0.0f, surface.Size.X - 1.0f)),
					std::clamp(pointer.Y + input.Y, 0.0f, std::max(0.0f, surface.Size.Y - 1.0f)),
				};
			} else {
				event.motion.xrel = input.X - pointer.X;
				event.motion.yrel = input.Y - pointer.Y;
			}
			event.motion.x = to.X;
			event.motion.y = to.Y;
			pointer = to;
			return true;
		}
		case InputAutomationKind::MouseButton: {
			const bool down = input.State != InputAutomationState::Up;
			event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
			event.button.windowID = surface.Window;
			event.button.button = input.Button == "right"	 ? SDL_BUTTON_RIGHT
								  : input.Button == "middle" ? SDL_BUTTON_MIDDLE
															 : SDL_BUTTON_LEFT;
			event.button.down = down;
			event.button.clicks = 1;
			event.button.x = input.X;
			event.button.y = input.Y;
			return true;
		}
		case InputAutomationKind::MouseWheel:
			event.type = SDL_EVENT_MOUSE_WHEEL;
			event.wheel.windowID = surface.Window;
			event.wheel.y = input.Wheel;
			return true;
		case InputAutomationKind::Key: {
			const bool down = input.State != InputAutomationState::Up;
			event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
			event.key.windowID = surface.Window;
			SDL_Keymod modifiers = ModifiersOf(input);
			if (input.Code != KeyCode::Unknown) {
				event.key.key = KeycodeOf(input.Code);
			} else {
				event.key.key = SDL_GetKeyFromName(input.Key.c_str());
				event.key.scancode = SDL_GetScancodeFromName(input.Key.c_str());
			}
			if (event.key.scancode == SDL_SCANCODE_UNKNOWN)
				event.key.scancode = SDL_GetScancodeFromKey(event.key.key, &modifiers);
			if (event.key.key == SDLK_UNKNOWN)
				event.key.key = SDL_GetKeyFromScancode(event.key.scancode, modifiers, true);
			event.key.mod = down ? modifiers : SDL_KMOD_NONE;
			event.key.down = down;
			return event.key.key != SDLK_UNKNOWN;
		}
		case InputAutomationKind::Text:
			event.type = SDL_EVENT_TEXT_INPUT;
			event.text.windowID = surface.Window;
			event.text.text = input.Text.c_str();
			return true;
		case InputAutomationKind::GamepadButton:
		case InputAutomationKind::GamepadAxis:
			break;
		}
		return false;
	}

	void BuildAutomationTouch(
		const scene::TouchAutomationEvent &input, const AutomationSurface &surface, SDL_Event &event
	) {
		event = {};
		event.common.timestamp = SDL_GetTicksNS();
		switch (input.Phase) {
		case scene::TouchAutomationPhase::Tap:
		case scene::TouchAutomationPhase::Down:
			event.type = SDL_EVENT_FINGER_DOWN;
			break;
		case scene::TouchAutomationPhase::Move:
			event.type = SDL_EVENT_FINGER_MOTION;
			break;
		case scene::TouchAutomationPhase::Up:
			event.type = SDL_EVENT_FINGER_UP;
			break;
		}
		event.tfinger.touchID = AUTOMATION_TOUCH;
		event.tfinger.fingerID = AUTOMATION_FINGER + input.Finger;
		event.tfinger.x = surface.Size.X > 0.0f ? input.X / surface.Size.X : 0.0f;
		event.tfinger.y = surface.Size.Y > 0.0f ? input.Y / surface.Size.Y : 0.0f;
		event.tfinger.pressure = event.type == SDL_EVENT_FINGER_UP ? 0.0f : 1.0f;
		event.tfinger.windowID = surface.Window;
	}

	size_t AutomationDriver::Drive(
		ecs::Store &store,
		const AutomationSurface &surface,
		core::Vector2 pointer,
		scene::AutomationRefusal blocked,
		const Sink &sink
	) {
		scene::AutomationState &state = scene::EnsureAutomation(store);
		if (World != store.Identity()) {
			// What was held was held in the world before.
			if (World != 0) LetGo(sink);
			World = store.Identity();
			SeenWithdrawals = state.Withdrawals();
		}
		state.Host(surface.Size, blocked);
		if (SeenWithdrawals != state.Withdrawals()) {
			SeenWithdrawals = state.Withdrawals();
			LetGo(sink);
		}
		if (state.Waiting() == 0) return 0;

		ENGINE_PROFILE("automation");
		const std::vector<scene::AutomationEntry> due = state.TakeDue(store.Time().Tick);
		for (const scene::AutomationEntry &entry : due) {
			SDL_Event event;
			if (const auto *finger = std::get_if<scene::TouchAutomationEvent>(&entry.What)) {
				BuildAutomationTouch(*finger, surface, event);
				sink.Feed(event);
				continue;
			}
			InputAutomationEvent input = std::get<InputAutomationEvent>(entry.What);
			if (input.Kind == InputAutomationKind::GamepadButton ||
				input.Kind == InputAutomationKind::GamepadAxis) {
				Pad(input, sink);
				continue;
			}
			// A press lands where the pointer is.
			if (input.Kind == InputAutomationKind::MouseButton) {
				input.X = pointer.X;
				input.Y = pointer.Y;
			}
			if (BuildAutomationEvent(input, surface, pointer, event)) sink.Feed(event);
		}
		return due.size();
	}

	void AutomationDriver::Pad(const InputAutomationEvent &input, const Sink &sink) {
		SDL_Event event{};
		event.common.timestamp = SDL_GetTicksNS();
		if (!PadConnected) {
			PadConnected = true;
			event.type = SDL_EVENT_GAMEPAD_ADDED;
			event.gdevice.which = AUTOMATION_PAD;
			sink.Feed(event);
		}
		const auto axis = [&](SDL_GamepadAxis which, float value, bool trigger) {
			event = {};
			event.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
			event.common.timestamp = SDL_GetTicksNS();
			event.gaxis.which = AUTOMATION_PAD;
			event.gaxis.axis = static_cast<uint8_t>(which);
			event.gaxis.value = AxisOf(value, trigger);
			sink.Feed(event);
		};
		if (input.Kind == InputAutomationKind::GamepadAxis) {
			if (input.Code == KeyCode::ButtonL2) return axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, input.X, true);
			if (input.Code == KeyCode::ButtonR2) return axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, input.X, true);
			const bool right = input.Code == KeyCode::Thumbstick2;
			axis(right ? SDL_GAMEPAD_AXIS_RIGHTX : SDL_GAMEPAD_AXIS_LEFTX, input.X, false);
			axis(right ? SDL_GAMEPAD_AXIS_RIGHTY : SDL_GAMEPAD_AXIS_LEFTY, input.Y, false);
			return;
		}
		const bool down = input.State != InputAutomationState::Up;
		// A trigger is a button through its axis, as on a real pad.
		if (input.Code == KeyCode::ButtonL2) return axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, down, true);
		if (input.Code == KeyCode::ButtonR2) return axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, down, true);
		event = {};
		event.common.timestamp = SDL_GetTicksNS();
		event.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
		event.gbutton.which = AUTOMATION_PAD;
		event.gbutton.button = PadButtonOf(input.Code);
		event.gbutton.down = down;
		if (event.gbutton.button != SDL_GAMEPAD_BUTTON_COUNT) sink.Feed(event);
	}

	void AutomationDriver::LetGo(const Sink &sink) {
		sink.Cancel();
		if (!PadConnected) return;
		PadConnected = false;
		SDL_Event event{};
		event.type = SDL_EVENT_GAMEPAD_REMOVED;
		event.gdevice.which = AUTOMATION_PAD;
		sink.Feed(event);
	}

	void AutomationDriver::Leave(ecs::Store &store, const Sink &sink) {
		if (World != store.Identity()) return;
		scene::EnsureAutomation(store).Host({}, scene::AutomationRefusal::NoHost);
		Leave(sink);
	}

	void AutomationDriver::Leave(const Sink &sink) {
		if (World != 0) LetGo(sink);
		World = 0;
	}
}
