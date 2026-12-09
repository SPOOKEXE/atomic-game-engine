// One goal: a person clicks into text boxes, types, moves between boxes and
// gives the keyboard back. Covers where the router sends focus, what `Focus`
// stores, the caret counted in characters, ClearTextOnFocus, Return, and boxes
// that move or die while focused.

#include "../fixtures/GuiWorld.hpp"

#include <engine/gui/Typing.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.gui.e2e.type_into_a_text_box")
TEST_TIER("e2e")
TEST_DEPENDS("engine.gui.input")
TEST_DEPENDS("engine.gui.services")
TEST_DEPENDS("engine.gui.typing")

using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using gui_fixture::World;

using namespace engine::gui;

namespace {
	Entity MakeTextBox(World &world, Entity parent, float y, std::string text, bool clearOnFocus) {
		const Entity made = world.Make("TextBox", parent);
		world.Box(made, 0.0f, y, 100.0f, 40.0f);
		Label label;
		label.Text = std::move(text);
		world.Data.Set(made, label);
		Entry entry;
		entry.ClearTextOnFocus = clearOnFocus;
		world.Data.Set(made, entry);
		return made;
	}

	// Index of the first event of `kind` for `instance`, or `events.size()`.
	size_t IndexOf(const std::vector<GuiEvent> &events, EventKind kind, Entity instance) {
		for (size_t index = 0; index < events.size(); index++) {
			if (events[index].Kind == kind && events[index].Instance == instance) {
				return index;
			}
		}
		return events.size();
	}

	TypeResult Send(World &world, std::string_view text) {
		Typing typing;
		typing.Text = text;
		return Type(world.Data, typing);
	}
}

TEST_CASE("typing into two text boxes and giving the keyboard back", "[gui][input][typing][e2e]") {
	World world("gui_e2e.type");
	const Entity screen = world.Make("ScreenGui");

	// Five characters in nine bytes: `h`, `é`, `l`, `l`, an emoji.
	const Entity name = MakeTextBox(world, screen, 0.0f, "h\xC3\xA9ll\xF0\x9F\x98\x80", false);
	const Entity search = MakeTextBox(world, screen, 100.0f, "last search", true);
	const Entity button = world.Make("TextButton", screen);
	world.Box(button, 0.0f, 200.0f, 100.0f, 40.0f);

	// **A hover is not a decision about where typing goes.**
	std::vector<GuiEvent> events = world.Move(50.0f, 20.0f);
	CHECK_FALSE(world.Has(events, EventKind::Focused, name));
	CHECK(FocusedTextBox(world.Data) == NULL_ENTITY);

	// A press takes the keyboard, and the caret lands after the last character,
	// counted in characters and one-based.
	events = world.Move(50.0f, 20.0f, true);
	CHECK(world.Has(events, EventKind::InputBegan, name));
	CHECK(world.Has(events, EventKind::Focused, name));
	CHECK(FocusedTextBox(world.Data) == name);
	CHECK(world.Data.Get<Entry>(name)->CursorPosition == 6);

	// **The release does not give it back**, even off the box.
	events = world.Move(50.0f, 220.0f, false);
	CHECK_FALSE(world.Has(events, EventKind::FocusReleased, name));

	const TypeResult typed = Send(world, "!");
	CHECK(typed.Instance == name);
	CHECK(typed.Changed);
	CHECK(world.Data.Get<Label>(name)->Text == "h\xC3\xA9ll\xF0\x9F\x98\x80!");
	CHECK(world.Data.Get<Entry>(name)->CursorPosition == 7);

	// **Moving the box to another collector does not interrupt typing.**
	const Entity other = world.Make("ScreenGui");
	REQUIRE(world.Data.SetParent(name, other));
	CHECK(FocusedTextBox(world.Data) == name);
	REQUIRE(world.Data.SetParent(name, screen));

	// **Released before captured** when the focus moves to another box, and the
	// new box empties because ClearTextOnFocus is on. Its caret is counted after
	// the text is decided.
	events = world.Move(50.0f, 120.0f, true);
	const size_t released = IndexOf(events, EventKind::FocusReleased, name);
	const size_t focused = IndexOf(events, EventKind::Focused, search);
	REQUIRE(released < events.size());
	REQUIRE(focused < events.size());
	CHECK(released < focused);
	CHECK(FocusedTextBox(world.Data) == search);
	CHECK(world.Data.Get<Label>(search)->Text.empty());
	CHECK(world.Data.Get<Entry>(search)->CursorPosition == 1);
	CHECK(world.Data.Get<Entry>(name)->CursorPosition == -1);
	CHECK(world.Data.Get<Entry>(name)->SelectionStart == -1);
	world.Move(50.0f, 120.0f, false);

	// Focusing what is focused changes nothing, and a button never takes it.
	CHECK_FALSE(Focus(world.Data, search));
	CHECK_FALSE(Focus(world.Data, button));
	CHECK(FocusedTextBox(world.Data) == search);

	// Return releases a single-line box.
	Send(world, "query");
	Typing submit;
	submit.Submit = true;
	CHECK(Type(world.Data, submit).Released);
	CHECK(FocusedTextBox(world.Data) == NULL_ENTITY);
	CHECK(world.Data.Get<Label>(search)->Text == "query");

	// A press on a button gives the keyboard back and does not focus the button.
	world.Move(50.0f, 20.0f, true);
	world.Move(50.0f, 20.0f, false);
	REQUIRE(FocusedTextBox(world.Data) == name);
	events = world.Move(50.0f, 220.0f, true);
	CHECK(world.Has(events, EventKind::FocusReleased, name));
	CHECK_FALSE(world.Has(events, EventKind::Focused, button));
	CHECK(FocusedTextBox(world.Data) == NULL_ENTITY);
	world.Move(50.0f, 220.0f, false);

	// A press on nothing gives it back too: clicking the background is how
	// anybody stops typing.
	world.Move(50.0f, 20.0f, true);
	world.Move(50.0f, 20.0f, false);
	REQUIRE(FocusedTextBox(world.Data) == name);
	events = world.Move(600.0f, 500.0f, true);
	CHECK(world.Has(events, EventKind::FocusReleased, name));
	CHECK(FocusedTextBox(world.Data) == NULL_ENTITY);
	world.Move(600.0f, 500.0f, false);

	// **A destroyed focused box releases nothing and blocks nothing**: there is
	// no instance to fire at, and the next press still focuses.
	world.Move(50.0f, 20.0f, true);
	world.Move(50.0f, 20.0f, false);
	REQUIRE(FocusedTextBox(world.Data) == name);
	world.Data.DestroyInstance(name);
	CHECK(FocusedTextBox(world.Data) == NULL_ENTITY);
	CHECK(Send(world, "x").Instance == NULL_ENTITY);

	events = world.Move(50.0f, 120.0f, true);
	for (const GuiEvent &event : events) {
		CHECK(event.Kind != EventKind::FocusReleased);
	}
	CHECK(FocusedTextBox(world.Data) == search);
}
