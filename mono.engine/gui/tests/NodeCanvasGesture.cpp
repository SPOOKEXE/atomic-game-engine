// Pointer gestures on a NodeCanvas, driven through the Router like a real frame.

#include "NodeCanvasScene.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

TEST_SUITE_ID("engine.gui.nodecanvasgesture")
TEST_DEPENDS("engine.gui.nodecanvas")
TEST_DEPENDS("engine.angview.view")

using Catch::Approx;
using engine::ecs::NULL_ENTITY;
using engine::gui::testing::Scene;
using namespace engine::gui;

TEST_CASE("dragging a node moves its element by the pointer travel over zoom", "[gui][nodecanvas][gesture]") {
	Scene scene("number", 2.0f);
	// At zoom 2 the source node draws at (100, 100)-(300, 220).
	scene.Drag({160.0f, 180.0f}, {200.0f, 200.0f});
	const Element *element = scene.Data.Get<Element>(scene.Source);
	CHECK(element->Position.X.Offset == Approx(70.0f));
	CHECK(element->Position.Y.Offset == Approx(60.0f));
	CHECK(scene.Data.Get<Element>(scene.Sink)->Position.X.Offset == Approx(300.0f));
	CHECK(scene.Route.GraphHeld() == NULL_ENTITY);
}

TEST_CASE("dragging empty canvas pans it", "[gui][nodecanvas][gesture]") {
	Scene scene("number", 2.0f);
	scene.Drag({500.0f, 350.0f}, {440.0f, 330.0f});
	const NodeCanvas *canvas = scene.Data.Get<NodeCanvas>(scene.Canvas);
	CHECK(canvas->Pan.X == Approx(30.0f));
	CHECK(canvas->Pan.Y == Approx(10.0f));
	CHECK(canvas->Zoom == Approx(2.0f));
}

TEST_CASE("pulling a wire from an output onto an input links them", "[gui][nodecanvas][gesture]") {
	Scene scene;
	scene.Send(145.0f, 75.0f, false);
	scene.Send(145.0f, 75.0f, true);
	scene.Send(220.0f, 80.0f, true);
	CHECK(scene.Route.GraphHeld() == scene.Canvas);
	NodeCanvasWire wire = scene.Route.NodeWire();
	CHECK(wire.Canvas == scene.Canvas);
	CHECK(wire.From.X == Approx(145.0f));
	CHECK(wire.To.X == Approx(220.0f));
	CHECK(!wire.OverPort);
	const auto over = scene.Send(305.0f, 75.0f, true);
	wire = scene.Route.NodeWire();
	CHECK(wire.OverPort);
	CHECK(wire.Accepts);
	const auto released = scene.Send(305.0f, 75.0f, false);
	CHECK(scene.Links() == 1);
	CHECK(scene.Route.NodeWire().Canvas == NULL_ENTITY);
	// The press became a gesture, so the port it began on is not activated.
	CHECK(!Scene::Has(released, EventKind::Activated, scene.Output));
	CHECK(!Scene::Has(over, EventKind::Activated, scene.Output));
}

TEST_CASE("a disabled node's ports take no wire until it is enabled", "[gui][nodecanvas][gesture]") {
	Scene scene;
	scene.Data.GetMutable<NodeCanvasNode>(scene.Sink)->Enabled = false;
	scene.Drag({145.0f, 75.0f}, {305.0f, 75.0f});
	CHECK(scene.Links() == 0);

	scene.Data.GetMutable<NodeCanvasNode>(scene.Sink)->Enabled = true;
	scene.Drag({145.0f, 75.0f}, {305.0f, 75.0f});
	CHECK(scene.Links() == 1);
}

