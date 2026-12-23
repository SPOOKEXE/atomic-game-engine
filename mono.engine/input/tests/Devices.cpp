// SDL events as devices and typed controls, and what named actions make of them.

#include <engine/input/Translate.hpp>
#include <engine/inputactions/InputActions.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_events.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.input.devices")
TEST_DEPENDS("engine.input.translate")
TEST_DEPENDS("engine.inputactions.evaluate")

using namespace engine;
using namespace engine::inputactions;
using Catch::Approx;
using input::Translator;

namespace {
	constexpr uint64_t MILLISECOND = 1'000'000;

	SDL_Event Key(SDL_Keycode key, SDL_Scancode scancode, bool down, uint64_t at = 0) {
		SDL_Event event{};
		event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
		event.common.timestamp = at;
		event.key.key = key;
		event.key.scancode = scancode;
		return event;
	}

	SDL_Event Button(uint8_t button, bool down) {
		SDL_Event event{};
		event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
		event.button.button = button;
		return event;
	}

	SDL_Event Motion(float x, float y, uint64_t at) {
		SDL_Event event{};
		event.type = SDL_EVENT_MOUSE_MOTION;
		event.common.timestamp = at;
		event.motion.xrel = x;
		event.motion.yrel = y;
		return event;
	}

	SDL_Event Pad(uint32_t type, SDL_JoystickID id) {
		SDL_Event event{};
		event.type = type;
		event.jdevice.which = id;
		return event;
	}

	SDL_Event PadButton(SDL_JoystickID id, uint8_t button, bool down, bool mapped = true) {
		SDL_Event event{};
		if (mapped) {
			event.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
			event.gbutton.which = id;
			event.gbutton.button = button;
		} else {
			event.type = down ? SDL_EVENT_JOYSTICK_BUTTON_DOWN : SDL_EVENT_JOYSTICK_BUTTON_UP;
			event.jbutton.which = id;
			event.jbutton.button = button;
		}
		return event;
	}

	SDL_Event PadAxis(SDL_JoystickID id, uint8_t axis, int16_t value) {
		SDL_Event event{};
		event.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
		event.gaxis.which = id;
		event.gaxis.axis = axis;
		event.gaxis.value = value;
		return event;
	}

	// "keyboard/a+ keyboard/a- mouse/delta=(3,1)", which is what a reader sees.
	std::string Told(const Translator &translator) {
		std::string told;
		for (const PhysicalEvent &event : translator.Devices().Events()) {
			if (!told.empty()) told += ' ';
			switch (event.Kind) {
			case PhysicalEventKind::Press:
				told += PathOf(event.Control) + "+";
				break;
			case PhysicalEventKind::Release:
				told += PathOf(event.Control) + "-";
				break;
			case PhysicalEventKind::Connected:
				told += "connected:" + std::to_string(event.Device.Index);
				break;
			case PhysicalEventKind::Disconnected:
				told += "gone:" + std::to_string(event.Device.Index);
				break;
			case PhysicalEventKind::Cancel:
				told += event.Control.IsValid() ? PathOf(event.Control) + "!"
												: "cancel:" + std::to_string(event.Device.Index);
				break;
			default: {
				const core::Vector2 at{event.Value.Frame.Position.X, event.Value.Frame.Position.Y};
				told += PathOf(event.Control) + "=" + std::to_string(static_cast<int>(at.X * 100.0f)) + "," +
						std::to_string(static_cast<int>(at.Y * 100.0f));
				break;
			}
			}
		}
		return told;
	}

	// A world fed from a translator, as both hosts do it.
	struct Played {
		Translator Input;
		InputActions Actions;
		double Elapsed = 0.0;
		uint64_t Clock = 0;

		void Feed() {
			HostInput host;
			host.Input = &Input.State();
			host.Controllers = &Input.Controllers();
			host.Touches = &Input.Touches();
			host.Sources[0].Devices = &Input.Devices().Devices();
			host.Sources[0].Events = Input.Devices().Events();
			host.Nanoseconds = Clock;
			host.PresentSeconds = Elapsed;
			Actions.Feed(host);
		}
		void Tick() {
			Elapsed += 1.0 / 60.0;
			Actions.AdvanceTick(Elapsed);
		}
		size_t Derived() const {
			size_t derived = 0;
			for (const TracedEvent &row : Actions.Trace())
				derived += row.Event.Origin == EventOrigin::Derived;
			return derived;
		}
	};
}

