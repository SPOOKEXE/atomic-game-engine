#include "Axis.hpp"

#include <engine/core/Log.hpp>
#include <engine/input/Translate.hpp>

#include <SDL3/SDL_gamepad.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numbers>
#include <utility>

namespace engine::input {

	using scene::ControllerAxis;
	using scene::ControllerButton;
	using scene::KeyCode;
	using scene::MouseButton;

	KeyCode KeyOf(SDL_Keycode code) {
		// **A switch and not a table indexed by keycode.** SDL's keycodes are not
		// dense - the letters are their ASCII values and the function keys are up
		// past 0x40000000 - so an array would be four gigabytes or a hash. A
		// switch compiles to a jump table over the dense run and compares over the
		// rest, which is what a compiler is for.
		switch (code) {
		case SDLK_A:
			return KeyCode::A;
		case SDLK_B:
			return KeyCode::B;
		case SDLK_C:
			return KeyCode::C;
		case SDLK_D:
			return KeyCode::D;
		case SDLK_E:
			return KeyCode::E;
		case SDLK_F:
			return KeyCode::F;
		case SDLK_G:
			return KeyCode::G;
		case SDLK_H:
			return KeyCode::H;
		case SDLK_I:
			return KeyCode::I;
		case SDLK_J:
			return KeyCode::J;
		case SDLK_K:
			return KeyCode::K;
		case SDLK_L:
			return KeyCode::L;
		case SDLK_M:
			return KeyCode::M;
		case SDLK_N:
			return KeyCode::N;
		case SDLK_O:
			return KeyCode::O;
		case SDLK_P:
			return KeyCode::P;
		case SDLK_Q:
			return KeyCode::Q;
		case SDLK_R:
			return KeyCode::R;
		case SDLK_S:
			return KeyCode::S;
		case SDLK_T:
			return KeyCode::T;
		case SDLK_U:
			return KeyCode::U;
		case SDLK_V:
			return KeyCode::V;
		case SDLK_W:
			return KeyCode::W;
		case SDLK_X:
			return KeyCode::X;
		case SDLK_Y:
			return KeyCode::Y;
		case SDLK_Z:
			return KeyCode::Z;

		case SDLK_0:
			return KeyCode::Zero;
		case SDLK_1:
			return KeyCode::One;
		case SDLK_2:
			return KeyCode::Two;
		case SDLK_3:
			return KeyCode::Three;
		case SDLK_4:
			return KeyCode::Four;
		case SDLK_5:
			return KeyCode::Five;
		case SDLK_6:
			return KeyCode::Six;
		case SDLK_7:
			return KeyCode::Seven;
		case SDLK_8:
			return KeyCode::Eight;
		case SDLK_9:
			return KeyCode::Nine;

		case SDLK_SPACE:
			return KeyCode::Space;
		case SDLK_RETURN:
			return KeyCode::Return;
		case SDLK_ESCAPE:
			return KeyCode::Escape;
		case SDLK_BACKSPACE:
			return KeyCode::Backspace;
		case SDLK_TAB:
			return KeyCode::Tab;
		case SDLK_LSHIFT:
			return KeyCode::LeftShift;
		case SDLK_RSHIFT:
			return KeyCode::RightShift;
		case SDLK_LCTRL:
			return KeyCode::LeftControl;
		case SDLK_RCTRL:
			return KeyCode::RightControl;
		case SDLK_LALT:
			return KeyCode::LeftAlt;
		case SDLK_RALT:
			return KeyCode::RightAlt;

		case SDLK_UP:
			return KeyCode::Up;
		case SDLK_DOWN:
			return KeyCode::Down;
		case SDLK_LEFT:
			return KeyCode::Left;
		case SDLK_RIGHT:
			return KeyCode::Right;

		case SDLK_F1:
			return KeyCode::F1;
		case SDLK_F2:
			return KeyCode::F2;
		case SDLK_F3:
			return KeyCode::F3;
		case SDLK_F4:
			return KeyCode::F4;
		case SDLK_F5:
			return KeyCode::F5;
		case SDLK_F6:
			return KeyCode::F6;
		case SDLK_F7:
			return KeyCode::F7;
		case SDLK_F8:
			return KeyCode::F8;
		case SDLK_F9:
			return KeyCode::F9;
		case SDLK_F10:
			return KeyCode::F10;
		case SDLK_F11:
			return KeyCode::F11;
		case SDLK_F12:
			return KeyCode::F12;
		case SDLK_SLASH:
			return KeyCode::Slash;
		case SDLK_SEMICOLON:
			return KeyCode::Semicolon;
		case SDLK_APOSTROPHE:
			return KeyCode::Quote;
		case SDLK_COMMA:
			return KeyCode::Comma;
		case SDLK_PERIOD:
			return KeyCode::Period;
		case SDLK_MINUS:
			return KeyCode::Minus;
		case SDLK_EQUALS:
			return KeyCode::Equals;
		case SDLK_LEFTBRACKET:
			return KeyCode::LeftBracket;
		case SDLK_RIGHTBRACKET:
			return KeyCode::RightBracket;
		case SDLK_BACKSLASH:
			return KeyCode::BackSlash;
		case SDLK_GRAVE:
			return KeyCode::Backquote;
		case SDLK_INSERT:
			return KeyCode::Insert;
		case SDLK_DELETE:
			return KeyCode::Delete;
		case SDLK_HOME:
			return KeyCode::Home;
		case SDLK_END:
			return KeyCode::End;
		case SDLK_PAGEUP:
			return KeyCode::PageUp;
		case SDLK_PAGEDOWN:
			return KeyCode::PageDown;

		default:
			break;
		}
		return KeyCode::Unknown;
	}

