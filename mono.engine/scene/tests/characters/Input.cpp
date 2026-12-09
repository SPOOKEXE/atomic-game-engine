#include <engine/scene/characters/Input.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>

TEST_SUITE_ID("engine.scene.input")

using engine::scene::Describe;
using engine::scene::InputSource;
using engine::scene::InputState;
using engine::scene::KeyBits;
using engine::scene::KeyCode;
using engine::scene::KeyFromName;
using engine::scene::MouseBehavior;
using engine::scene::MouseButton;

// The invariant `scene/AGENTS.md` states: a component is serialised as its
// object representation - `Column::Write` sends `sizeof(T)` bytes and does not
// know which of them a member claimed - so a byte the compiler inserted and
// nobody declared reaches a save file uninitialised.
//
// `static_assert` rather than a runtime `CHECK`, because the failure is a fact
// about the type and should stop the build that introduced it rather than a run
// that happens to execute this file.
static_assert(
	offsetof(InputState, Reserved) + sizeof(InputState::Reserved) == sizeof(InputState),
	"InputState::Reserved must reach the end of the object, or the bytes past it are unnamed "
	"padding that Column::Write puts in a save file uninitialised"
);

TEST_CASE("a key bit sets and clears alone, and a key past the end is refused", "[scene][input]") {
	KeyBits bits;
	CHECK_FALSE(bits.Any());

	bits.Set(KeyCode::W, true);
	bits.Set(KeyCode::Space, true);
	CHECK(bits.Has(KeyCode::W));
	CHECK(bits.Any());

	// The neighbours, because a shift computed from the wrong ordinal sets a
	// bit one along and every single-key check still passes.
	CHECK_FALSE(bits.Has(KeyCode::V));
	CHECK_FALSE(bits.Has(KeyCode::X));

	bits.Set(KeyCode::W, false);
	CHECK_FALSE(bits.Has(KeyCode::W));
	CHECK(bits.Has(KeyCode::Space));
	bits.Set(KeyCode::Space, false);
	CHECK_FALSE(bits.Any());

	// `Count` is not a key. Setting it would index one word past the array.
	bits.Set(KeyCode::Count, true);
	CHECK_FALSE(bits.Any());
	CHECK_FALSE(bits.Has(KeyCode::Count));
}

TEST_CASE("every input edge is the difference between two frames", "[scene][input]") {
	// A fresh state is the first frame: nothing measured, so every edge
	// answers no rather than reading an unwritten `Previous`, and the window
	// defaults draw the pointer and leave it free.
	InputState state;
	CHECK_FALSE(state.IsKeyDown(KeyCode::Space));
	CHECK_FALSE(state.WasKeyPressed(KeyCode::Space));
	CHECK_FALSE(state.WasButtonPressed(MouseButton::Left));
	CHECK_FALSE(state.WasFocusGained());
	CHECK_FALSE(state.WasFocusLost());
	CHECK_FALSE(state.WasLastSourceChanged());
	CHECK_FALSE(state.HasFrameEvents());
	CHECK(state.Focused);
	CHECK(state.MouseIconEnabled);
	CHECK(state.Behaviour == MouseBehavior::Default);
	CHECK(state.LastSource == InputSource::Keyboard);

	// A key: pressed, then held, then released. Held is not pressed: a bound
	// action fires on the edge, and a held key reporting a press every frame
	// turns one jump into a flight.
	state.Down.Set(KeyCode::Space, true);
	CHECK(state.WasKeyPressed(KeyCode::Space));
	CHECK(state.HasFrameEvents());
	state.Previous = state.Down;
	CHECK(state.IsKeyDown(KeyCode::Space));
	CHECK_FALSE(state.WasKeyPressed(KeyCode::Space));
	CHECK_FALSE(state.WasKeyReleased(KeyCode::Space));
	CHECK_FALSE(state.HasFrameEvents());
	state.Down.Set(KeyCode::Space, false);
	CHECK_FALSE(state.IsKeyDown(KeyCode::Space));
	CHECK(state.WasKeyReleased(KeyCode::Space));
	state.Previous = state.Down;

	// A mouse button the same way, and the right button's edge is not the
	// left's: a mask from the wrong ordinal answers right for one button only.
	state.Buttons = static_cast<uint8_t>(1u << static_cast<uint8_t>(MouseButton::Right));
	CHECK(state.WasButtonPressed(MouseButton::Right));
	CHECK_FALSE(state.WasButtonPressed(MouseButton::Left));
	CHECK_FALSE(state.WasButtonPressed(MouseButton::Middle));
	CHECK_FALSE(state.IsButtonDown(MouseButton::Left));
	CHECK(state.HasFrameEvents());
	state.PreviousButtons = state.Buttons;
	CHECK(state.IsButtonDown(MouseButton::Right));
	CHECK_FALSE(state.WasButtonPressed(MouseButton::Right));
	CHECK_FALSE(state.HasFrameEvents());
	state.Buttons = 0;
	CHECK(state.WasButtonReleased(MouseButton::Right));
	state.PreviousButtons = state.Buttons;

	// Pointer and wheel motion are frame events with no edge pair.
	state.MouseDelta.X = 1.0f;
	CHECK(state.HasFrameEvents());
	state.MouseDelta = {};
	state.WheelDelta = -1.0f;
	CHECK(state.HasFrameEvents());
	state.WheelDelta = 0.0f;
	CHECK_FALSE(state.HasFrameEvents());

	// The device change is an edge, and it changes back, which a one-way flag
	// would miss.
	state.LastSource = InputSource::MouseMovement;
	CHECK(state.WasLastSourceChanged());
	CHECK(state.HasFrameEvents());
	state.PreviousLastSource = state.LastSource;
	CHECK_FALSE(state.WasLastSourceChanged());
	state.LastSource = InputSource::Keyboard;
	CHECK(state.WasLastSourceChanged());
	state.PreviousLastSource = state.LastSource;

	// Losing focus is also the frame every held key reports released, because
	// the translator clears `Down` and leaves `Previous` alone.
	state.Down.Set(KeyCode::W, true);
	state.Previous = state.Down;
	state.PreviousFocused = state.Focused;
	state.Focused = false;
	state.Down = KeyBits{};
	CHECK(state.WasFocusLost());
	CHECK_FALSE(state.WasFocusGained());
	CHECK(state.WasKeyReleased(KeyCode::W));
	CHECK(state.HasFrameEvents());

	state.PreviousFocused = state.Focused;
	state.Focused = true;
	CHECK(state.WasFocusGained());
	CHECK_FALSE(state.WasFocusLost());

	// The frame after is a level, not an edge.
	state.PreviousFocused = state.Focused;
	CHECK_FALSE(state.WasFocusGained());
	CHECK_FALSE(state.WasFocusLost());
}

