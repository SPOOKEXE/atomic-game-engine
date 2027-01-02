// What the player is told while a script has the input, and how they take it back.

#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/input/Automation.hpp>
#include <engine/input/Translate.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/InputAutomation.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>
#include <catch2/catch_test_macros.hpp>

#include <client/ScriptInput.hpp>
#include <string>
#include <vector>

TEST_SUITE_ID("client.scriptinput")
TEST_DEPENDS("engine.input.automation")

TEST_CASE("the player is told while a script drives, and one key stops it", "[automation]") {
	client::ScriptInputNotice notice;
	notice.Update(false, 0.0);
	CHECK(notice.Text().empty());

	notice.Update(true, 1.0);
	CHECK(notice.Text().find("F11 stops it") != std::string_view::npos);
	// Taps a second apart do not make the line blink.
	notice.Update(false, 2.0);
	CHECK_FALSE(notice.Text().empty());
	notice.Update(false, 3.0);
	CHECK(notice.Text().empty());

	notice.Update(true, 4.0);
	notice.Toggle(4.0);
	CHECK_FALSE(notice.Allowed);
	notice.Update(true, 4.1);
	CHECK(notice.Text().find("may not") != std::string_view::npos);
	notice.Update(true, 9.0);
	CHECK(notice.Text().empty());

	notice.Toggle(10.0);
	CHECK(notice.Allowed);
	notice.Update(false, 10.0);
	CHECK(notice.Text() == "Scripts may control the input");
}

namespace {
	using engine::scene::AutomationRefusal;
	using engine::scene::InputAutomationEvent;
	using engine::scene::InputAutomationKind;
	using engine::scene::InputAutomationState;
	using engine::scene::KeyCode;

	// The client's frame as far as named actions go: one translator hears the person
	// and the script, and the world's rows and actions are written from it.
	struct Window {
		engine::ecs::Store World{"actions"};
		engine::ecs::Scheduler Systems;
		engine::input::Translator Input;
		engine::input::AutomationDriver Automation;
		AutomationRefusal Blocked = AutomationRefusal::None;
		uint64_t Read = 0;

		Window() {
			engine::scene::RegisterSceneComponents();
			engine::inputactions::RegisterInputActionClasses();
			World.SetResource(engine::scene::InputState{});
			World.SetResource(engine::scene::ControllerState{});
			World.SetResource(engine::scene::TouchState{});
			engine::inputactions::InstallInputActions(World, Systems);
			std::vector<engine::inputactions::MapIssue> issues;
			auto map = engine::inputactions::ParseMap(
				R"({"version": 1, "name": "Test", "actions": [
					{"name": "Fire", "bindings": ["keyboard/e"]},
					{"name": "Boost", "bindings": ["gamepad/button/west"]}]})",
				issues
			);
			REQUIRE(map.has_value());
			REQUIRE(engine::inputactions::ActionsOf(World)->SetLayer("test", 0, std::move(*map), issues));
			(void)Frames();
		}

		// A few frames, and what became of the two actions in them.
		std::string Frames() {
			for (int frame = 0; frame < 4; frame++) {
				Input.BeginFrame();
				for (const SDL_Event &event : Person)
					(void)Input.HandleEvent(event);
				Person.clear();
				(void)Automation.Drive(
					World,
					{0, {800.0f, 600.0f}},
					Input.State().MousePosition,
					Blocked,
					{.Feed = [&](const SDL_Event &event) { (void)Input.HandleSyntheticEvent(event); },
					 .Cancel = [&] { Input.CancelSyntheticInput(); }}
				);
				*World.ResourceMutable<engine::scene::InputState>() = Input.State();
				*World.ResourceMutable<engine::scene::ControllerState>() = Input.Controllers();
				engine::inputactions::HardwareInput hardware;
				hardware.Sources[0].Devices = &Input.Devices().Devices();
				hardware.Sources[0].Events = Input.Devices().Events();
				hardware.Nanoseconds = SDL_GetTicksNS();
				engine::inputactions::FeedInputActions(World, hardware);
				Systems.Tick(World, 1.0f / 60.0f);
			}
			std::string heard;
			const auto &ring = engine::inputactions::ActionsOf(World)->Transitions();
			for (; Read < ring.Written; Read++) {
				const engine::inputactions::ActionTransition &row = ring.At(Read);
				const std::string_view name = row.Action.Text();
				if (row.Kind == engine::inputactions::TransitionKind::Changed ||
					(name != "Fire" && name != "Boost"))
					continue;
				if (!heard.empty()) heard += ' ';
				heard += std::string(name) + ":" + std::string(engine::inputactions::Describe(row.Kind));
			}
			return heard;
		}

		void Script(InputAutomationKind kind, KeyCode code, bool down) {
			InputAutomationEvent event;
			event.Kind = kind;
			event.State = down ? InputAutomationState::Down : InputAutomationState::Up;
			event.Code = code;
			engine::scene::EnsureAutomation(World).Queue("one", {{0, event}}, 0, World.Time().Tick, {7, {}});
		}

		void Hand(bool down) {
			SDL_Event event{};
			event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
			event.key.key = SDLK_E;
			event.key.scancode = SDL_SCANCODE_E;
			event.key.down = down;
			event.key.timestamp = SDL_GetTicksNS();
			Person.push_back(event);
		}

		std::vector<SDL_Event> Person;
	};
}