	namespace {
		std::string BoundedText(const char *text) {
			if (text == nullptr) {
				return {};
			}

			size_t bytes = 0;
			while (bytes < TextComposition::MAXIMUM_BYTES && text[bytes] != '\0') {
				bytes++;
			}

			// A platform event is UTF-8. Do not retain the leading bytes of a
			// codepoint that crossed the budget, because the shaper must never see
			// a preedit corrupted only by this safety cap.
			size_t complete = 0;
			for (size_t offset = 0; offset < bytes;) {
				const uint8_t first = static_cast<uint8_t>(text[offset]);
				const size_t width = first < 0x80u				? 1
									 : (first & 0xE0u) == 0xC0u ? 2
									 : (first & 0xF0u) == 0xE0u ? 3
									 : (first & 0xF8u) == 0xF0u ? 4
																: 1;
				if (offset + width > bytes) {
					break;
				}
				complete = offset + width;
				offset += width;
			}
			return std::string(text, complete);
		}

		ControllerButton GamepadButtonOf(uint8_t button) {
			switch (button) {
			case SDL_GAMEPAD_BUTTON_SOUTH:
				return ControllerButton::A;
			case SDL_GAMEPAD_BUTTON_EAST:
				return ControllerButton::B;
			case SDL_GAMEPAD_BUTTON_WEST:
				return ControllerButton::X;
			case SDL_GAMEPAD_BUTTON_NORTH:
				return ControllerButton::Y;
			case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
				return ControllerButton::LeftShoulder;
			case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
				return ControllerButton::RightShoulder;
			case SDL_GAMEPAD_BUTTON_LEFT_STICK:
				return ControllerButton::LeftStick;
			case SDL_GAMEPAD_BUTTON_RIGHT_STICK:
				return ControllerButton::RightStick;
			case SDL_GAMEPAD_BUTTON_START:
				return ControllerButton::Start;
			case SDL_GAMEPAD_BUTTON_BACK:
				return ControllerButton::Select;
			case SDL_GAMEPAD_BUTTON_DPAD_UP:
				return ControllerButton::DPadUp;
			case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
				return ControllerButton::DPadDown;
			case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
				return ControllerButton::DPadLeft;
			case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
				return ControllerButton::DPadRight;
			default:
				return ControllerButton::Count;
			}
		}

		ControllerAxis GamepadAxisOf(uint8_t axis) {
			switch (axis) {
			case SDL_GAMEPAD_AXIS_LEFTX:
				return ControllerAxis::LeftX;
			case SDL_GAMEPAD_AXIS_LEFTY:
				return ControllerAxis::LeftY;
			case SDL_GAMEPAD_AXIS_RIGHTX:
				return ControllerAxis::RightX;
			case SDL_GAMEPAD_AXIS_RIGHTY:
				return ControllerAxis::RightY;
			case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
				return ControllerAxis::LeftTrigger;
			case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
				return ControllerAxis::RightTrigger;
			default:
				return ControllerAxis::Count;
			}
		}

		// The mouse button an SDL index names, or `Count` for one this engine has
		// no name for. Side buttons exist and are not exposed, because a name that
		// mapped to nothing would be offering completion for a button no test has
		// ever pressed.
		MouseButton ButtonOf(uint8_t index) {
			switch (index) {
			case SDL_BUTTON_LEFT:
				return MouseButton::Left;
			case SDL_BUTTON_RIGHT:
				return MouseButton::Right;
			case SDL_BUTTON_MIDDLE:
				return MouseButton::Middle;
			default:
				break;
			}
			return MouseButton::Count;
		}
	}

	void Translator::BeginFrame() {
		Adapter.BeginFrame();
		// **The bits are rolled and the deltas are cleared, and those are two
		// different operations.** A key that is down stays down across frames and
		// its *edge* is the difference from last frame; a mouse delta is only ever
		// this frame's, so carrying it would make a camera keep turning after the
		// mouse stopped.
		Current.Previous = Current.Down;
		Current.PreviousButtons = Current.Buttons;

		// **Focus is rolled with the other two rather than derived where it is
		// read**, because `UserInputService.WindowFocused` is an edge and an edge
		// is the difference between two frames. Nothing else in this module needs
		// it; `scene::InputState::WasFocusGained` is what does.
		Current.PreviousFocused = Current.Focused;

		// The same rule once more, for the edge a place watches to swap "press E"
		// for "click here". **Rolled here and not on the event that changes it**,
		// so several events in one frame produce at most one change: a player who
		// moved the mouse and then typed has changed device once as far as a
		// script is concerned.
		Current.PreviousLastSource = Current.LastSource;

		Current.MouseDelta = {};
		Current.WheelDelta = 0.0f;

		for (scene::ControllerSlot &slot : ControllerCurrent.Slots) {
			slot.PreviousButtons = slot.Buttons;
			slot.PreviousConnected = slot.Connected;
			slot.PressedButtons = 0;
			std::copy(std::begin(slot.Axes), std::end(slot.Axes), std::begin(slot.PreviousAxes));
		}

		// A delta like the two above it: a character was typed once, and there
		// is no previous value for it to be an edge against.
		Typed.clear();
	}

	void Translator::EnablePresentationInput() {
		PresentationEnabled = true;
		ConsumePresentation();
	}

	scene::ControllerState Translator::ControllersForPresentation() const {
		scene::ControllerState controllers = ControllerCurrent;
		for (size_t index = 0; index < scene::MAX_CONTROLLERS; index++) {
			const uint32_t pressed = PresentationPending.PressedControllerButtons[index];
			controllers.Slots[index].Buttons |= pressed;
			controllers.Slots[index].PreviousButtons = controllers.Slots[index].Buttons & ~pressed;
		}
		return controllers;
	}

	bool Translator::PrimaryDownForPresentation() const {
		return !PrimarySuppressedUntilRelease && !PresentationPending.PointerOverflowed && PrimaryHeld();
	}

	bool Translator::PrimaryHeld() const {
		return Current.IsButtonDown(MouseButton::Left);
	}

	void Translator::QueuePrimarySample(PrimaryPointerSample sample) {
		if (!PresentationEnabled || PresentationPending.PointerOverflowed) return;
		auto &samples = PresentationPending.PrimarySamples;
		if (sample.Motion && !samples.empty() && samples.back().Motion &&
			samples.back().Finger == sample.Finger) {
			samples.back() = sample;
			return;
		}
		if (samples.size() < PresentationInput::MAXIMUM_PRIMARY_SAMPLES) {
			samples.push_back(sample);
			return;
		}
		// A hidden or resizing window may accumulate events for arbitrarily long.
		// Cancel each held press once and ignore further samples until draw.
		CancelPointers(true);
		PresentationPending.PointerOverflowed = true;
		PrimarySuppressedUntilRelease = PrimaryHeld() || (sample.Finger == 0 && sample.Down);
		for (TouchContact &contact : Contacts)
			contact.Suppressed = contact.Active;
	}

