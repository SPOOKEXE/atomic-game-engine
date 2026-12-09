// Moving around the canvas, end to end: middle, Alt and Space drags pan and
// Escape puts a pan back, the wheel zooms about the cursor and clamps, F
// frames the whole graph or the selection, and on touch one finger drags a
// node while two pan and pinch, and a second finger cancels a drag.

#include "../Fixture.hpp"

#include <engine/testing/Suite.hpp>

TEST_SUITE_ID("engine.angview.e2e.navigatecanvas")
TEST_DEPENDS("engine.angview.layout")
TEST_DEPENDS("engine.ang.compile")
TEST_DEPENDS("engine.angview.view")
TEST_TIER("e2e")

using namespace engine::angview;
using engine::ang::Link;
using engine::core::Vector2;
namespace edit = engine::ang::edit;
using tests::Scene;

TEST_CASE("the canvas pans, zooms, frames and pinches by mouse, keys and touch", "[angview][view]") {
	{
		Scene scene;
		View &view = *scene.Canvas;
		tests::Drag(view, {500.0f, 500.0f}, {520.0f, 530.0f}, PointerButton::Middle);
		CHECK(view.Pan().X == 20.0f);
		CHECK(view.Pan().Y == 30.0f);
		tests::Drag(view, {500.0f, 500.0f}, {510.0f, 500.0f}, PointerButton::Left, {.Alt = true});
		CHECK(view.Pan().X == 30.0f);
		view.KeyDown(Key::Space);
		tests::Drag(view, {50.0f, 10.0f}, {60.0f, 10.0f});
		view.KeyUp(Key::Space);
		CHECK(view.Pan().X == 40.0f);
		// Space-drag over a node pans rather than moving it.
		CHECK(scene.Document.FindNode("one")->Position.X == 0.0f);
		view.PointerDown(PointerButton::Middle, {0.0f, 0.0f});
		view.PointerMove({100.0f, 100.0f});
		view.KeyDown(Key::Escape);
		CHECK(view.Pan().X == 40.0f);
		CHECK(view.Dragging() == DragKind::None);
	}
	{
		Scene scene;
		View &view = *scene.Canvas;
		const Vector2 cursor{400.0f, 300.0f};
		const Vector2 before = view.ToGraph(cursor);
		view.Wheel(3.0f, cursor);
		CHECK(view.Zoom() > 1.3f);
		const Vector2 after = view.ToGraph(cursor);
		CHECK(std::abs(after.X - before.X) < 1e-3f);
		CHECK(std::abs(after.Y - before.Y) < 1e-3f);
		for (int step = 0; step < 100; ++step) {
			view.Wheel(-1.0f, cursor);
		}
		CHECK(view.Zoom() == 0.1f);
		CHECK(!view.Wheel(0.0f, cursor));
	}
	{
		Scene scene;
		View &view = *scene.Canvas;
		view.SetPanZoom({-5000.0f, -5000.0f}, 3.0f);
		view.KeyDown(Key::F);
		const Rect bounds = view.Geometry().Bounds();
		const Vector2 min = view.ToView(bounds.Min);
		const Vector2 max = view.ToView(bounds.Max);
		CHECK(min.X >= 0.0f);
		CHECK(min.Y >= 0.0f);
		CHECK(max.X <= 1000.0f);
		CHECK(max.Y <= 800.0f);
		view.Select({"add"});
		view.Frame();
		const Vector2 centre = view.ToView(view.Geometry().Find("add")->Bounds.Centre());
		CHECK(std::abs(centre.X - 500.0f) < 0.5f);
		CHECK(std::abs(centre.Y - 400.0f) < 0.5f);
	}
	{
		Scene scene;
		View &view = *scene.Canvas;
		view.TouchDown(1, {50.0f, 10.0f});
		view.TouchMove(1, {80.0f, 10.0f});
		view.TouchUp(1, {80.0f, 10.0f});
		CHECK(scene.Document.FindNode("one")->Position.X == 30.0f);

		view.TouchDown(1, {600.0f, 400.0f});
		view.TouchDown(2, {700.0f, 400.0f});
		CHECK(view.Dragging() == DragKind::Pinch);
		view.TouchMove(2, {800.0f, 400.0f});
		CHECK(std::abs(view.Zoom() - 2.0f) < 1e-3f);
		const Vector2 pan = view.Pan();
		view.TouchMove(1, {650.0f, 450.0f});
		view.TouchMove(2, {850.0f, 450.0f});
		CHECK(view.Pan().Y > pan.Y);
		view.TouchUp(2, {850.0f, 450.0f});
		view.TouchUp(1, {650.0f, 450.0f});
		CHECK(view.Dragging() == DragKind::None);
		// The node did not move during the pinch.
		CHECK(scene.Document.FindNode("one")->Position.X == 30.0f);
		CHECK(!view.TouchMove(9, {}));
	}
	{
		Scene scene;
		View &view = *scene.Canvas;
		view.TouchDown(1, {50.0f, 10.0f});
		view.TouchMove(1, {150.0f, 10.0f});
		view.TouchDown(2, {600.0f, 400.0f});
		view.TouchUp(1, {150.0f, 10.0f});
		view.TouchUp(2, {600.0f, 400.0f});
		CHECK(scene.Document.FindNode("one")->Position.X == 0.0f);
	}
}
