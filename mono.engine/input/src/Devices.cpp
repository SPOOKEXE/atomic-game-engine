#include "Axis.hpp"

#include <engine/core/Log.hpp>
#include <engine/input/Devices.hpp>
#include <engine/input/Translate.hpp>

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_touch.h>

#include <algorithm>
#include <random>
#include <string_view>
#include <utility>

namespace engine::input {

	using namespace inputactions;
	using scene::ControllerAxis;
	using scene::ControllerButton;
	using scene::KeyCode;

	namespace {
		// Motion and levels closer together than this are one event, at the time of
		// the first, so a fast mouse costs a bounded amount.
		constexpr uint64_t MERGE_NANOSECONDS = 1'000'000;

		constexpr uint8_t PadDevice(size_t pad) {
			return static_cast<uint8_t>(FIRST_PAD_DEVICE + pad);
		}

		// `Count` for a button no binding can name.
		PointerButton PointerOf(uint8_t button) {
			switch (button) {
			case SDL_BUTTON_LEFT:
				return PointerButton::Primary;
			case SDL_BUTTON_RIGHT:
				return PointerButton::Secondary;
			case SDL_BUTTON_MIDDLE:
				return PointerButton::Middle;
			case SDL_BUTTON_X1:
				return PointerButton::Back;
			case SDL_BUTTON_X2:
				return PointerButton::Forward;
			default:
				return PointerButton::Count;
			}
		}

		uint64_t Hashed(uint64_t salt, std::string_view text) {
			uint64_t hash = salt;
			for (const char byte : text)
				hash = (hash ^ static_cast<unsigned char>(byte)) * 0x100000001B3ull;
			hash = (hash ^ (hash >> 30)) * 0xBF58476D1CE4E5B9ull;
			hash ^= hash >> 27;
			return hash == 0 ? 1 : hash;
		}

		uint8_t Counted(int count) {
			return static_cast<uint8_t>(std::clamp(count, 0, 255));
		}

		// Everything SDL can say of a joystick that nothing personal hides in.
		DeviceRecord DescribePad(SDL_JoystickID id, bool mapped, uint64_t salt) {
			DeviceRecord record;
			record.Kind = mapped ? DeviceKind::Gamepad : DeviceKind::Joystick;
			const char *name = mapped ? SDL_GetGamepadNameForID(id) : nullptr;
			if (name == nullptr) name = SDL_GetJoystickNameForID(id);
			record.DisplayName = name != nullptr ? name : mapped ? "Gamepad" : "Joystick";
			std::array<char, 33> guid{};
			SDL_GUIDToString(SDL_GetJoystickGUIDForID(id), guid.data(), static_cast<int>(guid.size()));
			record.MappingGuid = guid.data();
			record.Vendor = SDL_GetJoystickVendorForID(id);
			record.Product = SDL_GetJoystickProductForID(id);

			uint16_t can = static_cast<uint16_t>(DeviceCapability::Buttons) |
						   static_cast<uint16_t>(DeviceCapability::Axes);
			record.ButtonCount = static_cast<uint8_t>(ControllerButton::Count);
			record.AxisCount = static_cast<uint8_t>(ControllerAxis::Count);
			// Null for a device the host has not opened, which then has no more to
			// say than its name.
			if (SDL_Joystick *joystick = SDL_GetJoystickFromID(id); joystick != nullptr) {
				if (!mapped) {
					record.ButtonCount = Counted(SDL_GetNumJoystickButtons(joystick));
					record.AxisCount = Counted(SDL_GetNumJoystickAxes(joystick));
					record.HatCount = Counted(SDL_GetNumJoystickHats(joystick));
				}
				if (const char *serial = SDL_GetJoystickSerial(joystick);
					serial != nullptr && *serial != '\0')
					record.Fingerprint = Hashed(salt, serial);
				if (SDL_GetBooleanProperty(
						SDL_GetJoystickProperties(joystick), SDL_PROP_JOYSTICK_CAP_RUMBLE_BOOLEAN, false
					))
					can |= static_cast<uint16_t>(DeviceCapability::Rumble);
				if (SDL_GetBooleanProperty(
						SDL_GetJoystickProperties(joystick),
						SDL_PROP_JOYSTICK_CAP_TRIGGER_RUMBLE_BOOLEAN,
						false
					))
					can |= static_cast<uint16_t>(DeviceCapability::TriggerRumble);
				int percent = -1;
				if (SDL_GetJoystickPowerInfo(joystick, &percent) > SDL_POWERSTATE_NO_BATTERY &&
					percent >= 0) {
					can |= static_cast<uint16_t>(DeviceCapability::Battery);
					record.BatteryPercent = static_cast<int8_t>(std::min(percent, 100));
				}
			}
			if (record.HatCount != 0) can |= static_cast<uint16_t>(DeviceCapability::Hats);
			record.Capabilities = can;
			return record;
		}
	}