	// Replaces the queued samples with one cancellation for each pointer that
	// had any or is held, so whatever a router was told comes to an end.
	void Translator::CancelPointers(bool mouse) {
		auto &samples = PresentationPending.PrimarySamples;
		std::vector<PrimaryPointerSample> cancelled;
		const auto cancel = [&](uint32_t finger, core::Vector2 at) {
			for (const PrimaryPointerSample &queued : cancelled)
				if (queued.Finger == finger) return;
			cancelled.push_back(PrimaryPointerSample{at, false, true, false, false, finger});
		};
		if (mouse) cancel(0, Current.MousePosition);
		for (const PrimaryPointerSample &sample : samples)
			if (sample.Finger != 0) cancel(sample.Finger, sample.Position);
		for (const TouchContact &contact : Contacts)
			if (contact.Active) cancel(contact.Contact, contact.Position);
		samples = std::move(cancelled);
	}

	void Translator::QueueEdit(PresentationEditEvent event) {
		if (!PresentationEnabled || PresentationPending.EditsOverflowed) return;
		auto &pending = PresentationPending;
		if (pending.Edits.size() >= PresentationInput::MAXIMUM_EDIT_EVENTS ||
			event.Text.size() > PresentationInput::MAXIMUM_TEXT_BYTES - pending.TextBytes) {
			// Drop the whole edit batch rather than deliver a partial UTF-8 commit
			// or a key without the text that preceded it.
			pending.Edits.clear();
			pending.TextBytes = 0;
			pending.EditsOverflowed = true;
			return;
		}
		pending.TextBytes += event.Text.size();
		pending.Edits.push_back(std::move(event));
	}

	void Translator::ConsumePresentation() {
		if (PresentationPending.PointerOverflowed && PrimaryHeld()) {
			PrimarySuppressedUntilRelease = true;
		}
		PresentationPending.KeyPresses.clear();
		PresentationPending.PressedControllerButtons.fill(0);
		PresentationPending.Edits.clear();
		PresentationPending.TextBytes = 0;
		PresentationPending.WheelDelta = 0.0f;
		PresentationPending.PrimarySamples.clear();
		PresentationPending.PointerOverflowed = false;
		PresentationPending.EditsOverflowed = false;
		PresentationPending.KeysOverflowed = false;
	}

	bool Translator::HandleEvent(const SDL_Event &event) {
		return HandleEventFrom(event, false);
	}

	bool Translator::HandleSyntheticEvent(const SDL_Event &event) {
		return HandleEventFrom(event, true);
	}

	bool Translator::HandleEventFrom(const SDL_Event &event, const bool synthetic) {
		const size_t before = PadOf(event);
		const bool handled = Translate(event, synthetic);
		// A pad that has just left is still at the place it had.
		const size_t pad = before != scene::MAX_CONTROLLERS ? before : PadOf(event);
		Adapter.Observe(event, synthetic, pad, ControllerCurrent);
		return handled;
	}

	size_t Translator::PadOf(const SDL_Event &event) const {
		// Every pad event begins with the same three fields.
		const bool joystick =
			event.type >= SDL_EVENT_JOYSTICK_AXIS_MOTION && event.type <= SDL_EVENT_JOYSTICK_UPDATE_COMPLETE;
		const bool gamepad = event.type >= SDL_EVENT_GAMEPAD_AXIS_MOTION &&
							 event.type <= SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED;
		if ((!joystick && !gamepad) || event.jdevice.which == 0) return scene::MAX_CONTROLLERS;
		const auto *found = std::ranges::find(ControllerIds, event.jdevice.which);
		return static_cast<size_t>(found - std::begin(ControllerIds));
	}

