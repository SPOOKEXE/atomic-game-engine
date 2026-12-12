// One goal: a person pulls a wire from one node's output to another node's
// input on a NodeCanvas, driven through the Router like a real frame. Covers
// the click threshold, a gesture dropped by `Router::Forget`, a disabled node
// refusing the wire, the pending wire drawn while pulled, the link made on
// release, and a type mismatch refusing it.

#include "../NodeCanvasScene.hpp"

#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>

TEST_SUITE_ID("engine.gui.e2e.wire_two_nodes")
TEST_TIER("e2e")
TEST_DEPENDS("engine.gui.nodecanvasgesture")

using Catch::Approx;
using engine::ecs::NULL_ENTITY;
using engine::gui::testing::Scene;
using namespace engine::gui;

TEST_CASE("pulling a wire between two nodes", "[gui][nodecanvas][gesture][e2e]") {
	Scene scene;

	// A wobble under the claim distance stays a click on the output port and
	// moves nothing.
	scene.Send(145.0f, 75.0f, false);
	const auto pressed = scene.Send(145.0f, 75.0f, true);
	CHECK(Scene::Has(pressed, EventKind::InputBegan, scene.Output));
	scene.Send(146.0f, 76.0f, true);
	const auto clicked = scene.Send(146.0f, 76.0f, false);
	CHECK(Scene::Has(clicked, EventKind::Activated, scene.Output));
	CHECK(scene.Links() == 0);
	CHECK(scene.Data.Get<Element>(scene.Source)->Position.X.Offset == Approx(50.0f));

	// Forgetting the router drops a gesture in flight, so its release links
	// nothing.
	scene.Send(145.0f, 75.0f, false);
	scene.Send(145.0f, 75.0f, true);
	scene.Send(220.0f, 75.0f, true);
	REQUIRE(scene.Route.GraphHeld() == scene.Canvas);
	scene.Route.Forget();
	CHECK(scene.Route.GraphHeld() == NULL_ENTITY);
	CHECK(scene.Route.NodeWire().Canvas == NULL_ENTITY);
	scene.Send(305.0f, 75.0f, false);
	CHECK(scene.Links() == 0);

	// A disabled node's ports take no wire.
	scene.Data.GetMutable<NodeCanvasNode>(scene.Sink)->Enabled = false;
	scene.Drag({145.0f, 75.0f}, {305.0f, 75.0f});
	CHECK(scene.Links() == 0);
	scene.Data.GetMutable<NodeCanvasNode>(scene.Sink)->Enabled = true;

	// The pull: held by the canvas, a pending wire from the port to the pointer.
	scene.Send(145.0f, 75.0f, false);
	scene.Send(145.0f, 75.0f, true);
	scene.Send(220.0f, 80.0f, true);
	CHECK(scene.Route.GraphHeld() == scene.Canvas);
	NodeCanvasWire wire = scene.Route.NodeWire();
	CHECK(wire.Canvas == scene.Canvas);
	CHECK(wire.From.X == Approx(145.0f));
	CHECK(wire.To.X == Approx(220.0f));
	CHECK_FALSE(wire.OverPort);

	// The pending wire is drawn: white curve pieces sourced from the canvas,
	// ending at the pointer. The grid's dots are white too, and faint.
	scene.Request.Wire = wire;
	scene.List.Rebuild(scene.Data, scene.Request);
	size_t pieces = 0;
	float reach = 0.0f;
	for (const DrawCommand &command : scene.List.Commands().Commands) {
		if (command.Source == scene.Canvas && command.Kind == DrawKind::Rectangle &&
			command.Tint == engine::core::Color3{1.0f, 1.0f, 1.0f} && command.Bounds.Height() < 4.0f &&
			command.Transparency < 0.5f) {
			pieces++;
			reach = std::max(reach, command.Bounds.Max.X);
		}
	}
	CHECK(pieces >= 1);
	CHECK(reach == Approx(220.0f).margin(3.0f));

	// Over a compatible input it accepts, and the release links. The press
	// became a gesture, so the port it began on is not activated.
	const auto over = scene.Send(305.0f, 75.0f, true);
	wire = scene.Route.NodeWire();
	CHECK(wire.OverPort);
	CHECK(wire.Accepts);
	const auto released = scene.Send(305.0f, 75.0f, false);
	CHECK(scene.Links() == 1);
	CHECK(scene.Route.NodeWire().Canvas == NULL_ENTITY);
	CHECK_FALSE(Scene::Has(released, EventKind::Activated, scene.Output));
	CHECK_FALSE(Scene::Has(over, EventKind::Activated, scene.Output));

	// A string input refuses a number output, and the drop links nothing.
	Scene mismatched("string");
	mismatched.Send(145.0f, 75.0f, false);
	mismatched.Send(145.0f, 75.0f, true);
	mismatched.Send(300.0f, 76.0f, true);
	mismatched.Send(305.0f, 75.0f, true);
	CHECK(mismatched.Route.NodeWire().OverPort);
	CHECK_FALSE(mismatched.Route.NodeWire().Accepts);
	mismatched.Send(305.0f, 75.0f, false);
	CHECK(mismatched.Links() == 0);
}