	KeyCode PlaceOf(SDL_Scancode code) {
		if (code >= SDL_SCANCODE_A && code <= SDL_SCANCODE_Z)
			return static_cast<KeyCode>(static_cast<int>(KeyCode::A) + (code - SDL_SCANCODE_A));
		if (code >= SDL_SCANCODE_1 && code <= SDL_SCANCODE_9)
			return static_cast<KeyCode>(static_cast<int>(KeyCode::One) + (code - SDL_SCANCODE_1));
		switch (code) {
		case SDL_SCANCODE_0:
			return KeyCode::Zero;
		case SDL_SCANCODE_SPACE:
			return KeyCode::Space;
		case SDL_SCANCODE_RETURN:
			return KeyCode::Return;
		case SDL_SCANCODE_ESCAPE:
			return KeyCode::Escape;
		case SDL_SCANCODE_BACKSPACE:
			return KeyCode::Backspace;
		case SDL_SCANCODE_TAB:
			return KeyCode::Tab;
		case SDL_SCANCODE_SLASH:
			return KeyCode::Slash;
		case SDL_SCANCODE_SEMICOLON:
			return KeyCode::Semicolon;
		case SDL_SCANCODE_APOSTROPHE:
			return KeyCode::Quote;
		case SDL_SCANCODE_COMMA:
			return KeyCode::Comma;
		case SDL_SCANCODE_PERIOD:
			return KeyCode::Period;
		case SDL_SCANCODE_MINUS:
			return KeyCode::Minus;
		case SDL_SCANCODE_EQUALS:
			return KeyCode::Equals;
		case SDL_SCANCODE_LEFTBRACKET:
			return KeyCode::LeftBracket;
		case SDL_SCANCODE_RIGHTBRACKET:
			return KeyCode::RightBracket;
		// One key, which SDL numbers by the board's shape.
		case SDL_SCANCODE_BACKSLASH:
		case SDL_SCANCODE_NONUSHASH:
			return KeyCode::BackSlash;
		case SDL_SCANCODE_GRAVE:
			return KeyCode::Backquote;
		case SDL_SCANCODE_DELETE:
			return KeyCode::Delete;
		default:
			// The rest print nothing, and SDL makes their keycodes of their places.
			return KeyOf(SDL_SCANCODE_TO_KEYCODE(code));
		}
	}

	DeviceAdapter::DeviceAdapter() {
		std::random_device entropy;
		Salt = (static_cast<uint64_t>(entropy()) << 32) | entropy();
	}

	void DeviceAdapter::BeginFrame() {
		Pending.clear();
	}

