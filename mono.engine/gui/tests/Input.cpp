#include "Modal.hpp"
#include "PointerFrameFacts.hpp"
#include "PointerSelectors.hpp"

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

namespace {
	struct World {
		Store Data;
		CompileRequest Request;
		Compiled List;
		Router Route;

		explicit World(std::string_view name) : Data(name) {
			RegisterGuiClasses();

			// **The `GuiService`, because that is where the keyboard focus
			// lives.** A world without one routes the pointer exactly as it did
			// before focus existed and takes none at all - `gui::Focus`'s stated
			// answer - so a fixture that skipped this would pass every focus
			// case below by never focusing anything.
			InstallGuiServices(Data);

			// **A bare `Instance`, because `StarterGui` is not a `gui` class.**
			// It is `scene`'s service and this module may not link `scene`; what
			// the containment test reads is the *name*, so an instance carrying
			// that name is exactly as contained as the real service would be.
			// That is the same duplication `NormalId` already makes here.
			Container =
				Data.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Instance")), "StarterGui");
			Request.Display.Width = 800.0f;
			Request.Display.Height = 600.0f;
		}

		// The world's `StarterGui`, which is where a collector has to live to
		// draw at all.
		//
		// **Made by the fixture rather than by each case.** Containment is a
		// rule every case is now subject to, and parenting by hand in thirty of
		// them would be thirty chances to forget - and a forgotten one lays out
		// to nothing, which reads as the case being wrong rather than the
		// fixture being incomplete.
		//
		// Named rather than classed, for `Layout.cpp`'s reason: `StarterGui` is
		// `scene`'s service and this module may not link `scene`, so the string
		// is duplicated here and pinned by a test.
		Entity Container;

		Entity Make(std::string_view klass, Entity parent = Entity{}) {
			const Entity made = Data.CreateInstance(GuiClass(klass), klass);

			if (parent != engine::ecs::NULL_ENTITY) {
				Data.SetParent(made, parent);
			} else if (Data.IsA(made, GuiClass("LayerCollector"))) {
				// An unparented collector draws nothing, so a case that did not
				// say where its `ScreenGui` lives gets the ordinary answer
				// rather than the degenerate one.
				Data.SetParent(made, Container);
			}

			return made;
		}

		void Box(Entity instance, float x, float y, float width, float height) {
			Element element;
			element.Position = UDim2{0.0f, x, 0.0f, y};
			element.Size = UDim2{0.0f, width, 0.0f, height};
			Data.Set(instance, element);
		}

		void Compile() {
			Request.Hovered = Route.Hovered();
			Request.Pressed = Route.Pressed();
			List.Rebuild(Data, Request);
		}

		std::vector<GuiEvent> Move(float x, float y, bool down = false) {
			Compile();
			Pointer pointer;
			pointer.Position = Vector2{x, y};
			pointer.Down = down;
			const std::span<const GuiEvent> events = Route.Update(Data, List.Commands(), pointer);
			return std::vector<GuiEvent>(events.begin(), events.end());
		}

		bool Has(const std::vector<GuiEvent> &events, EventKind kind, Entity instance) {
			for (const GuiEvent &event : events) {
				if (event.Kind == kind && event.Instance == instance) {
					return true;
				}
			}
			return false;
		}
	};
}

TEST_CASE("semantic actions navigate and activate the selected control", "[gui][input][semantic]") {
	World world("gui_input.semantic");
	const Entity screen = world.Make("ScreenGui");
	const Entity first = world.Make("TextButton", screen);
	const Entity second = world.Make("TextButton", screen);
	world.Box(first, 0.0f, 0.0f, 80.0f, 40.0f);
	world.Box(second, 0.0f, 80.0f, 80.0f, 40.0f);
	world.Data.GetMutable<Element>(first)->Selectable = true;
	world.Data.GetMutable<Element>(second)->Selectable = true;
	world.Compile();

	const auto moved = world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
	CHECK(moved.empty());
	CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == first);

	const auto activated =
		world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Activate);
	const std::vector<GuiEvent> events(activated.begin(), activated.end());
	CHECK_FALSE(world.Has(events, EventKind::InputBegan, first));
	CHECK_FALSE(world.Has(events, EventKind::InputEnded, first));
	CHECK(world.Has(events, EventKind::Activated, first));
}