	bool Translator::Translate(const SDL_Event &event, const bool synthetic) {
		auto findSlot = [this](uint32_t id) -> size_t {
			for (size_t index = 0; index < scene::MAX_CONTROLLERS; index++) {
				if (ControllerIds[index] == id) {
					return index;
				}
			}
			return scene::MAX_CONTROLLERS;
		};
		auto connect = [this, &findSlot](uint32_t id, bool mapped) -> size_t {
			size_t slot = findSlot(id);
			if (slot == scene::MAX_CONTROLLERS) {
				for (size_t index = 0; index < scene::MAX_CONTROLLERS; index++) {
					if (ControllerIds[index] == 0) {
						slot = index;
						ControllerIds[index] = id;
						break;
					}
				}
			}
			if (slot != scene::MAX_CONTROLLERS) {
				ControllerCurrent.Slots[slot].Connected = true;
				ControllerCurrent.Slots[slot].Mapped = mapped || ControllerCurrent.Slots[slot].Mapped;
			}
			return slot;
		};

		switch (event.type) {
		case SDL_EVENT_GAMEPAD_ADDED:
			return connect(event.gdevice.which, true) != scene::MAX_CONTROLLERS;
		case SDL_EVENT_JOYSTICK_ADDED:
			return connect(event.jdevice.which, false) != scene::MAX_CONTROLLERS;
		case SDL_EVENT_GAMEPAD_REMOVED:
		case SDL_EVENT_JOYSTICK_REMOVED: {
			const uint32_t id =
				event.type == SDL_EVENT_GAMEPAD_REMOVED ? event.gdevice.which : event.jdevice.which;
			const size_t slot = findSlot(id);
			if (slot == scene::MAX_CONTROLLERS) return false;
			ControllerCurrent.Slots[slot].Buttons = 0;
			std::fill(
				std::begin(ControllerCurrent.Slots[slot].Axes),
				std::end(ControllerCurrent.Slots[slot].Axes),
				0.0f
			);
			ControllerCurrent.Slots[slot].Connected = false;
			ControllerCurrent.Slots[slot].Mapped = false;
			ControllerIds[slot] = 0;
			return true;
		}
		case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
		case SDL_EVENT_GAMEPAD_BUTTON_UP: {
			const size_t slot = findSlot(event.gbutton.which);
			const ControllerButton button = GamepadButtonOf(event.gbutton.button);
			if (slot == scene::MAX_CONTROLLERS || button == ControllerButton::Count) return false;
			const uint32_t bit = 1u << static_cast<uint8_t>(button);
			if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
				if ((ControllerCurrent.Slots[slot].Buttons & bit) == 0) {
					ControllerCurrent.Slots[slot].PressedButtons |= bit;
					if (PresentationEnabled) PresentationPending.PressedControllerButtons[slot] |= bit;
				}
				ControllerCurrent.Slots[slot].Buttons |= bit;
			} else {
				ControllerCurrent.Slots[slot].Buttons &= ~bit;
			}
			Current.LastSource =
				static_cast<scene::InputSource>(static_cast<uint8_t>(scene::InputSource::Gamepad1) + slot);
			return true;
		}
		case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
			const size_t slot = findSlot(event.gaxis.which);
			const ControllerAxis axis = GamepadAxisOf(event.gaxis.axis);
			if (slot == scene::MAX_CONTROLLERS || axis == ControllerAxis::Count) return false;
			const bool trigger = axis == ControllerAxis::LeftTrigger || axis == ControllerAxis::RightTrigger;
			const size_t axisIndex = static_cast<size_t>(axis);
			const float normalized = AxisValue(event.gaxis.value, trigger);
			if (ControllerCurrent.Slots[slot].Axes[axisIndex] == normalized) return false;
			ControllerCurrent.Slots[slot].Axes[axisIndex] = normalized;
			if (trigger) {
				const ControllerButton button = axis == ControllerAxis::LeftTrigger
													? ControllerButton::LeftTrigger
													: ControllerButton::RightTrigger;
				const uint32_t bit = 1u << static_cast<uint8_t>(button);
				if (ControllerCurrent.Slots[slot].Axes[axisIndex] >= 0.5f) {
					if ((ControllerCurrent.Slots[slot].Buttons & bit) == 0) {
						ControllerCurrent.Slots[slot].PressedButtons |= bit;
						if (PresentationEnabled) PresentationPending.PressedControllerButtons[slot] |= bit;
					}
					ControllerCurrent.Slots[slot].Buttons |= bit;
				} else {
					ControllerCurrent.Slots[slot].Buttons &= ~bit;
				}
			}
			Current.LastSource =
				static_cast<scene::InputSource>(static_cast<uint8_t>(scene::InputSource::Gamepad1) + slot);
			return true;
		}
		case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
		case SDL_EVENT_JOYSTICK_BUTTON_UP: {
			const size_t slot = findSlot(event.jbutton.which);
			if (slot == scene::MAX_CONTROLLERS || ControllerCurrent.Slots[slot].Mapped ||
				event.jbutton.button >= static_cast<uint8_t>(ControllerButton::Count))
				return false;
			const uint32_t bit = 1u << event.jbutton.button;
			if (event.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN) {
				if ((ControllerCurrent.Slots[slot].Buttons & bit) == 0) {
					ControllerCurrent.Slots[slot].PressedButtons |= bit;
					if (PresentationEnabled) PresentationPending.PressedControllerButtons[slot] |= bit;
				}
				ControllerCurrent.Slots[slot].Buttons |= bit;
			} else {
				ControllerCurrent.Slots[slot].Buttons &= ~bit;
			}
			Current.LastSource =
				static_cast<scene::InputSource>(static_cast<uint8_t>(scene::InputSource::Gamepad1) + slot);
			return true;
		}
		case SDL_EVENT_JOYSTICK_AXIS_MOTION: {
			const size_t slot = findSlot(event.jaxis.which);
			if (slot == scene::MAX_CONTROLLERS || ControllerCurrent.Slots[slot].Mapped ||
				event.jaxis.axis >= static_cast<uint8_t>(ControllerAxis::Count))
				return false;
			const float normalized = AxisValue(event.jaxis.value);
			if (ControllerCurrent.Slots[slot].Axes[event.jaxis.axis] == normalized) return false;
			ControllerCurrent.Slots[slot].Axes[event.jaxis.axis] = normalized;
			Current.LastSource =
				static_cast<scene::InputSource>(static_cast<uint8_t>(scene::InputSource::Gamepad1) + slot);
			return true;
		}
		case SDL_EVENT_JOYSTICK_HAT_MOTION: {
			const size_t slot = findSlot(event.jhat.which);
			if (slot == scene::MAX_CONTROLLERS || ControllerCurrent.Slots[slot].Mapped || event.jhat.hat != 0)
				return false;
			constexpr uint32_t HAT_BITS = (1u << static_cast<uint8_t>(ControllerButton::DPadUp)) |
										  (1u << static_cast<uint8_t>(ControllerButton::DPadDown)) |
										  (1u << static_cast<uint8_t>(ControllerButton::DPadLeft)) |
										  (1u << static_cast<uint8_t>(ControllerButton::DPadRight));
			auto &controller = ControllerCurrent.Slots[slot];
			const uint32_t before = controller.Buttons;
			auto &buttons = controller.Buttons;
			buttons &= ~HAT_BITS;
			if ((event.jhat.value & SDL_HAT_UP) != 0)
				buttons |= 1u << static_cast<uint8_t>(ControllerButton::DPadUp);
			if ((event.jhat.value & SDL_HAT_DOWN) != 0)
				buttons |= 1u << static_cast<uint8_t>(ControllerButton::DPadDown);
			if ((event.jhat.value & SDL_HAT_LEFT) != 0)
				buttons |= 1u << static_cast<uint8_t>(ControllerButton::DPadLeft);
			if ((event.jhat.value & SDL_HAT_RIGHT) != 0)
				buttons |= 1u << static_cast<uint8_t>(ControllerButton::DPadRight);
			controller.PressedButtons |= buttons & ~before;
			if (PresentationEnabled) PresentationPending.PressedControllerButtons[slot] |= buttons & ~before;
			Current.LastSource =
				static_cast<scene::InputSource>(static_cast<uint8_t>(scene::InputSource::Gamepad1) + slot);
			return true;
		}
		case SDL_EVENT_KEY_DOWN:
		case SDL_EVENT_KEY_UP: {
			// **A repeat is not an edge.** SDL sends key-down again while a key is
			// held, and setting the bit again is harmless - but it is worth
			// skipping rather than relying on that, because a future edge derived
			// from anything other than the two bitsets would fire once per repeat.
			if (event.key.repeat != 0) {
				return false;
			}

			const KeyCode key = KeyOf(event.key.key);
			if (key == KeyCode::Unknown) {
				// **`KeyCode` only names keys this engine can produce**, which is
				// `scene/Input.hpp`'s rule, so dropping the event is right. What
				// was missing is any way to tell: a script that cannot see a key
				// the player can see on their keyboard is a bug report with no
				// evidence in it, and the SDL keycode here is the thing somebody
				// would add to the switch above.
				ENGINE_DEBUG("SDL keycode {} has no scene::KeyCode; the event is dropped", event.key.key);
				return false;
			}
			auto &sourceKeys = synthetic ? SyntheticKeys : PhysicalKeys;
			sourceKeys.Set(key, event.type == SDL_EVENT_KEY_DOWN);
			const bool down = PhysicalKeys.Has(key) || SyntheticKeys.Has(key);
			if (PresentationEnabled && down && !Current.Down.Has(key)) {
				if (!PresentationPending.KeysOverflowed) {
					if (PresentationPending.KeyPresses.size() < PresentationInput::MAXIMUM_KEY_PRESSES) {
						PresentationPending.KeyPresses.push_back(key);
					} else {
						PresentationPending.KeyPresses.clear();
						PresentationPending.KeysOverflowed = true;
					}
				}
				PresentationEditEvent edit;
				switch (key) {
				case KeyCode::Backspace:
					edit.Kind = PresentationEditKind::Backspace;
					QueueEdit(std::move(edit));
					break;
				case KeyCode::Return:
					edit.Kind = PresentationEditKind::Submit;
					QueueEdit(std::move(edit));
					break;
				case KeyCode::Left:
				case KeyCode::Right:
					edit.Kind = key == KeyCode::Left ? PresentationEditKind::CaretLeft
													 : PresentationEditKind::CaretRight;
					edit.Extend =
						Current.Down.Has(KeyCode::LeftShift) || Current.Down.Has(KeyCode::RightShift);
					QueueEdit(std::move(edit));
					break;
				default:
					break;
				}
			}
			Current.Down.Set(key, down);

			// **Set on the release as well as the press**, because letting go of
			// a key is the keyboard speaking too - a place that swapped its
			// prompts on the press and swapped them back on the release would
			// flicker every time somebody walked.
			Current.LastSource = scene::InputSource::Keyboard;
			return true;
		}