	void DeviceAdapter::Push(
		uint8_t device, ControlId control, PhysicalEventKind kind, const ActionValue &value, bool synthetic
	) {
		PhysicalEvent event;
		event.Nanoseconds = Now;
		event.Device = Registry.At(device).Handle;
		event.Control = control;
		event.Kind = kind;
		event.Origin = synthetic ? EventOrigin::Automation : EventOrigin::Hardware;
		event.Value = value;
		const bool level = kind == PhysicalEventKind::Value;
		const bool motion = kind == PhysicalEventKind::Motion;
		if ((level || motion) && !Pending.empty()) {
			PhysicalEvent &last = Pending.back();
			const bool same = last.Device == event.Device && last.Control == control && last.Kind == kind &&
							  last.Origin == event.Origin;
			const bool near =
				Now - last.Nanoseconds < MERGE_NANOSECONDS || Pending.size() > MAXIMUM_EVENTS / 2;
			if (same && near) {
				// The first one's time is kept, so a run of them still ends.
				if (motion)
					last.Value.Frame.Position = last.Value.Frame.Position + value.Frame.Position;
				else
					last.Value = value;
				last.Sequence = ++Sequence;
				return;
			}
		}
		if (Pending.size() >= MAXIMUM_EVENTS) {
			if (OverflowCount++ == 0)
				ENGINE_WARN("more than {} input events in one frame; every device lets go", MAXIMUM_EVENTS);
			// Arrivals and departures are read off the registry, so nothing but
			// presses is lost, and nothing stays held.
			Pending.clear();
			ReleaseAll();
			return;
		}
		event.Sequence = ++Sequence;
		Pending.push_back(event);
	}

	void DeviceAdapter::PushDigital(uint8_t device, ControlId control, bool down, bool synthetic) {
		const PhysicalEventKind kind = down ? PhysicalEventKind::Press : PhysicalEventKind::Release;
		if (control.IsValid()) Push(device, control, kind, ActionValue::Of(down), synthetic);
	}

	void DeviceAdapter::ObserveKey(const SDL_KeyboardEvent &key, bool down, bool synthetic) {
		if (key.repeat) return;
		const auto change = [&](scene::KeyBits Held::*bits, KeyCode code, ControlId control) {
			if (code == KeyCode::Unknown) return;
			const bool was = (HeldBy[0].*bits).Has(code) || (HeldBy[1].*bits).Has(code);
			(HeldBy[synthetic ? 1 : 0].*bits).Set(code, down);
			const bool now = (HeldBy[0].*bits).Has(code) || (HeldBy[1].*bits).Has(code);
			if (now != was) PushDigital(KEYBOARD_DEVICE, control, now, synthetic);
		};
		// The letter, then its place: a reader pairs the two.
		const KeyCode code = KeyOf(key.key);
		const KeyCode place = PlaceOf(key.scancode);
		change(&Held::Keys, code, KeyControl(code));
		change(&Held::Places, place, ScancodeControl(place));
	}

	void DeviceAdapter::Arrive(size_t pad, SDL_JoystickID id, bool mapped) {
		const uint8_t device = PadDevice(pad);
		const DeviceRecord &held = Registry.At(device);
		// SDL announces a gamepad as a joystick too, in either order.
		if (held.Connected && Pads[pad].Id == id && (!mapped || held.Kind == DeviceKind::Gamepad)) return;
		if (held.Connected) Leave(pad);
		(void)Registry.ConnectAt(device, DescribePad(id, mapped, Salt));
		Pads[pad] = {};
		Pads[pad].Id = id;
		Push(device, {}, PhysicalEventKind::Connected, {}, false);
	}

	void DeviceAdapter::Leave(size_t pad) {
		const uint8_t device = PadDevice(pad);
		if (!Registry.At(device).Connected) return;
		Push(device, {}, PhysicalEventKind::Disconnected, {}, false);
		(void)Registry.Disconnect(Registry.At(device).Handle);
		Pads[pad] = {};
	}

