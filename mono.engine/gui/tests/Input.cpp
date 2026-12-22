#include "Modal.hpp"
#include "PointerFrameFacts.hpp"
#include "PointerSelectors.hpp"
#include "fixtures/GuiWorld.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/InputContinuity.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/gui/Typing.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.gui.input")

using Catch::Approx;
using engine::core::UDim2;
using engine::core::Vector2;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;

using namespace engine::gui;

using gui_fixture::World;

TEST_CASE("semantic actions reach only a current, visible, interactable control", "[gui][input][semantic]") {
	SECTION("semantic actions navigate and activate the selected control") {
		World world("gui_input.semantic");
		const Entity screen = world.Make("ScreenGui");
		const Entity first = world.Make("TextButton", screen);
		const Entity second = world.Make("TextButton", screen);
		world.Box(first, 0.0f, 0.0f, 80.0f, 40.0f);
		world.Box(second, 0.0f, 80.0f, 80.0f, 40.0f);
		world.Data.GetMutable<Element>(first)->Selectable = true;
		world.Data.GetMutable<Element>(second)->Selectable = true;
		world.Compile();

		const auto moved =
			world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
		CHECK(moved.empty());
		CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == first);

		const auto activated =
			world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Activate);
		const std::vector<GuiEvent> events(activated.begin(), activated.end());
		CHECK_FALSE(world.Has(events, EventKind::InputBegan, first));
		CHECK_FALSE(world.Has(events, EventKind::InputEnded, first));
		CHECK(world.Has(events, EventKind::Activated, first));
	}

	SECTION("semantic activation refuses stale and non-interactable selections") {
		World world("gui_input.semantic_refusal");
		const Entity screen = world.Make("ScreenGui");
		const Entity button = world.Make("TextButton", screen);
		world.Box(button, 0.0f, 0.0f, 80.0f, 40.0f);
		world.Data.GetMutable<Element>(button)->Selectable = true;
		world.Compile();
		REQUIRE(Select(world.Data, button));

		world.Data.GetMutable<Element>(button)->Interactable = false;
		const auto disabled =
			world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Activate);
		CHECK(disabled.empty());

		world.Data.GetMutable<Element>(button)->Interactable = true;
		world.Data.GetMutable<Element>(button)->Visible = false;
		world.Compile();
		const auto hidden =
			world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Activate);
		CHECK(hidden.empty());
	}

	SECTION("semantic targets require a visible current modal control") {
		World world("gui_input.semantic_target");
		const Entity screen = world.Make("ScreenGui");
		const Entity outside = world.Make("TextButton", screen);
		const Entity dialog = world.Make("Frame", screen);
		const Entity scope = world.Make("UIModalScope", dialog);
		const Entity inside = world.Make("TextButton", dialog);
		world.Box(outside, 0.0f, 0.0f, 80.0f, 40.0f);
		world.Box(dialog, 100.0f, 0.0f, 100.0f, 80.0f);
		world.Box(inside, 0.0f, 0.0f, 80.0f, 40.0f);
		world.Data.GetMutable<Element>(outside)->Selectable = true;
		world.Data.GetMutable<Element>(inside)->Selectable = true;
		world.Data.Set(scope, ModalScope{});
		world.Compile();

		CHECK(world.Route.UpdateSemantic(world.Data, world.List.Commands(), outside, SemanticAction::Activate)
				  .empty());
		const auto activated =
			world.Route.UpdateSemantic(world.Data, world.List.Commands(), inside, SemanticAction::Activate);
		CHECK(
			world.Has(std::vector<GuiEvent>(activated.begin(), activated.end()), EventKind::Activated, inside)
		);

		world.Data.GetMutable<Element>(inside)->Visible = false;
		world.Compile();
		CHECK(world.Route.UpdateSemantic(world.Data, world.List.Commands(), inside, SemanticAction::Activate)
				  .empty());
	}

	SECTION("semantic focus only reaches a currently visible text field") {
		World world("gui_input.semantic_focus");
		const Entity screen = world.Make("ScreenGui");
		const Entity field = world.Make("TextBox", screen);
		world.Box(field, 0.0f, 0.0f, 160.0f, 40.0f);
		world.Compile();

		const auto focused =
			world.Route.UpdateSemantic(world.Data, world.List.Commands(), field, SemanticAction::Focus);
		CHECK(world.Has(std::vector<GuiEvent>(focused.begin(), focused.end()), EventKind::Focused, field));
		CHECK(FocusedTextBox(world.Data) == field);

		world.Data.GetMutable<Element>(field)->Visible = false;
		world.Compile();
		CHECK(world.Route.UpdateSemantic(world.Data, world.List.Commands(), field, SemanticAction::Focus)
				  .empty());
	}
}

TEST_CASE("a cancel ends capture without a press or activation", "[gui][input][touch]") {
	SECTION("a cancelled touch ends capture without activating its button") {
		World world("gui_input.touch_cancel");
		const Entity screen = world.Make("ScreenGui");
		const Entity button = world.Make("TextButton", screen);
		world.Box(button, 0.0f, 0.0f, 80.0f, 40.0f);

		world.Compile();
		Pointer down;
		down.Position = Vector2{20.0f, 20.0f};
		down.Down = true;
		const auto began = world.Route.Update(world.Data, world.List.Commands(), down);
		CHECK(world.Has(std::vector<GuiEvent>(began.begin(), began.end()), EventKind::InputBegan, button));

		Pointer cancelled;
		cancelled.Position = Vector2{20.0f, 20.0f};
		cancelled.Cancelled = true;
		const auto ended = world.Route.Update(world.Data, world.List.Commands(), cancelled);
		const std::vector<GuiEvent> events(ended.begin(), ended.end());
		CHECK(world.Has(events, EventKind::InputEnded, button));
		CHECK_FALSE(world.Has(events, EventKind::Activated, button));
		CHECK(world.Route.Pressed() == NULL_ENTITY);
	}

	SECTION("cancellation while held cannot create a new press before release") {
		World world("gui_input.held_cancel");
		const Entity screen = world.Make("ScreenGui");
		const Entity first = world.Make("TextButton", screen);
		const Entity second = world.Make("TextButton", screen);
		world.Box(first, 0.0f, 0.0f, 80.0f, 40.0f);
		world.Box(second, 100.0f, 0.0f, 80.0f, 40.0f);
		world.Compile();
		Pointer pointer;
		pointer.Position = Vector2{20.0f, 20.0f};
		pointer.Down = true;
		world.Route.Update(world.Data, world.List.Commands(), pointer);
		REQUIRE(world.Route.Pressed() == first);

		pointer.Cancelled = true;
		pointer.Inside = false;
		const auto cancelled = world.Route.Update(world.Data, world.List.Commands(), pointer);
		CHECK(
			world.Has(std::vector<GuiEvent>(cancelled.begin(), cancelled.end()), EventKind::MouseLeave, first)
		);
		CHECK(world.Route.Hovered() == NULL_ENTITY);
		CHECK(world.Route.Pressed() == NULL_ENTITY);
		pointer.Cancelled = false;
		pointer.Inside = true;
		pointer.Position = Vector2{120.0f, 20.0f};
		const auto held = world.Route.Update(world.Data, world.List.Commands(), pointer);
		CHECK_FALSE(
			world.Has(std::vector<GuiEvent>(held.begin(), held.end()), EventKind::InputBegan, second)
		);
		CHECK(world.Route.Pressed() == NULL_ENTITY);
		pointer.Down = false;
		const auto released = world.Route.Update(world.Data, world.List.Commands(), pointer);
		CHECK_FALSE(
			world.Has(std::vector<GuiEvent>(released.begin(), released.end()), EventKind::Activated, second)
		);

		pointer.Down = true;
		world.Route.Update(world.Data, world.List.Commands(), pointer);
		CHECK(world.Route.Pressed() == second);
		pointer.Down = false;
		const auto clicked = world.Route.Update(world.Data, world.List.Commands(), pointer);
		CHECK(world.Has(std::vector<GuiEvent>(clicked.begin(), clicked.end()), EventKind::Activated, second));
	}
}

TEST_CASE("each finger holds its own press and scrolls what it pressed", "[gui][input][touch]") {
	World world("gui_input.fingers");
	const Entity screen = world.Make("ScreenGui");
	const Entity attack = world.Make("TextButton", screen);
	world.Box(attack, 300.0f, 0.0f, 80.0f, 80.0f);
	const Entity box = world.Make("TextBox", screen);
	world.Box(box, 300.0f, 100.0f, 80.0f, 40.0f);
	const Entity frame = world.Make("ScrollingFrame", screen);
	world.Box(frame, 0.0f, 0.0f, 200.0f, 100.0f);
	Scrolling scrolling;
	scrolling.Direction = ScrollingDirection::Y;
	scrolling.CanvasSize = UDim2{0.0f, 600.0f, 0.0f, 400.0f};
	world.Data.Set(frame, scrolling);
	const Entity row = world.Make("TextButton", frame);
	world.Box(row, 0.0f, 0.0f, 180.0f, 90.0f);
	world.Compile();

	const auto finger = [&](uint32_t id, float x, float y, bool down) {
		Pointer pointer;
		pointer.Finger = id;
		pointer.Position = Vector2{x, y};
		pointer.Down = down;
		const auto events = world.Route.Update(world.Data, world.List.Commands(), pointer);
		for (const GuiEvent &event : events)
			CHECK(event.Finger == id);
		return std::vector<GuiEvent>(events.begin(), events.end());
	};
	const auto scrolledTo = [&] { return world.Data.Get<Scrolling>(frame)->CanvasPosition; };

	SECTION("two fingers press two buttons, and lifting one ends only its own") {
		CHECK(world.Has(finger(1, 340.0f, 40.0f, true), EventKind::InputBegan, attack));
		CHECK(world.Has(finger(2, 40.0f, 40.0f, true), EventKind::InputBegan, row));
		const auto lifted = finger(2, 40.0f, 40.0f, false);
		CHECK(world.Has(lifted, EventKind::Activated, row));
		CHECK(world.Has(lifted, EventKind::MouseLeave, row));
		CHECK_FALSE(world.Has(lifted, EventKind::InputEnded, attack));
		CHECK(world.Route.Pressed() == attack);
		CHECK(world.Has(finger(1, 340.0f, 40.0f, false), EventKind::Activated, attack));
		CHECK(world.Route.Pressed() == NULL_ENTITY);
		CHECK(world.Route.Hovered() == NULL_ENTITY);
	}

	SECTION("a finger that travels from a row scrolls the list and clicks nothing") {
		finger(1, 340.0f, 40.0f, true);
		finger(2, 40.0f, 80.0f, true);
		CHECK_FALSE(world.Has(finger(2, 40.0f, 75.0f, true), EventKind::InputEnded, row));
		const auto taken = finger(2, 40.0f, 60.0f, true);
		CHECK(world.Has(taken, EventKind::InputEnded, row));
		finger(2, 20.0f, 20.0f, true);
		CHECK(scrolledTo().Y == Approx(40.0f));
		CHECK(scrolledTo().X == 0.0f);
		CHECK_FALSE(world.Has(finger(2, 20.0f, 20.0f, false), EventKind::Activated, row));
		CHECK(world.Route.Pressed() == attack);
	}

	SECTION("a finger moving across the scroll axis keeps its press") {
		finger(1, 40.0f, 40.0f, true);
		finger(1, 90.0f, 42.0f, true);
		CHECK(world.Route.Pressed() == row);
		CHECK(scrolledTo().Y == 0.0f);
	}

	SECTION("a tap focuses a text box when it lifts, and a tap elsewhere releases it") {
		CHECK_FALSE(world.Has(finger(1, 340.0f, 120.0f, true), EventKind::Focused, box));
		CHECK(world.Has(finger(1, 340.0f, 120.0f, false), EventKind::Focused, box));
		CHECK(FocusedTextBox(world.Data) == box);
		finger(1, 500.0f, 300.0f, true);
		CHECK(world.Has(finger(1, 500.0f, 300.0f, false), EventKind::FocusReleased, box));
	}

	SECTION("a mouse that travels from a row keeps its press") {
		world.Move(40.0f, 80.0f, true);
		world.Move(40.0f, 20.0f, true);
		CHECK(world.Route.Pressed() == row);
		CHECK(scrolledTo().Y == 0.0f);
	}
}

TEST_CASE("GuiState follows the pointer of the viewer that routes it", "[gui][input]") {
	World world("gui_input.gui_state");
	const Entity screen = world.Make("ScreenGui");
	const Entity button = world.Make("TextButton", screen);
	world.Box(button, 0.0f, 0.0f, 80.0f, 40.0f);
	const auto state = [&]() {
		engine::core::Name value;
		REQUIRE(world.Data.GetProperty(button, engine::core::Name("GuiState"), &value, sizeof(value)));
		return value;
	};

	CHECK(state() == engine::core::Name("Idle"));
	world.Move(20.0f, 20.0f);
	CHECK(state() == engine::core::Name("Hover"));
	world.Move(20.0f, 20.0f, true);
	CHECK(state() == engine::core::Name("Press"));

	// A second router on the world, idle elsewhere, takes nothing away.
	Router other;
	Pointer outside;
	outside.Inside = false;
	other.Update(world.Data, world.List.Commands(), outside);
	CHECK(state() == engine::core::Name("Press"));

	world.Data.GetMutable<Element>(button)->Interactable = false;
	CHECK(state() == engine::core::Name("NonInteractable"));
	world.Data.GetMutable<Element>(button)->Interactable = true;
	world.Move(20.0f, 20.0f);
	CHECK(state() == engine::core::Name("Hover"));
	world.Move(200.0f, 200.0f);
	CHECK(state() == engine::core::Name("Idle"));
}

