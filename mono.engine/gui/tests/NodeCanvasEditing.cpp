// Selecting, editing, undoing and viewing a NodeCanvas, driven through the
// router's pointer and command input like a real frame, and the overlay the
// compile draws for it.

#include "NodeCanvasScene.hpp"

#include <engine/core/Paths.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>

TEST_SUITE_ID("engine.gui.nodecanvasediting")
TEST_DEPENDS("engine.gui.nodecanvasgesture")
TEST_TIER("fast")

using Catch::Approx;
using engine::core::Color3;
using engine::core::Name;
using engine::core::Vector2;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::gui::testing::Keys;
using engine::gui::testing::Scene;
using namespace engine::gui;

namespace {
	float X(Scene &scene, Entity node) {
		return scene.Data.Get<Element>(node)->Position.X.Offset;
	}

	float Y(Scene &scene, Entity node) {
		return scene.Data.Get<Element>(node)->Position.Y.Offset;
	}

	bool Selected(Scene &scene, Entity node) {
		const auto selection = scene.Selection();
		return std::find(selection.begin(), selection.end(), node) != selection.end();
	}

	size_t CountWhere(Scene &scene, auto &&predicate) {
		const auto &commands = scene.List.Commands().Commands;
		return static_cast<size_t>(std::count_if(commands.begin(), commands.end(), predicate));
	}
}

TEST_CASE(
	"nodes are selected by click, Shift and box, and a selection draws outlined on top",
	"[gui][nodecanvas][editing]"
) {
	SECTION("a click selects a node, Shift adds and a click on nothing clears") {
		Scene scene;
		scene.Click(100.0f, 95.0f);
		CHECK(scene.Selection() == std::vector<Entity>{scene.Source});
		scene.Click(350.0f, 95.0f, Keys{.Shift = true});
		CHECK(Selected(scene, scene.Source));
		CHECK(Selected(scene, scene.Sink));
		scene.Click(350.0f, 95.0f, Keys{.Control = true});
		CHECK(scene.Selection() == std::vector<Entity>{scene.Source});
		scene.Click(500.0f, 300.0f);
		CHECK(scene.Selection().empty());
	}

	SECTION("a selected node draws an outline and paints over its siblings") {
		Scene scene;
		// The sink overlaps the source, and is drawn after it until the source is picked.
		scene.Box(scene.Sink, 120.0f, 60.0f, 100.0f, 60.0f);
		scene.Click(70.0f, 70.0f);
		scene.Rebuild();
		CHECK(CountWhere(scene, [&](const DrawCommand &command) {
				  return command.Kind == DrawKind::Outline && command.Source == scene.Source &&
						 command.Tint == NodeCanvasNodeStyle{}.Accent;
			  }) == 1);
		const auto &commands = scene.List.Commands().Commands;
		const auto last = [&](Entity source) {
			size_t at = 0;
			for (size_t index = 0; index < commands.size(); index++) {
				at = commands[index].Source == source ? index : at;
			}
			return at;
		};
		CHECK(last(scene.Source) > last(scene.Sink));
		// And a press where they overlap now finds the selected one.
		scene.Drag({130.0f, 100.0f}, {150.0f, 100.0f});
		CHECK(X(scene, scene.Source) == Approx(70.0f));
		CHECK(X(scene, scene.Sink) == Approx(120.0f));
	}

	SECTION("a Shift drag on empty canvas selects a box, and the selection moves together") {
		Scene scene;
		// The box is drawn while it is swept.
		scene.Send(20.0f, 20.0f, false, Keys{.Shift = true});
		scene.Send(20.0f, 20.0f, true, Keys{.Shift = true});
		scene.Send(200.0f, 100.0f, true, Keys{.Shift = true});
		REQUIRE(scene.Route.NodeDrag().Boxing);
		scene.Rebuild();
		CHECK(CountWhere(scene, [&](const DrawCommand &command) {
				  return command.Kind == DrawKind::Outline && command.Source == scene.Canvas &&
						 command.Bounds.Max.X == Approx(200.0f) && command.Bounds.Max.Y == Approx(100.0f);
			  }) == 1);
		scene.Send(200.0f, 100.0f, false, Keys{.Shift = true});
		CHECK(scene.Selection() == std::vector<Entity>{scene.Source});
		scene.Drag({20.0f, 20.0f}, {450.0f, 150.0f}, Keys{.Shift = true});
		CHECK(Selected(scene, scene.Source));
		CHECK(Selected(scene, scene.Sink));
		CHECK(scene.Data.Get<NodeCanvas>(scene.Canvas)->Pan.X == Approx(0.0f));
		scene.Drag({100.0f, 95.0f}, {130.0f, 115.0f});
		CHECK(X(scene, scene.Source) == Approx(80.0f));
		CHECK(Y(scene, scene.Source) == Approx(70.0f));
		CHECK(X(scene, scene.Sink) == Approx(330.0f));
		CHECK(Y(scene, scene.Sink) == Approx(70.0f));
	}
}