		case SDL_EVENT_TEXT_INPUT:
			// **Appended whole, because one byte is not one character.** SDL
			// hands over the composed UTF-8 a keystroke produced - one byte for
			// `a`, two for `é`, four for an emoji, and more than one character
			// at once when an input method commits a word - so anything here
			// that took a byte at a time, or assumed one event was one letter,
			// would cut a codepoint in half the first time somebody typed in
			// their own language.
			//
			// **Accumulated rather than assigned**, for `MouseDelta`'s reason:
			// several of these arrive in a frame and the text is all of them.
			//
			// **A key event with this in the same frame is not a duplicate.**
			// `SDL_EVENT_KEY_DOWN` says which key moved and this says what it
			// spelled; a game reads the first for movement and a text box reads
			// the second, and the layout is the whole of the difference between
			// them.
			//
			// **SDL sends none of these until a host calls `SDL_StartTextInput`
			// on the window**, which is the platform's rule rather than this
			// module's: text input is what raises an on-screen keyboard and
			// starts composition, so it is off until something says it is
			// wanted. `client::Client` asks while a `TextBox` has the keyboard,
			// so this case runs for exactly as long as somebody is typing.
			Typed += event.text.text;
			if (PresentationEnabled)
				QueueEdit(PresentationEditEvent{PresentationEditKind::Text, event.text.text});
			Preedit.clear();
			PreeditStart = -1;
			PreeditLength = -1;
			PreeditRevision++;
			Current.LastSource = scene::InputSource::Keyboard;
			return true;

		case SDL_EVENT_TEXT_EDITING:
			// **Assigned rather than accumulated.** Each SDL editing event names
			// the complete candidate currently being composed; appending would show
			// every intermediate spelling beside the final one.
			Preedit = BoundedText(event.edit.text);
			PreeditStart = event.edit.start;
			PreeditLength = event.edit.length;
			PreeditRevision++;
			Current.LastSource = scene::InputSource::Keyboard;
			return true;

		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP: {
			// SDL's mouse emulation of the first finger. The finger itself is
			// handled below, so the emulated click would be the same touch twice.
			if (event.button.which == SDL_TOUCH_MOUSEID) return false;
			const MouseButton button = ButtonOf(event.button.button);
			if (button == MouseButton::Count) {
				// Three buttons are named and a mouse may have eight.
				ENGINE_DEBUG("SDL mouse button {} is not one of the three named", event.button.button);
				return false;
			}
			const uint8_t bit = 1u << static_cast<uint8_t>(button);
			const bool wasDown = (Current.Buttons & bit) != 0;
			auto &sourceButtons = synthetic ? SyntheticButtons : PhysicalButtons;
			if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
				sourceButtons |= bit;
			else
				sourceButtons &= static_cast<uint8_t>(~bit);
			const bool down = ((PhysicalButtons | SyntheticButtons) & bit) != 0;
			Current.MousePosition = core::Vector2{event.button.x, event.button.y};
			if (button == MouseButton::Left && down != wasDown && PresentationEnabled) {
				if (PrimarySuppressedUntilRelease) {
					if (!down) PrimarySuppressedUntilRelease = false;
				} else {
					QueuePrimarySample(PrimaryPointerSample{Current.MousePosition, down, false, false});
				}
			}
			if (down) {
				Current.Buttons |= bit;
			} else {
				Current.Buttons &= static_cast<uint8_t>(~bit);
			}

			// **The button and not `MouseButton1` for all three**, because
			// `InputSource` shares its first three ordinals with `MouseButton` by
			// construction - see the `static_assert`s in `scene/Input.cpp` - so a
			// right-click reports as `MouseButton2` and a script asking which
			// device is live gets the one it saw in `InputBegan`.
			Current.LastSource = static_cast<scene::InputSource>(button);
			return true;
		}