TEST_CASE("a modal scope blocks outside targets within its own collector", "[gui][input][modal]") {
	SECTION("a modal scope blocks outside pointer and semantic targets") {
		World world("gui_input.modal");
		const Entity screen = world.Make("ScreenGui");
		const Entity outside = world.Make("TextButton", screen);
		const Entity dialog = world.Make("Frame", screen);
		const Entity scope = world.Make("UIModalScope", dialog);
		const Entity inside = world.Make("TextButton", dialog);
		world.Box(outside, 0.0f, 0.0f, 80.0f, 40.0f);
		world.Box(dialog, 100.0f, 0.0f, 100.0f, 80.0f);
		world.Box(inside, 0.0f, 0.0f, 80.0f, 40.0f);
		world.Data.GetMutable<Element>(outside)->Selectable = true;
		world.Data.GetMutable<Element>(inside)->Selectable = true;
		world.Data.Set(scope, ModalScope{});
		REQUIRE(Select(world.Data, outside));

		world.Compile();
		Pointer down;
		down.Position = Vector2{20.0f, 20.0f};
		down.Down = true;
		CHECK(world.Route.Update(world.Data, world.List.Commands(), down).empty());
		CHECK(world.Route.Pressed() == NULL_ENTITY);

		const auto moved =
			world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
		CHECK(moved.empty());
		CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == inside);

		world.Data.GetMutable<ModalScope>(scope)->Enabled = false;
		world.Compile();
		world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
		CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == outside);
	}

	SECTION("a button with Modal set frees the mouse and takes no input from the rest") {
		// A full-screen click catcher behind a dialog, as games build them.
		World world("gui_input.modal_button");
		const Entity screen = world.Make("ScreenGui");
		const Entity backdrop = world.Make("TextButton", screen);
		const Entity next = world.Make("TextButton", screen);
		world.Box(backdrop, 0.0f, 0.0f, 200.0f, 100.0f);
		world.Box(next, 100.0f, 0.0f, 80.0f, 40.0f);
		world.Data.GetMutable<Button>(backdrop)->Modal = true;
		world.Compile();
		CHECK(engine::gui::FreesMouse(world.Data, world.List.Commands()));

		Pointer down;
		down.Position = Vector2{120.0f, 20.0f};
		down.Down = true;
		const auto began = world.Route.Update(world.Data, world.List.Commands(), down);
		CHECK(world.Has(std::vector<GuiEvent>(began.begin(), began.end()), EventKind::InputBegan, next));

		world.Data.GetMutable<Element>(backdrop)->Visible = false;
		world.Compile();
		CHECK_FALSE(engine::gui::FreesMouse(world.Data, world.List.Commands()));
	}

	SECTION("a modal only constrains its own collector") {
		World world("gui_input.modal_collectors");
		const Entity screen = world.Make("ScreenGui");
		const Entity screenButton = world.Make("TextButton", screen);
		const Entity firstSurface = world.Make("ScreenGui");
		const Entity dialog = world.Make("Frame", firstSurface);
		const Entity scope = world.Make("UIModalScope", dialog);
		const Entity dialogButton = world.Make("TextButton", dialog);
		const Entity secondSurface = world.Make("ScreenGui");
		const Entity secondButton = world.Make("TextButton", secondSurface);

		SpatialCanvas spatial;
		spatial.Size = Vector2{100.0f, 100.0f};
		world.Data.Set(firstSurface, spatial);
		world.Data.Set(secondSurface, spatial);
		world.Data.Set(scope, ModalScope{});
		world.Data.GetMutable<Element>(screenButton)->Selectable = true;
		world.Data.GetMutable<Element>(dialogButton)->Selectable = true;
		world.Data.GetMutable<Element>(secondButton)->Selectable = true;

		DrawList list;
		const auto add = [&](Entity source, Entity collector) {
			DrawCommand command;
			command.Kind = DrawKind::Rectangle;
			command.Source = source;
			command.Collector = collector;
			command.Bounds = engine::core::Rect{0.0f, 0.0f, 80.0f, 40.0f};
			command.Clip = command.Bounds;
			list.Commands.push_back(command);
		};
		add(screenButton, screen);
		add(dialog, firstSurface);
		add(dialogButton, firstSurface);
		add(secondButton, secondSurface);

		REQUIRE(Select(world.Data, screenButton));
		const auto semantic = world.Route.UpdateSemantic(world.Data, list, SemanticAction::Activate);
		CHECK(world.Has(
			std::vector<GuiEvent>(semantic.begin(), semantic.end()), EventKind::Activated, screenButton
		));

		Pointer screenPointer;
		screenPointer.Position = Vector2{20.0f, 20.0f};
		screenPointer.Down = true;
		screenPointer.ScreenOnly = true;
		const auto screenEvents = world.Route.Update(world.Data, list, screenPointer);
		CHECK(world.Has(
			std::vector<GuiEvent>(screenEvents.begin(), screenEvents.end()),
			EventKind::InputBegan,
			screenButton
		));

		Pointer release = screenPointer;
		release.Down = false;
		world.Route.Update(world.Data, list, release);

		Pointer secondPointer;
		secondPointer.Position = Vector2{20.0f, 20.0f};
		secondPointer.Down = true;
		secondPointer.Collector = secondSurface;
		const auto secondEvents = world.Route.Update(world.Data, list, secondPointer);
		CHECK(world.Has(
			std::vector<GuiEvent>(secondEvents.begin(), secondEvents.end()),
			EventKind::InputBegan,
			secondButton
		));
	}

	SECTION("ambiguous modal collectors do not seed semantic selection") {
		World world("gui_input.ambiguous_modal_collectors");
		const Entity screen = world.Make("ScreenGui");
		const Entity outside = world.Make("TextButton", screen);
		const Entity first = world.Make("ScreenGui");
		const Entity firstDialog = world.Make("Frame", first);
		const Entity firstScope = world.Make("UIModalScope", firstDialog);
		const Entity firstButton = world.Make("TextButton", firstDialog);
		const Entity second = world.Make("ScreenGui");
		const Entity secondDialog = world.Make("Frame", second);
		const Entity secondScope = world.Make("UIModalScope", secondDialog);
		const Entity secondButton = world.Make("TextButton", secondDialog);
		world.Data.Set(firstScope, ModalScope{});
		world.Data.Set(secondScope, ModalScope{});
		world.Data.GetMutable<Element>(outside)->Selectable = true;
		world.Data.GetMutable<Element>(firstButton)->Selectable = true;
		world.Data.GetMutable<Element>(secondButton)->Selectable = true;

		DrawList list;
		const auto add = [&](Entity source, Entity collector) {
			DrawCommand command;
			command.Kind = DrawKind::Rectangle;
			command.Source = source;
			command.Collector = collector;
			command.Bounds = engine::core::Rect{0.0f, 0.0f, 80.0f, 40.0f};
			command.Clip = command.Bounds;
			list.Commands.push_back(command);
		};
		add(outside, screen);
		add(firstDialog, first);
		add(firstButton, first);
		add(secondDialog, second);
		add(secondButton, second);

		world.Route.UpdateSemantic(world.Data, list, SemanticAction::Down);
		CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == NULL_ENTITY);
	}
}

TEST_CASE(
	"nested modals restore last, and opening one cancels its collector's capture", "[gui][input][modal]"
) {
	SECTION("nested modal scopes restore only after the final scope closes") {
		World world("gui_input.nested_modal_restore");
		const Entity screen = world.Make("ScreenGui");
		const Entity outside = world.Make("TextButton", screen);
		const Entity dialog = world.Make("Frame", screen);
		const Entity outerScope = world.Make("UIModalScope", dialog);
		const Entity outerButton = world.Make("TextButton", dialog);
		const Entity nested = world.Make("Frame", dialog);
		const Entity nestedScope = world.Make("UIModalScope", nested);
		const Entity nestedButton = world.Make("TextButton", nested);
		world.Box(outside, 0.0f, 0.0f, 80.0f, 40.0f);
		world.Box(dialog, 100.0f, 0.0f, 100.0f, 80.0f);
		world.Box(outerButton, 0.0f, 0.0f, 80.0f, 40.0f);
		world.Box(nested, 0.0f, 0.0f, 80.0f, 40.0f);
		world.Box(nestedButton, 0.0f, 0.0f, 80.0f, 40.0f);
		world.Data.GetMutable<Element>(outside)->Selectable = true;
		world.Data.GetMutable<Element>(outerButton)->Selectable = true;
		world.Data.GetMutable<Element>(nestedButton)->Selectable = true;
		world.Data.Set(outerScope, ModalScope{});
		world.Data.Set(nestedScope, ModalScope{.Enabled = false});
		REQUIRE(Select(world.Data, outside));

		world.Compile();
		world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
		CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == outerButton);

		world.Data.GetMutable<ModalScope>(nestedScope)->Enabled = true;
		world.Compile();
		world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
		CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == nestedButton);

		world.Data.GetMutable<ModalScope>(nestedScope)->Enabled = false;
		world.Compile();
		world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
		// Closing the inner scope leaves its selection valid in the outer scope.
		// The pre-modal selection belongs to the whole stack and returns only when
		// the outer scope closes.
		CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject != outside);

		world.Data.GetMutable<ModalScope>(outerScope)->Enabled = false;
		world.Compile();
		Pointer idle;
		idle.Inside = false;
		world.Route.Update(world.Data, world.List.Commands(), idle);
		CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == outside);
	}

	SECTION("opening a modal cancels its collector capture") {
		World world("gui_input.modal_capture");
		const Entity screen = world.Make("ScreenGui");
		const Entity button = world.Make("TextButton", screen);
		const Entity dialog = world.Make("Frame", screen);
		const Entity scope = world.Make("UIModalScope", dialog);
		world.Box(button, 0.0f, 0.0f, 80.0f, 40.0f);
		world.Box(dialog, 100.0f, 0.0f, 80.0f, 40.0f);
		world.Data.Set(scope, ModalScope{.Enabled = false});

		world.Compile();
		Pointer down;
		down.Position = Vector2{20.0f, 20.0f};
		down.Down = true;
		world.Route.Update(world.Data, world.List.Commands(), down);
		REQUIRE(world.Route.Pressed() == button);

		world.Data.GetMutable<ModalScope>(scope)->Enabled = true;
		world.Compile();
		world.Route.Update(world.Data, world.List.Commands(), down);
		CHECK(world.Route.Pressed() == NULL_ENTITY);

		Pointer up = down;
		up.Down = false;
		const auto events = world.Route.Update(world.Data, world.List.Commands(), up);
		CHECK_FALSE(
			world.Has(std::vector<GuiEvent>(events.begin(), events.end()), EventKind::Activated, button)
		);
	}
}

TEST_CASE("every element under a point comes back front to back", "[gui][input]") {
	// **The three things `Pick` cannot answer**, which is why `ElementsAt` exists:
	// what is under the pointer *as well as* the thing that takes the click, in
	// what order, and only within one player's container.
	//
	// Two overlapping frames, so the order is actually asserted rather than
	// "something came back", and the assertion is made twice with the `ZIndex`
	// swapped - a walk that happened to return tree order would pass the first
	// half and fail the second.
	World world("gui_input.elements");

	const Entity mine = world.Make("ScreenGui");
	const Entity under = world.Make("Frame", mine);
	const Entity over = world.Make("Frame", mine);
	const Entity elsewhere = world.Make("Frame", mine);

	// **A second container, which is a player's own `PlayerGui` beside the
	// `StarterGui` template the fixture makes.** The layout resolves every
	// collector in the world - `Layout.hpp` names both containers - so an
	// unscoped answer would hand one player the rectangles of the template and of
	// everybody else's copy, which is the failure `ResetPlayerGui` exists one door
	// along to prevent.
	const Entity theirs =
		world.Data.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Instance")), "PlayerGui");
	const Entity intruder = world.Make("Frame", world.Make("ScreenGui", theirs));

	Element top;
	top.Position = UDim2{0.0f, 0.0f, 0.0f, 0.0f};
	top.Size = UDim2{0.0f, 200.0f, 0.0f, 200.0f};
	top.ZIndex = 5;
	world.Data.Set(over, top);

	world.Box(under, 0.0f, 0.0f, 200.0f, 200.0f);
	world.Box(elsewhere, 400.0f, 400.0f, 100.0f, 100.0f);
	world.Box(intruder, 0.0f, 0.0f, 200.0f, 200.0f);
	world.Compile();

	std::vector<Entity> found;
	CHECK(ElementsAt(world.Data, mine, Vector2{50.0f, 50.0f}, found) == 2);
	REQUIRE(found.size() == 2);

	// Front to back, so the higher `ZIndex` leads - and neither answer is the
	// frame in the other container or the one nowhere near the point.
	CHECK(found[0] == over);
	CHECK(found[1] == under);
	CHECK(found[0] != intruder);
	CHECK(found[1] != elsewhere);

	// **A plain `Frame` is in the list where `Pick` refuses it**, which is the
	// whole difference between the two questions: a decorative panel is
	// transparent to a click and is still under the pointer.
	CHECK(Pick(world.Data, world.List.Commands(), Vector2{50.0f, 50.0f}) == NULL_ENTITY);

	// The same point, the order swapped by the property that decides it.
	top.ZIndex = -5;
	world.Data.Set(over, top);
	world.Compile();

	REQUIRE(ElementsAt(world.Data, mine, Vector2{50.0f, 50.0f}, found) == 2);
	CHECK(found[0] == under);
	CHECK(found[1] == over);

	// The other container answers about its own, and a point over nothing is an
	// empty list rather than a stale one.
	REQUIRE(ElementsAt(world.Data, theirs, Vector2{50.0f, 50.0f}, found) == 1);
	CHECK(found[0] == intruder);

	CHECK(ElementsAt(world.Data, mine, Vector2{700.0f, 50.0f}, found) == 0);
	CHECK(found.empty());
	CHECK(ElementsAt(world.Data, NULL_ENTITY, Vector2{50.0f, 50.0f}, found) == 0);
}

TEST_CASE("a hidden or clipped element is not under the point either", "[gui][input]") {
	// `ElementsAt` drops the `Active` test and keeps every other one, and this is
	// where that is pinned: the two filters below are what make the answer "what
	// is on screen here" rather than "what has a rectangle here".
	World world("gui_input.elements.hidden");

	const Entity screen = world.Make("ScreenGui");
	const Entity window = world.Make("Frame", screen);
	const Entity inside = world.Make("Frame", window);
	const Entity hidden = world.Make("Frame", screen);

	Element outer;
	outer.Size = UDim2{0.0f, 100.0f, 0.0f, 100.0f};
	outer.ClipsDescendants = true;
	world.Data.Set(window, outer);

	Element invisible;
	invisible.Size = UDim2{0.0f, 400.0f, 0.0f, 400.0f};
	invisible.Visible = false;
	world.Data.Set(hidden, invisible);

	world.Box(inside, 0.0f, 0.0f, 400.0f, 400.0f);
	world.Compile();

	std::vector<Entity> found;

	// Inside the clip: the child and the window it is in, child first.
	REQUIRE(ElementsAt(world.Data, screen, Vector2{50.0f, 50.0f}, found) == 2);
	CHECK(found[0] == inside);
	CHECK(found[1] == window);

	// Inside the child's rectangle and outside its clip. The rectangle survives
	// deliberately, so the clip test is what stops it - and the invisible frame
	// covering the same point is absent for the other reason.
	CHECK(ElementsAt(world.Data, screen, Vector2{250.0f, 250.0f}, found) == 0);
}

TEST_CASE(
	"the screen's visible elements are listed front to back with what is left of them", "[gui][input]"
) {
	World world("gui_input.screen_elements");
	const Entity screen = world.Make("ScreenGui");
	const Entity window = world.Make("Frame", screen);
	const Entity button = world.Make("TextButton", window);
	const Entity off = world.Make("TextButton", screen);
	const Entity hidden = world.Make("TextButton", screen);
	const Entity spatial = world.Make("ScreenGui");
	const Entity sign = world.Make("TextButton", spatial);

	world.Box(window, 100.0f, 100.0f, 100.0f, 100.0f);
	world.Data.GetMutable<Element>(window)->ClipsDescendants = true;
	world.Box(button, 50.0f, 20.0f, 100.0f, 40.0f);
	world.Box(off, 0.0f, 0.0f, 40.0f, 40.0f);
	world.Data.GetMutable<Element>(off)->Interactable = false;
	world.Box(hidden, 0.0f, 0.0f, 400.0f, 400.0f);
	world.Data.GetMutable<Element>(hidden)->Visible = false;
	world.Box(sign, 0.0f, 0.0f, 400.0f, 400.0f);
	world.Data.Set(spatial, SpatialCanvas{.Size = Vector2{200.0f, 100.0f}});
	world.Compile();

	std::vector<ScreenElement> found;
	ScreenElements(world.Data, NULL_ENTITY, found);
	REQUIRE(found.size() == 3);
	CHECK(found[0].Order > found[1].Order);
	CHECK(found[1].Order > found[2].Order);

	ScreenElement seen;
	REQUIRE(ScreenElementOf(world.Data, button, seen));
	CHECK(seen.Interactive);
	// Half of it is cut off by the window it is in.
	CHECK(seen.Visible.Min == Vector2{150.0f, 120.0f});
	CHECK(seen.Visible.Max == Vector2{200.0f, 160.0f});
	REQUIRE(ScreenElementOf(world.Data, off, seen));
	CHECK_FALSE(seen.Interactive);
	CHECK_FALSE(ScreenElementOf(world.Data, hidden, seen));
	CHECK_FALSE(ScreenElementOf(world.Data, sign, seen));
	CHECK_FALSE(ScreenElementOf(world.Data, screen, seen));

	ScreenElements(world.Data, window, found);
	REQUIRE(found.size() == 1);
	CHECK(found[0].Instance == button);

	CHECK(ScreenTargetAt(world.Data, Vector2{170.0f, 130.0f}) == button);
	CHECK(ScreenTargetAt(world.Data, Vector2{170.0f, 180.0f}) == NULL_ENTITY);
	// A button that is switched off still takes the press.
	CHECK(ScreenTargetAt(world.Data, Vector2{20.0f, 20.0f}) == off);

	// A canvas drawn at another scale answers in window pixels.
	world.Data.Set(screen, CanvasTransform{.Origin = Vector2{10.0f, 0.0f}, .Scale = Vector2{2.0f, 2.0f}});
	REQUIRE(ScreenElementOf(world.Data, button, seen));
	CHECK(seen.Visible.Min == Vector2{310.0f, 240.0f});
	CHECK(ScreenTargetAt(world.Data, Vector2{350.0f, 260.0f}) == button);
}