	void DeviceAdapter::ObserveGamepad(size_t pad, const scene::ControllerSlot &row, bool synthetic) {
		static const std::array<ControlId, 4> AXES{
			FindControl("gamepad/stick/left"),
			FindControl("gamepad/stick/right"),
			FindControl("gamepad/trigger/left"),
			FindControl("gamepad/trigger/right")
		};
		const uint8_t device = PadDevice(pad);
		Pad &told = Pads[pad];
		// Up is positive for an action and negative for SDL. Subtracting keeps an
		// idle stick at 0 rather than -0.
		for (size_t stick = 0; stick < 2; stick++) {
			const size_t x = stick * 2;
			if (told.Axes[x] == row.Axes[x] && told.Axes[x + 1] == row.Axes[x + 1]) continue;
			told.Axes[x] = row.Axes[x];
			told.Axes[x + 1] = row.Axes[x + 1];
			const core::Vector2 value{row.Axes[x], 0.0f - row.Axes[x + 1]};
			Push(device, AXES[stick], PhysicalEventKind::Value, ActionValue::Of(value), synthetic);
		}
		for (size_t trigger = 0; trigger < 2; trigger++) {
			const size_t axis = static_cast<size_t>(ControllerAxis::LeftTrigger) + trigger;
			if (told.Axes[axis] == row.Axes[axis]) continue;
			told.Axes[axis] = row.Axes[axis];
			Push(
				device,
				AXES[2 + trigger],
				PhysicalEventKind::Value,
				ActionValue::Of(row.Axes[axis]),
				synthetic
			);
		}
		for (uint8_t button = 0; button < static_cast<uint8_t>(ControllerButton::Count); button++) {
			const uint32_t bit = 1u << button;
			if ((told.Buttons & bit) == (row.Buttons & bit)) continue;
			told.Buttons ^= bit;
			const ControlId control = GamepadControl(static_cast<ControllerButton>(button));
			PushDigital(device, control, (row.Buttons & bit) != 0, synthetic);
		}
	}

	void DeviceAdapter::ObserveJoystick(const SDL_Event &event, size_t pad, bool synthetic) {
		static const size_t FIRST_BUTTON = FindControl("joystick/button/0").Value - 1;
		static const size_t FIRST_AXIS = FindControl("joystick/axis/0").Value - 1;
		static const size_t FIRST_HAT = FindControl("joystick/hat/0").Value - 1;
		const uint8_t device = PadDevice(pad);
		switch (event.type) {
		case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
		case SDL_EVENT_JOYSTICK_BUTTON_UP: {
			if (event.jbutton.button >= MAXIMUM_JOYSTICK_BUTTONS) return;
			const uint32_t bit = 1u << event.jbutton.button;
			const bool down = event.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN;
			if (((Pads[pad].Buttons & bit) != 0) == down) return;
			Pads[pad].Buttons ^= bit;
			PushDigital(device, ControlAt(FIRST_BUTTON + event.jbutton.button), down, synthetic);
			return;
		}
		case SDL_EVENT_JOYSTICK_AXIS_MOTION:
			if (event.jaxis.axis >= MAXIMUM_JOYSTICK_AXES) return;
			Push(
				device,
				ControlAt(FIRST_AXIS + event.jaxis.axis),
				PhysicalEventKind::Value,
				ActionValue::Of(AxisValue(event.jaxis.value)),
				synthetic
			);
			return;
		case SDL_EVENT_JOYSTICK_HAT_MOTION: {
			if (event.jhat.hat >= MAXIMUM_JOYSTICK_HATS) return;
			const auto way = [&](uint8_t positive, uint8_t negative) {
				return ((event.jhat.value & positive) != 0 ? 1.0f : 0.0f) -
					   ((event.jhat.value & negative) != 0 ? 1.0f : 0.0f);
			};
			const core::Vector2 value{way(SDL_HAT_RIGHT, SDL_HAT_LEFT), way(SDL_HAT_UP, SDL_HAT_DOWN)};
			Push(
				device,
				ControlAt(FIRST_HAT + event.jhat.hat),
				PhysicalEventKind::Value,
				ActionValue::Of(value),
				synthetic
			);
			return;
		}
		default:
			return;
		}
	}