TEST_CASE(
	"Delete removes the selection and its wires, and undo and redo replay it", "[gui][nodecanvas][editing]"
) {
	Scene scene;
	scene.Link();
	scene.Drag({100.0f, 95.0f}, {120.0f, 95.0f});
	REQUIRE(X(scene, scene.Source) == Approx(70.0f));
	scene.Command(NodeCanvasAction::Delete);
	CHECK(scene.Nodes() == 1);
	CHECK(scene.Links() == 0);
	CHECK(scene.Selection().empty());

	scene.Command(NodeCanvasAction::Undo);
	CHECK(scene.Nodes() == 2);
	CHECK(scene.Links() == 1);
	const Entity restored = scene.NodeNamed("source");
	REQUIRE(restored != NULL_ENTITY);
	CHECK(X(scene, restored) == Approx(70.0f));
	CHECK(scene.Selection() == std::vector<Entity>{restored});

	scene.Command(NodeCanvasAction::Redo);
	CHECK(scene.Nodes() == 1);
	CHECK(scene.Links() == 0);
	scene.Command(NodeCanvasAction::Undo);
	// The undo before the delete is the drag.
	scene.Command(NodeCanvasAction::Undo);
	CHECK(X(scene, scene.NodeNamed("source")) == Approx(50.0f));
	scene.Command(NodeCanvasAction::Redo);
	CHECK(X(scene, scene.NodeNamed("source")) == Approx(70.0f));
}

TEST_CASE(
	"Duplicate and Copy and Paste copy the selection with fresh ids and inner wires",
	"[gui][nodecanvas][editing]"
) {
	SECTION("Duplicate copies the selection with fresh ids and its inner wires") {
		Scene scene;
		scene.Link();
		scene.Command(NodeCanvasAction::SelectAll);
		CHECK(scene.Command(NodeCanvasAction::Duplicate).empty());
		// No canvas has been pressed in yet, so the command had nowhere to go.
		CHECK(scene.Nodes() == 2);

		scene.Click(500.0f, 300.0f);
		scene.Command(NodeCanvasAction::SelectAll);
		REQUIRE(scene.Selection().size() == 2);
		scene.Command(NodeCanvasAction::Duplicate);
		CHECK(scene.Nodes() == 4);
		CHECK(scene.Links() == 2);
		const Entity copy = scene.NodeNamed("source_2");
		REQUIRE(copy != NULL_ENTITY);
		CHECK(X(scene, copy) == Approx(74.0f));
		CHECK(Selected(scene, copy));
		CHECK(!Selected(scene, scene.Source));

		scene.Command(NodeCanvasAction::Undo);
		CHECK(scene.Nodes() == 2);
		CHECK(scene.Links() == 1);
	}

	SECTION("Copy and Paste place the copies at the pointer") {
		Scene scene;
		scene.Link();
		scene.Click(500.0f, 300.0f);
		scene.Command(NodeCanvasAction::SelectAll);
		scene.Command(NodeCanvasAction::Copy);
		scene.Send(400.0f, 300.0f, false);
		scene.Command(NodeCanvasAction::Paste);
		CHECK(scene.Nodes() == 4);
		CHECK(scene.Links() == 2);
		CHECK(X(scene, scene.NodeNamed("source_2")) == Approx(400.0f));
		CHECK(Y(scene, scene.NodeNamed("source_2")) == Approx(300.0f));
		CHECK(X(scene, scene.NodeNamed("sink_2")) == Approx(650.0f));

		// Cut takes the pasted pair away again, and undo puts them back.
		scene.Command(NodeCanvasAction::Cut);
		CHECK(scene.Nodes() == 2);
		scene.Command(NodeCanvasAction::Undo);
		CHECK(scene.Nodes() == 4);
	}
}

