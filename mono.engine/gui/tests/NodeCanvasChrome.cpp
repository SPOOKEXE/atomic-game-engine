// The built-in node canvas look and its furniture: a node made by hand lays
// itself out in rows and draws its own title and port labels, wires route
// through waypoints and carry their value and `+`, and widgets edit their
// values through the router like a real frame.

#include "../src/NodeCanvasChrome.hpp"

#include "NodeCanvasScene.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

TEST_SUITE_ID("engine.gui.nodecanvaschrome")
TEST_DEPENDS("engine.gui.nodecanvasgesture")
TEST_TIER("fast")

using Catch::Approx;
using engine::core::Color3;
using engine::core::Name;
using engine::core::UDim2;
using engine::core::Vector2;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::gui::testing::Keys;
using engine::gui::testing::Scene;
using namespace engine::gui;
using namespace engine::gui::detail;

namespace {
	template <class Predicate> size_t CountWhere(Scene &scene, Predicate predicate) {
		const auto &commands = scene.List.Commands().Commands;
		return static_cast<size_t>(std::count_if(commands.begin(), commands.end(), predicate));
	}

	bool HasText(Scene &scene, std::string_view text) {
		return CountWhere(scene, [&](const DrawCommand &command) {
				   return command.Kind == DrawKind::Text && command.Text == text;
			   }) > 0;
	}

	// A node as `Instance.new` makes one: class defaults, `Rows` layout.
	Entity HandMadeNode(Scene &scene, const char *id, float x, float y = 200.0f) {
		const Entity node = scene.Make("NodeCanvasNode", scene.Canvas);
		Element element = *scene.Data.Get<Element>(node);
		element.Position = UDim2{0.0f, x, 0.0f, y};
		scene.Data.Set(node, element);
		NodeCanvasNode state = *scene.Data.Get<NodeCanvasNode>(node);
		state.Id = Name(id);
		state.Title = "Hand Made";
		scene.Data.Set(node, state);
		return node;
	}

	Entity HandMadePort(Scene &scene, Entity node, NodePortDirection direction, const char *id) {
		const Entity port = scene.Make("NodeCanvasPort", node);
		NodeCanvasPort state = *scene.Data.Get<NodeCanvasPort>(port);
		state.Id = Name(id);
		state.ValueType = Name("number");
		state.Direction = direction;
		scene.Data.Set(port, state);
		return port;
	}

	Entity Widget(Scene &scene, Entity node, NodeWidgetKind kind, const char *key) {
		const Entity widget = scene.Make("NodeCanvasWidget", node);
		NodeCanvasWidget state = *scene.Data.Get<NodeCanvasWidget>(widget);
		state.Kind = kind;
		state.Key = Name(key);
		state.Caption = key;
		scene.Data.Set(widget, state);
		return widget;
	}

	const Resolved &Where(Scene &scene, Entity entity) {
		return *scene.Data.Get<Resolved>(entity);
	}

	Vector2 Centre(Scene &scene, Entity entity) {
		const Resolved &resolved = Where(scene, entity);
		return resolved.AbsolutePosition + resolved.AbsoluteSize * 0.5f;
	}
}

TEST_CASE("a node made by hand lays itself out in rows and draws its own text", "[gui][nodecanvas][chrome]") {
	Scene scene;
	const Entity node = HandMadeNode(scene, "made", 50.0f);
	const Entity first = HandMadePort(scene, node, NodePortDirection::Input, "a");
	const Entity second = HandMadePort(scene, node, NodePortDirection::Input, "b");
	const Entity out = HandMadePort(scene, node, NodePortDirection::Output, "sum");
	scene.Rebuild();

	const Resolved &body = Where(scene, node);
	// Inputs on the left edge, one row apart; the output on the right edge.
	CHECK(Centre(scene, first).X == Approx(body.AbsolutePosition.X));
	CHECK(Centre(scene, second).X == Approx(body.AbsolutePosition.X));
	CHECK(Centre(scene, second).Y > Centre(scene, first).Y);
	CHECK(Centre(scene, out).X == Approx(body.AbsolutePosition.X + body.AbsoluteSize.X));
	CHECK(Centre(scene, out).Y == Approx(Centre(scene, first).Y));

	CHECK(HasText(scene, "Hand Made"));
	CHECK(HasText(scene, "a"));
	CHECK(HasText(scene, "sum"));

	// A widget gets a row of its own and the node grows to hold it.
	const float before = body.AbsoluteSize.Y;
	const Entity slider = Widget(scene, node, NodeWidgetKind::Slider, "amount");
	scene.Rebuild();
	CHECK(
		Where(scene, node).AbsoluteSize.Y ==
		Approx(before + NodeCanvasWidgetHeight(NodeWidgetKind::Slider) + 8.0f)
	);
	CHECK(Where(scene, slider).AbsolutePosition.Y > Centre(scene, second).Y);

	// Collapsed: the header only, every port on its row.
	NodeCanvasNodeStyle style = *scene.Data.Get<NodeCanvasNodeStyle>(node);
	style.Collapsed = true;
	scene.Data.Set(node, style);
	scene.Rebuild();
	CHECK(Where(scene, node).AbsoluteSize.Y < before);
	CHECK(Centre(scene, first).Y == Approx(Centre(scene, out).Y));
	CHECK(CountWhere(scene, [&](const DrawCommand &command) { return command.Source == slider; }) == 0);
}

