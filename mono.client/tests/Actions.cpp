#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>
#include <catch2/catch_test_macros.hpp>

#include <client/Actions.hpp>

TEST_SUITE_ID("client.actions")

using client::Action;
using client::Actions;

namespace {
	SDL_Event KeyEvent(SDL_Keycode key, bool down, bool repeat = false) {
		SDL_Event event{};
		event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
		event.key.key = key;
		event.key.repeat = repeat;
		return event;
	}
}

TEST_CASE("bound keys fire their action once per press and for one frame", "[input]") {
	Actions actions;
	actions.BeginFrame();

	REQUIRE(actions.HandleEvent(KeyEvent(SDLK_F3, true)));
	CHECK(actions.Fired(Action::ToggleStatistics));
	CHECK_FALSE(actions.Fired(Action::ToggleFrameGraph));

	actions.BeginFrame();
	REQUIRE(actions.HandleEvent(KeyEvent(SDLK_F5, true)));
	CHECK(actions.Fired(Action::ToggleFrameGraph));

	// A fire lasts one frame.
	actions.BeginFrame();
	CHECK_FALSE(actions.Fired(Action::ToggleFrameGraph));

	// The OS turns a held key into a stream of presses. An action is an
	// intent, and holding F5 is one intent.
	actions.HandleEvent(KeyEvent(SDLK_F5, true, /*repeat=*/true));
	CHECK_FALSE(actions.Fired(Action::ToggleFrameGraph));

	// Escape opens settings and F12 remains the explicit quit binding.
	actions.BeginFrame();
	REQUIRE(actions.HandleEvent(KeyEvent(SDLK_ESCAPE, true)));
	CHECK(actions.Fired(Action::ToggleSettings));
	CHECK_FALSE(actions.Fired(Action::Quit));
	actions.BeginFrame();
	REQUIRE(actions.HandleEvent(KeyEvent(SDLK_F12, true)));
	CHECK(actions.Fired(Action::Quit));

	// A window close request is the quit action too.
	actions.BeginFrame();
	SDL_Event close{};
	close.type = SDL_EVENT_QUIT;
	REQUIRE(actions.HandleEvent(close));
	CHECK(actions.Fired(Action::Quit));

	// An unbound key is not consumed, pressed or repeated.
	CHECK_FALSE(actions.HandleEvent(KeyEvent(SDLK_J, true)));
	CHECK_FALSE(actions.HandleEvent(KeyEvent(SDLK_J, true, /*repeat=*/true)));
}

TEST_CASE("held tracks the key going down and up", "[input]") {
	Actions actions;

	actions.BeginFrame();
	REQUIRE_FALSE(actions.Held(Action::ScrollProfilerDown));

	actions.HandleEvent(KeyEvent(SDLK_PAGEDOWN, true));
	REQUIRE(actions.Held(Action::ScrollProfilerDown));

	actions.BeginFrame();
	REQUIRE(actions.Held(Action::ScrollProfilerDown));

	actions.HandleEvent(KeyEvent(SDLK_PAGEDOWN, false));
	REQUIRE_FALSE(actions.Held(Action::ScrollProfilerDown));
}

TEST_CASE("every action has a name and a discoverable binding", "[input]") {
	// The overlay shows the binding, so an action without one is a feature
	// nobody can find.
	for (uint8_t index = 0; index < static_cast<uint8_t>(Action::Count); index++) {
		const auto action = static_cast<Action>(index);
		REQUIRE(client::GetActionName(action) != "?");
		REQUIRE_FALSE(client::GetActionBinding(action).empty());
	}
}