TEST_CASE(
	"Escape puts a drag back and the keyboard leaves with a press elsewhere", "[gui][nodecanvas][editing]"
) {
	Scene scene;
	scene.Send(100.0f, 95.0f, false);
	scene.Send(100.0f, 95.0f, true);
	scene.Send(140.0f, 95.0f, true);
	// Drawn moved, and not written until the drag is let go.
	REQUIRE(scene.Route.NodeDrag().Offset.X == Approx(40.0f));
	REQUIRE(X(scene, scene.Source) == Approx(50.0f));
	scene.Command(NodeCanvasAction::Cancel);
	CHECK(X(scene, scene.Source) == Approx(50.0f));
	CHECK(scene.Route.GraphHeld() == NULL_ENTITY);
	scene.Send(140.0f, 95.0f, false);
	CHECK(X(scene, scene.Source) == Approx(50.0f));

	CHECK(scene.Route.NodeCanvasFocused() == scene.Canvas);
	scene.Click(700.0f, 500.0f);
	CHECK(scene.Route.NodeCanvasFocused() == NULL_ENTITY);
	std::vector<GuiEvent> events;
	CHECK(!scene.Route.UpdateNodeCanvas(scene.Data, NodeCanvasAction::Delete, events));
}

TEST_CASE("wires are cut, detached and dropped into the insert menu", "[gui][nodecanvas][editing]") {
	SECTION("a wire dropped on empty canvas asks for the insert menu") {
		Scene scene;
		scene.Send(145.0f, 75.0f, false);
		scene.Send(145.0f, 75.0f, true);
		scene.Send(220.0f, 200.0f, true);
		const auto released = [&] {
			scene.Send(250.0f, 250.0f, true);
			return scene.Send(250.0f, 250.0f, false);
		}();
		const GuiEvent *request = Scene::Find(released, EventKind::NodeInsertRequested);
		REQUIRE(request != nullptr);
		CHECK(request->Instance == scene.Canvas);
		CHECK(request->Port == scene.Output);
		CHECK(request->Local.X == Approx(250.0f));
		CHECK(request->Local.Y == Approx(250.0f));
		CHECK(scene.Links() == 0);
	}

	SECTION("pulling a wire off an input detaches it, and undo reseats it") {
		Scene scene;
		scene.Link();
		scene.Drag({305.0f, 75.0f}, {450.0f, 250.0f});
		CHECK(scene.Links() == 0);
		scene.Command(NodeCanvasAction::Undo);
		CHECK(scene.Links() == 1);
	}

	SECTION("Control and a press on a wire cuts it") {
		Scene scene;
		scene.Link();
		scene.Click(225.0f, 75.0f, Keys{.Control = true});
		CHECK(scene.Links() == 0);
		scene.Command(NodeCanvasAction::Undo);
		CHECK(scene.Links() == 1);
	}
}

TEST_CASE(
	"the secondary button pans by dragging and asks for the menu by clicking", "[gui][nodecanvas][editing]"
) {
	Scene scene("number", 2.0f);
	scene.Drag({500.0f, 300.0f}, {450.0f, 280.0f}, Keys{.Secondary = true});
	CHECK(scene.Data.Get<NodeCanvas>(scene.Canvas)->Pan.X == Approx(25.0f));
	CHECK(scene.Data.Get<NodeCanvas>(scene.Canvas)->Pan.Y == Approx(10.0f));

	const auto clicked = scene.Click(500.0f, 300.0f, Keys{.Secondary = true});
	const GuiEvent *request = Scene::Find(clicked, EventKind::NodeInsertRequested);
	REQUIRE(request != nullptr);
	CHECK(request->Port == NULL_ENTITY);
	CHECK(request->Local.X == Approx(275.0f));
	CHECK(request->Local.Y == Approx(160.0f));

	// Tab asks too, at the pointer.
	const auto tabbed = scene.Command(NodeCanvasAction::Insert);
	REQUIRE(Scene::Find(tabbed, EventKind::NodeInsertRequested) != nullptr);
	CHECK(Scene::Find(tabbed, EventKind::NodeInsertRequested)->Local.X == Approx(275.0f));
}