TEST_CASE("semantic activation refuses stale and non-interactable selections", "[gui][input][semantic]") {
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

TEST_CASE("semantic targets require a visible current modal control", "[gui][input][semantic][modal]") {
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
	CHECK(world.Has(std::vector<GuiEvent>(activated.begin(), activated.end()), EventKind::Activated, inside));

	world.Data.GetMutable<Element>(inside)->Visible = false;
	world.Compile();
	CHECK(world.Route.UpdateSemantic(world.Data, world.List.Commands(), inside, SemanticAction::Activate)
			  .empty());
}

TEST_CASE("semantic focus only reaches a currently visible text field", "[gui][input][semantic]") {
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
	CHECK(
		world.Route.UpdateSemantic(world.Data, world.List.Commands(), field, SemanticAction::Focus).empty()
	);
}

TEST_CASE("a cancelled touch ends capture without activating its button", "[gui][input][touch]") {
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

TEST_CASE("cancellation while held cannot create a new press before release", "[gui][input]") {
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
	CHECK(world.Has(std::vector<GuiEvent>(cancelled.begin(), cancelled.end()), EventKind::MouseLeave, first));
	CHECK(world.Route.Hovered() == NULL_ENTITY);
	CHECK(world.Route.Pressed() == NULL_ENTITY);
	pointer.Cancelled = false;
	pointer.Inside = true;
	pointer.Position = Vector2{120.0f, 20.0f};
	const auto held = world.Route.Update(world.Data, world.List.Commands(), pointer);
	CHECK_FALSE(world.Has(std::vector<GuiEvent>(held.begin(), held.end()), EventKind::InputBegan, second));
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

TEST_CASE("a modal scope blocks outside pointer and semantic targets", "[gui][input][modal]") {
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

	const auto moved = world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
	CHECK(moved.empty());
	CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == inside);

	world.Data.GetMutable<ModalScope>(scope)->Enabled = false;
	world.Compile();
	world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
	CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == outside);
}

TEST_CASE("a button with Modal set routes as its own modal scope", "[gui][input][modal]") {
	World world("gui_input.modal_button");
	const Entity screen = world.Make("ScreenGui");
	const Entity outside = world.Make("TextButton", screen);
	const Entity dialog = world.Make("TextButton", screen);
	world.Box(outside, 0.0f, 0.0f, 80.0f, 40.0f);
	world.Box(dialog, 100.0f, 0.0f, 80.0f, 40.0f);
	world.Data.GetMutable<Button>(dialog)->Modal = true;
	world.Compile();

	Pointer down;
	down.Position = Vector2{20.0f, 20.0f};
	down.Down = true;
	CHECK(world.Route.Update(world.Data, world.List.Commands(), down).empty());
	CHECK(world.Route.Pressed() == NULL_ENTITY);
	Pointer up = down;
	up.Down = false;
	world.Route.Update(world.Data, world.List.Commands(), up);

	down.Position = Vector2{120.0f, 20.0f};
	const auto began = world.Route.Update(world.Data, world.List.Commands(), down);
	CHECK(world.Has(std::vector<GuiEvent>(began.begin(), began.end()), EventKind::InputBegan, dialog));
	up.Position = down.Position;
	world.Route.Update(world.Data, world.List.Commands(), up);

	world.Data.GetMutable<Button>(dialog)->Modal = false;
	world.Compile();
	down.Position = Vector2{20.0f, 20.0f};
	const auto freed = world.Route.Update(world.Data, world.List.Commands(), down);
	CHECK(world.Has(std::vector<GuiEvent>(freed.begin(), freed.end()), EventKind::InputBegan, outside));
}

TEST_CASE("a modal only constrains its own collector", "[gui][input][modal]") {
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
	CHECK(
		world.Has(std::vector<GuiEvent>(semantic.begin(), semantic.end()), EventKind::Activated, screenButton)
	);

	Pointer screenPointer;
	screenPointer.Position = Vector2{20.0f, 20.0f};
	screenPointer.Down = true;
	screenPointer.ScreenOnly = true;
	const auto screenEvents = world.Route.Update(world.Data, list, screenPointer);
	CHECK(world.Has(
		std::vector<GuiEvent>(screenEvents.begin(), screenEvents.end()), EventKind::InputBegan, screenButton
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
		std::vector<GuiEvent>(secondEvents.begin(), secondEvents.end()), EventKind::InputBegan, secondButton
	));
}

TEST_CASE("ambiguous modal collectors do not seed semantic selection", "[gui][input][modal]") {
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

TEST_CASE("nested modal scopes restore only after the final scope closes", "[gui][input][modal]") {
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

TEST_CASE("opening a modal cancels its collector capture", "[gui][input][modal]") {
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
	CHECK_FALSE(world.Has(std::vector<GuiEvent>(events.begin(), events.end()), EventKind::Activated, button));
}

TEST_CASE("a button takes the click and a plain frame does not", "[gui][input]") {
	World world("gui_input.active");
	const Entity screen = world.Make("ScreenGui");
	const Entity panel = world.Make("Frame", screen);
	const Entity button = world.Make("TextButton", panel);

	world.Box(panel, 0.0f, 0.0f, 400.0f, 400.0f);
	world.Box(button, 10.0f, 10.0f, 100.0f, 40.0f);

	world.Compile();

	// A `GuiButton` is hit whatever its `Active` says, which is Roblox's rule.
	CHECK(Pick(world.Data, world.List.Commands(), Vector2{50.0f, 30.0f}) == button);

	// **A decorative panel is transparent to input.** This is what lets a
	// background exist without swallowing the interface it contains, and it is
	// why the pick walk continues past a miss rather than stopping.
	CHECK(Pick(world.Data, world.List.Commands(), Vector2{300.0f, 300.0f}) == NULL_ENTITY);

	Element active;
	active.Position = UDim2{0.0f, 0.0f, 0.0f, 0.0f};
	active.Size = UDim2{0.0f, 400.0f, 0.0f, 400.0f};
	active.Active = true;
	world.Data.Set(panel, active);

	world.Compile();
	CHECK(Pick(world.Data, world.List.Commands(), Vector2{300.0f, 300.0f}) == panel);
}

TEST_CASE("the topmost element wins", "[gui][input]") {
	World world("gui_input.order");
	const Entity screen = world.Make("ScreenGui");
	const Entity under = world.Make("TextButton", screen);
	const Entity over = world.Make("TextButton", screen);

	world.Box(under, 0.0f, 0.0f, 200.0f, 200.0f);
	world.Box(over, 0.0f, 0.0f, 200.0f, 200.0f);

	world.Compile();

	// The list is in paint order and the pick reads it backwards, so the answer
	// falls out of the same sort that decided what covered what. Two answers to
	// "what is on top" is the thing this arrangement exists to prevent.
	CHECK(Pick(world.Data, world.List.Commands(), Vector2{50.0f, 50.0f}) == over);
}

TEST_CASE("a clipped element is not hit where it would have been", "[gui][input]") {
	World world("gui_input.clip");
	const Entity screen = world.Make("ScreenGui");
	const Entity window = world.Make("Frame", screen);
	const Entity button = world.Make("TextButton", window);

	Element outer;
	outer.Size = UDim2{0.0f, 100.0f, 0.0f, 100.0f};
	outer.ClipsDescendants = true;
	world.Data.Set(window, outer);

	world.Box(button, 0.0f, 0.0f, 400.0f, 400.0f);
	world.Compile();

	CHECK(Pick(world.Data, world.List.Commands(), Vector2{50.0f, 50.0f}) == button);

	// **Inside its rectangle and outside its clip.** The rectangle survives
	// deliberately - `Resolved` keeps it so "scrolled away" is
	// distinguishable from "never laid out" - so the clip test is what stops
	// the hit.
	CHECK(Pick(world.Data, world.List.Commands(), Vector2{250.0f, 250.0f}) == NULL_ENTITY);
}

TEST_CASE("enter and leave fire in that order", "[gui][input]") {
	World world("gui_input.hover");
	const Entity screen = world.Make("ScreenGui");
	const Entity left = world.Make("TextButton", screen);
	const Entity right = world.Make("TextButton", screen);

	world.Box(left, 0.0f, 0.0f, 100.0f, 100.0f);
	world.Box(right, 100.0f, 0.0f, 100.0f, 100.0f);

	std::vector<GuiEvent> events = world.Move(50.0f, 50.0f);
	CHECK(world.Has(events, EventKind::MouseEnter, left));
	CHECK(world.Route.Hovered() == left);

	events = world.Move(150.0f, 50.0f);

	// **Leave before enter.** A handler that moves something on leave has to run
	// before the one reacting to the arrival, or a swap between two adjacent
	// buttons produces an enter against state the leave is about to undo.
	REQUIRE(events.size() >= 2);
	CHECK(events[0].Kind == EventKind::MouseLeave);
	CHECK(events[0].Instance == left);
	CHECK(events[1].Kind == EventKind::MouseEnter);
	CHECK(events[1].Instance == right);
}

TEST_CASE("the first update does not invent a move", "[gui][input]") {
	World world("gui_input.first");
	const Entity screen = world.Make("ScreenGui");
	const Entity corner = world.Make("TextButton", screen);
	world.Box(corner, 0.0f, 0.0f, 50.0f, 50.0f);

	// A router that has never seen a pointer must not report a move from the
	// origin, which would fire at whatever happens to be under (0, 0) - here,
	// deliberately, a button.
	const std::vector<GuiEvent> events = world.Move(0.0f, 0.0f);
	CHECK_FALSE(world.Has(events, EventKind::MouseMoved, corner));
	CHECK(world.Has(events, EventKind::MouseEnter, corner));
}

TEST_CASE("press and release on one element activates it", "[gui][input]") {
	World world("gui_input.activate");
	const Entity screen = world.Make("ScreenGui");
	const Entity button = world.Make("TextButton", screen);
	world.Box(button, 0.0f, 0.0f, 100.0f, 100.0f);

	world.Move(50.0f, 50.0f);

	std::vector<GuiEvent> events = world.Move(50.0f, 50.0f, true);
	CHECK(world.Has(events, EventKind::InputBegan, button));
	CHECK(world.Route.Pressed() == button);

	events = world.Move(50.0f, 50.0f, false);
	CHECK(world.Has(events, EventKind::InputEnded, button));
	CHECK(world.Has(events, EventKind::Activated, button));
	CHECK(world.Route.Pressed() == NULL_ENTITY);
}

TEST_CASE("dragging off a button ends the input and activates nothing", "[gui][input]") {
	World world("gui_input.drag");
	const Entity screen = world.Make("ScreenGui");
	const Entity button = world.Make("TextButton", screen);
	const Entity other = world.Make("TextButton", screen);

	world.Box(button, 0.0f, 0.0f, 100.0f, 100.0f);
	world.Box(other, 200.0f, 0.0f, 100.0f, 100.0f);

	world.Move(50.0f, 50.0f);
	world.Move(50.0f, 50.0f, true);

	const std::vector<GuiEvent> events = world.Move(250.0f, 50.0f, false);

	// **`InputEnded` goes where the press began, not where the release
	// happened.** That is what makes dragging off a button and back one
	// interaction; a release routed by position leaves the pressed button stuck
	// looking pressed.
	CHECK(world.Has(events, EventKind::InputEnded, button));
	CHECK_FALSE(world.Has(events, EventKind::Activated, button));
	CHECK_FALSE(world.Has(events, EventKind::Activated, other));
}

TEST_CASE("dragging off and back still activates", "[gui][input]") {
	World world("gui_input.return");
	const Entity screen = world.Make("ScreenGui");
	const Entity button = world.Make("TextButton", screen);
	world.Box(button, 0.0f, 0.0f, 100.0f, 100.0f);

	world.Move(50.0f, 50.0f);
	world.Move(50.0f, 50.0f, true);
	world.Move(500.0f, 500.0f, true);

	const std::vector<GuiEvent> events = world.Move(50.0f, 50.0f, false);
	CHECK(world.Has(events, EventKind::Activated, button));
}

TEST_CASE("leaving the canvas ends the hover", "[gui][input]") {
	World world("gui_input.outside");
	const Entity screen = world.Make("ScreenGui");
	const Entity button = world.Make("TextButton", screen);
	world.Box(button, 0.0f, 0.0f, 100.0f, 100.0f);

	world.Move(50.0f, 50.0f);
	REQUIRE(world.Route.Hovered() == button);

	world.Compile();
	Pointer gone;
	gone.Position = Vector2{50.0f, 50.0f};
	gone.Inside = false;

	// Position unchanged, and the hover still ends: the pointer being over the
	// canvas at all is a separate fact from where it is, and a window the mouse
	// has left is exactly the case a position test cannot see.
	const std::span<const GuiEvent> events = world.Route.Update(world.Data, world.List.Commands(), gone);
	REQUIRE(!events.empty());
	CHECK(events[0].Kind == EventKind::MouseLeave);
	CHECK(world.Route.Hovered() == NULL_ENTITY);
}

TEST_CASE("an invisible button is not hit", "[gui][input]") {
	World world("gui_input.hidden");
	const Entity screen = world.Make("ScreenGui");
	const Entity button = world.Make("TextButton", screen);

	Element element;
	element.Size = UDim2{0.0f, 100.0f, 0.0f, 100.0f};
	element.Visible = false;
	world.Data.Set(button, element);

	world.Compile();
	CHECK(Pick(world.Data, world.List.Commands(), Vector2{50.0f, 50.0f}) == NULL_ENTITY);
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

TEST_CASE("a rotated element is clickable where it is drawn", "[gui][input]") {
	// **`D00025`, closed, and it is the half no backend could fix.** `Pick`
	// tested `DrawCommand::Bounds` as an axis-aligned rectangle and ignored
	// `Rotation` beside it, so a rotated button drew in one place and answered a
	// pointer in another - the kind of bug people file twice, once against the
	// drawing and once against the input.
	//
	// A wide, short button turned a quarter turn is tall and narrow. The two
	// points below are chosen so that *each* is inside exactly one of the two
	// interpretations: a hit test that ignored the rotation gets both answers
	// backwards, which is the strongest form this check takes.
	World world("gui_input.rotated");
	const Entity screen = world.Make("ScreenGui");
	const Entity button = world.Make("TextButton", screen);

	Element element;
	element.Position = UDim2{0.0f, 100.0f, 0.0f, 190.0f};
	element.Size = UDim2{0.0f, 200.0f, 0.0f, 20.0f};
	element.Rotation = 90.0f;
	world.Data.Set(button, element);

	world.Compile();

	// The unrotated box spans x 100..300, y 190..210 - centred at (200, 200).
	// Turned, it spans x 190..210, y 100..300.
	const Vector2 alongTurned{200.0f, 120.0f}; // inside turned, outside flat
	const Vector2 alongFlat{280.0f, 200.0f};   // inside flat, outside turned

	CHECK(Pick(world.Data, world.List.Commands(), alongTurned) == button);
	CHECK(Pick(world.Data, world.List.Commands(), alongFlat) == NULL_ENTITY);

	// **The centre is in both**, so it is asserted separately rather than being
	// allowed to stand in for either - a test that only checked the middle would
	// pass against a hit test that ignored rotation entirely.
	CHECK(Pick(world.Data, world.List.Commands(), Vector2{200.0f, 200.0f}) == button);
}

// --- the keyboard focus -----------------------------------------------------
//
// **What the router decides, where `gui/tests/Services.cpp` covers where the
// answer rests.** Both halves are needed: the storage cases would pass against a
// router that never called `Focus`, and these would pass against a `Focus` that
// stored nothing if they only looked at the events.

namespace {
	// A `TextBox` with a rectangle, which is what a pointer can be aimed at.
	Entity MakeTextBox(World &world, Entity parent, float x, float y) {
		const Entity made = world.Make("TextBox", parent);
		world.Box(made, x, y, 100.0f, 40.0f);
		return made;
	}
}

TEST_CASE("a press takes the keyboard and a press elsewhere gives it back", "[gui][input]") {
	World world("gui_input.focus");
	const Entity screen = world.Make("ScreenGui");
	const Entity box = MakeTextBox(world, screen, 0.0f, 0.0f);
	const Entity button = world.Make("TextButton", screen);
	world.Box(button, 0.0f, 100.0f, 100.0f, 40.0f);

	// Arriving over the box takes nothing: a hover is not a decision about
	// where typing goes.
	std::vector<GuiEvent> events = world.Move(50.0f, 20.0f);
	CHECK_FALSE(world.Has(events, EventKind::Focused, box));
	CHECK(FocusedTextBox(world.Data) == NULL_ENTITY);

	events = world.Move(50.0f, 20.0f, true);
	CHECK(world.Has(events, EventKind::InputBegan, box));
	CHECK(world.Has(events, EventKind::Focused, box));
	CHECK(FocusedTextBox(world.Data) == box);

	// **The release does not give it back**, which is what makes dragging a
	// selection out of a box and letting go somewhere else keep it focused.
	events = world.Move(50.0f, 120.0f, false);
	CHECK_FALSE(world.Has(events, EventKind::FocusReleased, box));
	CHECK(FocusedTextBox(world.Data) == box);

	// A press on the button does.
	events = world.Move(50.0f, 120.0f, true);
	CHECK(world.Has(events, EventKind::FocusReleased, box));
	CHECK_FALSE(world.Has(events, EventKind::Focused, button));
	CHECK(FocusedTextBox(world.Data) == NULL_ENTITY);
}

TEST_CASE("a press that lands on nothing releases the keyboard", "[gui][input]") {
	// **Roblox's answer, and the one a person expects**: clicking the background
	// is how anybody stops typing. Keeping focus until some *other* box took it
	// would leave a game with no way to give the keyboard back to itself without
	// adding a widget for the purpose.
	World world("gui_input.focus_background");
	const Entity screen = world.Make("ScreenGui");
	const Entity box = MakeTextBox(world, screen, 0.0f, 0.0f);

	world.Move(50.0f, 20.0f, true);
	REQUIRE(FocusedTextBox(world.Data) == box);
	world.Move(50.0f, 20.0f, false);

	const std::vector<GuiEvent> events = world.Move(600.0f, 500.0f, true);
	CHECK(world.Has(events, EventKind::FocusReleased, box));
	CHECK(FocusedTextBox(world.Data) == NULL_ENTITY);
}

TEST_CASE("the focus moves between two boxes as one pair of events", "[gui][input]") {
	// **Released before captured**, for the reason `MouseLeave` precedes
	// `MouseEnter`: a handler putting state back runs before the one reacting to
	// the arrival. A world in which two boxes both read as focused never exists.
	World world("gui_input.focus_swap");
	const Entity screen = world.Make("ScreenGui");
	const Entity first = MakeTextBox(world, screen, 0.0f, 0.0f);
	const Entity second = MakeTextBox(world, screen, 0.0f, 100.0f);

	world.Move(50.0f, 20.0f, true);
	world.Move(50.0f, 20.0f, false);
	REQUIRE(FocusedTextBox(world.Data) == first);

	const std::vector<GuiEvent> events = world.Move(50.0f, 120.0f, true);
	CHECK(FocusedTextBox(world.Data) == second);

	size_t released = events.size();
	size_t focused = events.size();
	for (size_t index = 0; index < events.size(); index++) {
		if (events[index].Kind == EventKind::FocusReleased && events[index].Instance == first) {
			released = index;
		}
		if (events[index].Kind == EventKind::Focused && events[index].Instance == second) {
			focused = index;
		}
	}

	REQUIRE(released < events.size());
	REQUIRE(focused < events.size());
	CHECK(released < focused);
}

TEST_CASE("a destroyed focused box releases nothing and blocks nothing", "[gui][input]") {
	// **The dangling case from the router's side.** `FocusReleased` names an
	// element and a dead element has nothing to fire at - `Router::Forget`'s
	// argument - so the event is not emitted; what must still be true is that the
	// next press focuses, which a stale handle compared against itself would
	// refuse.
	World world("gui_input.focus_destroyed");
	const Entity screen = world.Make("ScreenGui");
	const Entity box = MakeTextBox(world, screen, 0.0f, 0.0f);
	const Entity other = MakeTextBox(world, screen, 0.0f, 100.0f);

	world.Move(50.0f, 20.0f, true);
	REQUIRE(FocusedTextBox(world.Data) == box);
	world.Move(50.0f, 20.0f, false);

	world.Data.DestroyInstance(box);
	CHECK(FocusedTextBox(world.Data) == NULL_ENTITY);

	const std::vector<GuiEvent> events = world.Move(50.0f, 120.0f, true);
	for (const GuiEvent &event : events) {
		CHECK(event.Kind != EventKind::FocusReleased);
	}
	CHECK(FocusedTextBox(world.Data) == other);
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

TEST_CASE("a wheel scrolls the nearest frame that can take it", "[gui][input]") {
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

TEST_CASE("a nested scrolling frame takes the wheel before its parent", "[gui][input]") {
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

TEST_CASE("a wheel zooms a node canvas inside its bounds", "[gui][input]") {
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

	Pointer pointer;
	pointer.Position = grab;
	pointer.Down = true;
	CHECK(Send(world, pointer).empty());
	CHECK(world.Route.ScrollBarHeld() == frame);

	// Dragged well past the end of its travel, which stops at the end of the
	// canvas rather than running on.
	pointer.Position = Vector2{grab.X, grab.Y + 500.0f};
	CHECK(Send(world, pointer).empty());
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

TEST_CASE("a drag on a scrolling frame's background moves its canvas", "[gui][input]") {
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

TEST_CASE("a press outside a scrolling frame cannot start its canvas drag", "[gui][input]") {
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

TEST_CASE("lost canvas capture cannot create a new press before release", "[gui][input]") {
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
	CHECK(
		fixture.Scene.Has(std::vector<GuiEvent>(clicked.begin(), clicked.end()), EventKind::Activated, screen)
	);
}

TEST_CASE("lost drag detector capture ends without an invalid event", "[gui][input]") {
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

TEST_CASE("lost scrollbar capture ends while the button remains held", "[gui][input]") {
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

TEST_CASE("destroying a pressed control does not dispatch to a dead instance", "[gui][input]") {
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

TEST_CASE("pointer eligibility observes current modal scope without mutation", "[gui][input][modal]") {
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

TEST_CASE("modal routing follows scope changes with many siblings", "[gui][input][modal]") {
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

TEST_CASE("modal routing preserves its ancestor search limit", "[gui][input][modal]") {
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
		CHECK(fixture.Scene.Route.WantsPointer(fixture.Scene.Data, fixture.List, pointer) == (depth > 256));
		fixture.Scene.Route.Update(fixture.Scene.Data, fixture.List, pointer);
		CHECK(fixture.Scene.Route.Pressed() == (depth > 256 ? background : NULL_ENTITY));
	}
}

TEST_CASE("pointer eligibility previews modal capture cancellation", "[gui][input][modal]") {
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

TEST_CASE("scrollbar capture respects pointer collector and presentation scale", "[gui][input]") {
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

TEST_CASE("drag detectors respect pointer collector and presentation scale", "[gui][input]") {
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

TEST_CASE("wheel input respects pointer collector and presentation scale", "[gui][input]") {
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

TEST_CASE("node canvas wheel input stays in the pointer collector", "[gui][input][nodecanvas]") {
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

TEST_CASE("a press on something active is not a canvas drag", "[gui][input]") {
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

TEST_CASE("a pull past the end is resisted, bounded and springs back", "[gui][input]") {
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

TEST_CASE("elastic never means the canvas stops at its end", "[gui][input]") {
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

TEST_CASE("a frame with nothing to scroll only stretches when told Always", "[gui][input]") {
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

TEST_CASE("displayed frame detects a changed text caret", "[gui][input][decision]") {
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
	CHECK_FALSE(fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer));
}

TEST_CASE("displayed frame tracks scrollbar state", "[gui][input][decision]") {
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
	CHECK_FALSE(fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer));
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

TEST_CASE("displayed gesture targets reject changed routing state", "[gui][input][decision]") {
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

TEST_CASE("displayed disabled buttons still block spatial input", "[gui][input][decision]") {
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

TEST_CASE("displayed authoring picks include noninteractive spatial GUI", "[gui][input][decision]") {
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
	CHECK_FALSE(fixture.Scene.Route.MatchesVisibleFrame(fixture.Scene.Data, fixture.List, frame, pointer));
	CHECK(frame.VisibleAt(pointer) == decoration);
	pointer.ScreenOnly = true;
	CHECK(frame.VisibleAt(pointer) == NULL_ENTITY);
}

TEST_CASE("displayed text press rejects a changed focus-clear effect", "[gui][input][decision]") {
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
	CHECK_FALSE(fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer));
	fixture.Scene.Data.GetMutable<Label>(box)->Text = "shown";
	fixture.Scene.Data.GetMutable<Entry>(box)->ClearTextOnFocus =
		!fixture.Scene.Data.Get<Entry>(box)->ClearTextOnFocus;
	CHECK_FALSE(fixture.Scene.Route.MatchesPointerFrame(fixture.Scene.Data, fixture.List, frame, pointer));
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

TEST_CASE("semantic frame refuses navigation to an undisplayed control", "[gui][input][semantic]") {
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
		world.Data, world.List.Commands(), frame, *frame.InitialRouterContinuity(), 11, SemanticAction::Down
	));
	auto late = world.Make("TextButton", screen);
	world.Box(late, 0, 60, 80, 40);
	world.Data.GetMutable<Element>(late)->Selectable = true;
	world.Compile();
	CHECK_FALSE(world.Route.MatchesSemanticFrame(
		world.Data, world.List.Commands(), frame, *frame.InitialRouterContinuity(), 11, SemanticAction::Down
	));
	CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == first);
}
TEST_CASE("semantic frame validates targeted focus text and collector", "[gui][input][semantic]") {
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
TEST_CASE("two ordered navigation actions use the updated selection", "[gui][input][semantic]") {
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
		world.Data, world.List.Commands(), frame, *frame.InitialRouterContinuity(), 11, SemanticAction::Down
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

TEST_CASE("semantic frame tracks modal selection restoration", "[gui][input][semantic]") {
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
		world.Data, world.List.Commands(), frame, *frame.InitialRouterContinuity(), 11, SemanticAction::Down
	));
	world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
	CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == inside);
	world.Data.GetMutable<ModalScope>(scope)->Enabled = false;
	world.Compile();
	auto closed = world.Route.CapturePointerFrameWithContinuity(world.Data, world.List.Commands(), 11);
	REQUIRE(closed.Valid());
	REQUIRE(closed.InitialRouterContinuity());
	CHECK(world.Route.MatchesSemanticFrame(
		world.Data, world.List.Commands(), closed, *closed.InitialRouterContinuity(), 11, SemanticAction::Down
	));
	world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down);
	CHECK(world.Data.Get<GuiServiceState>(GuiServiceOf(world.Data))->SelectedObject == outside);
}
TEST_CASE("semantic frame permits no-service modal navigation no-op", "[gui][input][semantic]") {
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
		world.Data, world.List.Commands(), frame, *frame.InitialRouterContinuity(), 11, SemanticAction::Down
	));
	CHECK(world.Route.UpdateSemantic(world.Data, world.List.Commands(), SemanticAction::Down).empty());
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