TEST_CASE("screen and spatial picks stay inside their collector", "[gui][input]") {
	World world("gui_input.collector_filter");
	const Entity screen = world.Make("ScreenGui");
	const Entity screenButton = world.Make("TextButton", screen);
	const Entity spatialCollector = world.Make("ScreenGui");
	const Entity spatialButton = world.Make("TextButton", spatialCollector);

	SpatialCanvas spatial;
	spatial.Size = Vector2{200.0f, 100.0f};
	world.Data.Set(spatialCollector, spatial);

	DrawList list;
	DrawCommand screenCommand;
	screenCommand.Kind = DrawKind::Rectangle;
	screenCommand.Source = screenButton;
	screenCommand.Collector = screen;
	screenCommand.Bounds = engine::core::Rect{0.0f, 0.0f, 100.0f, 100.0f};
	screenCommand.Clip = screenCommand.Bounds;
	list.Commands.push_back(screenCommand);

	DrawCommand spatialCommand = screenCommand;
	spatialCommand.Source = spatialButton;
	spatialCommand.Collector = spatialCollector;
	list.Commands.push_back(spatialCommand);

	const Vector2 point{50.0f, 50.0f};
	CHECK(Pick(world.Data, list, point) == spatialButton);
	CHECK(PickScreen(world.Data, list, point) == screenButton);
	CHECK(PickInCollector(world.Data, list, spatialCollector, point) == spatialButton);
	CHECK(PickInCollector(world.Data, list, screen, point) == screenButton);
}

TEST_CASE("visible screen pick selects decorative elements in paint order", "[gui][input]") {
	World world("gui_input.visible_screen_pick");
	const Entity screen = world.Make("ScreenGui");
	const Entity frame = world.Make("Frame", screen);
	const Entity spatial = world.Make("Frame", screen);

	DrawList list;
	DrawCommand decoration;
	decoration.Kind = DrawKind::Rectangle;
	decoration.Source = frame;
	decoration.Collector = screen;
	decoration.Bounds = engine::core::Rect{0.0f, 0.0f, 100.0f, 100.0f};
	decoration.Clip = decoration.Bounds;
	list.Commands.push_back(decoration);

	DrawCommand projected = decoration;
	projected.Source = spatial;
	projected.Spatial = true;
	list.Commands.push_back(projected);

	const Vector2 point{50.0f, 50.0f};
	CHECK(PickScreen(world.Data, list, point) == NULL_ENTITY);
	CHECK(PickVisibleScreen(list, point) == frame);
}

namespace {
	// One frame of routing with a pointer the case built itself.
	//
	// `World::Move` covers position and the button; a wheel turn and a bar drag
	// need the whole struct, so these two cases build one and this compiles
	// first for `World::Move`'s reason - the router reads the list the compile
	// produced.
	std::vector<GuiEvent> Send(World &world, const Pointer &pointer) {
		world.Compile();
		const std::span<const GuiEvent> events =
			world.Route.Update(world.Data, world.List.Commands(), pointer);
		return std::vector<GuiEvent>(events.begin(), events.end());
	}
}

TEST_CASE("the wheel scrolls the nearest able frame, inner first, and zooms a node canvas", "[gui][input]") {
	SECTION("a wheel scrolls the nearest frame that can take it") {
		// **Up the ancestors from what is under the pointer**, which is the rule
		// that makes a wheel over a button inside a list scroll the list. A wheel
		// that only worked when the pointer was over bare frame would be one nobody
		// could use, because a list is made of things.
		World world("gui_input.wheel");

		const Entity screen = world.Make("ScreenGui");
		const Entity frame = world.Make("ScrollingFrame", screen);
		world.Box(frame, 0.0f, 0.0f, 100.0f, 100.0f);

		Scrolling scrolling;
		scrolling.CanvasSize = UDim2{0.0f, 100.0f, 0.0f, 400.0f};
		world.Data.Set(frame, scrolling);

		const Entity button = world.Make("TextButton", screen);
		world.Data.SetParent(button, frame);
		world.Box(button, 0.0f, 0.0f, 80.0f, 20.0f);

		Pointer pointer;
		pointer.Position = Vector2{40.0f, 10.0f};

		// A turn away from the person moves the canvas back towards its start, and
		// it is already there - so this does nothing, which is what pins the sign.
		pointer.Wheel = 1.0f;
		Send(world, pointer);
		CHECK(world.Data.Get<Scrolling>(frame)->CanvasPosition.Y == Approx(0.0f));

		pointer.Wheel = -2.0f;
		Send(world, pointer);
		CHECK(world.Data.Get<Scrolling>(frame)->CanvasPosition.Y == Approx(120.0f));

		// **Clamped at the writer**, so turning the wheel at the bottom of a list
		// does not build up a position the frame will never use.
		pointer.Wheel = -100.0f;
		Send(world, pointer);
		CHECK(world.Data.Get<Scrolling>(frame)->CanvasPosition.Y == Approx(300.0f));

		// And a frame told not to scroll ignores the wheel entirely, while a script
		// may still place its canvas - which is the split the property is for.
		scrolling.Enabled = false;
		scrolling.CanvasPosition = Vector2{10.0f, 10.0f};
		world.Data.Set(frame, scrolling);

		pointer.Wheel = -5.0f;
		Send(world, pointer);
		CHECK(world.Data.Get<Scrolling>(frame)->CanvasPosition.Y == Approx(10.0f));
	}

	SECTION("a frame that takes no clicks hears the pointer pass and the wheel over the target behind it") {
		World world("gui_input.wheel_over_label");
		const Entity screen = world.Make("ScreenGui");
		const Entity button = world.Make("TextButton", screen);
		world.Box(button, 0.0f, 0.0f, 100.0f, 100.0f);
		const Entity panel = world.Make("Frame", screen);
		world.Box(panel, 0.0f, 0.0f, 100.0f, 100.0f);
		world.Data.GetMutable<Element>(panel)->ZIndex = 2;
		const Entity mark = world.Make("Frame", panel);
		world.Box(mark, 0.0f, 0.0f, 50.0f, 50.0f);

		Pointer pointer;
		pointer.Position = Vector2{20.0f, 20.0f};
		pointer.Wheel = 2.0f;
		std::vector<Entity> heard;
		for (const GuiEvent &event : Send(world, pointer)) {
			CHECK(event.Passive == (event.Instance != button));
			if (event.Kind != EventKind::Scrolled) continue;
			CHECK(event.Wheel == 2.0f);
			heard.push_back(event.Instance);
		}
		CHECK(heard == std::vector<Entity>{button, mark, panel});

		// Going from the mark to its panel leaves the mark and nothing else.
		pointer.Wheel = 0.0f;
		pointer.Position = Vector2{70.0f, 70.0f};
		const std::vector<GuiEvent> crossed = Send(world, pointer);
		CHECK(world.Has(crossed, EventKind::MouseLeave, mark));
		CHECK_FALSE(world.Has(crossed, EventKind::MouseLeave, panel));
		CHECK_FALSE(world.Has(crossed, EventKind::MouseEnter, panel));
		CHECK(world.Has(crossed, EventKind::MouseMoved, panel));

		pointer.Inside = false;
		CHECK(world.Has(Send(world, pointer), EventKind::MouseLeave, panel));
	}

	SECTION("a nested scrolling frame takes the wheel before its parent") {
		World world("gui_input.nested_wheel");
		const Entity screen = world.Make("ScreenGui");
		const Entity outer = world.Make("ScrollingFrame", screen);
		world.Box(outer, 0.0f, 0.0f, 200.0f, 200.0f);
		Scrolling outerScrolling;
		outerScrolling.CanvasSize = UDim2{0.0f, 200.0f, 0.0f, 600.0f};
		world.Data.Set(outer, outerScrolling);

		const Entity inner = world.Make("ScrollingFrame", outer);
		world.Box(inner, 10.0f, 20.0f, 150.0f, 100.0f);
		Scrolling innerScrolling;
		innerScrolling.CanvasSize = UDim2{0.0f, 150.0f, 0.0f, 400.0f};
		world.Data.Set(inner, innerScrolling);
		world.Compile();
		REQUIRE(world.Data.Get<Resolved>(outer) != nullptr);
		REQUIRE(world.Data.Get<Resolved>(inner) != nullptr);
		REQUIRE(world.Data.Get<Resolved>(outer)->Order > world.Data.Get<Resolved>(inner)->Order);

		Pointer pointer;
		pointer.Position = Vector2{40.0f, 50.0f};
		pointer.Wheel = -1.0f;
		Send(world, pointer);
		CHECK(world.Data.Get<Scrolling>(inner)->CanvasPosition.Y == Approx(60.0f));
		CHECK(world.Data.Get<Scrolling>(outer)->CanvasPosition.Y == Approx(0.0f));

		pointer.Wheel = -100.0f;
		Send(world, pointer);
		CHECK(world.Data.Get<Scrolling>(inner)->CanvasPosition.Y == Approx(300.0f));
		CHECK(world.Data.Get<Scrolling>(outer)->CanvasPosition.Y == Approx(0.0f));
	}

	SECTION("a wheel zooms a node canvas inside its bounds") {
		World world("gui_input.node_canvas_zoom");
		const Entity screen = world.Make("ScreenGui");
		const Entity canvas = world.Make("NodeCanvas", screen);
		world.Box(canvas, 20.0f, 20.0f, 200.0f, 160.0f);

		NodeCanvas state;
		state.Zoom = 1.0f;
		state.MinimumZoom = 0.5f;
		state.MaximumZoom = 1.5f;
		world.Data.Set(canvas, state);

		Pointer pointer;
		pointer.Position = Vector2{80.0f, 60.0f};
		pointer.Wheel = 1.0f;
		Send(world, pointer);
		CHECK(world.Data.Get<NodeCanvas>(canvas)->Zoom == Approx(1.1f));
		CHECK(world.Data.Get<NodeCanvas>(canvas)->Pan.X == Approx(60.0f - 60.0f / 1.1f));
		CHECK(world.Data.Get<NodeCanvas>(canvas)->Pan.Y == Approx(40.0f - 40.0f / 1.1f));

		pointer.Wheel = 100.0f;
		Send(world, pointer);
		CHECK(world.Data.Get<NodeCanvas>(canvas)->Zoom == Approx(1.5f));

		state = *world.Data.Get<NodeCanvas>(canvas);
		state.MinimumZoom = std::numeric_limits<float>::quiet_NaN();
		world.Data.Set(canvas, state);
		pointer.Wheel = 1.0f;
		Send(world, pointer);
		CHECK(world.Data.Get<NodeCanvas>(canvas)->Zoom == Approx(1.5f));
	}
}

TEST_CASE("a drawn node link takes pointer input along its rotated wire", "[gui][input][nodecanvas]") {
	World world("gui_input.node_canvas_link");
	const Entity link = world.Make("NodeCanvasLink");

	DrawList list;
	DrawCommand segment;
	segment.Source = link;
	segment.Bounds = engine::core::Rect{Vector2{40.0f, 98.5f}, Vector2{160.0f, 101.5f}};
	segment.Clip = engine::core::Rect{Vector2{0.0f, 0.0f}, Vector2{200.0f, 200.0f}};
	segment.Rotation = 45.0f;
	list.Commands.push_back(segment);

	CHECK(Pick(world.Data, list, Vector2{100.0f, 100.0f}) == link);
	CHECK(Pick(world.Data, list, Vector2{110.0f, 110.0f}) == link);
	CHECK(Pick(world.Data, list, Vector2{110.0f, 120.0f}) == NULL_ENTITY);
	CHECK(ContainsDrawCommand(world.Data, list, segment, Vector2{110.0f, 110.0f}));
	CHECK_FALSE(ContainsDrawCommand(world.Data, list, segment, Vector2{110.0f, 120.0f}));

	Pointer pointer;
	pointer.Position = Vector2{110.0f, 110.0f};
	pointer.Down = true;
	const auto pressed = world.Route.Update(world.Data, list, pointer);
	CHECK(world.Route.Pressed() == link);
	CHECK(world.Has(std::vector<GuiEvent>(pressed.begin(), pressed.end()), EventKind::InputBegan, link));

	pointer.Down = false;
	const auto released = world.Route.Update(world.Data, list, pointer);
	CHECK(world.Has(std::vector<GuiEvent>(released.begin(), released.end()), EventKind::Activated, link));
}

TEST_CASE("draw command containment uses collector transform, rotation and clip", "[gui][input]") {
	World world("gui_input.command_containment");
	const Entity screen = world.Make("ScreenGui");
	const Entity frame = world.Make("Frame", screen);
	DrawList list;
	list.Transforms.push_back({screen, Vector2{100.0f, 100.0f}, Vector2{2.0f, 2.0f}});
	DrawCommand command;
	command.Source = frame;
	command.Collector = screen;
	command.Bounds = engine::core::Rect{0.0f, 0.0f, 100.0f, 20.0f};
	command.Clip = engine::core::Rect{0.0f, 0.0f, 100.0f, 100.0f};
	command.Rotation = 90.0f;
	CHECK(ContainsDrawCommand(world.Data, list, command, Vector2{200.0f, 120.0f}));
	CHECK_FALSE(ContainsDrawCommand(world.Data, list, command, Vector2{110.0f, 110.0f}));
	command.Clip = engine::core::Rect{40.0f, 0.0f, 60.0f, 20.0f};
	CHECK_FALSE(ContainsDrawCommand(world.Data, list, command, Vector2{200.0f, 160.0f}));
}