TEST_CASE("a pulled wire hints compatible ports and says why a port refuses", "[gui][nodecanvas][editing]") {
	SECTION("a compatible input is hinted") {
		Scene scene;
		scene.Send(145.0f, 75.0f, false);
		scene.Send(145.0f, 75.0f, true);
		scene.Send(220.0f, 75.0f, true);
		CHECK(scene.Route.NodeWire().Compatible == std::vector<Entity>{scene.Input});
		scene.Send(220.0f, 75.0f, false);
	}
	SECTION("a cycle is refused with its reason") {
		Scene scene;
		const Entity back = scene.Port(scene.Sink, NodePortDirection::Output, "number", 90.0f, "out");
		const Entity in = scene.Port(scene.Source, NodePortDirection::Input, "number", 0.0f, "in");
		scene.Link();
		scene.Send(395.0f, 75.0f, false);
		scene.Send(395.0f, 75.0f, true);
		scene.Send(200.0f, 75.0f, true);
		scene.Send(55.0f, 75.0f, true);
		const NodeCanvasWire wire = scene.Route.NodeWire();
		CHECK(wire.OverPort);
		CHECK(!wire.Accepts);
		CHECK(wire.Target == in);
		CHECK(wire.Reason.find("cycle") != std::string::npos);
		scene.Rebuild();
		CHECK(CountWhere(scene, [&](const DrawCommand &command) {
				  return command.Kind == DrawKind::Text && command.Text == wire.Reason;
			  }) == 1);
		scene.Send(55.0f, 75.0f, false);
		CHECK(scene.Links() == 1);
		(void)back;
	}
	SECTION("a mismatched type is not hinted") {
		Scene scene("string");
		scene.Send(145.0f, 75.0f, false);
		scene.Send(145.0f, 75.0f, true);
		scene.Send(220.0f, 75.0f, true);
		CHECK(scene.Route.NodeWire().Compatible.empty());
		scene.Send(220.0f, 75.0f, false);
	}
}

TEST_CASE(
	"nodes resize to their minimum, move with their group and snap to the grid", "[gui][nodecanvas][editing]"
) {
	SECTION("a node's corner resizes it down to its minimum size") {
		Scene scene;
		const auto size = [&] { return scene.Data.Get<Element>(scene.Source)->Size; };
		scene.Drag({148.0f, 108.0f}, {198.0f, 128.0f});
		CHECK(size().X.Offset == Approx(150.0f));
		CHECK(size().Y.Offset == Approx(80.0f));
		CHECK(X(scene, scene.Source) == Approx(50.0f));
		scene.Drag({198.0f, 128.0f}, {60.0f, 60.0f});
		CHECK(size().X.Offset == Approx(80.0f));
		CHECK(size().Y.Offset == Approx(48.0f));
		scene.Command(NodeCanvasAction::Undo);
		CHECK(scene.Data.Get<Element>(scene.Source)->Size.X.Offset == Approx(150.0f));
	}

	SECTION("dragging a group's background moves the group and its nodes") {
		Scene scene;
		const Entity group = scene.Make("NodeCanvasGroup", scene.Canvas);
		scene.Box(group, 20.0f, 200.0f, 300.0f, 150.0f);
		NodeCanvasGroup state;
		state.Id = Name("group");
		scene.Data.Set(group, state);
		const Entity inner = scene.Node("inner", 150.0f, 40.0f, group);
		scene.Drag({30.0f, 210.0f}, {60.0f, 230.0f});
		CHECK(scene.Data.Get<Element>(group)->Position.X.Offset == Approx(50.0f));
		CHECK(scene.Data.Get<Element>(group)->Position.Y.Offset == Approx(220.0f));
		CHECK(X(scene, inner) == Approx(150.0f));
		scene.Rebuild();
		CHECK(scene.Data.Get<Resolved>(inner)->AbsolutePosition.X == Approx(200.0f));
		scene.Command(NodeCanvasAction::Undo);
		CHECK(scene.Data.Get<Element>(group)->Position.X.Offset == Approx(20.0f));
	}

	SECTION("nodes land on the grid when the canvas snaps") {
		Scene scene;
		NodeCanvas view = *scene.Data.Get<NodeCanvas>(scene.Canvas);
		view.SnapToGrid = true;
		view.GridSize = 32.0f;
		scene.Data.Set(scene.Canvas, view);
		scene.Drag({100.0f, 95.0f}, {137.0f, 100.0f});
		CHECK(X(scene, scene.Source) == Approx(96.0f));
		CHECK(Y(scene, scene.Source) == Approx(64.0f));
	}
}

