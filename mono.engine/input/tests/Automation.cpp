// Emulated input through the translator real input goes through.

#include <engine/ecs/Store.hpp>
#include <engine/input/Automation.hpp>
#include <engine/input/Translate.hpp>
#include <engine/inputactions/Device.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>

TEST_SUITE_ID("engine.input.automation")
TEST_DEPENDS("engine.input.translate")

using Catch::Approx;
using engine::core::Vector2;
using engine::ecs::Store;
using engine::input::AutomationDriver;
using engine::input::AutomationSurface;
using engine::input::Translator;
using namespace engine::scene;

namespace {
	constexpr AutomationSurface SCREEN{0, {800.0f, 600.0f}};

	// A host with one world, one translator and the driver between them.
	struct Played {
		Store World{"played"};
		Translator Input;
		AutomationDriver Driver;
		uint64_t Tick = 0;
		int Cancelled = 0;

		AutomationDriver::Sink Sink() {
			return {
				[this](const SDL_Event &event) { (void)Input.HandleSyntheticEvent(event); },
				[this] {
					Cancelled++;
					Input.CancelSyntheticInput();
				},
			};
		}

		AutomationState &State() {
			return EnsureAutomation(World);
		}

		void Ask(std::vector<AutomationState::Step> steps) {
			REQUIRE(State().Admit(Tick, steps.size()) == AutomationRefusal::None);
			State().Queue("any", std::move(steps), 0, Tick, {1, {}});
		}

		// One frame of one tick, and what the world reads in it.
		const InputState &Frame(AutomationRefusal blocked = AutomationRefusal::None) {
			World.AdvanceTick(1.0f / 60.0f);
			Tick = World.Time().Tick;
			Input.BeginFrame();
			Driver.Drive(World, SCREEN, Input.State().MousePosition, blocked, Sink());
			return Input.State();
		}
	};

	InputAutomationEvent Make(InputAutomationKind kind, KeyCode code, float x = 0.0f, float y = 0.0f) {
		return {.Kind = kind, .State = InputAutomationState::Down, .X = x, .Y = y, .Code = code};
	}

	InputAutomationEvent Up(InputAutomationEvent event) {
		event.State = InputAutomationState::Up;
		return event;
	}
}

TEST_CASE("every keyboard key a script can name reaches the game as that key", "[automation]") {
	Played played;
	played.Frame();
	size_t known = 0;
	for (uint8_t index = 1; index < static_cast<uint8_t>(KeyCode::KeyboardCount); index++) {
		const auto code = static_cast<KeyCode>(index);
		INFO("key " << static_cast<int>(index));
		const InputAutomationEvent press = Make(InputAutomationKind::Key, code);
		played.Ask({{1, press}, {2, Up(press)}});
		CHECK(played.Frame().IsKeyDown(code));
		CHECK_FALSE(played.Frame().IsKeyDown(code));
		known++;
	}
	CHECK(known > 60);
}

TEST_CASE("an emulated mouse moves, presses where it is, and turns the wheel", "[automation]") {
	Played played;
	played.Frame();
	InputAutomationEvent press{.Kind = InputAutomationKind::MouseButton, .State = InputAutomationState::Down};
	press.Button = "right";
	played.Ask({
		{1, InputAutomationEvent{.Kind = InputAutomationKind::MouseMove, .X = 120.0f, .Y = 40.0f}},
		{1, press},
		{2, Up(press)},
		{2, InputAutomationEvent{.Kind = InputAutomationKind::MouseWheel, .Wheel = -2.0f}},
		{3,
		 InputAutomationEvent{
			 .Kind = InputAutomationKind::MouseMove, .X = -500.0f, .Y = 5.0f, .Relative = true
		 }},
	});
	{
		const InputState &now = played.Frame();
		CHECK(now.MousePosition == Vector2{120.0f, 40.0f});
		CHECK(now.IsButtonDown(MouseButton::Right));
		CHECK_FALSE(now.IsButtonDown(MouseButton::Left));
	}
	{
		const InputState &now = played.Frame();
		CHECK_FALSE(now.IsButtonDown(MouseButton::Right));
		CHECK(now.WheelDelta == Approx(-2.0f));
	}
	{
		// The pointer stops at the edge and the motion does not.
		const InputState &now = played.Frame();
		CHECK(now.MousePosition == Vector2{0.0f, 45.0f});
		CHECK(now.MouseDelta.X == Approx(-500.0f));
	}
}