TEST_CASE("dragging a scroll bar moves the canvas and presses nothing", "[gui][input]") {
	// **The bar is chrome and not an instance.** Grabbing it must not produce an
	// `InputBegan` at the frame, because nothing in the tree was pressed - and a
	// release must not produce an `Activated` at whatever the pointer wandered
	// over on the way.
	World world("gui_input.bardrag");

	const Entity screen = world.Make("ScreenGui");
	const Entity frame = world.Make("ScrollingFrame", screen);
	world.Box(frame, 0.0f, 0.0f, 100.0f, 100.0f);

	Scrolling scrolling;
	scrolling.CanvasSize = UDim2{0.0f, 100.0f, 0.0f, 200.0f};
	scrolling.BarThickness = 10;
	world.Data.Set(frame, scrolling);

	world.Compile();

	const ScrollState *state = world.Data.Get<ScrollState>(frame);
	REQUIRE(state != nullptr);
	REQUIRE_FALSE(state->VerticalThumb.Empty());

	// The thumb is half the track, because the window is half the canvas.
	CHECK(state->VerticalThumb.Height() == Approx(50.0f));

	const Vector2 grab{
		(state->VerticalThumb.Min.X + state->VerticalThumb.Max.X) * 0.5f,
		state->VerticalThumb.Min.Y + 5.0f,
	};

	// The frame may hear the pointer pass, and nothing is pressed.
	const auto quiet = [](const std::vector<GuiEvent> &events) {
		return std::all_of(events.begin(), events.end(), [](const GuiEvent &event) { return event.Passive; });
	};

	Pointer pointer;
	pointer.Position = grab;
	pointer.Down = true;
	CHECK(quiet(Send(world, pointer)));
	CHECK(world.Route.ScrollBarHeld() == frame);

	// Dragged well past the end of its travel, which stops at the end of the
	// canvas rather than running on.
	pointer.Position = Vector2{grab.X, grab.Y + 500.0f};
	CHECK(quiet(Send(world, pointer)));
	CHECK(world.Data.Get<Scrolling>(frame)->CanvasPosition.Y == Approx(100.0f));

	pointer.Down = false;
	for (const GuiEvent &event : Send(world, pointer)) {
		CHECK(event.Kind != EventKind::Activated);
		CHECK(event.Kind != EventKind::InputBegan);
	}
	CHECK(world.Route.ScrollBarHeld() == engine::ecs::NULL_ENTITY);
}

TEST_CASE("a drag detector moves its parent and not the press", "[gui][input]") {
	// **A drag is not a press and must not become one.** A draggable button that
	// fired `Activated` every time it was moved would be the shape of bug people
	// file against the button rather than against the drag.
	World world("gui_input.drag");

	const Entity screen = world.Make("ScreenGui");
	const Entity panel = world.Make("TextButton", screen);
	world.Box(panel, 100.0f, 100.0f, 80.0f, 40.0f);

	const Entity detector = world.Make("UIDragDetector", panel);
	world.Data.Set(detector, DragDetector{});

	Pointer pointer;
	pointer.Position = Vector2{120.0f, 110.0f};
	pointer.Down = true;

	// **The hover still moves onto the button**, which is why this is a search
	// rather than a count: a drag is not a press and does not suppress the
	// pointer entering the thing it is about to move.
	const auto only = [](const std::vector<GuiEvent> &events, EventKind kind) {
		for (const GuiEvent &event : events) {
			if (event.Kind == kind) {
				return event;
			}
		}
		FAIL("no event of that kind");
		return GuiEvent{};
	};

	std::vector<GuiEvent> events = Send(world, pointer);
	CHECK(only(events, EventKind::DragBegan).Instance == detector);
	CHECK(world.Route.DragHeld() == detector);

	// Nothing was pressed, so nothing is holding.
	CHECK(world.Route.Pressed() == engine::ecs::NULL_ENTITY);

	// **`MouseMoved` still fires beside it**, which is Roblox's behaviour and the
	// useful one: a drag is a gesture the pointer is making *over* an element,
	// and a handler watching the pointer has not stopped being interested.
	pointer.Position = Vector2{150.0f, 130.0f};
	events = Send(world, pointer);
	CHECK(only(events, EventKind::DragContinue).Local.X == Approx(30.0f));
	CHECK(only(events, EventKind::DragContinue).Instance == detector);

	// The element moved by exactly the pointer's travel, in offset.
	CHECK(world.Data.Get<Element>(panel)->Position.X.Offset == Approx(130.0f));
	CHECK(world.Data.Get<Element>(panel)->Position.Y.Offset == Approx(120.0f));

	pointer.Down = false;
	events = Send(world, pointer);
	CHECK(only(events, EventKind::DragEnded).Instance == detector);
	for (const GuiEvent &event : events) {
		CHECK(event.Kind != EventKind::Activated);
	}
	CHECK(world.Route.DragHeld() == engine::ecs::NULL_ENTITY);
}

TEST_CASE("a line drag keeps only what lies along its axis", "[gui][input]") {
	World world("gui_input.dragline");

	const Entity screen = world.Make("ScreenGui");
	const Entity panel = world.Make("Frame", screen);
	world.Box(panel, 0.0f, 0.0f, 80.0f, 40.0f);

	const Entity detector = world.Make("UIDragDetector", panel);
	DragDetector along;
	along.Style = DragStyle::TranslateLine;
	along.Axis = Vector2{0.0f, 1.0f};
	world.Data.Set(detector, along);

	Pointer pointer;
	pointer.Position = Vector2{10.0f, 10.0f};
	pointer.Down = true;
	Send(world, pointer);

	pointer.Position = Vector2{200.0f, 60.0f};
	Send(world, pointer);

	// The sideways travel is dropped whole; only the fifty pixels down survive.
	CHECK(world.Data.Get<Element>(panel)->Position.X.Offset == Approx(0.0f));
	CHECK(world.Data.Get<Element>(panel)->Position.Y.Offset == Approx(50.0f));

	// **The clamp is on the *translation* and not on the position**, so it
	// bounds how far one gesture may move the element rather than where the
	// element may end up. A second drag therefore starts its own twenty pixels
	// from wherever the first one left it, which is what makes grabbing again
	// and again a way to travel.
	pointer.Down = false;
	Send(world, pointer);

	along.MaxTranslation = Vector2{1.0e6f, 20.0f};
	world.Data.Set(detector, along);

	// Grabbed where the element *is now*, which is fifty pixels lower than it
	// was - the drag is a gesture on a rectangle, not on a name.
	pointer.Position = Vector2{10.0f, 60.0f};
	pointer.Down = true;
	Send(world, pointer);
	pointer.Position = Vector2{10.0f, 500.0f};
	Send(world, pointer);

	CHECK(world.Data.Get<Element>(panel)->Position.Y.Offset == Approx(70.0f));
}

TEST_CASE("a scrolling frame's canvas drags only from a press inside it on nothing active", "[gui][input]") {
	SECTION("a drag on a scrolling frame's background moves its canvas") {
		// **The gesture `ElasticBehavior` was always about.** Until v0.17 the only
		// thing that ever moved a canvas was the wheel, so the property was
		// authored, replicated, and describing a pull nothing could produce.
		World world("gui_input.canvasdrag");

		const Entity screen = world.Make("ScreenGui");
		const Entity frame = world.Make("ScrollingFrame", screen);
		world.Box(frame, 0.0f, 0.0f, 100.0f, 100.0f);

		Scrolling scrolling;
		scrolling.CanvasSize = UDim2{0.0f, 100.0f, 0.0f, 400.0f};
		world.Data.Set(frame, scrolling);

		// Press on the frame's own background, then drag upward. The content
		// follows the hand, so the canvas moves the other way - which is what every
		// touch surface does and the opposite of what a scroll bar does.
		world.Move(40.0f, 80.0f, true);
		REQUIRE(world.Route.CanvasHeld() == frame);

		world.Move(40.0f, 50.0f, true);
		CHECK(world.Data.Get<Scrolling>(frame)->CanvasPosition.Y == Approx(30.0f));

		world.Move(40.0f, 30.0f, true);
		CHECK(world.Data.Get<Scrolling>(frame)->CanvasPosition.Y == Approx(50.0f));

		world.Move(40.0f, 30.0f, false);
		CHECK(world.Route.CanvasHeld() == engine::ecs::NULL_ENTITY);
		CHECK(world.Data.Get<Scrolling>(frame)->CanvasPosition.Y == Approx(50.0f));
	}

	SECTION("a press outside a scrolling frame cannot start its canvas drag") {
		World world("gui_input.canvasdrag_outside");
		const Entity screen = world.Make("ScreenGui");
		const Entity frame = world.Make("ScrollingFrame", screen);
		world.Box(frame, 0.0f, 0.0f, 100.0f, 100.0f);
		Scrolling scrolling;
		scrolling.CanvasSize = UDim2{0.0f, 100.0f, 0.0f, 400.0f};
		world.Data.Set(frame, scrolling);

		world.Move(400.0f, 400.0f, true);
		CHECK(world.Route.CanvasHeld() == NULL_ENTITY);
	}

	SECTION("a press on something active is not a canvas drag") {
		// **The rule that keeps a list usable.** A button inside a scrolling frame
		// has to stay clickable, so only a press on the frame's own background is a
		// scroll gesture. Getting this wrong makes every button in every list into
		// a scroll handle, which is invisible until somebody tries to press one.
		World world("gui_input.canvasdragpick");

		const Entity screen = world.Make("ScreenGui");
		const Entity frame = world.Make("ScrollingFrame", screen);
		world.Box(frame, 0.0f, 0.0f, 100.0f, 100.0f);

		Scrolling scrolling;
		scrolling.CanvasSize = UDim2{0.0f, 100.0f, 0.0f, 400.0f};
		world.Data.Set(frame, scrolling);

		const Entity button = world.Make("TextButton", screen);
		world.Data.SetParent(button, frame);
		world.Box(button, 0.0f, 0.0f, 80.0f, 20.0f);

		world.Move(40.0f, 10.0f, true);
		CHECK(world.Route.CanvasHeld() == engine::ecs::NULL_ENTITY);
		CHECK(world.Route.Pressed() == button);

		// And the canvas did not move under the press either.
		world.Move(40.0f, 5.0f, true);
		CHECK(world.Data.Get<Scrolling>(frame)->CanvasPosition.Y == Approx(0.0f));
	}
}

TEST_CASE("canvas dragging stays within the pointer collector", "[gui][input]") {
	World world("gui_input.canvasdrag_collector");
	const Entity screen = world.Make("ScreenGui");
	const Entity surface = world.Make("ScreenGui");
	world.Data.Set(surface, SpatialCanvas{});
	const Entity screenFrame = world.Make("ScrollingFrame", screen);
	const Entity surfaceFrame = world.Make("ScrollingFrame", surface);
	Scrolling scrolling;
	ScrollState state;
	state.WindowSize = Vector2{100.0f, 100.0f};
	state.CanvasSize = Vector2{100.0f, 400.0f};
	world.Data.Set(screenFrame, scrolling);
	world.Data.Set(surfaceFrame, scrolling);
	world.Data.Set(screenFrame, state);
	world.Data.Set(surfaceFrame, state);

	DrawList list;
	for (const auto &[frame, collector] :
		 {std::pair{screenFrame, screen}, std::pair{surfaceFrame, surface}}) {
		DrawCommand command;
		command.Source = frame;
		command.Collector = collector;
		command.Bounds = engine::core::Rect{0.0f, 0.0f, 100.0f, 100.0f};
		command.Clip = command.Bounds;
		list.Commands.push_back(command);
	}
	Pointer pointer;
	pointer.Position = Vector2{50.0f, 50.0f};
	pointer.Down = true;
	Entity expected = screenFrame;
	SECTION("explicit collector") {
		pointer.Collector = screen;
	}
	SECTION("screen pointer") {
		pointer.ScreenOnly = true;
	}
	SECTION("transformed collector") {
		list.Transforms.push_back({screen, Vector2{100.0f, 100.0f}, Vector2{2.0f, 2.0f}});
		pointer.Position = Vector2{150.0f, 150.0f};
		pointer.Collector = screen;
	}
	SECTION("outside the canvas") {
		pointer.Inside = false;
		expected = NULL_ENTITY;
	}
	world.Route.Update(world.Data, list, pointer);
	CHECK(world.Route.CanvasHeld() == expected);
	if (!list.Transforms.empty()) {
		pointer.Position.Y -= 20.0f;
		world.Route.Update(world.Data, list, pointer);
		CHECK(world.Data.Get<Scrolling>(screenFrame)->CanvasPosition.Y == Approx(10.0f));
	}
}

TEST_CASE("virtual input events retain the picked item identity", "[gui][input]") {
	World world("gui_input.virtual_identity");
	const Entity screen = world.Make("ScreenGui");
	const Entity other = world.Make("ScreenGui");
	world.Data.Set(other, SpatialCanvas{});
	const Entity button = world.Make("TextButton", screen);
	const Entity collection = world.Make("Frame", screen);
	const Entity otherCollection = world.Make("Frame", screen);

	DrawList list;
	DrawCommand chosen;
	chosen.Source = button;
	chosen.Collector = screen;
	chosen.Bounds = engine::core::Rect{0.0f, 0.0f, 100.0f, 100.0f};
	chosen.Clip = chosen.Bounds;
	chosen.Collection = collection;
	chosen.Key = "chosen";
	chosen.Index = 7;
	list.Commands.push_back(chosen);

	Pointer pointer;
	pointer.Position = Vector2{5.0f, 5.0f};
	pointer.Down = true;
	pointer.Collector = screen;
	SECTION("scaled collector") {
		list.Transforms.push_back({screen, Vector2{100.0f, 100.0f}, Vector2{2.0f, 2.0f}});
		pointer.Position = Vector2{150.0f, 150.0f};
	}
	SECTION("clipped command") {
		DrawCommand hidden = chosen;
		hidden.Collection = otherCollection;
		hidden.Key = "hidden";
		hidden.Clip = engine::core::Rect{75.0f, 75.0f, 100.0f, 100.0f};
		list.Commands.push_back(hidden);
	}
	SECTION("rotated command") {
		DrawCommand rotated = chosen;
		rotated.Collection = otherCollection;
		rotated.Key = "rotated";
		rotated.Bounds = engine::core::Rect{0.0f, 0.0f, 100.0f, 20.0f};
		rotated.Rotation = 90.0f;
		list.Commands.push_back(rotated);
	}
	SECTION("different collector") {
		DrawCommand spatial = chosen;
		spatial.Collector = other;
		spatial.Collection = otherCollection;
		spatial.Key = "spatial";
		list.Commands.push_back(spatial);
	}
	const auto pressed = world.Route.Update(world.Data, list, pointer);
	size_t checked = 0;
	for (const GuiEvent &event : pressed) {
		if (event.Kind != EventKind::MouseEnter && event.Kind != EventKind::InputBegan) continue;
		CHECK(event.Instance == button);
		CHECK(event.Collection == collection);
		CHECK(event.Key == "chosen");
		CHECK(event.Index == 7);
		++checked;
	}
	CHECK(checked == 2);
	pointer.Down = false;
	const auto released = world.Route.Update(world.Data, list, pointer);
	checked = 0;
	for (const GuiEvent &event : released) {
		if (event.Kind != EventKind::InputEnded && event.Kind != EventKind::Activated) continue;
		CHECK(event.Collection == collection);
		CHECK(event.Key == "chosen");
		CHECK(event.Index == 7);
		++checked;
	}
	CHECK(checked == 2);
}

