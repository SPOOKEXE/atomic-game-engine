// Pointer gestures on a NodeCanvas, driven through the Router like a real frame.
// Pulling a wire between ports is walked through by `e2e/WireTwoNodes.cpp`.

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
TEST_DEPENDS("engine.gui.node_canvas")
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