TEST_CASE("keys and the mouse are told once per edge, whoever holds them", "[input][devices]") {
	Translator input;
	input.BeginFrame();
	// The key the layout calls A where a US board has Q.
	(void)input.HandleEvent(Key(SDLK_A, SDL_SCANCODE_Q, true));
	SDL_Event repeat = Key(SDLK_A, SDL_SCANCODE_Q, true);
	repeat.key.repeat = true;
	(void)input.HandleEvent(repeat);
	CHECK(Told(input) == "keyboard/a+ keyboard/scancode/q+");

	SECTION("automation shares a key with a person") {
		input.BeginFrame();
		(void)input.HandleSyntheticEvent(Key(SDLK_A, SDL_SCANCODE_Q, true));
		(void)input.HandleEvent(Key(SDLK_A, SDL_SCANCODE_Q, false));
		CHECK(Told(input).empty());
		CHECK(input.State().Down.Has(scene::KeyCode::A));
		input.CancelSyntheticInput();
		CHECK(Told(input) == "keyboard/a! keyboard/scancode/q!");
		CHECK(input.Devices().Events().front().Origin == EventOrigin::Automation);
	}
	SECTION("a key with no name still has a place") {
		input.BeginFrame();
		CHECK_FALSE(input.HandleEvent(Key(0x444, SDL_SCANCODE_W, true)));
		CHECK(Told(input) == "keyboard/scancode/w+");
	}
	SECTION("losing the window cancels every device") {
		input.BeginFrame();
		SDL_Event lost{};
		lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
		(void)input.HandleEvent(lost);
		CHECK(Told(input) == "cancel:0 cancel:1");
	}
	SECTION("side buttons, motion and the wheel") {
		input.BeginFrame();
		CHECK_FALSE(input.HandleEvent(Button(SDL_BUTTON_X1, true)));
		(void)input.HandleEvent(Motion(1, 2, 10 * MILLISECOND));
		(void)input.HandleEvent(Motion(2, 0, 10 * MILLISECOND + 100));
		(void)input.HandleEvent(Motion(5, 0, 12 * MILLISECOND));
		SDL_Event wheel{};
		wheel.type = SDL_EVENT_MOUSE_WHEEL;
		wheel.wheel.y = -1.0f;
		(void)input.HandleEvent(wheel);
		CHECK(Told(input) == "mouse/button/back+ mouse/delta=300,200 mouse/delta=500,0 mouse/wheel=0,-100");
	}
}

TEST_CASE("every key the engine names has one place on the board", "[input][devices]") {
	scene::KeyBits seen;
	for (int code = 0; code < SDL_SCANCODE_COUNT; code++) {
		const scene::KeyCode place = input::PlaceOf(static_cast<SDL_Scancode>(code));
		if (place == scene::KeyCode::Unknown || code == SDL_SCANCODE_NONUSHASH) continue;
		INFO(code);
		CHECK_FALSE(seen.Has(place));
		seen.Set(place, true);
	}
	for (size_t key = 1; key < static_cast<size_t>(scene::KeyCode::KeyboardCount); key++) {
		INFO(key);
		CHECK(seen.Has(static_cast<scene::KeyCode>(key)));
	}
}

TEST_CASE("a pad announced twice is one device, and its handle dies with it", "[input][devices]") {
	Translator input;
	const DeviceRegistry &devices = input.Devices().Devices();
	const size_t resident = devices.ConnectedCount();
	(void)input.HandleEvent(Pad(SDL_EVENT_JOYSTICK_ADDED, 7));
	const DeviceHandle raw = devices.At(FIRST_PAD_DEVICE).Handle;
	CHECK(devices.Find(raw)->Kind == DeviceKind::Joystick);
	// A mapping turns up. Its controls have other names, so it is another device.
	(void)input.HandleEvent(Pad(SDL_EVENT_GAMEPAD_ADDED, 7));
	const DeviceHandle first = devices.At(FIRST_PAD_DEVICE).Handle;
	CHECK(first != raw);
	CHECK(devices.Find(raw) == nullptr);
	CHECK(devices.Find(first)->Kind == DeviceKind::Gamepad);
	(void)input.HandleEvent(Pad(SDL_EVENT_JOYSTICK_ADDED, 7));
	(void)input.HandleEvent(Pad(SDL_EVENT_GAMEPAD_ADDED, 7));
	CHECK(devices.At(FIRST_PAD_DEVICE).Handle == first);
	CHECK(devices.ConnectedCount() == resident + 1);
	CHECK(Told(input) == "connected:3 gone:3 connected:3");
	CHECK_FALSE(devices.At(FIRST_PAD_DEVICE).DisplayName.empty());

	input.BeginFrame();
	(void)input.HandleEvent(PadButton(7, SDL_GAMEPAD_BUTTON_SOUTH, true));
	(void)input.HandleEvent(PadAxis(7, SDL_GAMEPAD_AXIS_LEFTY, -32767));
	(void)input.HandleEvent(PadAxis(7, SDL_GAMEPAD_AXIS_LEFTY, -32767));
	(void)input.HandleEvent(PadAxis(7, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767));
	// The same press as SDL's raw twin says it is not a second one.
	(void)input.HandleEvent(PadButton(7, 0, true, false));
	CHECK(
		Told(input) == "gamepad/button/south+ gamepad/stick/left=0,100 gamepad/trigger/right=100,0 "
					   "gamepad/button/righttrigger+"
	);

	input.BeginFrame();
	(void)input.HandleEvent(Pad(SDL_EVENT_GAMEPAD_REMOVED, 7));
	(void)input.HandleEvent(Pad(SDL_EVENT_JOYSTICK_REMOVED, 7));
	CHECK(Told(input) == "gone:3");
	CHECK(devices.Find(first) == nullptr);
	(void)input.HandleEvent(Pad(SDL_EVENT_GAMEPAD_ADDED, 9));
	CHECK(devices.Find(first) == nullptr);
	CHECK(devices.At(FIRST_PAD_DEVICE).Handle.Index == first.Index);
	CHECK(devices.At(FIRST_PAD_DEVICE).Handle.Generation > first.Generation);
}