TEST_CASE("synthetic and physical sources hold an action independently", "[input]") {
	Actions actions;
	actions.BeginFrame();
	REQUIRE(actions.HandleEvent(KeyEvent(SDLK_PAGEDOWN, true)));
	REQUIRE(actions.HandleSyntheticEvent(KeyEvent(SDLK_PAGEDOWN, true)));
	REQUIRE(actions.HandleSyntheticEvent(KeyEvent(SDLK_PAGEUP, true)));
	actions.CancelSyntheticInput();
	CHECK(actions.Held(Action::ScrollProfilerDown));
	CHECK(actions.Fired(Action::ScrollProfilerDown));
	CHECK_FALSE(actions.Held(Action::ScrollProfilerUp));
	CHECK_FALSE(actions.Fired(Action::ScrollProfilerUp));
	REQUIRE(actions.HandleEvent(KeyEvent(SDLK_PAGEDOWN, false)));
	CHECK_FALSE(actions.Held(Action::ScrollProfilerDown));

	// Releasing one action source keeps the other held.
	REQUIRE(actions.HandleSyntheticEvent(KeyEvent(SDLK_PAGEDOWN, true)));
	REQUIRE(actions.HandleEvent(KeyEvent(SDLK_PAGEDOWN, true)));
	REQUIRE(actions.HandleSyntheticEvent(KeyEvent(SDLK_PAGEDOWN, false)));
	CHECK(actions.Held(Action::ScrollProfilerDown));
	REQUIRE(actions.HandleEvent(KeyEvent(SDLK_PAGEDOWN, false)));
	CHECK_FALSE(actions.Held(Action::ScrollProfilerDown));
}

TEST_CASE("the frame graph's letters are the game's while it is closed", "[input]") {
	Actions actions;
	const std::pair<SDL_Keycode, Action> keys[]{
		{SDLK_E, Action::NextProfilerStatistic},
		{SDLK_Q, Action::PreviousProfilerStatistic},
		{SDLK_F1, Action::WriteProfilerReport},
	};
	for (const auto &[key, action] : keys) {
		INFO(client::GetActionName(action));
		actions.SetProfilerKeys(false);
		actions.BeginFrame();
		CHECK_FALSE(actions.HandleEvent(KeyEvent(key, true)));
		CHECK_FALSE(actions.Fired(action));
		CHECK_FALSE(actions.Held(action));

		actions.SetProfilerKeys(true);
		CHECK(actions.HandleEvent(KeyEvent(key, true)));
		CHECK(actions.Fired(action));

		// Let go after the panel closed.
		actions.SetProfilerKeys(false);
		actions.HandleEvent(KeyEvent(key, false));
		CHECK_FALSE(actions.Held(action));
	}
}

TEST_CASE("a key that writes a character is no action while somebody types", "[input]") {
	Actions actions;
	actions.SetProfilerKeys(true);
	for (const auto key : {SDLK_MINUS, SDLK_EQUALS, SDLK_E, SDLK_Q}) {
		INFO(SDL_GetKeyName(key));
		actions.SetTyping(true);
		actions.BeginFrame();
		CHECK_FALSE(actions.HandleEvent(KeyEvent(key, true)));

		// Ctrl+E is a shortcut and not the letter.
		actions.SetTyping(false);
		SDL_Event shortcut = KeyEvent(key, true);
		shortcut.key.mod = SDL_KMOD_LCTRL;
		CHECK_FALSE(actions.HandleEvent(shortcut));
		for (uint8_t index = 0; index < static_cast<uint8_t>(Action::Count); index++) {
			CHECK_FALSE(actions.Fired(static_cast<Action>(index)));
			CHECK_FALSE(actions.Held(static_cast<Action>(index)));
		}

		CHECK(actions.HandleEvent(KeyEvent(key, true)));
		CHECK(actions.HandleEvent(KeyEvent(key, false)));
	}

	// No text box wants these, and a key let go while typing does not stay held.
	actions.HandleEvent(KeyEvent(SDLK_MINUS, true));
	actions.SetTyping(true);
	actions.HandleEvent(KeyEvent(SDLK_MINUS, false));
	CHECK_FALSE(actions.Held(Action::DecreaseProfilerDepth));
	actions.BeginFrame();
	CHECK(actions.HandleEvent(KeyEvent(SDLK_F5, true)));
	CHECK(actions.Fired(Action::ToggleFrameGraph));
	CHECK(actions.HandleEvent(KeyEvent(SDLK_ESCAPE, true)));
	CHECK(actions.Fired(Action::ToggleSettings));
}

TEST_CASE("focus loss clears physical and synthetic action holds", "[input]") {
	Actions actions;
	REQUIRE(actions.HandleEvent(KeyEvent(SDLK_PAGEDOWN, true)));
	REQUIRE(actions.HandleSyntheticEvent(KeyEvent(SDLK_PAGEUP, true)));
	SDL_Event focus{};
	focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
	CHECK_FALSE(actions.HandleEvent(focus));
	CHECK_FALSE(actions.Held(Action::ScrollProfilerDown));
	CHECK_FALSE(actions.Held(Action::ScrollProfilerUp));
}