		case SDL_EVENT_MOUSE_MOTION:
			if (event.motion.which == SDL_TOUCH_MOUSEID) return false;
			Current.MousePosition = core::Vector2{event.motion.x, event.motion.y};
			Current.LastSource = scene::InputSource::MouseMovement;
			if (Current.IsButtonDown(MouseButton::Left) && !PrimarySuppressedUntilRelease) {
				QueuePrimarySample(PrimaryPointerSample{Current.MousePosition, true, false, true});
			}

			// **Accumulated rather than assigned**, because several motion events
			// arrive per frame and a camera wants all of the movement. Assigning
			// would make the turn depend on how the compositor happened to batch.
			Current.MouseDelta = core::Vector2{
				Current.MouseDelta.X + event.motion.xrel, Current.MouseDelta.Y + event.motion.yrel
			};
			return true;

		case SDL_EVENT_MOUSE_WHEEL:
			if (event.wheel.which == SDL_TOUCH_MOUSEID) return false;
			Current.WheelDelta += event.wheel.y;
			if (PresentationEnabled) PresentationPending.WheelDelta += event.wheel.y;
			Current.LastSource = scene::InputSource::MouseWheel;
			return true;

		case SDL_EVENT_FINGER_DOWN:
		case SDL_EVENT_FINGER_MOTION:
		case SDL_EVENT_FINGER_UP:
		case SDL_EVENT_FINGER_CANCELED:
			// A pen is the pointer and a device of its own. As a finger too it would
			// press everything twice.
			if (event.tfinger.touchID == SDL_PEN_TOUCHID) return false;
			return HandleFinger(event.tfinger, event.type, synthetic);

		case SDL_EVENT_WINDOW_FOCUS_GAINED:
			Current.Focused = true;
			return true;

		case SDL_EVENT_WINDOW_FOCUS_LOST:
			// **Everything released, because SDL sends no key-up for a key let go
			// in another window.** Without this a character walks forever after an
			// alt-tab, which is the bug every engine ships once.
			Current.Focused = false;

			// The frame this happens on reports every held key as released, and
			// a character that keeps walking after an alt-tab is what a missing
			// one looks like. Said at `debug` because it is the first thing to
			// check when that is the report.
			ENGINE_DEBUG("window focus lost; releasing everything held");
			ReleaseAll();
			return true;