TEST_CASE(
	"a drag held at the canvas edge scrolls the canvas and keeps the node under the pointer",
	"[gui][nodecanvas][editing]"
) {
	Scene scene;
	scene.Send(100.0f, 95.0f, false);
	scene.Send(100.0f, 95.0f, true);
	scene.Send(300.0f, 95.0f, true);
	scene.Send(598.0f, 95.0f, true);
	for (int step = 0; step < 5; step++) {
		scene.Send(598.0f, 95.0f, true);
	}
	const float pan = scene.Data.Get<NodeCanvas>(scene.Canvas)->Pan.X;
	CHECK(pan > 0.0f);
	scene.Send(598.0f, 95.0f, false);
	CHECK(X(scene, scene.Source) == Approx(50.0f + 498.0f + pan));
}

TEST_CASE("Frame fits the selection or every node", "[gui][nodecanvas][editing]") {
	Scene scene;
	NodeCanvas view = *scene.Data.Get<NodeCanvas>(scene.Canvas);
	view.Pan = {900.0f, -300.0f};
	view.Zoom = 0.5f;
	scene.Data.Set(scene.Canvas, view);
	scene.Click(590.0f, 390.0f);
	scene.Command(NodeCanvasAction::Frame);
	const NodeCanvas *framed = scene.Data.Get<NodeCanvas>(scene.Canvas);
	CHECK(framed->Zoom == Approx(1.0f));
	CHECK(framed->Pan.X == Approx(-75.0f));
	CHECK(framed->Pan.Y == Approx(-120.0f));
}

TEST_CASE("a node's state, progress and status text draw over it", "[gui][nodecanvas][editing]") {
	Scene scene;
	NodeCanvasNodeStatus status;
	status.State = NodeState::Failed;
	status.Progress = 0.5f;
	status.Text = "boom";
	scene.Data.Set(scene.Source, status);
	scene.Rebuild();
	CHECK(CountWhere(scene, [&](const DrawCommand &command) {
			  return command.Kind == DrawKind::Outline && command.Source == scene.Source &&
					 command.Tint.R > 0.8f && command.Tint.G < 0.4f;
		  }) == 1);
	CHECK(CountWhere(scene, [&](const DrawCommand &command) {
			  return command.Kind == DrawKind::Rectangle && command.Source == scene.Source &&
					 command.Bounds.Height() == Approx(3.0f) && command.Bounds.Width() == Approx(44.0f);
		  }) == 1);
	CHECK(CountWhere(scene, [&](const DrawCommand &command) {
			  return command.Kind == DrawKind::Text && command.Source == scene.Source &&
					 command.Text == "boom";
		  }) == 1);
	// Idle with no progress or text draws no bar and no line.
	scene.Data.Set(scene.Source, NodeCanvasNodeStatus{});
	scene.Rebuild();
	CHECK(CountWhere(scene, [&](const DrawCommand &command) {
			  return command.Source == scene.Source &&
					 ((command.Kind == DrawKind::Text && command.Text == "boom") ||
					  command.Bounds.Height() == Approx(3.0f));
		  }) == 0);
}

