// SDL events as devices and typed controls, and what named actions make of them.

#include <engine/input/Translate.hpp>
#include <engine/inputactions/InputActions.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_pen.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <initializer_list>
#include <limits>
#include <string>
#include <vector>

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

	SDL_Event PenEvent(uint32_t type, SDL_PenID id = 7, uint64_t at = 0) {
		SDL_Event event{};
		event.type = type;
		event.common.timestamp = at;
		event.pproximity.which = id;
		return event;
	}

	SDL_Event PenTouch(bool down, bool eraser = false) {
		SDL_Event event = PenEvent(down ? SDL_EVENT_PEN_DOWN : SDL_EVENT_PEN_UP);
		event.ptouch.eraser = eraser;
		event.ptouch.down = down;
		return event;
	}

	SDL_Event PenButtonEvent(uint8_t button, bool down) {
		SDL_Event event = PenEvent(down ? SDL_EVENT_PEN_BUTTON_DOWN : SDL_EVENT_PEN_BUTTON_UP);
		event.pbutton.button = button;
		event.pbutton.down = down;
		return event;
	}

	SDL_Event PenMotion(float x, float y, uint64_t at = 0) {
		SDL_Event event = PenEvent(SDL_EVENT_PEN_MOTION, 7, at);
		event.pmotion.x = x;
		event.pmotion.y = y;
		return event;
	}

	SDL_Event PenAxis(SDL_PenAxis axis, float value, uint64_t at = 0) {
		SDL_Event event = PenEvent(SDL_EVENT_PEN_AXIS, 7, at);
		event.paxis.axis = axis;
		event.paxis.value = value;
		return event;
	}

	// What SDL makes of a pen for programs that know only a mouse, or only fingers.
	//@{
	SDL_Event PenMouse(uint8_t button, bool down) {
		SDL_Event event = Button(button, down);
		event.button.which = SDL_PEN_MOUSEID;
		return event;
	}

	SDL_Event PenMouseMotion(float x, float y, float byX, float byY, uint64_t at = 0) {
		SDL_Event event = Motion(byX, byY, at);
		event.motion.which = SDL_PEN_MOUSEID;
		event.motion.x = x;
		event.motion.y = y;
		return event;
	}

	SDL_Event PenFinger(uint32_t type) {
		SDL_Event event{};
		event.type = type;
		event.tfinger.touchID = SDL_PEN_TOUCHID;
		event.tfinger.fingerID = SDL_BUTTON_LEFT;
		event.tfinger.x = 0.5f;
		event.tfinger.y = 0.5f;
		return event;
	}
	//@}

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
		bool Pointer = true;

		void Feed() {
			HostInput host;
			host.Input = &Input.State();
			host.Controllers = &Input.Controllers();
			host.Touches = &Input.Touches();
			host.Sources[0].Devices = &Input.Devices().Devices();
			host.Sources[0].Events = Input.Devices().Events();
			host.Nanoseconds = Clock;
			host.Pointer = Pointer;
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

TEST_CASE("a pen says where it is, how hard it presses and how it leans", "[input][devices]") {
	Translator input;
	const auto told = [&](std::initializer_list<SDL_Event> events) {
		input.BeginFrame();
		for (const SDL_Event &event : events)
			(void)input.HandleEvent(event);
		return Told(input);
	};
	CHECK_FALSE(input.Devices().Devices().At(PEN_DEVICE).Connected);
	// One that leaves without having come is nobody.
	CHECK(told({PenEvent(SDL_EVENT_PEN_PROXIMITY_OUT)}).empty());

	// Coming near is not a touch, and the first place it is seen at is no motion.
	const std::string connected = "connected:" + std::to_string(PEN_DEVICE);
	CHECK(
		told({PenEvent(SDL_EVENT_PEN_PROXIMITY_IN), PenMotion(100, 50), PenMotion(103, 48)}) ==
		connected + " pen/near+ pen/delta=300,-200"
	);
	CHECK(input.Devices().Devices().At(PEN_DEVICE).Kind == DeviceKind::Pen);

	CHECK(
		told(
			{PenTouch(true),
			 PenAxis(SDL_PEN_AXIS_PRESSURE, 0.5f),
			 PenAxis(SDL_PEN_AXIS_XTILT, 45.0f),
			 PenAxis(SDL_PEN_AXIS_ROTATION, -90.0f),
			 PenAxis(SDL_PEN_AXIS_DISTANCE, 0.25f),
			 PenAxis(SDL_PEN_AXIS_SLIDER, 0.75f),
			 PenButtonEvent(1, true),
			 PenAxis(SDL_PEN_AXIS_YTILT, -90.0f),
			 PenAxis(SDL_PEN_AXIS_TANGENTIAL_PRESSURE, 1.0f)}
		) == "pen/tip+ pen/pressure=50,0 pen/tilt=50,0 pen/rotation=-50,0 pen/distance=25,0 pen/slider=75,0 "
			 "pen/button/1+ pen/tilt=50,-100 pen/squeeze=100,0"
	);
	// Said again, out of range, not a number, and an axis and a button of later pens.
	CHECK(
		told(
			{PenTouch(true),
			 PenAxis(SDL_PEN_AXIS_PRESSURE, 9.0f),
			 PenAxis(SDL_PEN_AXIS_PRESSURE, std::numeric_limits<float>::quiet_NaN()),
			 PenAxis(SDL_PEN_AXIS_COUNT, 1.0f),
			 PenButtonEvent(6, true),
			 PenButtonEvent(0, true)}
		) == "pen/pressure=100,0"
	);
	// Lifting ends the pressure, whether or not the tablet says so.
	CHECK(told({PenButtonEvent(1, false), PenTouch(false)}) == "pen/button/1- pen/tip- pen/pressure=0,0");
	CHECK(told({PenTouch(true, true), PenTouch(false, true)}) == "pen/eraser+ pen/eraser-");

	// Taken away in the middle of a stroke, the stroke is cancelled, not finished.
	CHECK(
		told({PenTouch(true), PenEvent(SDL_EVENT_PEN_PROXIMITY_OUT)}) ==
		"pen/tip+ pen/tip! pen/tilt=0,-100 pen/tilt=0,0 pen/rotation=0,0 pen/distance=0,0 pen/slider=0,0 "
		"pen/squeeze=0,0 pen/near-"
	);
	// Another pen, or the other end of this one, starts afresh.
	(void)told({PenMotion(10, 10), PenTouch(true)});
	CHECK(told({PenEvent(SDL_EVENT_PEN_PROXIMITY_IN, 8)}) == "pen/tip! pen/near- pen/near+");
	const std::string all = "cancel:" + std::to_string(PEN_DEVICE);
	SDL_Event focus{};
	focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
	CHECK(told({focus}).ends_with(all));

	// The finger SDL makes of a pen would be a second press.
	CHECK(told({PenFinger(SDL_EVENT_FINGER_DOWN)}).empty());
	CHECK(input.Touches().Active == 0);

	// Two seconds of a fast tablet in one frame, each report with the mouse's copy.
	Translator quick;
	for (uint64_t report = 1; report <= 600; report++) {
		const uint64_t at = report * 3'333'333;
		const auto place = static_cast<float>(report);
		(void)quick.HandleEvent(PenMotion(place, 0, at));
		(void)quick.HandleEvent(PenMouseMotion(place, 0, 1, 0, at));
		(void)quick.HandleEvent(PenAxis(SDL_PEN_AXIS_PRESSURE, place / 1000.0f, at));
		(void)quick.HandleEvent(PenAxis(SDL_PEN_AXIS_XTILT, place / 10.0f, at));
	}
	CHECK(quick.Devices().Overflows() == 0);
	float moved = 0.0f;
	float copied = 0.0f;
	uint64_t last = 0;
	bool rising = true;
	for (const PhysicalEvent &event : quick.Devices().Events()) {
		if (event.Kind == PhysicalEventKind::Motion)
			(event.FromPen ? copied : moved) += event.Value.Frame.Position.X;
		rising = rising && event.Sequence > last;
		last = event.Sequence;
	}
	CHECK(moved == 599.0f);
	CHECK(copied == 600.0f);
	CHECK(rising);
}

TEST_CASE("one stroke of a pen is not also a click", "[input][devices]") {
	Played played;
	std::vector<MapIssue> issues;
	const auto map = ParseMap(
		R"({"version": 1, "name": "Paint",
			"contexts": [{"name": "Canvas"}, {"name": "World", "active": true}],
			"actions": [
				{"name": "Draw", "contexts": ["Canvas"], "bindings": ["pen/tip"]},
				{"name": "Erase", "contexts": ["Canvas"], "bindings": ["pen/eraser"]},
				{"name": "Weight", "type": "Scalar", "contexts": ["Canvas"], "bindings": ["pen/pressure"]},
				{"name": "Brush", "type": "Vector2", "contexts": ["Canvas"], "bindings": ["pen/position"]},
				{"name": "Shoot", "contexts": ["World"], "bindings": ["mouse/button/primary"]},
				{"name": "Aim", "contexts": ["World"], "bindings": ["mouse/button/secondary"]}]})",
		issues
	);
	REQUIRE(map.has_value());
	REQUIRE(played.Actions.SetLayer("test", 0, *map, issues));
	const auto on = [&](std::string_view action) {
		return played.Actions.ReadTick(0, core::Name(action)).Value.AsBoolean();
	};
	const auto frame = [&](std::initializer_list<SDL_Event> events) {
		played.Input.BeginFrame();
		for (const SDL_Event &event : events)
			(void)played.Input.HandleEvent(event);
		played.Feed();
		played.Tick();
	};

	// Nothing live reads the pen, so it is a mouse, as in every game that never heard
	// of one.
	frame({PenEvent(SDL_EVENT_PEN_PROXIMITY_IN), PenMotion(5, 5), PenMouseMotion(5, 5, 5, 5)});
	frame({PenTouch(true), PenMouse(SDL_BUTTON_LEFT, true)});
	CHECK(on("Shoot"));
	CHECK_FALSE(on("Draw"));
	frame({PenTouch(false), PenMouse(SDL_BUTTON_LEFT, false)});
	CHECK_FALSE(on("Shoot"));

	// Over a canvas the stroke draws, with its weight and place, and shoots nothing.
	REQUIRE(played.Actions.EnableContext(0, "Canvas", true));
	played.Tick();
	frame(
		{PenTouch(true),
		 PenMouse(SDL_BUTTON_LEFT, true),
		 PenAxis(SDL_PEN_AXIS_PRESSURE, 0.4f),
		 PenMotion(20, 30),
		 PenMouseMotion(20, 30, 15, 25)}
	);
	CHECK(on("Draw"));
	CHECK_FALSE(on("Shoot"));
	CHECK(played.Actions.ReadTick(0, core::Name("Weight")).Value.AsScalar() == Approx(0.4f));
	CHECK(played.Actions.ReadTick(0, core::Name("Brush")).Value.AsVector2().Y == 30.0f);
	// A barrel button nothing reads is still the mouse's other button.
	frame({PenButtonEvent(1, true), PenMouse(SDL_BUTTON_RIGHT, true)});
	CHECK(on("Aim"));
	frame(
		{PenButtonEvent(1, false),
		 PenMouse(SDL_BUTTON_RIGHT, false),
		 PenTouch(false),
		 PenMouse(SDL_BUTTON_LEFT, false)}
	);
	CHECK_FALSE(on("Draw"));
	CHECK(played.Actions.ReadTick(0, core::Name("Weight")).Value.AsScalar() == 0.0f);
	// The mouse on the desk is nobody's copy.
	frame({Button(SDL_BUTTON_LEFT, true)});
	CHECK(on("Shoot"));
	frame({Button(SDL_BUTTON_LEFT, false)});
	// The other end.
	frame({PenTouch(true, true), PenMouse(SDL_BUTTON_LEFT, true)});
	CHECK(on("Erase"));
	CHECK_FALSE(on("Shoot"));

	// A world that stops hearing the pointer lets go of the pen as well.
	played.Input.BeginFrame();
	played.Pointer = false;
	played.Feed();
	played.Tick();
	CHECK_FALSE(on("Erase"));
	played.Pointer = true;
	frame({PenTouch(false, true), PenMouse(SDL_BUTTON_LEFT, false)});

	// A player binds the pen by touching it down, not by bringing it near.
	std::string reason;
	REQUIRE(played.Actions.BeginRebind(0, "Erase", "", {}, reason));
	frame({PenEvent(SDL_EVENT_PEN_PROXIMITY_OUT)});
	frame({PenEvent(SDL_EVENT_PEN_PROXIMITY_IN), PenAxis(SDL_PEN_AXIS_DISTANCE, 0.9f)});
	CHECK(played.Actions.Slot(0)->Rebind.Phase == RebindPhase::Capturing);
	frame({PenButtonEvent(2, true), PenMouse(SDL_BUTTON_MIDDLE, true)});
	CHECK(played.Actions.Slot(0)->Rebind.Captured == "pen/button/2");
}