TEST_CASE("a node's header shows its icon, badge, subtitle and footer", "[gui][nodecanvas][chrome]") {
	Scene scene;
	NodeCanvasNodeStyle style;
	style.Icon = "robot";
	style.Badge = "cached";
	style.Subtitle = "read_file rules.md";
	style.Footer = "500 tok";
	scene.Data.Set(scene.Source, style);
	NodeCanvasNode state = *scene.Data.Get<NodeCanvasNode>(scene.Source);
	state.InputLayout = InputPortLayout::Rows;
	scene.Data.Set(scene.Source, state);
	scene.Rebuild();
	CHECK(HasText(scene, "cached"));
	CHECK(HasText(scene, "read_file rules.md"));
	CHECK(HasText(scene, "500 tok"));
	// The icon is strokes in the accent.
	CHECK(CountWhere(scene, [&](const DrawCommand &command) {
			  return command.Source == scene.Source && command.Tint == style.Accent &&
					 command.Rotation != 0.0f;
		  }) > 3);

	// An unknown icon name is an image.
	style.Icon = "rbxassetid://7";
	scene.Data.Set(scene.Source, style);
	scene.Rebuild();
	CHECK(CountWhere(scene, [&](const DrawCommand &command) {
			  return command.Kind == DrawKind::Image && command.Image == Name("rbxassetid://7");
		  }) == 1);
}

TEST_CASE("a wire routes through its waypoints and shows its value", "[gui][nodecanvas][chrome]") {
	Scene scene;
	scene.Link();
	Entity link;
	scene.Data.EachChild(scene.Canvas, [&](Entity child) {
		if (scene.Data.Get<NodeCanvasLink>(child) != nullptr) link = child;
	});
	REQUIRE(link != NULL_ENTITY);
	const Entity waypoint = scene.Make("NodeCanvasWaypoint", link);
	NodeCanvasWaypoint point;
	point.Position = {220.0f, 300.0f};
	point.ShowValue = true;
	scene.Data.Set(waypoint, point);
	NodeCanvasLinkStyle look = *scene.Data.Get<NodeCanvasLinkStyle>(link);
	look.ValueText = "42";
	scene.Data.Set(link, look);
	scene.Rebuild();

	// Some piece of the wire passes the waypoint, well below both ports.
	float lowest = 0.0f;
	CountWhere(scene, [&](const DrawCommand &command) {
		if (command.Source == link && command.Kind == DrawKind::Rectangle && command.Bounds.Height() < 4.0f) {
			lowest = std::max(lowest, command.Bounds.Center().Y);
		}
		return false;
	});
	CHECK(lowest == Approx(300.0f).margin(3.0f));
	CHECK(HasText(scene, "42"));
	CHECK(CountWhere(scene, [&](const DrawCommand &command) { return command.Source == waypoint; }) > 0);
	// The `+` sits on the wire.
	CHECK(CountWhere(scene, [&](const DrawCommand &command) {
			  return command.Source == link && command.Key == "NodeCanvasInsert";
		  }) > 0);

	// A secondary press on the waypoint takes it off.
	scene.Send(220.0f, 300.0f, false, Keys{.Secondary = true});
	scene.Send(220.0f, 300.0f, true, Keys{.Secondary = true});
	CHECK_FALSE(scene.Data.Alive(waypoint));
}