TEST_CASE("a named action hears a script and a person as one player", "[automation]") {
	Window window;
	constexpr auto KEY = InputAutomationKind::Key;
	constexpr auto PAD = InputAutomationKind::GamepadButton;

	window.Script(KEY, KeyCode::E, true);
	CHECK(window.Frames() == "Fire:Started Fire:Performed");
	window.Script(KEY, KeyCode::E, false);
	CHECK(window.Frames() == "Fire:Completed");

	// Whoever presses second and whoever lets go first says nothing.
	window.Hand(true);
	CHECK(window.Frames() == "Fire:Started Fire:Performed");
	window.Script(KEY, KeyCode::E, true);
	CHECK(window.Frames().empty());
	window.Hand(false);
	CHECK(window.Frames().empty());

	SECTION("the person stops the script") {
		window.Blocked = AutomationRefusal::StoppedByUser;
		CHECK(window.Frames() == "Fire:Cancelled");
		window.Blocked = AutomationRefusal::None;
	}
	SECTION("the window loses the focus") {
		SDL_Event focus{};
		focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
		window.Person.push_back(focus);
		window.Blocked = AutomationRefusal::NotFocused;
		CHECK(window.Frames() == "Fire:Cancelled");
		focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
		window.Person.push_back(focus);
		window.Blocked = AutomationRefusal::None;
	}
	SECTION("the script ends") {
		engine::scene::EnsureAutomation(window.World).ReleaseRuntime(7, window.World.Time().Tick);
		CHECK(window.Frames() == "Fire:Cancelled");
	}
	SECTION("the person holds it while the script is stopped") {
		window.Hand(true);
		CHECK(window.Frames().empty());
		window.Blocked = AutomationRefusal::StoppedByUser;
		CHECK(window.Frames().empty());
		window.Hand(false);
		CHECK(window.Frames() == "Fire:Completed");
		window.Blocked = AutomationRefusal::None;
	}
	CHECK(window.Frames().empty());

	window.Script(PAD, KeyCode::ButtonX, true);
	CHECK(window.Frames() == "Boost:Started Boost:Performed");
	window.Script(PAD, KeyCode::ButtonX, false);
	CHECK(window.Frames() == "Boost:Completed");
	window.Script(PAD, KeyCode::ButtonX, true);
	CHECK(window.Frames() == "Boost:Started Boost:Performed");
	window.Blocked = AutomationRefusal::StoppedByUser;
	CHECK(window.Frames() == "Boost:Cancelled");
	CHECK(window.Frames().empty());
}