		default:
			break;
		}
		return false;
	}

	void Translator::ReleaseAll() {
		// **`Previous` is left alone**, so the frame this happens on reports every
		// held key as *released* rather than as never having been down. A listener
		// waiting for a key-up gets one, which is what makes the state consistent
		// rather than merely empty.
		const bool mouseHeld = PrimaryHeld() || std::any_of(
													PresentationPending.PrimarySamples.begin(),
													PresentationPending.PrimarySamples.end(),
													[](const PrimaryPointerSample &sample) {
														return sample.Cancelled && sample.Finger == 0;
													}
												);
		// Every finger ends too: SDL sends no finger-up for a touch the window
		// lost, and a thumbstick left held would walk the character forever.
		for (size_t slot = 0; slot < Contacts.size(); slot++) {
			if (Contacts[slot].Active) EndTouch(slot, Contacts[slot].Position, TouchNanoseconds, true);
		}
		Adapter.ReleaseAll();
		PhysicalKeys = {};
		SyntheticKeys = {};
		PhysicalButtons = 0;
		SyntheticButtons = 0;
		if (PresentationEnabled) {
			CancelPointers(mouseHeld);
			std::vector<PrimaryPointerSample> cancelled = std::move(PresentationPending.PrimarySamples);
			ConsumePresentation();
			PresentationPending.PrimarySamples = std::move(cancelled);
		}
		PrimarySuppressedUntilRelease = false;
		Current.Down = scene::KeyBits{};
		Current.Buttons = 0;
		Current.MouseDelta = {};
		Current.WheelDelta = 0.0f;
		for (scene::ControllerSlot &slot : ControllerCurrent.Slots) {
			slot.Buttons = 0;
			std::fill(std::begin(slot.Axes), std::end(slot.Axes), 0.0f);
		}
		Typed.clear();
		Preedit.clear();
		PreeditStart = -1;
		PreeditLength = -1;
		PreeditRevision++;
	}

	void Translator::CancelSyntheticInput() {
		const bool cancelPrimary = (SyntheticButtons & (1u << static_cast<uint8_t>(MouseButton::Left))) != 0;
		for (size_t slot = 0; slot < Contacts.size(); slot++) {
			if (Contacts[slot].Active && Contacts[slot].Synthetic)
				EndTouch(slot, Contacts[slot].Position, TouchNanoseconds, true);
		}
		Adapter.CancelSynthetic();
		SyntheticKeys = {};
		SyntheticButtons = 0;
		Current.Down = PhysicalKeys;
		Current.Buttons = PhysicalButtons;
		if (cancelPrimary && PresentationEnabled) {
			QueuePrimarySample(PrimaryPointerSample{Current.MousePosition, false, true, false});
			PrimarySuppressedUntilRelease = Current.IsButtonDown(MouseButton::Left);
		}
	}

	namespace {
		// A finger that lifts within this many pixels of where it landed, and
		// within `TAP_NANOSECONDS`, was a tap.
		constexpr float TAP_DISTANCE = 12.0f;
		constexpr uint64_t TAP_NANOSECONDS = 350'000'000;

		// A finger that has not travelled after this long is a long press.
		constexpr uint64_t LONG_PRESS_NANOSECONDS = 500'000'000;

		// A drag this long and this quick from landing to lift is a swipe.
		constexpr float SWIPE_DISTANCE = 60.0f;
		constexpr uint64_t SWIPE_NANOSECONDS = 400'000'000;

		// Pinches shorter than this between two fingers have no stable scale.
		constexpr float PINCH_MINIMUM_DISTANCE = 1.0f;

		float Distance(core::Vector2 a, core::Vector2 b) {
			return (a - b).Magnitude();
		}

		float AngleBetween(core::Vector2 a, core::Vector2 b) {
			return std::atan2(b.Y - a.Y, b.X - a.X);
		}

		float SecondsBetween(uint64_t from, uint64_t to) {
			return from != 0 && to > from ? static_cast<float>(to - from) * 1e-9f : 0.0f;
		}
	}

	void Translator::SetTouchSurface(core::Vector2 size) {
		if (size.X > 0.0f && size.Y > 0.0f) TouchSurface = size;
	}

	void Translator::SetTouchPresent(bool present) {
		TouchCurrent.Enabled = TouchCurrent.Enabled || present;
	}

	void Translator::Advance(uint64_t nanoseconds) {
		TouchNanoseconds = std::max(TouchNanoseconds, nanoseconds);
		for (TouchContact &contact : Contacts) {
			if (!contact.Active || contact.Travelled || contact.LongPressed ||
				nanoseconds < contact.StartNanoseconds + LONG_PRESS_NANOSECONDS) {
				continue;
			}
			contact.LongPressed = true;
			PushLongPress(contact, scene::TouchGesturePhase::Begin);
		}
	}

	void Translator::PushLongPress(const TouchContact &contact, scene::TouchGesturePhase phase) {
		scene::TouchEvent event;
		event.Kind = scene::TouchEventKind::LongPress;
		event.Phase = phase;
		event.Position = contact.Position;
		event.StartPosition = contact.Start;
		event.Contact = contact.Contact;
		TouchCurrent.Push(event);
	}

	void Translator::PushPinch(scene::TouchGesturePhase phase, uint64_t nanoseconds) {
		const TouchContact &first = Contacts[PinchFirst];
		const TouchContact &second = Contacts[PinchSecond];
		const bool begins = phase == scene::TouchGesturePhase::Begin;
		const float seconds = begins ? 0.0f : SecondsBetween(PinchLastNanoseconds, nanoseconds);

		scene::TouchEvent event;
		event.Phase = phase;
		event.Position = first.Position;
		event.Other = second.Position;
		event.StartPosition = first.Start;
		event.Contact = first.Contact;
		event.Fingers = 2;

		event.Kind = scene::TouchEventKind::Pinch;
		event.Scale = begins ? 1.0f : Distance(first.Position, second.Position) / PinchStartDistance;
		event.Velocity = seconds > 0.0f ? (event.Scale - PinchLastScale) / seconds : 0.0f;
		TouchCurrent.Push(event);
		PinchLastScale = event.Scale;

		// The turn is summed step by step, so it counts past a half circle.
		const float angle = AngleBetween(first.Position, second.Position);
		const float step =
			begins ? 0.0f : std::remainder(angle - RotateLastAngle, 2.0f * std::numbers::pi_v<float>);
		RotateTurn = begins ? 0.0f : RotateTurn + step;
		RotateLastAngle = angle;
		event.Kind = scene::TouchEventKind::Rotate;
		event.Scale = RotateTurn;
		event.Velocity = seconds > 0.0f ? step / seconds : 0.0f;
		TouchCurrent.Push(event);
		PinchLastNanoseconds = nanoseconds;
	}

	void Translator::PushPan(scene::TouchEventKind kind, scene::TouchGesturePhase phase) {
		scene::TouchEvent event;
		event.Kind = kind;
		event.Phase = phase;
		event.Delta = Pan.Total;
		event.PanVelocity = Pan.Velocity;
		event.StartPosition = Pan.Start;
		event.Contact = Pan.Contact;
		uint8_t listed = 0;
		for (const TouchContact &contact : Contacts) {
			if (!contact.Active || listed == 2) continue;
			(listed == 0 ? event.Position : event.Other) = contact.Position;
			listed++;
		}
		event.Fingers = listed;
		if (kind == scene::TouchEventKind::Swipe) {
			event.Fingers = Pan.Fingers;
			event.Direction =
				std::abs(Pan.Total.X) >= std::abs(Pan.Total.Y)
					? (Pan.Total.X > 0.0f ? scene::SwipeDirection::Right : scene::SwipeDirection::Left)
					: (Pan.Total.Y > 0.0f ? scene::SwipeDirection::Down : scene::SwipeDirection::Up);
		}
		TouchCurrent.Push(event);
	}

	void Translator::EndTouch(size_t slot, core::Vector2 at, uint64_t nanoseconds, bool cancelled) {
		TouchContact &contact = Contacts[slot];
		const core::Vector2 delta = at - contact.Position;
		contact.Position = at;
		if (Distance(at, contact.Start) > TAP_DISTANCE) contact.Travelled = true;
		if (Pinching && (slot == PinchFirst || slot == PinchSecond)) {
			PushPinch(scene::TouchGesturePhase::End, nanoseconds);
			Pinching = false;
		}
		if (contact.LongPressed) PushLongPress(contact, scene::TouchGesturePhase::End);

		const bool last = TouchCurrent.Active <= 1;
		if (last) {
			Pan.Total = Pan.Total + delta;
			if (Pan.Panning) PushPan(scene::TouchEventKind::Pan, scene::TouchGesturePhase::End);
			if (!cancelled && Pan.Total.Magnitude() >= SWIPE_DISTANCE &&
				nanoseconds <= Pan.StartNanoseconds + SWIPE_NANOSECONDS) {
				PushPan(scene::TouchEventKind::Swipe, scene::TouchGesturePhase::End);
			}
			Pan = PanGesture{};
		}

		scene::TouchEvent ended;
		ended.Kind = scene::TouchEventKind::Ended;
		ended.Phase = scene::TouchGesturePhase::End;
		ended.Position = at;
		ended.Delta = delta;
		ended.StartPosition = contact.Start;
		ended.Contact = contact.Contact;
		// A palm, a call or a lost focus: no finger chose to lift, so nothing is a gesture.
		if (cancelled) ended.Fingers = 0;
		TouchCurrent.Push(ended);

		// A lift stamped earlier than the landing took no time at all.
		const uint64_t held =
			nanoseconds > contact.StartNanoseconds ? nanoseconds - contact.StartNanoseconds : 0;
		const bool tapped =
			!cancelled && !contact.Travelled && !contact.LongPressed && held <= TAP_NANOSECONDS;
		if (tapped) {
			scene::TouchEvent tap = ended;
			tap.Kind = scene::TouchEventKind::Tap;
			TouchCurrent.Push(tap);
		}

		if (contact.Primary) Current.MousePosition = at;
		if (!contact.Suppressed)
			QueuePrimarySample(PrimaryPointerSample{at, false, cancelled, false, tapped, contact.Contact});
		contact = TouchContact{};
		if (TouchCurrent.Active > 0) TouchCurrent.Active--;
	}

	bool Translator::HandleFinger(const SDL_TouchFingerEvent &finger, uint32_t type, bool synthetic) {
		const core::Vector2 at{finger.x * TouchSurface.X, finger.y * TouchSurface.Y};
		if (finger.timestamp != 0) TouchNanoseconds = finger.timestamp;
		const uint64_t nanoseconds = TouchNanoseconds;
		size_t slot = Contacts.size();
		for (size_t index = 0; index < Contacts.size(); index++) {
			if (Contacts[index].Active && Contacts[index].Finger == finger.fingerID) {
				slot = index;
				break;
			}
		}

		if (type == SDL_EVENT_FINGER_DOWN) {
			// A second down for a finger already held is a platform repeat.
			if (slot != Contacts.size()) return false;
			for (size_t index = 0; index < Contacts.size(); index++) {
				if (!Contacts[index].Active) {
					slot = index;
					break;
				}
			}
			if (slot == Contacts.size()) {
				ENGINE_DEBUG(
					"touch: more than {} fingers; finger {} ignored", scene::MAX_TOUCHES, finger.fingerID
				);
				return false;
			}
			const bool alone = TouchCurrent.Active == 0;
			TouchContact &contact = Contacts[slot];
			contact = TouchContact{};
			contact.Finger = finger.fingerID;
			contact.Contact = NextContact++;
			if (NextContact == 0) NextContact = 1;
			contact.Position = at;
			contact.Start = at;
			contact.StartNanoseconds = nanoseconds;
			contact.Active = true;
			contact.Synthetic = synthetic;
			contact.Primary = alone;
			contact.Suppressed = PresentationPending.PointerOverflowed;
			TouchCurrent.Active++;
			TouchCurrent.Enabled = true;
			Current.LastSource = scene::InputSource::Touch;

			if (alone) {
				Pan = PanGesture{};
				Pan.Start = at;
				Pan.StartNanoseconds = nanoseconds;
				Pan.Contact = contact.Contact;
			}
			Pan.Fingers = std::max(Pan.Fingers, static_cast<uint8_t>(TouchCurrent.Active));
			Pan.LastNanoseconds = nanoseconds;

			scene::TouchEvent started;
			started.Kind = scene::TouchEventKind::Started;
			started.Phase = scene::TouchGesturePhase::Begin;
			started.Position = at;
			started.StartPosition = at;
			started.Contact = contact.Contact;
			TouchCurrent.Push(started);

			if (contact.Primary) Current.MousePosition = at;
			QueuePrimarySample(PrimaryPointerSample{at, true, false, false, false, contact.Contact});

			// The second finger down starts a pinch with the first one still held.
			if (!Pinching && TouchCurrent.Active == 2) {
				for (size_t index = 0; index < Contacts.size(); index++) {
					if (index == slot || !Contacts[index].Active) continue;
					const float apart = Distance(Contacts[index].Position, at);
					if (apart < PINCH_MINIMUM_DISTANCE) break;
					Pinching = true;
					PinchFirst = index;
					PinchSecond = slot;
					PinchStartDistance = apart;
					PushPinch(scene::TouchGesturePhase::Begin, nanoseconds);
					break;
				}
			}
			return true;
		}

		if (slot == Contacts.size()) return false;
		TouchContact &contact = Contacts[slot];
		Current.LastSource = scene::InputSource::Touch;

		if (type == SDL_EVENT_FINGER_MOTION) {
			const core::Vector2 delta = at - contact.Position;
			if (delta.X == 0.0f && delta.Y == 0.0f) return false;
			contact.Position = at;
			if (Distance(at, contact.Start) > TAP_DISTANCE) contact.Travelled = true;

			scene::TouchEvent moved;
			moved.Kind = scene::TouchEventKind::Moved;
			moved.Phase = scene::TouchGesturePhase::Change;
			moved.Position = at;
			moved.Delta = delta;
			moved.StartPosition = contact.Start;
			moved.Contact = contact.Contact;
			TouchCurrent.Push(moved);

			if (contact.Primary) Current.MousePosition = at;
			if (!contact.Suppressed)
				QueuePrimarySample(PrimaryPointerSample{at, true, false, true, false, contact.Contact});
			if (contact.LongPressed) PushLongPress(contact, scene::TouchGesturePhase::Change);
			if (Pinching && (slot == PinchFirst || slot == PinchSecond))
				PushPinch(scene::TouchGesturePhase::Change, nanoseconds);

			const core::Vector2 mean = delta * (1.0f / static_cast<float>(TouchCurrent.Active));
			Pan.Total = Pan.Total + mean;
			if (const float seconds = SecondsBetween(Pan.LastNanoseconds, nanoseconds); seconds > 0.0f)
				Pan.Velocity = mean * (1.0f / seconds);
			Pan.LastNanoseconds = nanoseconds;
			if (Pan.Panning) {
				PushPan(scene::TouchEventKind::Pan, scene::TouchGesturePhase::Change);
			} else if (Pan.Total.Magnitude() > TAP_DISTANCE) {
				Pan.Panning = true;
				PushPan(scene::TouchEventKind::Pan, scene::TouchGesturePhase::Begin);
			}
			return true;
		}

		EndTouch(slot, at, nanoseconds, type == SDL_EVENT_FINGER_CANCELED);
		return true;
	}
}