TEST_CASE("a dragged node and its wires draw at the drag until it is let go", "[gui][nodecanvas][editing]") {
	Scene scene;
	scene.Link();
	scene.Send(100.0f, 95.0f, false);
	scene.Send(100.0f, 95.0f, true);
	scene.Send(140.0f, 135.0f, true);
	scene.Rebuild();
	const auto &commands = scene.List.Commands().Commands;
	const auto fill = std::find_if(commands.begin(), commands.end(), [&](const DrawCommand &command) {
		// The body, not the shadow under it.
		return command.Source == scene.Source && command.Kind == DrawKind::Rectangle &&
			   command.Bounds.Width() == Approx(100.0f);
	});
	REQUIRE(fill != commands.end());
	CHECK(fill->Bounds.Min.X == Approx(90.0f));
	CHECK(fill->Bounds.Min.Y == Approx(90.0f));
	float wireStart = 1e9f;
	for (const DrawCommand &command : commands) {
		if (scene.Data.Get<NodeCanvasLink>(command.Source) != nullptr) {
			wireStart = std::min(wireStart, command.Bounds.Center().X);
		}
	}
	CHECK(wireStart > 180.0f);
	CHECK(X(scene, scene.Source) == Approx(50.0f));
	scene.Send(140.0f, 135.0f, false);
	CHECK(X(scene, scene.Source) == Approx(90.0f));
	CHECK(scene.Route.NodeDrag().Canvas == NULL_ENTITY);
}

TEST_CASE(
	"a node off the canvas is not compiled until it is panned into view", "[gui][nodecanvas][editing]"
) {
	SECTION("a node off the canvas is not compiled at all") {
		Scene scene;
		scene.Link();
		scene.Box(scene.Sink, 2000.0f, 50.0f, 100.0f, 60.0f);
		scene.Rebuild();
		CHECK(CountWhere(scene, [&](const DrawCommand &command) {
				  return command.Source == scene.Sink;
			  }) == 0);
		CHECK(CountWhere(scene, [&](const DrawCommand &command) {
				  return command.Source == scene.Source;
			  }) > 0);
	}

	SECTION("a node laid out past the canvas edge draws once it is panned into view") {
		Scene scene;
		scene.Box(scene.Sink, 900.0f, 50.0f, 100.0f, 60.0f);
		NodeCanvas view = *scene.Data.Get<NodeCanvas>(scene.Canvas);
		view.Pan = {600.0f, 0.0f};
		scene.Data.Set(scene.Canvas, view);
		scene.Rebuild();
		const auto &commands = scene.List.Commands().Commands;
		const auto fill = std::find_if(commands.begin(), commands.end(), [&](const DrawCommand &command) {
			return command.Source == scene.Sink && command.Kind == DrawKind::Rectangle &&
				   command.Bounds.Width() == Approx(100.0f);
		});
		REQUIRE(fill != commands.end());
		CHECK(fill->Bounds.Min.X == Approx(300.0f));
		CHECK(fill->Clip.Intersection(fill->Bounds) == fill->Bounds);
		// And a press there finds it.
		scene.Click(350.0f, 95.0f);
		CHECK(scene.Selection() == std::vector<Entity>{scene.Sink});
	}
}