TEST_CASE("a screen-only pointer rejects an explicitly named spatial collector", "[gui][input]") {
	World world("gui_input.screen_only_spatial");
	const Entity surface = world.Make("ScreenGui");
	world.Data.Set(surface, SpatialCanvas{});
	const Entity button = world.Make("TextButton", surface);
	DrawCommand command;
	command.Source = button;
	command.Collector = surface;
	command.Bounds = engine::core::Rect{0.0f, 0.0f, 100.0f, 100.0f};
	command.Clip = command.Bounds;
	DrawList list;
	list.Commands.push_back(command);
	Pointer pointer;
	pointer.Position = Vector2{50.0f, 50.0f};
	pointer.Down = true;
	pointer.Collector = surface;
	pointer.ScreenOnly = true;
	const auto events = world.Route.Update(world.Data, list, pointer);
	CHECK(events.empty());
	CHECK(world.Route.Pressed() == NULL_ENTITY);
}

namespace {
	struct ScopedPointerWorld {
		World Scene{"gui_input.scoped_pointer"};
		Entity Screen = Scene.Make("ScreenGui");
		Entity Surface = Scene.Make("ScreenGui");
		DrawList List;

		ScopedPointerWorld() {
			Scene.Data.Set(Surface, SpatialCanvas{});
		}

		Entity Add(std::string_view name, Entity collector, int32_t order) {
			const Entity entity = Scene.Make(name, collector);
			Scene.Box(entity, 0.0f, 0.0f, 100.0f, 100.0f);
			Resolved resolved;
			resolved.AbsoluteSize = Vector2{100.0f, 100.0f};
			resolved.Clip = engine::core::Rect{0.0f, 0.0f, 100.0f, 100.0f};
			resolved.Order = order;
			resolved.Rendered = true;
			Scene.Data.Set(entity, resolved);

			DrawCommand command;
			command.Source = entity;
			command.Collector = collector;
			command.Bounds = resolved.Clip;
			command.Clip = resolved.Clip;
			List.Commands.push_back(command);
			return entity;
		}

		void Scrollable(Entity entity, bool thumb) {
			Scrolling scrolling;
			ScrollState state;
			state.WindowSize = Vector2{100.0f, 100.0f};
			state.CanvasSize = Vector2{100.0f, 200.0f};
			if (thumb) state.VerticalThumb = engine::core::Rect{90.0f, 0.0f, 100.0f, 50.0f};
			Scene.Data.Set(entity, scrolling);
			Scene.Data.Set(entity, state);
		}
	};
}

TEST_CASE("pointer eligibility is side effect free and operation aware", "[gui][input]") {
	ScopedPointerWorld fixture;
	const Entity frame = fixture.Add("ScrollingFrame", fixture.Screen, 1);
	fixture.Scrollable(frame, false);
	Pointer pointer;
	pointer.Position = Vector2{50.0f, 50.0f};
	pointer.ScreenOnly = true;
	CHECK_FALSE(fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer));

	pointer.Wheel = -1.0f;
	CHECK(fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer));
	CHECK(fixture.Scene.Data.Get<Scrolling>(frame)->CanvasPosition.Y == Approx(0.0f));
	CHECK(fixture.Scene.Route.CanvasHeld() == NULL_ENTITY);
	CHECK(fixture.Scene.Route.CapturedCollector(fixture.Scene.Data) == NULL_ENTITY);

	pointer.Wheel = 0.0f;
	pointer.Down = true;
	CHECK(fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer));
	CHECK(fixture.Scene.Data.Get<ScrollMotion>(frame) == nullptr);
	fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
	REQUIRE(fixture.Scene.Route.CanvasHeld() == frame);
	CHECK(fixture.Scene.Route.CapturedCollector(fixture.Scene.Data) == fixture.Screen);
	pointer.Inside = false;
	CHECK(fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer));
	pointer.Collector = fixture.Surface;
	pointer.ScreenOnly = false;
	CHECK_FALSE(fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer));
}

TEST_CASE("spatial capture excludes a screen eligibility query", "[gui][input]") {
	ScopedPointerWorld fixture;
	const Entity screen = fixture.Add("TextButton", fixture.Screen, 1);
	const Entity surface = fixture.Add("ScrollingFrame", fixture.Surface, 2);
	fixture.Scrollable(surface, false);
	Pointer pointer;
	pointer.Position = Vector2{50.0f, 50.0f};
	pointer.Down = true;
	pointer.Collector = fixture.Surface;
	fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
	REQUIRE(fixture.Scene.Route.CanvasHeld() == surface);
	CHECK(fixture.Scene.Route.CapturedCollector(fixture.Scene.Data) == fixture.Surface);
	CHECK(fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer));
	pointer.Collector = NULL_ENTITY;
	pointer.ScreenOnly = true;
	CHECK_FALSE(fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer));
	CHECK(fixture.Scene.Data.Alive(screen));
}

TEST_CASE("lost capture ends cleanly and never dispatches to a dead instance", "[gui][input]") {
	SECTION("lost canvas capture cannot create a new press before release") {
		ScopedPointerWorld fixture;
		const Entity screen = fixture.Add("TextButton", fixture.Screen, 1);
		const Entity frame = fixture.Add("ScrollingFrame", fixture.Surface, 2);
		fixture.Scrollable(frame, false);
		Pointer pointer;
		pointer.Position = Vector2{50.0f, 50.0f};
		pointer.Down = true;
		pointer.Collector = fixture.Surface;
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		REQUIRE(fixture.Scene.Route.CanvasHeld() == frame);
		SECTION("destroyed frame") {
			fixture.Scene.Data.Destroy(frame);
		}
		SECTION("detached frame") {
			REQUIRE(fixture.Scene.Data.SetParent(frame, NULL_ENTITY));
		}
		fixture.List.Commands.pop_back();
		pointer.Collector = NULL_ENTITY;
		pointer.ScreenOnly = true;
		const auto held = fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Route.CanvasHeld() == NULL_ENTITY);
		CHECK_FALSE(
			fixture.Scene.Has(std::vector<GuiEvent>(held.begin(), held.end()), EventKind::InputBegan, screen)
		);
		pointer.Down = false;
		const auto released = fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK_FALSE(fixture.Scene.Has(
			std::vector<GuiEvent>(released.begin(), released.end()), EventKind::Activated, screen
		));
		pointer.Down = true;
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Route.Pressed() == screen);
		pointer.Down = false;
		const auto clicked = fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Has(
			std::vector<GuiEvent>(clicked.begin(), clicked.end()), EventKind::Activated, screen
		));
	}

	SECTION("lost drag detector capture ends without an invalid event") {
		ScopedPointerWorld fixture;
		const Entity screen = fixture.Add("TextButton", fixture.Screen, 1);
		const Entity frame = fixture.Add("Frame", fixture.Surface, 2);
		const Entity detector = fixture.Scene.Make("UIDragDetector", frame);
		fixture.Scene.Data.Set(detector, DragDetector{});
		Pointer pointer;
		pointer.Position = Vector2{50.0f, 50.0f};
		pointer.Down = true;
		pointer.Collector = fixture.Surface;
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		REQUIRE(fixture.Scene.Route.DragHeld() == detector);
		SECTION("destroyed frame") {
			fixture.Scene.Data.Destroy(frame);
		}
		SECTION("detached frame") {
			REQUIRE(fixture.Scene.Data.SetParent(frame, NULL_ENTITY));
		}
		SECTION("destroyed detector") {
			fixture.Scene.Data.Destroy(detector);
		}
		fixture.List.Commands.pop_back();
		pointer.Collector = NULL_ENTITY;
		pointer.ScreenOnly = true;
		const auto held = fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Route.DragHeld() == NULL_ENTITY);
		for (const GuiEvent &event : held) {
			CHECK(event.Instance != NULL_ENTITY);
			CHECK(event.Kind != EventKind::DragContinue);
			CHECK(event.Kind != EventKind::InputBegan);
		}
		pointer.Down = false;
		const auto released = fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK_FALSE(fixture.Scene.Has(
			std::vector<GuiEvent>(released.begin(), released.end()), EventKind::Activated, screen
		));
		pointer.Down = true;
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Route.Pressed() == screen);
	}

	SECTION("lost scrollbar capture ends while the button remains held") {
		ScopedPointerWorld fixture;
		const Entity screen = fixture.Add("TextButton", fixture.Screen, 1);
		const Entity frame = fixture.Add("ScrollingFrame", fixture.Surface, 2);
		fixture.Scrollable(frame, true);
		Pointer pointer;
		pointer.Position = Vector2{95.0f, 10.0f};
		pointer.Down = true;
		pointer.Collector = fixture.Surface;
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		REQUIRE(fixture.Scene.Route.ScrollBarHeld() == frame);
		SECTION("destroyed frame") {
			fixture.Scene.Data.Destroy(frame);
		}
		SECTION("detached frame") {
			REQUIRE(fixture.Scene.Data.SetParent(frame, NULL_ENTITY));
		}
		fixture.List.Commands.pop_back();
		pointer.Collector = NULL_ENTITY;
		pointer.ScreenOnly = true;
		const auto held = fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Route.ScrollBarHeld() == NULL_ENTITY);
		CHECK_FALSE(
			fixture.Scene.Has(std::vector<GuiEvent>(held.begin(), held.end()), EventKind::InputBegan, screen)
		);
		pointer.Down = false;
		const auto released = fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK_FALSE(fixture.Scene.Has(
			std::vector<GuiEvent>(released.begin(), released.end()), EventKind::Activated, screen
		));
	}

	SECTION("destroying a pressed control does not dispatch to a dead instance") {
		ScopedPointerWorld fixture;
		const Entity screen = fixture.Add("TextButton", fixture.Screen, 1);
		const Entity surface = fixture.Add("TextButton", fixture.Surface, 2);
		Pointer pointer;
		pointer.Position = Vector2{50.0f, 50.0f};
		pointer.Down = true;
		pointer.Collector = fixture.Surface;
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		REQUIRE(fixture.Scene.Route.Pressed() == surface);
		fixture.Scene.Data.Destroy(surface);
		fixture.List.Commands.pop_back();
		pointer.Collector = NULL_ENTITY;
		pointer.ScreenOnly = true;
		const auto held = fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Route.Pressed() == NULL_ENTITY);
		for (const GuiEvent &event : held) {
			CHECK(event.Instance != surface);
			CHECK(event.Kind != EventKind::InputBegan);
		}
		pointer.Down = false;
		const auto released = fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		for (const GuiEvent &event : released)
			CHECK(event.Instance != surface);
		CHECK_FALSE(fixture.Scene.Has(
			std::vector<GuiEvent>(released.begin(), released.end()), EventKind::Activated, screen
		));
	}
}

TEST_CASE("modal routing follows scope changes and previews without mutation", "[gui][input][modal]") {
	SECTION("pointer eligibility observes current modal scope without mutation") {
		ScopedPointerWorld fixture;
		const Entity background = fixture.Add("ScrollingFrame", fixture.Screen, 1);
		fixture.Scrollable(background, false);
		const Entity modal = fixture.Add("Frame", fixture.Screen, 2);
		const Entity scope = fixture.Scene.Make("UIModalScope", modal);
		fixture.Scene.Data.Set(scope, ModalScope{});
		Pointer pointer;
		pointer.Position = Vector2{50.0f, 50.0f};
		pointer.Down = true;
		pointer.ScreenOnly = true;
		CHECK_FALSE(fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer));
		CHECK(fixture.Scene.Route.CanvasHeld() == NULL_ENTITY);
		CHECK(fixture.Scene.Data.Get<ScrollMotion>(background) == nullptr);
	}

	SECTION("modal routing follows scope changes with many siblings") {
		ScopedPointerWorld fixture;
		const Entity background = fixture.Add("TextButton", fixture.Screen, 1);
		const Entity dialog = fixture.Scene.Make("Frame", fixture.Screen);
		const Entity scope = fixture.Scene.Make("UIModalScope", dialog);
		fixture.Scene.Data.Set(scope, ModalScope{.Enabled = false});
		for (int index = 0; index < 300; ++index) {
			const Entity decoration = fixture.Add("Frame", fixture.Screen, index + 2);
			fixture.Scene.Data.SetParent(decoration, dialog);
			fixture.List.Commands.back().Bounds = engine::core::Rect{200.0f, 200.0f, 300.0f, 300.0f};
			fixture.List.Commands.back().Clip = fixture.List.Commands.back().Bounds;
		}
		Pointer pointer;
		pointer.Position = Vector2{50.0f, 50.0f};
		pointer.ScreenOnly = true;
		pointer.Down = true;
		CHECK(fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer));
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Route.Pressed() == background);
		pointer.Down = false;
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);

		fixture.Scene.Data.GetMutable<ModalScope>(scope)->Enabled = true;
		pointer.Down = true;
		CHECK_FALSE(fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer));
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Route.Pressed() == NULL_ENTITY);
		pointer.Down = false;
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);

		fixture.Scene.Data.GetMutable<ModalScope>(scope)->Enabled = false;
		pointer.Down = true;
		CHECK(fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer));
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Route.Pressed() == background);
	}

	SECTION("modal routing preserves its ancestor search limit") {
		for (const int depth : {255, 256, 257}) {
			INFO("modal depth: " << depth);
			ScopedPointerWorld fixture;
			const Entity background = fixture.Add("TextButton", fixture.Screen, 1);
			const Entity dialog = fixture.Scene.Make("Frame", fixture.Screen);
			const Entity scope = fixture.Scene.Make("UIModalScope", dialog);
			fixture.Scene.Data.Set(scope, ModalScope{});
			Entity current = dialog;
			Entity sharedAncestor;
			for (int index = 1; index < depth; ++index) {
				current = fixture.Scene.Make("Frame", current);
				if (index == 1) sharedAncestor = current;
			}
			DrawCommand deep = fixture.List.Commands.front();
			deep.Source = current;
			deep.Bounds = engine::core::Rect{200.0f, 200.0f, 300.0f, 300.0f};
			deep.Clip = deep.Bounds;
			fixture.List.Commands.push_back(deep);
			// A second collector makes its modal lookup cache the common ancestor
			// before the deeper command is visited in the same routing pass.
			DrawCommand shallow = deep;
			shallow.Source = sharedAncestor;
			shallow.Collector = fixture.Surface;
			fixture.List.Commands.push_back(shallow);

			Pointer pointer;
			pointer.Position = Vector2{50.0f, 50.0f};
			pointer.ScreenOnly = true;
			pointer.Down = true;
			CHECK(
				fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer) == (depth > 256)
			);
			fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
			CHECK(fixture.Scene.Route.Pressed() == (depth > 256 ? background : NULL_ENTITY));
		}
	}

	SECTION("pointer eligibility previews modal capture cancellation") {
		ScopedPointerWorld fixture;
		const Entity background = fixture.Add("ScrollingFrame", fixture.Screen, 1);
		fixture.Scrollable(background, false);
		Pointer pointer;
		pointer.Position = Vector2{50.0f, 50.0f};
		pointer.Down = true;
		pointer.ScreenOnly = true;
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		REQUIRE(fixture.Scene.Route.CanvasHeld() == background);
		const Entity modal = fixture.Add("Frame", fixture.Screen, 2);
		const Entity scope = fixture.Scene.Make("UIModalScope", modal);
		fixture.Scene.Data.Set(scope, ModalScope{});
		pointer.Inside = false;
		CHECK_FALSE(fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer));
		CHECK(fixture.Scene.Route.CanvasHeld() == background);
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Route.CanvasHeld() == NULL_ENTITY);
	}
}

