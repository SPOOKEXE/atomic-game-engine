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
#include <engine/gui/ShapeGeometry.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>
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

TEST_CASE("a grid of dots is a handful of commands that hold each mark once", "[gui][nodecanvas]") {
	struct Size {
		float Width, Height, Zoom;
	};
	// A small canvas, one on a large screen, and one zoomed out until only majors are left.
	for (const Size &size : {Size{600, 400, 1}, Size{3840, 2160, 0.5f}, Size{3840, 2160, 0.07f}}) {
		CAPTURE(size.Width, size.Zoom);
		Scene scene("number", size.Zoom);
		scene.Request.Display.Width = size.Width;
		scene.Request.Display.Height = size.Height;
		scene.Box(scene.Canvas, 0.0f, 0.0f, size.Width, size.Height);
		NodeCanvas view = *scene.Data.Get<NodeCanvas>(scene.Canvas);
		view.Pan = {-37.0f, 11.0f};
		view.GridSize = 32.0f;
		scene.Data.Set(scene.Canvas, view);
		NodeCanvasStyle style;
		style.GridStyle = NodeGridStyle::Dots;
		scene.Data.Set(scene.Canvas, style);
		scene.List.Rebuild(scene.Data, scene.Request);

		size_t commands = 0, marks = 0;
		std::set<std::pair<long, long>> places;
		engine::core::Vector2 low{1.0e9f, 1.0e9f}, high{-1.0e9f, -1.0e9f};
		for (const DrawCommand &command : scene.List.Commands().Commands) {
			if (command.Kind != DrawKind::Marks) continue;
			++commands;
			const MarkCount count = MarksOf(command);
			REQUIRE(count.Columns * count.Rows > 0);
			for (uint32_t column = 0; column < count.Columns; ++column) {
				for (uint32_t row = 0; row < count.Rows; ++row, ++marks) {
					const engine::core::Vector2 at = MarkAt(command, column, row).Center();
					const float step = view.GridSize * view.Zoom;
					const float x = (at.X + view.Pan.X * view.Zoom) / step;
					const float y = (at.Y + view.Pan.Y * view.Zoom) / step;
					places.insert({std::lround(x), std::lround(y)});
					if (std::abs(x - std::round(x)) > 0.02f || std::abs(y - std::round(y)) > 0.02f)
						FAIL("a mark is off the grid");
					low = {std::min(low.X, at.X), std::min(low.Y, at.Y)};
					high = {std::max(high.X, at.X), std::max(high.Y, at.Y)};
				}
			}
			// The pointer finds the canvas under a mark, not the mark.
			CHECK_FALSE(ContainsDrawCommand(
				scene.Data, scene.List.Commands(), command, MarkAt(command, 0, 0).Center()
			));
		}
		CHECK(commands >= 1);
		CHECK(commands <= 5);
		CHECK(places.size() == marks);
		const float reach = view.GridSize * view.Zoom * 8.0f;
		CHECK(low.X <= reach);
		CHECK(low.Y <= reach);
		CHECK(high.X >= size.Width - reach);
		CHECK(high.Y >= size.Height - reach);
		CHECK(
			PickVisibleScreen(scene.List.Commands(), {size.Width - 40.0f, size.Height - 40.0f}) ==
			scene.Canvas
		);
	}
}