TEST_CASE("text inside a zoomed canvas is shaped at the zoomed size", "[gui][nodecanvas][editing]") {
	const std::filesystem::path previous = engine::core::Paths::Assets();
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base());
	std::ifstream file(engine::core::Paths::Fonts() / "Inter.ttf", std::ios::binary);
	std::vector<std::byte> bytes;
	for (char byte; file.get(byte);) {
		bytes.push_back(static_cast<std::byte>(byte));
	}
	engine::core::Paths::SetAssetsOverride(previous);
	REQUIRE(!bytes.empty());
	FontPackage fonts;
	REQUIRE(fonts.Add(Name("fonts/Inter.ttf"), FontFace::Regular, bytes));

	const auto advance = [&](float zoom) {
		Scene scene("number", zoom);
		scene.Request.Fonts = &fonts;
		const Entity label = scene.Make("TextLabel", scene.Source);
		scene.Box(label, 0.0f, 0.0f, 100.0f, 20.0f);
		Label text = *scene.Data.Get<Label>(label);
		text.Text = "Wide title";
		text.Size = 14;
		scene.Data.Set(label, text);
		scene.Rebuild();
		for (const DrawCommand &command : scene.List.Commands().Commands) {
			if (command.Source == label && command.Kind == DrawKind::Text) {
				// The label's own clip moves with the zoom, or it cuts the text away.
				CHECK(command.Clip.Intersection(command.Bounds) == command.Bounds);
				return std::pair{command.Shaping.Advance, command.TextSize};
			}
		}
		return std::pair{0.0f, 0};
	};
	const auto [plain, plainSize] = advance(1.0f);
	const auto [zoomed, zoomedSize] = advance(2.0f);
	const auto [shrunk, shrunkSize] = advance(0.5f);
	REQUIRE(plain > 0.0f);
	CHECK(zoomedSize == plainSize * 2);
	CHECK(zoomed == Approx(plain * 2.0f));
	CHECK(shrunk == Approx(plain * 0.5f));
	CHECK(shrunkSize > 0);
}

TEST_CASE(
	"an interface scale changes where nodes show, not how far they move", "[gui][nodecanvas][editing]"
) {
	Scene scene;
	scene.Request.Display.Width = 1600.0f;
	scene.Request.Display.Height = 1200.0f;
	scene.Request.Display.InterfaceScale = 2.0f;
	scene.Drag({200.0f, 190.0f}, {260.0f, 190.0f});
	CHECK(X(scene, scene.Source) == Approx(80.0f));
	scene.Click(1100.0f, 700.0f);
	CHECK(scene.Selection().empty());
	scene.Click(700.0f, 190.0f);
	CHECK(scene.Selection() == std::vector<Entity>{scene.Sink});
}

TEST_CASE("a group draws its title", "[gui][nodecanvas][editing]") {
	Scene scene;
	const Entity group = scene.Make("NodeCanvasGroup", scene.Canvas);
	scene.Box(group, 20.0f, 200.0f, 300.0f, 150.0f);
	NodeCanvasGroup state;
	state.Id = Name("group");
	state.Title = "Inputs";
	scene.Data.Set(group, state);
	scene.Rebuild();
	CHECK(CountWhere(scene, [&](const DrawCommand &command) {
			  return command.Kind == DrawKind::Text && command.Source == group && command.Text == "Inputs";
		  }) == 1);
}

namespace {
	// The node copies editors hold for undo and the clipboard, which live under
	// client-local roots named for their editor.
	size_t Backups(Scene &scene) {
		size_t count = 0;
		scene.Data.EachRoot([&](Entity root) {
			if (scene.Data.InstanceNameOf(root).Text().starts_with("NodeCanvasEditor:")) {
				scene.Data.EachChild(root, [&](Entity) { count++; });
			}
		});
		return count;
	}
}

TEST_CASE(
	"undo copies are bounded and released with their canvas or their router", "[gui][nodecanvas][editing]"
) {
	Scene scene;
	scene.Click(100.0f, 95.0f);
	// Each duplicate keeps a copy to redo it with; the oldest edits go past the budget.
	for (int step = 0; step < 300; step++) {
		scene.Command(NodeCanvasAction::Duplicate);
	}
	CHECK(Backups(scene) > 0);
	CHECK(Backups(scene) <= 256);

	// A router that goes away leaves its copies for the next one to release.
	scene.Route = Router{};
	scene.Send(500.0f, 300.0f, false);
	scene.Send(500.0f, 300.0f, true);
	scene.Send(500.0f, 300.0f, false);
	CHECK(Backups(scene) == 0);

	// A canvas that is destroyed takes its history with it.
	scene.Click(100.0f, 95.0f);
	scene.Command(NodeCanvasAction::Delete);
	REQUIRE(Backups(scene) == 1);
	scene.Data.DestroyInstance(scene.Canvas);
	scene.Send(500.0f, 300.0f, false);
	CHECK(Backups(scene) == 0);
}