TEST_CASE("pointer eligibility recognizes transformed drag detectors", "[gui][input]") {
	ScopedPointerWorld fixture;
	const Entity frame = fixture.Add("Frame", fixture.Screen, 1);
	const Entity detector = fixture.Scene.Make("UIDragDetector", frame);
	fixture.Scene.Data.Set(detector, DragDetector{});
	fixture.List.Transforms.push_back({fixture.Screen, Vector2{100.0f, 100.0f}, Vector2{2.0f, 2.0f}});
	Pointer pointer;
	pointer.Position = Vector2{150.0f, 150.0f};
	pointer.Down = true;
	pointer.ScreenOnly = true;
	CHECK(fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer));
	CHECK(fixture.Scene.Route.DragHeld() == NULL_ENTITY);
	fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
	CHECK(fixture.Scene.Route.DragHeld() == detector);
}

TEST_CASE(
	"scrollbar, detector, wheel and node canvas input respect the pointer collector and scale", "[gui][input]"
) {
	SECTION("scrollbar capture respects pointer collector and presentation scale") {
		ScopedPointerWorld fixture;
		const Entity screen = fixture.Add("ScrollingFrame", fixture.Screen, 1);
		const Entity surface = fixture.Add("ScrollingFrame", fixture.Surface, 2);
		fixture.Scrollable(screen, true);
		fixture.Scrollable(surface, true);

		Pointer pointer;
		pointer.Down = true;
		pointer.Position = Vector2{95.0f, 10.0f};
		Entity expected = screen;
		SECTION("screen pointer") {
			pointer.ScreenOnly = true;
		}
		SECTION("explicit collector") {
			pointer.Collector = fixture.Screen;
		}
		SECTION("outside canvas") {
			pointer.Inside = false;
			expected = NULL_ENTITY;
		}
		SECTION("scaled collector") {
			fixture.List.Transforms.push_back({fixture.Screen, Vector2{100.0f, 100.0f}, Vector2{2.0f, 2.0f}});
			pointer.Collector = fixture.Screen;
			pointer.Position = Vector2{290.0f, 120.0f};
		}
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Route.ScrollBarHeld() == expected);
		if (!fixture.List.Transforms.empty()) {
			pointer.Position.Y += 40.0f;
			fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
			CHECK(fixture.Scene.Data.Get<Scrolling>(screen)->CanvasPosition.Y == Approx(40.0f));
		}
	}

	SECTION("drag detectors respect pointer collector and presentation scale") {
		ScopedPointerWorld fixture;
		const Entity screen = fixture.Add("Frame", fixture.Screen, 1);
		const Entity surface = fixture.Add("Frame", fixture.Surface, 2);
		const Entity screenDetector = fixture.Scene.Make("UIDragDetector", screen);
		const Entity surfaceDetector = fixture.Scene.Make("UIDragDetector", surface);
		fixture.Scene.Data.Set(screenDetector, DragDetector{});
		fixture.Scene.Data.Set(surfaceDetector, DragDetector{});

		Pointer pointer;
		pointer.Down = true;
		pointer.Position = Vector2{50.0f, 50.0f};
		Entity expected = screenDetector;
		SECTION("screen pointer") {
			pointer.ScreenOnly = true;
		}
		SECTION("explicit collector") {
			pointer.Collector = fixture.Screen;
		}
		SECTION("outside canvas") {
			pointer.Inside = false;
			expected = NULL_ENTITY;
		}
		SECTION("scaled collector") {
			fixture.List.Transforms.push_back({fixture.Screen, Vector2{100.0f, 100.0f}, Vector2{2.0f, 2.0f}});
			pointer.Collector = fixture.Screen;
			pointer.Position = Vector2{150.0f, 150.0f};
		}
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Route.DragHeld() == expected);
		if (!fixture.List.Transforms.empty()) {
			pointer.Position.X += 20.0f;
			fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
			CHECK(fixture.Scene.Data.Get<Element>(screen)->Position.X.Offset == Approx(10.0f));
		}
	}

	SECTION("wheel input respects pointer collector and presentation scale") {
		ScopedPointerWorld fixture;
		const Entity screen = fixture.Add("ScrollingFrame", fixture.Screen, 1);
		const Entity surface = fixture.Add("ScrollingFrame", fixture.Surface, 2);
		fixture.Scrollable(screen, false);
		fixture.Scrollable(surface, false);

		Pointer pointer;
		pointer.Position = Vector2{50.0f, 50.0f};
		pointer.Wheel = -1.0f;
		SECTION("screen pointer") {
			pointer.ScreenOnly = true;
		}
		SECTION("explicit collector") {
			pointer.Collector = fixture.Screen;
		}
		SECTION("scaled collector") {
			fixture.List.Transforms.push_back({fixture.Screen, Vector2{100.0f, 100.0f}, Vector2{2.0f, 2.0f}});
			pointer.Collector = fixture.Screen;
			pointer.Position = Vector2{150.0f, 150.0f};
		}
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Data.Get<Scrolling>(screen)->CanvasPosition.Y == Approx(60.0f));
		CHECK(fixture.Scene.Data.Get<Scrolling>(surface)->CanvasPosition.Y == Approx(0.0f));
	}

	SECTION("node canvas wheel input stays in the pointer collector") {
		ScopedPointerWorld fixture;
		const Entity screen = fixture.Add("NodeCanvas", fixture.Screen, 1);
		const Entity surface = fixture.Add("NodeCanvas", fixture.Surface, 2);
		fixture.Scene.Data.Set(screen, NodeCanvas{});
		fixture.Scene.Data.Set(surface, NodeCanvas{});
		Pointer pointer;
		pointer.Position = Vector2{50.0f, 50.0f};
		pointer.Wheel = 1.0f;
		SECTION("screen pointer") {
			pointer.ScreenOnly = true;
		}
		SECTION("explicit collector") {
			pointer.Collector = fixture.Screen;
		}
		SECTION("scaled collector") {
			fixture.List.Transforms.push_back({fixture.Screen, Vector2{100.0f, 100.0f}, Vector2{2.0f, 2.0f}});
			pointer.Collector = fixture.Screen;
			pointer.Position = Vector2{150.0f, 150.0f};
		}
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Data.Get<NodeCanvas>(screen)->Zoom == Approx(1.1f));
		CHECK(fixture.Scene.Data.Get<NodeCanvas>(surface)->Zoom == Approx(1.0f));
	}
}

TEST_CASE(
	"overscroll is elastic, bounded and springs back, and only stretches an empty frame when told",
	"[gui][input]"
) {
	SECTION("a pull past the end is resisted, bounded and springs back") {
		// The three halves of `ElasticBehavior`, in the order somebody meets them.
		World world("gui_input.elastic");

		const Entity screen = world.Make("ScreenGui");
		const Entity frame = world.Make("ScrollingFrame", screen);
		world.Box(frame, 0.0f, 0.0f, 100.0f, 100.0f);

		Scrolling scrolling;
		scrolling.CanvasSize = UDim2{0.0f, 100.0f, 0.0f, 400.0f};
		scrolling.Elastic = ElasticBehavior::WhenScrollable;
		world.Data.Set(frame, scrolling);

		const auto overshoot = [&]() {
			const ScrollMotion *motion = world.Data.Get<ScrollMotion>(frame);
			return motion != nullptr ? motion->Overshoot.Y : 0.0f;
		};

		// Already at the top, so dragging down can only go past the end.
		world.Move(40.0f, 20.0f, true);
		REQUIRE(world.Route.CanvasHeld() == frame);

		world.Move(40.0f, 60.0f, true);

		// **Resisted by half**, so forty pixels of hand is twenty of canvas. And
		// `CanvasPosition` stays inside its range while the frame is visibly past
		// the end, which is what keeps a script's idea of the canvas from lurching.
		CHECK(overshoot() == Approx(-20.0f));
		CHECK(world.Data.Get<Scrolling>(frame)->CanvasPosition.Y == Approx(0.0f));

		// **Bounded to a fraction of the window**, so a flick cannot drag the
		// content off the frame entirely. The window is a hundred tall.
		world.Move(40.0f, 600.0f, true);
		CHECK(overshoot() == Approx(-35.0f));

		// Let go, and the rubber band comes back along a decay.
		world.Move(40.0f, 600.0f, false);
		CHECK(world.Route.CanvasHeld() == engine::ecs::NULL_ENTITY);

		// **The first layout after the release is when the spring starts**, not the
		// release itself: the router has no clock and deliberately does not get one,
		// so it says "this was let go of" and the layout says when. The pull is
		// still its full height at that moment.
		world.Request.Seconds = 0.0;
		world.Compile();
		CHECK(overshoot() == Approx(-35.0f));

		// The time constant is 0.12s, so one of them leaves about a third.
		world.Request.Seconds = 0.12;
		world.Compile();
		CHECK(overshoot() == Approx(-35.0f * std::exp(-1.0f)).margin(0.5f));

		// And it settles rather than approaching forever, which is what stops the
		// compile signature moving for a frame nobody can see.
		world.Request.Seconds = 2.0;
		world.Compile();
		CHECK(overshoot() == Approx(0.0f));
		CHECK(world.Data.Get<ScrollMotion>(frame)->ReleasedAt < 0.0);
	}

	SECTION("elastic never means the canvas stops at its end") {
		World world("gui_input.elasticnever");

		const Entity screen = world.Make("ScreenGui");
		const Entity frame = world.Make("ScrollingFrame", screen);
		world.Box(frame, 0.0f, 0.0f, 100.0f, 100.0f);

		Scrolling scrolling;
		scrolling.CanvasSize = UDim2{0.0f, 100.0f, 0.0f, 400.0f};
		scrolling.Elastic = ElasticBehavior::Never;
		world.Data.Set(frame, scrolling);

		world.Move(40.0f, 20.0f, true);
		REQUIRE(world.Route.CanvasHeld() == frame);
		world.Move(40.0f, 200.0f, true);

		const ScrollMotion *motion = world.Data.Get<ScrollMotion>(frame);
		REQUIRE(motion != nullptr);
		CHECK(motion->Overshoot.Y == Approx(0.0f));
		CHECK(world.Data.Get<Scrolling>(frame)->CanvasPosition.Y == Approx(0.0f));
	}

	SECTION("a frame with nothing to scroll only stretches when told Always") {
		// `WhenScrollable` is the member worth a case: it asks whether there is
		// anything to scroll, so a short list in a tall frame does not rubber-band.
		World world("gui_input.elasticshort");

		const Entity screen = world.Make("ScreenGui");
		const Entity frame = world.Make("ScrollingFrame", screen);
		world.Box(frame, 0.0f, 0.0f, 100.0f, 100.0f);

		const auto pullFor = [&](ElasticBehavior behaviour) {
			Scrolling scrolling;
			// A canvas smaller than the window: nothing to scroll at all.
			scrolling.CanvasSize = UDim2{0.0f, 50.0f, 0.0f, 50.0f};
			scrolling.Elastic = behaviour;
			scrolling.CanvasPosition = Vector2{0.0f, 0.0f};
			world.Data.Set(frame, scrolling);
			world.Data.Set(frame, ScrollMotion{});
			world.Route.Forget();

			world.Move(40.0f, 20.0f, true);
			world.Move(40.0f, 60.0f, true);
			const ScrollMotion *motion = world.Data.Get<ScrollMotion>(frame);
			const float pull = motion != nullptr ? motion->Overshoot.Y : 0.0f;
			world.Move(40.0f, 60.0f, false);
			return pull;
		};

		CHECK(pullFor(ElasticBehavior::WhenScrollable) == Approx(0.0f));
		CHECK(pullFor(ElasticBehavior::Always) == Approx(-20.0f));
	}
}

TEST_CASE("queued release validates the displayed scene after its press", "[gui][input][decision]") {
	World world("gui_input.decision_fifo");
	const Entity screen = world.Make("ScreenGui");
	const Entity button = world.Make("TextButton", screen);
	world.Box(button, 10, 10, 80, 40);
	world.Compile();
	Pointer press;
	press.Position = Vector2{30, 20};
	press.Down = true;
	Pointer release = press;
	release.Down = false;
	auto frame = world.Route.CapturePointerFrame(world.Data, world.List.Commands());
	REQUIRE(frame.Valid());
	world.Route.Update(world.Data, world.List.Commands(), press);
	CHECK(world.Route.MatchesPointerFrame(world.Data, world.List.Commands(), frame, release));
	const auto events = world.Route.Update(world.Data, world.List.Commands(), release);
	CHECK(std::any_of(events.begin(), events.end(), [button](const auto &event) {
		return event.Kind == EventKind::Activated && event.Instance == button;
	}));
}

TEST_CASE("a displayed frame detects changed caret, scrollbar and gesture state", "[gui][input][decision]") {
	SECTION("displayed frame detects a changed text caret") {
		ScopedPointerWorld fixture;
		fixture.Add("TextBox", fixture.Screen, 1);
		DrawCommand text = fixture.List.Commands.back();
		text.Kind = DrawKind::Text;
		text.TextSize = 16;
		text.LineHeight = 1;
		text.Shaping.Lines.push_back({});
		text.Shaping.GraphemeBoundaries = {0, 1};
		text.Shaping.CaretStops = {{0, 0, 0}, {0, 1, 0}};
		fixture.List.Commands.push_back(text);
		Pointer pointer;
		pointer.ScreenOnly = true;
		pointer.Position = Vector2{50, 10};
		pointer.Down = true;
		auto frame = fixture.Scene.Route.CapturePointerFrame(fixture.Scene.Data, fixture.List);
		REQUIRE(frame.Valid());
		CHECK(fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer));
		fixture.List.Commands.back().Shaping.CaretStops[0].X = 100000;
		CHECK_FALSE(
			fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer)
		);
	}

	SECTION("displayed frame tracks scrollbar state") {
		ScopedPointerWorld fixture;
		const Entity scrolling = fixture.Add("ScrollingFrame", fixture.Screen, 1);
		fixture.Scrollable(scrolling, true);
		Pointer pointer;
		pointer.ScreenOnly = true;
		pointer.Position = Vector2{95, 10};
		pointer.Down = true;
		auto frame = fixture.Scene.Route.CapturePointerFrame(fixture.Scene.Data, fixture.List);
		REQUIRE(frame.Valid());
		CHECK(frame.PointerStatus(pointer) == PointerFrameStatus::Consume);
		CHECK(fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer));
		fixture.Scene.Data.GetMutable<ScrollState>(scrolling)->VerticalThumb.Max.Y += 1;
		CHECK_FALSE(
			fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer)
		);
	}

	SECTION("displayed gesture targets reject changed routing state") {
		ScopedPointerWorld fixture;
		Pointer pointer;
		pointer.ScreenOnly = true;
		pointer.Position = Vector2{50, 50};
		pointer.Down = true;
		SECTION("drag detector disabled") {
			const Entity target = fixture.Add("Frame", fixture.Screen, 1);
			const Entity detector = fixture.Scene.Make("UIDragDetector", target);
			fixture.Scene.Data.Set(detector, DragDetector{});
			auto frame = fixture.Scene.Route.CapturePointerFrame(fixture.Scene.Data, fixture.List);
			REQUIRE(frame.PointerStatus(pointer) == PointerFrameStatus::Consume);
			fixture.Scene.Data.GetMutable<DragDetector>(detector)->Enabled = false;
			CHECK_FALSE(
				fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer)
			);
		}
		SECTION("canvas overshoot changed") {
			const Entity target = fixture.Add("ScrollingFrame", fixture.Screen, 1);
			fixture.Scrollable(target, false);
			fixture.Scene.Data.Set(target, ScrollMotion{});
			auto frame = fixture.Scene.Route.CapturePointerFrame(fixture.Scene.Data, fixture.List);
			REQUIRE(frame.PointerStatus(pointer) == PointerFrameStatus::Consume);
			fixture.Scene.Data.GetMutable<ScrollMotion>(target)->Overshoot.Y = 4.0f;
			CHECK_FALSE(
				fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer)
			);
		}
		SECTION("wheel position changed") {
			const Entity target = fixture.Add("ScrollingFrame", fixture.Screen, 1);
			fixture.Scrollable(target, false);
			pointer.Down = false;
			pointer.Wheel = -1;
			auto frame = fixture.Scene.Route.CapturePointerFrame(fixture.Scene.Data, fixture.List);
			REQUIRE(frame.PointerStatus(pointer) == PointerFrameStatus::Consume);
			fixture.Scene.Data.GetMutable<Scrolling>(target)->CanvasPosition.Y = 4.0f;
			CHECK_FALSE(
				fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer)
			);
		}
	}

	SECTION("displayed text press rejects a changed focus-clear effect") {
		ScopedPointerWorld fixture;
		const Entity box = fixture.Add("TextBox", fixture.Screen, 1);
		fixture.Scene.Data.GetMutable<Label>(box)->Text = "shown";
		Pointer pointer;
		pointer.ScreenOnly = true;
		pointer.Position = Vector2{50, 50};
		pointer.Down = true;
		auto frame = fixture.Scene.Route.CapturePointerFrame(fixture.Scene.Data, fixture.List);
		REQUIRE(frame.Valid());
		CHECK(fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer));
		fixture.Scene.Data.GetMutable<Label>(box)->Text = "changed";
		CHECK_FALSE(
			fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer)
		);
		fixture.Scene.Data.GetMutable<Label>(box)->Text = "shown";
		fixture.Scene.Data.GetMutable<Entry>(box)->ClearTextOnFocus =
			!fixture.Scene.Data.Get<Entry>(box)->ClearTextOnFocus;
		CHECK_FALSE(
			fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer)
		);
	}
}