TEST_CASE("an emulated gamepad reads back the numbers that were asked for", "[automation]") {
	Played played;
	played.Frame();
	const InputAutomationEvent jump = Make(InputAutomationKind::GamepadButton, KeyCode::ButtonA);
	played.Ask({
		{1, Make(InputAutomationKind::GamepadAxis, KeyCode::Thumbstick1, 0.5f, -1.0f)},
		{1, jump},
		{1, Make(InputAutomationKind::GamepadAxis, KeyCode::ButtonR2, 0.25f)},
		{2, Up(jump)},
		{2, Make(InputAutomationKind::GamepadAxis, KeyCode::Thumbstick1)},
	});
	const auto axis = [&](ControllerAxis which) {
		return played.Input.Controllers().Slots[0].Axes[static_cast<size_t>(which)];
	};
	played.Frame();
	const auto &pad = played.Input.Controllers().Slots[0];
	REQUIRE(pad.Connected);
	CHECK(axis(ControllerAxis::LeftX) == Approx(0.5f).margin(0.001));
	CHECK(axis(ControllerAxis::LeftY) == Approx(-1.0f).margin(0.001));
	CHECK(axis(ControllerAxis::RightTrigger) == Approx(0.25f).margin(0.001));
	CHECK(pad.IsDown(ControllerButton::A));
	CHECK(played.State().Held().size() == 3);

	played.Frame();
	CHECK(axis(ControllerAxis::LeftX) == 0.0f);
	CHECK(axis(ControllerAxis::LeftY) == 0.0f);
	CHECK_FALSE(pad.IsDown(ControllerButton::A));
	CHECK(played.State().Held().size() == 1);

	// Stopping takes the whole pad away.
	played.Frame(AutomationRefusal::StoppedByUser);
	CHECK_FALSE(played.Input.Controllers().Slots[0].Connected);
	CHECK(played.Cancelled == 1);
	CHECK(played.State().CancelReason() == "StoppedByUser");
}

TEST_CASE("input held in one world does not follow the player to another", "[automation]") {
	Played played;
	played.Frame();
	played.Ask({{1, Make(InputAutomationKind::Key, KeyCode::W)}});
	CHECK(played.Frame().IsKeyDown(KeyCode::W));

	SECTION("when the host says it left") {
		played.Driver.Leave(played.World, played.Sink());
		CHECK_FALSE(played.Input.State().IsKeyDown(KeyCode::W));
		CHECK(played.State().Admit(9, 1) == AutomationRefusal::NoHost);
	}
	SECTION("when the host just drives the next one") {
		Store other("other");
		played.Driver.Drive(other, SCREEN, {}, AutomationRefusal::None, played.Sink());
		CHECK_FALSE(played.Input.State().IsKeyDown(KeyCode::W));
	}
	CHECK(played.Cancelled == 1);
}

TEST_CASE("what a script that ended held is taken back as a cancel", "[automation]") {
	Played played;
	played.Frame();
	played.Ask({{1, Make(InputAutomationKind::Key, KeyCode::W)}});
	CHECK(played.Frame().IsKeyDown(KeyCode::W));
	played.State().ReleaseRuntime(1, played.Tick);
	CHECK_FALSE(played.Frame().IsKeyDown(KeyCode::W));
	CHECK(played.Cancelled == 1);
	const auto &events = played.Input.Devices().Events();
	CHECK(std::ranges::any_of(events, [](const auto &event) {
		return event.Kind == engine::inputactions::PhysicalEventKind::Cancel;
	}));
	CHECK(std::ranges::none_of(events, [](const auto &event) {
		return event.Kind == engine::inputactions::PhysicalEventKind::Release;
	}));
	played.Frame();
	CHECK(played.Cancelled == 1);
}

TEST_CASE("fingers and text arrive as a touch screen and a keyboard send them", "[automation]") {
	Played played;
	played.Frame();
	TouchAutomationEvent finger{.Finger = 3, .Phase = TouchAutomationPhase::Down, .X = 400.0f, .Y = 150.0f};
	TouchAutomationEvent lift = finger;
	lift.Phase = TouchAutomationPhase::Up;
	InputAutomationEvent text{.Kind = InputAutomationKind::Text};
	text.Text = "h\xC3\xA9";
	std::vector<SDL_Event> events;
	std::vector<std::string> typed;
	auto sink = played.Sink();
	sink.Feed = [&](const SDL_Event &event) {
		events.push_back(event);
		if (event.type == SDL_EVENT_TEXT_INPUT) typed.emplace_back(event.text.text);
	};
	played.Ask({{0, finger}, {0, lift}, {0, text}});
	// A press never comes with its own release: that waits for the next frame.
	CHECK(played.Driver.Drive(played.World, SCREEN, {}, AutomationRefusal::None, sink) == 1);
	CHECK(played.Driver.Drive(played.World, SCREEN, {}, AutomationRefusal::None, sink) == 2);
	REQUIRE(events.size() == 3);
	CHECK(events[0].type == SDL_EVENT_FINGER_DOWN);
	CHECK(events[0].tfinger.x == Approx(0.5f));
	CHECK(events[0].tfinger.y == Approx(0.25f));
	CHECK(events[1].type == SDL_EVENT_FINGER_UP);
	CHECK(events[1].tfinger.fingerID == events[0].tfinger.fingerID);
	REQUIRE(typed.size() == 1);
	CHECK(typed[0] == "h\xC3\xA9");
}