	void DeviceAdapter::Observe(
		const SDL_Event &event, bool synthetic, size_t pad, const scene::ControllerState &controllers
	) {
		static const ControlId MOTION = FindControl("mouse/delta");
		static const ControlId WHEEL = FindControl("mouse/wheel");
		Now = event.common.timestamp;
		switch (event.type) {
		case SDL_EVENT_KEY_DOWN:
		case SDL_EVENT_KEY_UP:
			return ObserveKey(event.key, event.type == SDL_EVENT_KEY_DOWN, synthetic);
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP: {
			const PointerButton button = PointerOf(event.button.button);
			if (event.button.which == SDL_TOUCH_MOUSEID || button == PointerButton::Count) return;
			const auto bit = static_cast<uint8_t>(1u << static_cast<uint8_t>(button));
			const auto all = [&] { return (HeldBy[0].Buttons | HeldBy[1].Buttons) & bit; };
			const bool was = all() != 0;
			uint8_t &buttons = HeldBy[synthetic ? 1 : 0].Buttons;
			buttons = static_cast<uint8_t>(
				event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? buttons | bit : buttons & ~bit
			);
			const bool now = all() != 0;
			if (now != was) PushDigital(MOUSE_DEVICE, PointerControl(button), now, synthetic);
			return;
		}
		case SDL_EVENT_MOUSE_MOTION: {
			const core::Vector2 moved{event.motion.xrel, event.motion.yrel};
			if (event.motion.which == SDL_TOUCH_MOUSEID || (moved.X == 0.0f && moved.Y == 0.0f)) return;
			return Push(MOUSE_DEVICE, MOTION, PhysicalEventKind::Motion, ActionValue::Of(moved), synthetic);
		}
		case SDL_EVENT_MOUSE_WHEEL: {
			const core::Vector2 turned{event.wheel.x, event.wheel.y};
			if (event.wheel.which == SDL_TOUCH_MOUSEID || (turned.X == 0.0f && turned.Y == 0.0f)) return;
			return Push(MOUSE_DEVICE, WHEEL, PhysicalEventKind::Motion, ActionValue::Of(turned), synthetic);
		}
		default:
			break;
		}

		if (pad >= scene::MAX_CONTROLLERS) return;
		DeviceRecord &record = Registry.At(PadDevice(pad));
		switch (event.type) {
		case SDL_EVENT_GAMEPAD_ADDED:
			return Arrive(pad, event.gdevice.which, true);
		case SDL_EVENT_JOYSTICK_ADDED:
			return Arrive(pad, event.jdevice.which, false);
		case SDL_EVENT_GAMEPAD_REMOVED:
		case SDL_EVENT_JOYSTICK_REMOVED:
			return Leave(pad);
		case SDL_EVENT_JOYSTICK_BATTERY_UPDATED:
			record.BatteryPercent = static_cast<int8_t>(std::clamp(event.jbattery.percent, -1, 100));
			return;
		case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
		case SDL_EVENT_GAMEPAD_BUTTON_UP:
		case SDL_EVENT_GAMEPAD_AXIS_MOTION:
			if (record.Kind == DeviceKind::Gamepad) ObserveGamepad(pad, controllers.Slots[pad], synthetic);
			return;
		default:
			if (record.Kind == DeviceKind::Joystick) ObserveJoystick(event, pad, synthetic);
			return;
		}
	}

	void DeviceAdapter::CancelSynthetic() {
		const Held automation = std::exchange(HeldBy[1], Held{});
		const auto cancel = [&](uint8_t device, ControlId control) {
			if (control.IsValid())
				Push(device, control, PhysicalEventKind::Cancel, ActionValue::Of(false), true);
		};
		for (size_t key = 1; key < static_cast<size_t>(KeyCode::KeyboardCount); key++) {
			const auto code = static_cast<KeyCode>(key);
			if (automation.Keys.Has(code) && !HeldBy[0].Keys.Has(code))
				cancel(KEYBOARD_DEVICE, KeyControl(code));
			if (automation.Places.Has(code) && !HeldBy[0].Places.Has(code))
				cancel(KEYBOARD_DEVICE, ScancodeControl(code));
		}
		for (uint8_t button = 0; button < static_cast<uint8_t>(PointerButton::Count); button++) {
			if ((automation.Buttons & ~HeldBy[0].Buttons & (1u << button)) != 0)
				cancel(MOUSE_DEVICE, PointerControl(static_cast<PointerButton>(button)));
		}
	}

	void DeviceAdapter::ReleaseAll() {
		HeldBy = {};
		for (Pad &pad : Pads) {
			pad.Buttons = 0;
			pad.Axes = {};
		}
		for (const uint8_t device : {KEYBOARD_DEVICE, MOUSE_DEVICE})
			Push(device, {}, PhysicalEventKind::Cancel, {}, false);
		for (size_t pad = 0; pad < Pads.size(); pad++) {
			if (Registry.At(PadDevice(pad)).Connected)
				Push(PadDevice(pad), {}, PhysicalEventKind::Cancel, {}, false);
		}
	}
}