TEST_CASE(
	"displayed pointer frames keep immutable hits and reject stale live targets", "[gui][input][decision]"
) {
	ScopedPointerWorld fixture;
	const Entity button = fixture.Add("TextButton", fixture.Screen, 1);
	Pointer pointer;
	pointer.ScreenOnly = true;
	pointer.Position = Vector2{50, 50};
	pointer.Down = true;
	auto frame = fixture.Scene.Route.CapturePointerFrame(fixture.Scene.Data, fixture.List);
	REQUIRE(frame.Valid());
	CHECK(frame.StoreIdentity() == fixture.Scene.Data.Identity());
	CHECK(frame.RetainedBytes() > 0);
	CHECK(frame.PointerStatus(pointer) == PointerFrameStatus::Consume);
	CHECK(frame.PaintOrder(pointer) == 1);
	CHECK(fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer));
	fixture.Scene.Data.GetMutable<Element>(button)->Interactable = false;
	CHECK(frame.PointerStatus(pointer) == PointerFrameStatus::Consume);
	CHECK_FALSE(fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer));
	auto moved = std::move(frame);
	CHECK_FALSE(frame.Valid());
	CHECK(frame.RetainedBytes() == 0);
	CHECK(moved.Valid());
	CHECK(moved.RetainedBytes() > 0);
	pointer.Position = Vector2{500, 500};
	CHECK(moved.PointerStatus(pointer) == PointerFrameStatus::Pass);
	CHECK(moved.PaintOrder(pointer) == 0);
	CHECK(frame.PointerStatus(pointer) == PointerFrameStatus::Invalid);
}

TEST_CASE("displayed frame validation does not charge the held virtual key twice", "[gui][input][decision]") {
	ScopedPointerWorld fixture;
	fixture.Add("TextButton", fixture.Screen, 1);
	fixture.List.Commands.back().Collection = fixture.Screen;
	fixture.List.Commands.back().Key = std::string(40000, 'k');
	Pointer pointer;
	pointer.ScreenOnly = true;
	pointer.Position = Vector2{50, 50};
	pointer.Down = true;
	auto frame = fixture.Scene.Route.CapturePointerFrame(fixture.Scene.Data, fixture.List);
	REQUIRE(frame.Valid());
	fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
	pointer.Down = false;
	CHECK(fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer));
}

TEST_CASE("displayed frame reports oversized hit samples as invalid", "[gui][input][decision]") {
	ScopedPointerWorld fixture;
	fixture.Add("TextButton", fixture.Screen, 1);
	const DrawCommand copy = fixture.List.Commands.back();
	fixture.List.Commands.resize(4097, copy);
	auto frame = fixture.Scene.Route.CapturePointerFrame(fixture.Scene.Data, fixture.List);
	REQUIRE(frame.Valid());
	Pointer pointer;
	pointer.ScreenOnly = true;
	pointer.Position = Vector2{50, 50};
	pointer.Down = true;
	CHECK(frame.PointerStatus(pointer) == PointerFrameStatus::Invalid);
	CHECK_FALSE(fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer));
}

TEST_CASE("displayed command respects its source collector modal scope", "[gui][input][decision]") {
	ScopedPointerWorld fixture;
	const Entity modal = fixture.Add("Frame", fixture.Screen, 1);
	fixture.List.Commands.back().Bounds = engine::core::Rect{150, 150, 200, 200};
	fixture.List.Commands.back().Clip = fixture.List.Commands.back().Bounds;
	const Entity scope = fixture.Scene.Make("UIModalScope", modal);
	fixture.Scene.Data.Set(scope, ModalScope{});
	const Entity target = fixture.Add("Frame", fixture.Screen, 2);
	const Entity detector = fixture.Scene.Make("UIDragDetector", target);
	fixture.Scene.Data.Set(detector, DragDetector{});
	fixture.List.Commands.back().Collector = fixture.Surface;
	Pointer pointer;
	pointer.Collector = fixture.Surface;
	pointer.Position = Vector2{50, 50};
	pointer.Down = true;
	auto frame = fixture.Scene.Route.CapturePointerFrame(fixture.Scene.Data, fixture.List);
	REQUIRE(frame.Valid());
	CHECK(frame.PointerStatus(pointer) == PointerFrameStatus::Pass);
	CHECK(fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer));
	fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
	CHECK(fixture.Scene.Route.DragHeld() == NULL_ENTITY);
}

TEST_CASE("closed modal cleanup preserves an unchanged displayed frame", "[gui][input][decision]") {
	ScopedPointerWorld fixture;
	const Entity modal = fixture.Add("Frame", fixture.Screen, 1);
	const Entity scope = fixture.Scene.Make("UIModalScope", modal);
	fixture.Scene.Data.Set(scope, ModalScope{});
	Pointer pointer;
	pointer.ScreenOnly = true;
	pointer.Position = Vector2{50, 50};
	fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
	fixture.Scene.Data.GetMutable<ModalScope>(scope)->Enabled = false;
	auto frame = fixture.Scene.Route.CapturePointerFrame(fixture.Scene.Data, fixture.List);
	REQUIRE(frame.Valid());
	fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
	CHECK(fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer));
}

TEST_CASE(
	"displayed spatial picks block on disabled buttons and include authoring targets",
	"[gui][input][decision]"
) {
	SECTION("displayed disabled buttons still block spatial input") {
		ScopedPointerWorld fixture;
		const Entity button = fixture.Add("TextButton", fixture.Screen, 1);
		fixture.Scene.Data.GetMutable<Element>(button)->Interactable = false;
		Pointer pointer;
		pointer.ScreenOnly = true;
		pointer.Position = Vector2{50, 50};
		pointer.Down = true;
		auto frame = fixture.Scene.Route.CapturePointerFrame(fixture.Scene.Data, fixture.List);
		REQUIRE(frame.Valid());
		CHECK(frame.PointerStatus(pointer) == PointerFrameStatus::Consume);
		CHECK(fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer));
		const auto events = fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(events.empty());
	}

	SECTION("displayed authoring picks include noninteractive spatial GUI") {
		ScopedPointerWorld fixture;
		const Entity decoration = fixture.Add("Frame", fixture.Surface, 1);
		fixture.List.Commands.back().Collection = fixture.Surface;
		fixture.List.Commands.back().Key = "row";
		Pointer pointer;
		pointer.Collector = fixture.Surface;
		pointer.Position = Vector2{50, 50};
		pointer.Down = true;
		auto frame = fixture.Scene.Route.CapturePointerFrame(fixture.Scene.Data, fixture.List);
		REQUIRE(frame.Valid());
		CHECK(frame.PointerStatus(pointer) == PointerFrameStatus::Pass);
		CHECK(frame.VisibleAt(pointer) == decoration);
		CHECK(frame.VisiblePaintOrder(pointer) == 1);
		CHECK(fixture.Scene.Route.MatchesVisibleFrame(fixture.Scene.Data, fixture.List, frame, pointer));
		fixture.List.Commands.back().Key = "other";
		CHECK_FALSE(
			fixture.Scene.Route.MatchesVisibleFrame(fixture.Scene.Data, fixture.List, frame, pointer)
		);
		CHECK(frame.VisibleAt(pointer) == decoration);
		pointer.ScreenOnly = true;
		CHECK(frame.VisibleAt(pointer) == NULL_ENTITY);
	}
}

TEST_CASE("displayed frame retains initial Store and Router continuity", "[gui][input][pointer]") {
	World world("initial continuity");
	auto screen = world.Make("ScreenGui");
	auto box = world.Make("TextBox", screen);
	world.Box(box, 0, 0, 80, 40);
	auto *label = world.Data.GetMutable<Label>(box);
	REQUIRE(label);
	label->Text = "shown";
	REQUIRE(Focus(world.Data, box));
	world.Compile();
	auto ordinary = world.Route.CapturePointerFrame(world.Data, world.List.Commands());
	REQUIRE(ordinary.Valid());
	CHECK(ordinary.InitialInputContinuity() == nullptr);
	CHECK(ordinary.InitialRouterContinuity() == nullptr);
	auto frame = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 71);
	REQUIRE(frame.Valid());
	REQUIRE(frame.InitialInputContinuity());
	REQUIRE(frame.InitialRouterContinuity());
	CHECK(frame.RetainedBytes() > ordinary.RetainedBytes());
	CHECK(MatchesInputContinuity(world.Data, *frame.InitialInputContinuity()));
	CHECK(world.Route.MatchesRouterContinuity(world.Data, *frame.InitialRouterContinuity(), 71));
	CHECK_FALSE(world.Route.MatchesRouterContinuity(world.Data, *frame.InitialRouterContinuity(), 72));
	world.Data.GetMutable<Label>(box)->Text = "changed";
	CHECK_FALSE(MatchesInputContinuity(world.Data, *frame.InitialInputContinuity()));
}

TEST_CASE(
	"a semantic frame validates its navigation, focus text and modal restoration", "[gui][input][semantic]"
) {
	SECTION("semantic frame refuses navigation to an undisplayed control") {
		World world("semantic displayed navigation");
		auto screen = world.Make("ScreenGui");
		auto first = world.Make("TextButton", screen);
		auto shown = world.Make("TextButton", screen);
		world.Box(first, 0, 0, 80, 40);
		world.Box(shown, 0, 120, 80, 40);
		world.Data.GetMutable<Element>(first)->Selectable = true;
		world.Data.GetMutable<Element>(shown)->Selectable = true;
		world.Compile();
		REQUIRE(Select(world.Data, first));
		auto frame = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
		REQUIRE(frame.Valid());
		REQUIRE(frame.InitialRouterContinuity());
		CHECK(world.Route.MatchesSemanticFrame(
			world.Data,
			world.List.Commands(),
			frame,
			*frame.InitialRouterContinuity(),
			11,
			SemanticAction::Down
		));
		auto late = world.Make("TextButton", screen);
		world.Box(late, 0, 60, 80, 40);
		world.Data.GetMutable<Element>(late)->Selectable = true;
		world.Compile();
		CHECK_FALSE(world.Route.MatchesSemanticFrame(
			world.Data,
			world.List.Commands(),
			frame,
			*frame.InitialRouterContinuity(),
			11,
			SemanticAction::Down
		));
		CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == first);
	}

	SECTION("semantic frame validates targeted focus text and collector") {
		World world("semantic targeted focus");
		auto screen = world.Make("ScreenGui");
		auto box = world.Make("TextBox", screen);
		world.Box(box, 0, 0, 80, 40);
		world.Data.GetMutable<Label>(box)->Text = "shown";
		world.Compile();
		auto frame = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
		REQUIRE(frame.Valid());
		REQUIRE(frame.InitialRouterContinuity());
		CHECK(world.Route.MatchesTargetedSemanticFrame(
			world.Data,
			world.List.Commands(),
			frame,
			*frame.InitialRouterContinuity(),
			11,
			box,
			screen,
			SemanticAction::Focus
		));
		world.Data.GetMutable<Label>(box)->Text = "changed";
		CHECK_FALSE(world.Route.MatchesTargetedSemanticFrame(
			world.Data,
			world.List.Commands(),
			frame,
			*frame.InitialRouterContinuity(),
			11,
			box,
			screen,
			SemanticAction::Focus
		));
		CHECK_FALSE(world.Route.MatchesTargetedSemanticFrame(
			world.Data,
			world.List.Commands(),
			frame,
			*frame.InitialRouterContinuity(),
			11,
			box,
			Entity{999},
			SemanticAction::Focus
		));
	}

	SECTION("two ordered navigation actions use the updated selection") {
		World world("semantic ordered navigation");
		auto screen = world.Make("ScreenGui");
		auto first = world.Make("TextButton", screen);
		auto second = world.Make("TextButton", screen);
		auto third = world.Make("TextButton", screen);
		world.Box(first, 0, 0, 80, 40);
		world.Box(second, 0, 60, 80, 40);
		world.Box(third, 0, 120, 80, 40);
		for (auto e : {first, second, third})
			world.Data.GetMutable<Element>(e)->Selectable = true;
		world.Compile();
		REQUIRE(Select(world.Data, first));
		auto frame = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
		REQUIRE(frame.Valid());
		REQUIRE(frame.InitialRouterContinuity());
		CHECK(world.Route.MatchesSemanticFrame(
			world.Data,
			world.List.Commands(),
			frame,
			*frame.InitialRouterContinuity(),
			11,
			SemanticAction::Down
		));
		world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
		CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == second);
		auto continuity = world.Route.CaptureRouterContinuity(world.Data, 1024 * 1024, 11);
		REQUIRE(continuity.Valid());
		CHECK(world.Route.MatchesSemanticFrame(
			world.Data, world.List.Commands(), frame, continuity, 11, SemanticAction::Down
		));
		world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
		CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == third);
	}

	SECTION("semantic frame tracks modal selection restoration") {
		World world("semantic modal restoration");
		const auto screen = world.Make("ScreenGui");
		const auto outside = world.Make("TextButton", screen);
		const auto dialog = world.Make("Frame", screen);
		const auto scope = world.Make("UIModalScope", dialog);
		const auto inside = world.Make("TextButton", dialog);
		world.Box(outside, 0, 0, 80, 40);
		world.Box(dialog, 100, 0, 100, 80);
		world.Box(inside, 0, 0, 80, 40);
		world.Data.GetMutable<Element>(outside)->Selectable = true;
		world.Data.GetMutable<Element>(inside)->Selectable = true;
		world.Data.Set(scope, ModalScope{});
		REQUIRE(Select(world.Data, outside));
		world.Compile();
		auto frame = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
		REQUIRE(frame.Valid());
		REQUIRE(frame.InitialRouterContinuity());
		CHECK(world.Route.MatchesSemanticFrame(
			world.Data,
			world.List.Commands(),
			frame,
			*frame.InitialRouterContinuity(),
			11,
			SemanticAction::Down
		));
		world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
		CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == inside);
		world.Data.GetMutable<ModalScope>(scope)->Enabled = false;
		world.Compile();
		auto closed = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
		REQUIRE(closed.Valid());
		REQUIRE(closed.InitialRouterContinuity());
		CHECK(world.Route.MatchesSemanticFrame(
			world.Data,
			world.List.Commands(),
			closed,
			*closed.InitialRouterContinuity(),
			11,
			SemanticAction::Down
		));
		world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
		CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == outside);
	}

	SECTION("semantic frame permits no-service modal navigation no-op") {
		World world("semantic no service");
		auto screen = world.Make("ScreenGui");
		auto dialog = world.Make("Frame", screen);
		auto scope = world.Make("UIModalScope", dialog);
		world.Box(dialog, 0, 0, 100, 100);
		world.Data.Set(scope, ModalScope{});
		world.Data.DestroyInstance(GuiServiceOf(world.Data));
		world.Compile();
		auto frame = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
		REQUIRE(frame.Valid());
		REQUIRE(frame.InitialRouterContinuity());
		CHECK(world.Route.MatchesSemanticFrame(
			world.Data,
			world.List.Commands(),
			frame,
			*frame.InitialRouterContinuity(),
			11,
			SemanticAction::Down
		));
		CHECK(world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down).empty());
	}
}