TEST_CASE("Alt puts a draggable waypoint on a wire, and its edits undo", "[gui][nodecanvas][chrome]") {
	SECTION("Alt and a press on a wire puts a waypoint there, and it drags") {
		Scene scene;
		scene.Link();
		Entity link;
		scene.Data.EachChild(scene.Canvas, [&](Entity child) {
			if (scene.Data.Get<NodeCanvasLink>(child) != nullptr) link = child;
		});
		NodeCanvasLinkStyle look = *scene.Data.Get<NodeCanvasLinkStyle>(link);
		look.ShowInsertButton = false;
		scene.Data.Set(link, look);
		scene.Click(180.0f, 75.0f, Keys{.Alt = true});
		Entity waypoint;
		scene.Data.EachChild(link, [&](Entity child) {
			if (scene.Data.Get<NodeCanvasWaypoint>(child) != nullptr) waypoint = child;
		});
		REQUIRE(waypoint != NULL_ENTITY);
		CHECK(scene.Data.Get<NodeCanvasWaypoint>(waypoint)->Position.X == Approx(180.0f).margin(1.0f));
		CHECK(scene.Links() == 1);

		scene.Drag({180.0f, 75.0f}, {200.0f, 250.0f});
		CHECK(scene.Data.Get<NodeCanvasWaypoint>(waypoint)->Position.Y == Approx(250.0f));
		// The nodes did not move.
		CHECK(scene.Data.Get<Element>(scene.Source)->Position.X.Offset == Approx(50.0f));
	}

	SECTION("waypoint edits undo, and undo brings a wire back with its look") {
		Scene scene;
		scene.Link();
		const auto linkOf = [&]() {
			Entity found;
			scene.Data.EachChild(scene.Canvas, [&](Entity child) {
				if (scene.Data.Get<NodeCanvasLink>(child) != nullptr) found = child;
			});
			return found;
		};
		const auto waypoints = [&]() {
			std::vector<Vector2> points;
			scene.Data.EachChild(linkOf(), [&](Entity child) {
				if (const NodeCanvasWaypoint *point = scene.Data.Get<NodeCanvasWaypoint>(child)) {
					points.push_back(point->Position);
				}
			});
			return points;
		};
		NodeCanvasLinkStyle look = *scene.Data.Get<NodeCanvasLinkStyle>(linkOf());
		look.ShowInsertButton = false;
		look.Dashed = true;
		scene.Data.Set(linkOf(), look);

		scene.Click(180.0f, 75.0f, Keys{.Alt = true});
		REQUIRE(waypoints().size() == 1);
		scene.Drag({180.0f, 75.0f}, {200.0f, 250.0f});
		REQUIRE(waypoints().front().Y == Approx(250.0f));
		scene.Command(NodeCanvasAction::Undo);
		CHECK(waypoints().front().Y == Approx(75.0f).margin(1.0f));
		scene.Command(NodeCanvasAction::Undo);
		CHECK(waypoints().empty());
		scene.Command(NodeCanvasAction::Redo);
		CHECK(waypoints().size() == 1);
		CHECK(scene.Data.Get<NodeCanvasLinkStyle>(linkOf())->Dashed);

		// Deleting the sink takes its wire; undo brings back the dashed wire and its waypoint.
		scene.Click(350.0f, 100.0f);
		scene.Command(NodeCanvasAction::Delete);
		CHECK(scene.Links() == 0);
		scene.Command(NodeCanvasAction::Undo);
		REQUIRE(scene.Links() == 1);
		CHECK(scene.Data.Get<NodeCanvasLinkStyle>(linkOf())->Dashed);
		CHECK(waypoints().size() == 1);
	}
}

TEST_CASE("a wire's + asks for the insert menu with the wire", "[gui][nodecanvas][chrome]") {
	Scene scene;
	scene.Link();
	Entity link;
	scene.Data.EachChild(scene.Canvas, [&](Entity child) {
		if (scene.Data.Get<NodeCanvasLink>(child) != nullptr) link = child;
	});
	// Ports at (145, 75) and (305, 75): the button sits halfway.
	const auto events = scene.Click(225.0f, 75.0f);
	const GuiEvent *asked = Scene::Find(events, EventKind::NodeInsertRequested);
	REQUIRE(asked != nullptr);
	CHECK(asked->Link == link);
	CHECK(asked->Instance == scene.Canvas);
	CHECK(scene.Links() == 1);
}