TEST_CASE("disabled and bypassed nodes paint their policy", "[gui][nodecanvas][gesture]") {
	Scene scene;
	scene.Port(scene.Source, NodePortDirection::Input, "number", 0.0f);
	scene.Rebuild();
	const auto count = [&](DrawKind kind) {
		return std::count_if(
			scene.List.Commands().Commands.begin(),
			scene.List.Commands().Commands.end(),
			[&](const DrawCommand &command) { return command.Source == scene.Source && command.Kind == kind; }
		);
	};
	const auto rectangles = count(DrawKind::Rectangle);
	const auto outlines = count(DrawKind::Outline);

	scene.Data.GetMutable<NodeCanvasNode>(scene.Source)->Enabled = false;
	scene.Rebuild();
	CHECK(count(DrawKind::Rectangle) == rectangles + 1);

	// A valid bypass draws its route; an invalid one is outlined instead.
	NodeCanvasNode *policy = scene.Data.GetMutable<NodeCanvasNode>(scene.Source);
	policy->Enabled = true;
	policy->BypassMode = NodeBypassMode::Bypass;
	policy->BypassInput = engine::core::Name("value");
	policy->BypassOutput = engine::core::Name("value");
	scene.Rebuild();
	CHECK(count(DrawKind::Rectangle) == rectangles + 1);
	CHECK(count(DrawKind::Outline) == outlines);

	scene.Data.GetMutable<NodeCanvasNode>(scene.Source)->BypassOutput = engine::core::Name("missing");
	scene.Rebuild();
	CHECK(count(DrawKind::Rectangle) == rectangles);
	CHECK(count(DrawKind::Outline) == outlines + 1);
}

TEST_CASE("the pending wire is drawn while it is pulled", "[gui][nodecanvas][gesture]") {
	Scene scene;
	scene.Send(145.0f, 75.0f, false);
	scene.Send(145.0f, 75.0f, true);
	scene.Send(220.0f, 75.0f, true);
	scene.Request.Wire = scene.Route.NodeWire();
	scene.List.Rebuild(scene.Data, scene.Request);
	// White curve pieces sourced from the canvas, ending at the pointer. The
	// grid's dots are white too, and round.
	size_t pieces = 0;
	float reach = 0.0f;
	for (const DrawCommand &command : scene.List.Commands().Commands) {
		if (command.Source == scene.Canvas && command.Kind == DrawKind::Rectangle &&
			command.Tint == engine::core::Color3{1.0f, 1.0f, 1.0f} && command.Bounds.Height() < 4.0f &&
			command.CornerRadius == 0.0f) {
			pieces++;
			reach = std::max(reach, command.Bounds.Max.X);
		}
	}
	CHECK(pieces >= 1);
	CHECK(reach == Approx(220.0f).margin(3.0f));
	scene.Send(220.0f, 75.0f, false);
}

TEST_CASE("a wire dropped on an incompatible input links nothing", "[gui][nodecanvas][gesture]") {
	Scene scene("string");
	scene.Send(145.0f, 75.0f, false);
	scene.Send(145.0f, 75.0f, true);
	scene.Send(300.0f, 76.0f, true);
	scene.Send(305.0f, 75.0f, true);
	CHECK(scene.Route.NodeWire().OverPort);
	CHECK(!scene.Route.NodeWire().Accepts);
	scene.Send(305.0f, 75.0f, false);
	CHECK(scene.Links() == 0);
}

TEST_CASE("a press released in place is still a click", "[gui][nodecanvas][gesture]") {
	Scene scene;
	scene.Send(145.0f, 75.0f, false);
	const auto pressed = scene.Send(145.0f, 75.0f, true);
	CHECK(Scene::Has(pressed, EventKind::InputBegan, scene.Output));
	// A wobble under the claim distance stays a click.
	scene.Send(146.0f, 76.0f, true);
	const auto released = scene.Send(146.0f, 76.0f, false);
	CHECK(Scene::Has(released, EventKind::Activated, scene.Output));
	CHECK(scene.Links() == 0);
	CHECK(scene.Data.Get<Element>(scene.Source)->Position.X.Offset == Approx(50.0f));
}

TEST_CASE("forgetting the router drops a gesture in flight", "[gui][nodecanvas][gesture]") {
	Scene scene;
	scene.Send(145.0f, 75.0f, false);
	scene.Send(145.0f, 75.0f, true);
	scene.Send(220.0f, 75.0f, true);
	REQUIRE(scene.Route.GraphHeld() == scene.Canvas);
	scene.Route.Forget();
	CHECK(scene.Route.GraphHeld() == NULL_ENTITY);
	CHECK(scene.Route.NodeWire().Canvas == NULL_ENTITY);
	scene.Send(305.0f, 75.0f, false);
	CHECK(scene.Links() == 0);
}