TEST_CASE("semantic modal transition validates captured canvas continuity", "[gui][input][semantic]") {
	World world("semantic modal canvas");
	const auto screen = world.Make("ScreenGui");
	const auto canvas = world.Make("ScrollingFrame", screen);
	world.Box(canvas, 0, 0, 100, 100);
	Scrolling scrolling;
	scrolling.CanvasSize = UDim2{0, 100, 0, 400};
	world.Data.Set(canvas, scrolling);
	world.Move(40, 80, true);
	REQUIRE(world.Route.CanvasHeld() == canvas);
	const auto dialog = world.Make("Frame", screen);
	const auto scope = world.Make("UIModalScope", dialog);
	const auto button = world.Make("TextButton", dialog);
	world.Box(dialog, 120, 0, 100, 80);
	world.Box(button, 0, 0, 80, 40);
	world.Data.GetMutable<Element>(button)->Selectable = true;
	world.Data.Set(scope, ModalScope{});
	world.Compile();
	auto frame = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
	REQUIRE(frame.Valid());
	REQUIRE(frame.InitialRouterContinuity());
	auto *motion = world.Data.GetMutable<ScrollMotion>(canvas);
	REQUIRE(motion);
	const bool held = motion->Held;
	motion->Held = !held;
	CHECK_FALSE(world.Route.MatchesSemanticFrame(
		world.Data, world.List.Commands(), frame, *frame.InitialRouterContinuity(), 11, SemanticAction::Down
	));
	motion->Held = held;
	CHECK(world.Route.MatchesSemanticFrame(
		world.Data, world.List.Commands(), frame, *frame.InitialRouterContinuity(), 11, SemanticAction::Down
	));
	world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
	CHECK(world.Route.CanvasHeld() == NULL_ENTITY);
	CHECK_FALSE(world.Data.Get<ScrollMotion>(canvas)->Held);
}

TEST_CASE(
	"typing validates displayed entry editability without freezing ordered text", "[gui][input][semantic]"
) {
	World world("typing displayed entry");
	auto screen = world.Make("ScreenGui");
	auto box = world.Make("TextBox", screen);
	world.Box(box, 0, 0, 80, 40);
	auto *entry = world.Data.GetMutable<Entry>(box);
	entry->ClearTextOnFocus = false;
	entry->TextEditable = false;
	world.Data.GetMutable<Label>(box)->Text = "before";
	REQUIRE(Focus(world.Data, box));
	world.Compile();
	auto frame = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
	REQUIRE(frame.Valid());
	CHECK(world.Route.MatchesTypingFrame(world.Data, world.List.Commands(), frame));
	world.Data.GetMutable<Entry>(box)->TextEditable = true;
	auto refreshed = CaptureInputContinuity(world.Data, 1024 * 1024);
	REQUIRE(refreshed);
	REQUIRE(MatchesInputContinuity(world.Data, *refreshed));
	CHECK_FALSE(world.Route.MatchesTypingFrame(world.Data, world.List.Commands(), frame));
	world.Data.GetMutable<Entry>(box)->TextEditable = false;
	world.Data.GetMutable<Label>(box)->Text = "ordered earlier text";
	CHECK(world.Route.MatchesTypingFrame(world.Data, world.List.Commands(), frame));
}

TEST_CASE(
	"captured canvas continuation follows ordered motion without accepting outside writes",
	"[gui][input][pointer]"
) {
	World world("captured canvas continuation");
	auto screen = world.Make("ScreenGui");
	auto canvas = world.Make("ScrollingFrame", screen);
	world.Box(canvas, 0, 0, 100, 100);
	Scrolling scrolling;
	scrolling.CanvasSize = UDim2{0, 100, 0, 400};
	world.Data.Set(canvas, scrolling);
	world.Compile();
	auto frame = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
	REQUIRE(frame.Valid());
	Pointer pointer;
	pointer.Position = {40, 80};
	pointer.ScreenOnly = true;
	pointer.Down = true;
	world.Route.Update(world.Data, world.List.Commands(), pointer);
	REQUIRE(world.Route.CanvasHeld() == canvas);
	pointer.Position = {40, 60};
	world.Route.Update(world.Data, world.List.Commands(), pointer);
	world.Compile();
	auto witness = world.Route.CaptureRouterContinuity(world.Data, 1024 * 1024, 11);
	REQUIRE(witness.Valid());
	pointer.Position = {40, 50};
	CHECK_FALSE(world.Route.MatchesPointerFrame(world.Data, world.List.Commands(), frame, pointer));
	CHECK_FALSE(
		world.Route.MatchesCapturedCanvasFrame(world.Data, world.List.Commands(), frame, pointer, witness, 11)
	);
	auto displayed = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
	REQUIRE(displayed.Valid());
	CHECK(world.Route.MatchesCapturedCanvasFrame(
		world.Data, world.List.Commands(), displayed, pointer, witness, 11
	));
	pointer.Wheel = 1.0f;
	CHECK_FALSE(
		world.Route.MatchesCapturedCanvasFrame(world.Data, world.List.Commands(), frame, pointer, witness, 11)
	);
	pointer.Wheel = 0.0f;
	pointer.Down = false;
	CHECK_FALSE(
		world.Route.MatchesCapturedCanvasFrame(world.Data, world.List.Commands(), frame, pointer, witness, 11)
	);
	pointer.Down = true;
	pointer.Collector = Entity{999};
	CHECK_FALSE(
		world.Route.MatchesCapturedCanvasFrame(world.Data, world.List.Commands(), frame, pointer, witness, 11)
	);
	pointer.Collector = {};
	auto *scroll = world.Data.GetMutable<Scrolling>(canvas);
	REQUIRE(scroll);
	scroll->CanvasPosition.Y += 5;
	CHECK_FALSE(
		world.Route.MatchesCapturedCanvasFrame(world.Data, world.List.Commands(), frame, pointer, witness, 11)
	);
	world.Data.Remove<ScrollState>(canvas);
	auto missing = world.Route.CaptureRouterContinuity(world.Data, 1024 * 1024, 11);
	REQUIRE(missing.Valid());
	CHECK_FALSE(
		world.Route.MatchesCapturedCanvasFrame(world.Data, world.List.Commands(), frame, pointer, missing, 11)
	);
}

TEST_CASE("captured canvas continuation refuses undisplayed hover targets", "[gui][input][pointer]") {
	World world("captured canvas hover change");
	auto screen = world.Make("ScreenGui");
	auto canvas = world.Make("ScrollingFrame", screen);
	world.Box(canvas, 0, 0, 100, 100);
	Scrolling scrolling;
	scrolling.CanvasSize = UDim2{0, 100, 0, 400};
	world.Data.Set(canvas, scrolling);
	world.Compile();
	auto frame = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
	REQUIRE(frame.Valid());
	Pointer pointer;
	pointer.Position = {40, 80};
	pointer.ScreenOnly = true;
	pointer.Down = true;
	world.Route.Update(world.Data, world.List.Commands(), pointer);
	REQUIRE(world.Route.CanvasHeld() == canvas);
	pointer.Position = {40, 60};
	world.Route.Update(world.Data, world.List.Commands(), pointer);
	auto late = world.Make("TextButton", screen);
	world.Box(late, 0, 0, 100, 100);
	world.Compile();
	auto witness = world.Route.CaptureRouterContinuity(world.Data, 1024 * 1024, 11);
	REQUIRE(witness.Valid());
	pointer.Position = {40, 50};
	CHECK_FALSE(
		world.Route.MatchesCapturedCanvasFrame(world.Data, world.List.Commands(), frame, pointer, witness, 11)
	);
}

TEST_CASE(
	"captured detector continues ordered movement and rejects external changes", "[gui][input][pointer]"
) {
	World world("captured detector continuation");
	const Entity screen = world.Make("ScreenGui");
	const Entity panel = world.Make("TextButton", screen);
	world.Box(panel, 100, 100, 80, 40);
	const Entity detector = world.Make("UIDragDetector", panel);
	world.Data.Set(detector, DragDetector{});
	world.Compile();
	auto frame = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
	REQUIRE(frame.Valid());
	Pointer pointer;
	pointer.Position = {120, 110};
	pointer.ScreenOnly = true;
	pointer.Down = true;
	world.Route.Update(world.Data, world.List.Commands(), pointer);
	REQUIRE(world.Route.DragHeld() == detector);
	pointer.Position = {150, 120};
	world.Route.Update(world.Data, world.List.Commands(), pointer);
	world.Compile();
	auto witness = world.Route.CaptureRouterContinuity(world.Data, 1024 * 1024, 11);
	REQUIRE(witness.Valid());
	pointer.Position = {155, 120};
	CHECK_FALSE(world.Route.MatchesPointerFrame(world.Data, world.List.Commands(), frame, pointer));
	CHECK_FALSE(world.Route.MatchesCapturedDetectorFrame(
		world.Data, world.List.Commands(), frame, pointer, witness, 11
	));
	auto displayed = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
	REQUIRE(displayed.Valid());
	CHECK(world.Route.MatchesCapturedDetectorFrame(
		world.Data, world.List.Commands(), displayed, pointer, witness, 11
	));
	world.Data.GetMutable<DragDetector>(detector)->Axis.X = 2;
	CHECK_FALSE(world.Route.MatchesCapturedDetectorFrame(
		world.Data, world.List.Commands(), frame, pointer, witness, 11
	));
	auto modified = world.Route.CaptureRouterContinuity(world.Data, 1024 * 1024, 11);
	REQUIRE(modified.Valid());
	CHECK_FALSE(world.Route.MatchesCapturedDetectorFrame(
		world.Data, world.List.Commands(), displayed, pointer, modified, 11
	));
	world.Data.GetMutable<DragDetector>(detector)->Axis.X = 1;
	pointer.Down = false;
	CHECK(world.Route.MatchesCapturedDetectorFrame(
		world.Data, world.List.Commands(), displayed, pointer, witness, 11
	));
	world.Route.Update(world.Data, world.List.Commands(), pointer);
	auto idle = world.Route.CaptureRouterContinuity(world.Data, 1024 * 1024, 11);
	REQUIRE(idle.Valid());
	CHECK(world.Route.MatchesIdlePointerFrame(world.Data, world.List.Commands(), frame, pointer, idle, 11));
	pointer.Position.X += 1;
	CHECK_FALSE(
		world.Route.MatchesIdlePointerFrame(world.Data, world.List.Commands(), frame, pointer, idle, 11)
	);
	auto current = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
	REQUIRE(current.Valid());
	CHECK(world.Route.MatchesIdlePointerFrame(world.Data, world.List.Commands(), current, pointer, idle, 11));
	const auto moved = world.Route.Update(world.Data, world.List.Commands(), pointer);
	CHECK(std::any_of(moved.begin(), moved.end(), [](const GuiEvent &event) {
		return event.Kind == EventKind::MouseMoved;
	}));
	pointer.Position.X -= 1;
	pointer.Down = true;
	const Entity late = world.Make("TextButton", screen);
	world.Box(late, 145, 110, 30, 30);
	world.Compile();
	auto changed = world.Route.CaptureRouterContinuity(world.Data, 1024 * 1024, 11);
	REQUIRE(changed.Valid());
	CHECK_FALSE(world.Route.MatchesCapturedDetectorFrame(
		world.Data, world.List.Commands(), frame, pointer, changed, 11
	));
}
TEST_CASE("detector rejects unrelated authored movement after capture", "[gui][input][pointer]") {
	World world("detector provenance");
	const Entity screen = world.Make("ScreenGui");
	const Entity panel = world.Make("TextButton", screen);
	world.Box(panel, 100, 100, 100, 100);
	const Entity detector = world.Make("UIDragDetector", panel);
	world.Data.Set(detector, DragDetector{});
	world.Compile();
	auto frame = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
	REQUIRE(frame.Valid());
	Pointer pointer;
	pointer.Position = {120, 120};
	pointer.ScreenOnly = true;
	pointer.Down = true;
	world.Route.Update(world.Data, world.List.Commands(), pointer);
	REQUIRE(world.Route.DragHeld() == detector);
	world.Data.GetMutable<Element>(panel)->Position.X.Offset += 5;
	world.Compile();
	auto witness = world.Route.CaptureRouterContinuity(world.Data, 1024 * 1024, 11);
	REQUIRE(witness.Valid());
	pointer.Position.X += 1;
	CHECK_FALSE(world.Route.MatchesCapturedDetectorFrame(
		world.Data, world.List.Commands(), frame, pointer, witness, 11
	));
}
TEST_CASE("canvas capture rejects unrelated scroll before witness refresh", "[gui][input][pointer]") {
	World world("canvas provenance");
	const Entity screen = world.Make("ScreenGui");
	const Entity canvas = world.Make("ScrollingFrame", screen);
	world.Box(canvas, 0, 0, 100, 100);
	Scrolling scrolling;
	scrolling.CanvasSize = UDim2{0, 100, 0, 400};
	world.Data.Set(canvas, scrolling);
	world.Compile();
	auto frame = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
	REQUIRE(frame.Valid());
	Pointer pointer;
	pointer.Position = {40, 80};
	pointer.ScreenOnly = true;
	pointer.Down = true;
	world.Route.Update(world.Data, world.List.Commands(), pointer);
	REQUIRE(world.Route.CanvasHeld() == canvas);
	world.Data.GetMutable<Scrolling>(canvas)->CanvasPosition.Y = 40;
	world.Compile();
	auto witness = world.Route.CaptureRouterContinuity(world.Data, 1024 * 1024, 11);
	REQUIRE(witness.Valid());
	pointer.Position = {40, 75};
	CHECK_FALSE(
		world.Route.MatchesCapturedCanvasFrame(world.Data, world.List.Commands(), frame, pointer, witness, 11)
	);
}