TEST_CASE("node widgets drag, flip, pick, scrub and commit typed text", "[gui][nodecanvas][chrome]") {
	SECTION("a slider drags, a toggle flips and a dropdown picks") {
		Scene scene;
		// High on the canvas, so the dropdown's options open inside it.
		const Entity node = HandMadeNode(scene, "made", 50.0f, 20.0f);
		const Entity slider = Widget(scene, node, NodeWidgetKind::Slider, "amount");
		const Entity toggle = Widget(scene, node, NodeWidgetKind::Toggle, "on");
		const Entity choice = Widget(scene, node, NodeWidgetKind::Dropdown, "mode");
		NodeCanvasWidget options = *scene.Data.Get<NodeCanvasWidget>(choice);
		options.Options = "soft\nhard\nsharp";
		scene.Data.Set(choice, options);
		scene.Rebuild();

		const engine::core::Rect sliderBounds{
			Where(scene, slider).AbsolutePosition,
			Where(scene, slider).AbsolutePosition + Where(scene, slider).AbsoluteSize
		};
		const engine::core::Rect track = NodeCanvasSliderTrack(sliderBounds);
		scene.Drag(
			Vector2{track.Min.X + 2.0f, track.Center().Y}, Vector2{track.Max.X + 40.0f, track.Center().Y}
		);
		CHECK(scene.Data.Get<NodeCanvasWidget>(slider)->Value == Approx(1.0));
		CHECK(scene.Data.Get<Element>(node)->Position.X.Offset == Approx(50.0f));
		scene.Rebuild();
		CHECK(scene.Data.Get<Label>(slider)->Text == "1.00");

		scene.Click(Centre(scene, toggle).X + 80.0f, Centre(scene, toggle).Y);
		CHECK(scene.Data.Get<NodeCanvasWidget>(toggle)->Checked);
		// A toggle never takes the keyboard.
		CHECK(FocusedTextBox(scene.Data) == NULL_ENTITY);

		scene.Click(Centre(scene, choice).X + 60.0f, Centre(scene, choice).Y);
		REQUIRE(scene.Route.NodeMenu().Widget == choice);
		scene.Rebuild();
		CHECK(HasText(scene, "sharp"));
		const Vector2 third = NodeCanvasMenuRow(scene.Data, choice, 2).Center();
		scene.Click(third.X, third.Y);
		CHECK(scene.Data.Get<NodeCanvasWidget>(choice)->Text == "sharp");
		CHECK(scene.Route.NodeMenu().Canvas == NULL_ENTITY);
	}

	SECTION("typed widget text commits into the value it edits") {
		NodeCanvasWidget number;
		number.Kind = NodeWidgetKind::Number;
		number.Minimum = 0.0;
		number.Maximum = 10.0;
		number.Step = 0.5;
		CHECK(CommitNodeCanvasWidgetText(number, " 3.3 "));
		CHECK(number.Value == Approx(3.5));
		CHECK(CommitNodeCanvasWidgetText(number, "40"));
		CHECK(number.Value == Approx(10.0));
		CHECK_FALSE(CommitNodeCanvasWidgetText(number, "abc"));
		CHECK(number.Value == Approx(10.0));

		NodeCanvasWidget colour;
		colour.Kind = NodeWidgetKind::Color;
		CHECK(CommitNodeCanvasWidgetText(colour, "#FF8000"));
		CHECK(colour.Color.G == Approx(128.0f / 255.0f));
		CHECK(FormatNodeCanvasWidget(colour) == "#FF8000");
		CHECK(CommitNodeCanvasWidgetText(colour, "0, 255, 0"));
		CHECK(colour.Color.G == Approx(1.0f));

		NodeCanvasWidget choice;
		choice.Kind = NodeWidgetKind::Dropdown;
		choice.Options = "a\nb";
		CHECK(FormatNodeCanvasWidget(choice) == "a");
		CHECK_FALSE(CommitNodeCanvasWidgetText(choice, "c"));
		CHECK(CommitNodeCanvasWidgetText(choice, "b"));
	}

	SECTION("a number scrubs with a drag and still types") {
		Scene scene;
		const Entity node = HandMadeNode(scene, "made", 50.0f, 20.0f);
		const Entity number = Widget(scene, node, NodeWidgetKind::Number, "count");
		scene.Rebuild();
		const Vector2 at = Centre(scene, number) + Vector2{40.0f, 0.0f};
		// Range 0 to 1: a two-hundredth a pixel.
		scene.Drag(at, at + Vector2{40.0f, 0.0f});
		CHECK(scene.Data.Get<NodeCanvasWidget>(number)->Value == Approx(0.2));
		CHECK(scene.Data.Get<Element>(node)->Position.X.Offset == Approx(50.0f));
		// The field kept the keyboard; letting go of it keeps the scrubbed value.
		scene.Click(500.0f, 380.0f);
		scene.Rebuild();
		CHECK(scene.Data.Get<NodeCanvasWidget>(number)->Value == Approx(0.2));
		CHECK(scene.Data.Get<Label>(number)->Text == "0.20");
	}

	SECTION("a dropdown near the canvas bottom opens upward") {
		Scene scene;
		const Entity node = HandMadeNode(scene, "low", 50.0f, 300.0f);
		const Entity choice = Widget(scene, node, NodeWidgetKind::Dropdown, "mode");
		NodeCanvasWidget options = *scene.Data.Get<NodeCanvasWidget>(choice);
		options.Options = "a\nb\nc";
		scene.Data.Set(choice, options);
		scene.Rebuild();
		const float top = Where(scene, choice).AbsolutePosition.Y;
		CHECK(NodeCanvasMenuRow(scene.Data, choice, 2).Max.Y <= top);
		scene.Click(Centre(scene, choice).X + 60.0f, Centre(scene, choice).Y);
		REQUIRE(scene.Route.NodeMenu().Widget == choice);
		const Vector2 last = NodeCanvasMenuRow(scene.Data, choice, 2).Center();
		scene.Click(last.X, last.Y);
		CHECK(scene.Data.Get<NodeCanvasWidget>(choice)->Text == "c");
	}
}