TEST_CASE("every key, button and source name is distinct and round-trips", "[scene][input]") {
	// `Describe` and `KeyFromName` are inverses over one table. A key inserted
	// in the middle of the enum without a name beside it shifts every name
	// after it, so `Enum.KeyCode.W` resolves to V; two keys sharing a name make
	// the lookup's answer depend on table order.
	std::unordered_set<std::string> seen;
	for (size_t ordinal = 0; ordinal < static_cast<size_t>(KeyCode::Count); ordinal++) {
		const auto key = static_cast<KeyCode>(ordinal);
		const char *name = Describe(key);
		REQUIRE(name != nullptr);
		CHECK(KeyFromName(name) == key);
		CHECK(seen.insert(std::string(name)).second);
	}

	// An unknown name is Unknown rather than a guess, and case matters, so only
	// the documented spelling works.
	CHECK(KeyFromName("") == KeyCode::Unknown);
	CHECK(KeyFromName("NotAKey") == KeyCode::Unknown);
	CHECK(KeyFromName("w") == KeyCode::Unknown);

	for (const MouseButton button : {MouseButton::Left, MouseButton::Right, MouseButton::Middle}) {
		const char *name = Describe(button);
		REQUIRE(name != nullptr);
		CHECK(std::string_view(name) != "?");
	}

	// `IsMouseButtonPressed` casts a `UserInputType` ordinal to a button, so the
	// sources overlap the buttons exactly; a source inserted ahead of them would
	// make "is the left button down" answer about the right one.
	CHECK(std::string_view(Describe(InputSource::MouseButton1)) == Describe(MouseButton::Left));
	CHECK(std::string_view(Describe(InputSource::MouseButton2)) == Describe(MouseButton::Right));
	CHECK(std::string_view(Describe(InputSource::MouseButton3)) == Describe(MouseButton::Middle));
	CHECK(std::string_view(Describe(InputSource::Keyboard)) == "Keyboard");
	CHECK(std::string_view(Describe(InputSource::MouseMovement)) == "MouseMovement");
	CHECK(std::string_view(Describe(InputSource::MouseWheel)) == "MouseWheel");
	seen.clear();
	for (size_t ordinal = 0; ordinal < static_cast<size_t>(InputSource::Count); ordinal++) {
		CHECK(seen.insert(std::string(Describe(static_cast<InputSource>(ordinal)))).second);
	}
}

TEST_CASE("controller buttons have key names without growing InputState", "[scene][input][gamepad]") {
	CHECK(sizeof(InputState) == 96);
	CHECK(engine::scene::KeyOf(engine::scene::ControllerButton::A) == KeyCode::ButtonA);
	CHECK(engine::scene::KeyOf(engine::scene::ControllerButton::RightTrigger) == KeyCode::ButtonR2);

	engine::scene::ControllerState controllers;
	auto &slot = controllers.Slots[0];
	slot.Connected = true;
	slot.Buttons = 1u << static_cast<uint8_t>(engine::scene::ControllerButton::A);
	controllers.LatchPresses();
	CHECK(slot.IsDown(engine::scene::ControllerButton::A));
	CHECK(controllers.AnyConnected());
	controllers.ConsumeTaps();
	CHECK(slot.PressedButtons == 0);
}