TEST_CASE("an unmapped joystick is numbered, past what the rows can show", "[input][devices]") {
	Played played;
	played.Actions.SetTracing(true);
	(void)played.Input.HandleEvent(Pad(SDL_EVENT_JOYSTICK_ADDED, 4));
	played.Feed();
	played.Tick();
	played.Input.BeginFrame();
	(void)played.Input.HandleEvent(PadButton(4, 20, true, false));
	SDL_Event hat{};
	hat.type = SDL_EVENT_JOYSTICK_HAT_MOTION;
	hat.jhat.which = 4;
	hat.jhat.value = SDL_HAT_RIGHTDOWN;
	(void)played.Input.HandleEvent(hat);
	SDL_Event axis{};
	axis.type = SDL_EVENT_JOYSTICK_AXIS_MOTION;
	axis.jaxis.which = 4;
	axis.jaxis.axis = 9;
	axis.jaxis.value = 32767;
	(void)played.Input.HandleEvent(axis);
	CHECK(Told(played.Input) == "joystick/button/20+ joystick/hat/0=100,-100 joystick/axis/9=100,0");
}

TEST_CASE("events and rows of one frame are one input", "[input][devices]") {
	Played played;
	played.Actions.SetTracing(true);
	const auto on = [&](std::string_view action) {
		return played.Actions.ReadTick(0, core::Name(action)).Value.AsBoolean();
	};
	(void)played.Input.HandleEvent(Pad(SDL_EVENT_GAMEPAD_ADDED, 5));
	played.Feed();
	played.Tick();

	// Pressed and released between two ticks. No row shows it at the tick.
	played.Input.BeginFrame();
	(void)played.Input.HandleEvent(Key(SDLK_SPACE, SDL_SCANCODE_SPACE, true));
	(void)played.Input.HandleEvent(Key(SDLK_SPACE, SDL_SCANCODE_SPACE, false));
	(void)played.Input.HandleEvent(PadAxis(5, SDL_GAMEPAD_AXIS_LEFTX, 32767));
	(void)played.Input.HandleEvent(Motion(4, 0, 0));
	played.Feed();
	// A second write of the same frame says nothing new.
	played.Feed();
	played.Tick();
	CHECK(on("Jump"));
	CHECK(played.Actions.ReadTick(0, core::Name("Jump")).Performed == 1);
	CHECK(played.Actions.ReadTick(0, core::Name("Move")).Value.AsVector2().X == Approx(1.0f));
	CHECK(played.Derived() == 0);
	played.Tick();
	CHECK_FALSE(on("Jump"));

	// A pad pulled out in the middle of a push stops, and comes back to its player.
	played.Input.BeginFrame();
	(void)played.Input.HandleEvent(Pad(SDL_EVENT_GAMEPAD_REMOVED, 5));
	played.Feed();
	played.Tick();
	CHECK(played.Actions.ReadTick(0, core::Name("Move")).Value.Magnitude() == 0.0f);
	played.Input.BeginFrame();
	(void)played.Input.HandleEvent(Pad(SDL_EVENT_GAMEPAD_ADDED, 6));
	(void)played.Input.HandleEvent(PadButton(6, SDL_GAMEPAD_BUTTON_SOUTH, true));
	played.Feed();
	played.Tick();
	CHECK(on("Jump"));

	// Losing the window lets go of what is held, and holding on brings nothing back.
	played.Input.BeginFrame();
	SDL_Event focus{};
	focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
	(void)played.Input.HandleEvent(focus);
	played.Feed();
	played.Tick();
	CHECK_FALSE(on("Jump"));
	CHECK(played.Derived() == 0);
}

TEST_CASE("a flood of input lets go instead of growing", "[input][devices]") {
	Translator input;
	(void)input.HandleEvent(Key(SDLK_W, SDL_SCANCODE_W, true));
	for (int index = 0; index < 3000; index++)
		(void)input.HandleEvent(Key(SDLK_E, SDL_SCANCODE_E, index % 2 == 0));
	CHECK(input.Devices().Events().size() <= input::DeviceAdapter::MAXIMUM_EVENTS);
	CHECK(input.Devices().Overflows() >= 1);
	// The mouse that never stops costs what a mouse does.
	Translator quick;
	for (uint64_t index = 0; index < 8000; index++)
		(void)quick.HandleEvent(Motion(1, 0, 1 + index * 1000));
	CHECK(quick.Devices().Events().size() <= 9);
	float moved = 0.0f;
	for (const PhysicalEvent &event : quick.Devices().Events())
		moved += event.Value.Frame.Position.X;
	CHECK(moved == 8000.0f);
}
