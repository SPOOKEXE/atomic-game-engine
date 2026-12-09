// One goal: a person moves the pointer over a screen of buttons and clicks
// one. Hover, enter and leave order, press, release, activation, dragging off
// and back, the pointer leaving the window, and which element a point hits.

#include "../fixtures/GuiWorld.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.gui.e2e.click_a_button")
TEST_TIER("e2e")
TEST_DEPENDS("engine.gui.input")

using engine::core::UDim2;
using engine::core::Vector2;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using gui_fixture::World;

using namespace engine::gui;

TEST_CASE("clicking a button on a crowded screen", "[gui][input][e2e]") {
	World world("gui_e2e.click");
	const Entity screen = world.Make("ScreenGui");

	// A plain panel holding two adjacent buttons.
	const Entity panel = world.Make("Frame", screen);
	const Entity left = world.Make("TextButton", panel);
	const Entity right = world.Make("TextButton", panel);
	world.Box(panel, 0.0f, 0.0f, 400.0f, 400.0f);
	world.Box(left, 0.0f, 0.0f, 100.0f, 100.0f);
	world.Box(right, 100.0f, 0.0f, 100.0f, 100.0f);

	// Two buttons on the same rectangle; the later sibling paints on top.
	const Entity under = world.Make("TextButton", screen);
	const Entity over = world.Make("TextButton", screen);
	world.Box(under, 500.0f, 0.0f, 200.0f, 200.0f);
	world.Box(over, 500.0f, 0.0f, 200.0f, 200.0f);

	// A button larger than the clipping window it sits in.
	const Entity window = world.Make("Frame", screen);
	const Entity clipped = world.Make("TextButton", window);
	Element outer;
	outer.Position = UDim2{0.0f, 0.0f, 0.0f, 400.0f};
	outer.Size = UDim2{0.0f, 100.0f, 0.0f, 100.0f};
	outer.ClipsDescendants = true;
	world.Data.Set(window, outer);
	world.Box(clipped, 0.0f, 0.0f, 400.0f, 400.0f);

	const Entity hidden = world.Make("TextButton", screen);
	Element invisible;
	invisible.Position = UDim2{0.0f, 500.0f, 0.0f, 300.0f};
	invisible.Size = UDim2{0.0f, 100.0f, 0.0f, 100.0f};
	invisible.Visible = false;
	world.Data.Set(hidden, invisible);

	// A wide, short button turned a quarter turn: flat it spans x 100..300,
	// y 190..210; turned it spans x 190..210, y 100..300.
	const Entity rotated = world.Make("TextButton", screen);
	Element turned;
	turned.Position = UDim2{0.0f, 100.0f, 0.0f, 190.0f};
	turned.Size = UDim2{0.0f, 200.0f, 0.0f, 20.0f};
	turned.Rotation = 90.0f;
	world.Data.Set(rotated, turned);

	// **The first update does not invent a move** from the origin, only an
	// enter.
	std::vector<GuiEvent> events = world.Move(50.0f, 50.0f);
	CHECK(world.Has(events, EventKind::MouseEnter, left));
	CHECK_FALSE(world.Has(events, EventKind::MouseMoved, left));
	CHECK(world.Route.Hovered() == left);

	// **Leave before enter**, so a handler undoing state on leave runs before
	// the one reacting to the arrival.
	events = world.Move(150.0f, 50.0f);
	REQUIRE(events.size() >= 2);
	CHECK(events[0].Kind == EventKind::MouseLeave);
	CHECK(events[0].Instance == left);
	CHECK(events[1].Kind == EventKind::MouseEnter);
	CHECK(events[1].Instance == right);

	// Press and release on one button activates it.
	events = world.Move(150.0f, 50.0f, true);
	CHECK(world.Has(events, EventKind::InputBegan, right));
	CHECK(world.Route.Pressed() == right);
	events = world.Move(150.0f, 50.0f, false);
	CHECK(world.Has(events, EventKind::InputEnded, right));
	CHECK(world.Has(events, EventKind::Activated, right));
	CHECK(world.Route.Pressed() == NULL_ENTITY);

	// Dragging off and back is still one interaction.
	world.Move(150.0f, 50.0f, true);
	world.Move(750.0f, 550.0f, true);
	events = world.Move(150.0f, 50.0f, false);
	CHECK(world.Has(events, EventKind::Activated, right));

	// **Dragging off ends the input where the press began** and activates
	// nothing, neither the pressed button nor the one under the release.
	world.Move(50.0f, 50.0f);
	world.Move(50.0f, 50.0f, true);
	events = world.Move(150.0f, 50.0f, false);
	CHECK(world.Has(events, EventKind::InputEnded, left));
	CHECK_FALSE(world.Has(events, EventKind::Activated, left));
	CHECK_FALSE(world.Has(events, EventKind::Activated, right));

	// The pointer leaving the window ends the hover at an unchanged position.
	world.Move(50.0f, 50.0f);
	REQUIRE(world.Route.Hovered() == left);
	world.Compile();
	Pointer gone;
	gone.Position = Vector2{50.0f, 50.0f};
	gone.Inside = false;
	const std::span<const GuiEvent> left_window = world.Route.Update(world.Data, world.List.Commands(), gone);
	REQUIRE(!left_window.empty());
	CHECK(left_window[0].Kind == EventKind::MouseLeave);
	CHECK(world.Route.Hovered() == NULL_ENTITY);

	// What each point hits.
	world.Compile();
	const auto pick = [&](float x, float y) {
		return Pick(world.Data, world.List.Commands(), Vector2{x, y});
	};
	CHECK(pick(50.0f, 50.0f) == left);
	CHECK(pick(600.0f, 50.0f) == over);
	CHECK(pick(50.0f, 450.0f) == clipped);
	CHECK(pick(250.0f, 550.0f) == NULL_ENTITY); // inside the rectangle, outside the clip
	CHECK(pick(550.0f, 350.0f) == NULL_ENTITY); // invisible
	CHECK(pick(200.0f, 120.0f) == rotated);		// inside turned, outside flat
	CHECK(pick(280.0f, 200.0f) == NULL_ENTITY); // inside flat, outside turned
	CHECK(pick(200.0f, 200.0f) == rotated);

	// **A plain frame is transparent to input** until it is `Active`.
	CHECK(pick(300.0f, 350.0f) == NULL_ENTITY);
	Element active;
	active.Size = UDim2{0.0f, 400.0f, 0.0f, 400.0f};
	active.Active = true;
	world.Data.Set(panel, active);
	world.Compile();
	CHECK(pick(300.0f, 350.0f) == panel);
}