TEST_CASE("every built-in icon draws and an unknown name does not", "[gui][nodecanvas][chrome]") {
	for (const std::string_view name : NodeCanvasIconNames()) {
		INFO(name);
		DrawList out;
		CHECK(EmitNodeCanvasIcon(
			out, DrawCommand{}, name, engine::core::Rect{{0.0f, 0.0f}, {16.0f, 16.0f}}, 1.5f
		));
		CHECK_FALSE(out.Commands.empty());
	}
	DrawList none;
	CHECK_FALSE(EmitNodeCanvasIcon(none, DrawCommand{}, "no such icon", engine::core::Rect{}, 1.5f));
}

TEST_CASE(
	"an image row shows its picture and badge, and a swatch opens a palette", "[gui][nodecanvas][chrome]"
) {
	Scene scene;
	const Entity node = HandMadeNode(scene, "pics", 50.0f, 20.0f);
	const Entity image = Widget(scene, node, NodeWidgetKind::Image, "preview");
	NodeCanvasWidget picture = *scene.Data.Get<NodeCanvasWidget>(image);
	picture.Text = "engine.Checker";
	picture.Caption = "64²";
	picture.Value = 70.0;
	scene.Data.Set(image, picture);
	const Entity colour = Widget(scene, node, NodeWidgetKind::Color, "tint");
	scene.Rebuild();
	CHECK(Where(scene, image).AbsoluteSize.Y == Approx(70.0f));
	CHECK(CountWhere(scene, [&](const DrawCommand &command) {
			  return command.Kind == DrawKind::Image && command.Image == Name("engine.Checker");
		  }) == 1);
	CHECK(HasText(scene, "64²"));

	// The swatch opens the palette and a press on a cell takes its colour.
	const engine::core::Rect bounds{
		Where(scene, colour).AbsolutePosition,
		Where(scene, colour).AbsolutePosition + Where(scene, colour).AbsoluteSize
	};
	const Vector2 swatch = NodeCanvasSwatchRect(bounds).Center();
	scene.Click(swatch.X, swatch.Y);
	REQUIRE(scene.Route.NodeMenu().Widget == colour);
	CHECK(FocusedTextBox(scene.Data) == NULL_ENTITY);
	const Vector2 cell = NodeCanvasMenuRow(scene.Data, colour, 2).Center();
	scene.Click(cell.X, cell.Y);
	CHECK(scene.Data.Get<NodeCanvasWidget>(colour)->Color == NodeCanvasSwatch(2));
	// The hex beside it is still typed.
	const engine::core::Rect value =
		NodeCanvasWidgetValueRect(*scene.Data.Get<NodeCanvasWidget>(colour), bounds);
	scene.Click(value.Center().X, value.Center().Y);
	CHECK(FocusedTextBox(scene.Data) == colour);
}
