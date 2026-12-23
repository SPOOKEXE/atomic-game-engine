#include "Fixture.hpp"

#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <string>

TEST_SUITE_ID("engine.angview.view")
TEST_DEPENDS("engine.angview.layout")
TEST_DEPENDS("engine.ang.compile")
TEST_TIER("fast")

using namespace engine::angview;
using engine::ang::Graph;
using engine::ang::Link;
using engine::core::Vector2;
namespace edit = engine::ang::edit;
using tests::Scene;

TEST_CASE("dragging a node previews, then moves it with one undoable edit", "[angview][view]") {
	Scene scene;
	View &view = *scene.Canvas;
	view.PointerDown(PointerButton::Left, {50.0f, 10.0f});
	CHECK(view.Dragging() == DragKind::Nodes);
	CHECK(view.Selection() == std::vector<std::string>{"one"});
	view.PointerMove({90.0f, 30.0f});
	// The document waits for release; the layout shows the preview.
	CHECK(scene.Document.FindNode("one")->Position.X == 0.0f);
	CHECK(view.Geometry().Find("one")->Bounds.Min.X == 40.0f);
	view.PointerUp(PointerButton::Left, {90.0f, 30.0f});
	CHECK(scene.Document.FindNode("one")->Position.X == 40.0f);
	CHECK(scene.Document.FindNode("one")->Position.Y == 20.0f);
	const auto records = view.TakeEdits();
	REQUIRE(records.size() == 1);
	REQUIRE(scene.Document.Apply(std::span<const engine::ang::Edit>(records[0].Inverse)).Ok);
	CHECK(scene.Document.FindNode("one")->Position.X == 0.0f);
}

TEST_CASE("a selection moves together and zoom scales the drag", "[angview][view]") {
	Scene scene;
	View &view = *scene.Canvas;
	view.Select({"one", "add"});
	view.SetPanZoom({0.0f, 0.0f}, 2.0f);
	tests::Drag(view, {100.0f, 20.0f}, {140.0f, 20.0f});
	CHECK(scene.Document.FindNode("one")->Position.X == 20.0f);
	CHECK(scene.Document.FindNode("add")->Position.X == 320.0f);
	CHECK(scene.Document.FindNode("text")->Position.X == 0.0f);
}

TEST_CASE("box select replaces or adds, and a click on nothing clears", "[angview][view]") {
	Scene scene;
	View &view = *scene.Canvas;
	tests::Drag(view, {-20.0f, -20.0f}, {200.0f, 400.0f});
	CHECK(view.Selection() == std::vector<std::string>{"one", "text"});
	tests::Drag(view, {280.0f, -20.0f}, {500.0f, 50.0f}, PointerButton::Left, {.Shift = true});
	CHECK(view.Selection().size() == 3);
	view.PointerDown(PointerButton::Left, {900.0f, 700.0f});
	CHECK(view.BoxSelection() == std::nullopt);
	view.PointerUp(PointerButton::Left, {900.0f, 700.0f});
	CHECK(view.Selection().empty());
	// Shift-click toggles one node.
	view.PointerDown(PointerButton::Left, {50.0f, 10.0f}, {.Shift = true});
	view.PointerUp(PointerButton::Left, {50.0f, 10.0f}, {.Shift = true});
	view.PointerDown(PointerButton::Left, {350.0f, 10.0f}, {.Shift = true});
	view.PointerUp(PointerButton::Left, {350.0f, 10.0f}, {.Shift = true});
	CHECK(view.Selection() == std::vector<std::string>{"one", "add"});
	view.PointerDown(PointerButton::Left, {50.0f, 10.0f}, {.Shift = true});
	view.PointerUp(PointerButton::Left, {50.0f, 10.0f}, {.Shift = true});
	CHECK(view.Selection() == std::vector<std::string>{"add"});
}

TEST_CASE("Delete removes the selection, Ctrl+A selects all, Ctrl-click cuts a wire", "[angview][view]") {
	Scene scene;
	REQUIRE(scene.Document.Apply(edit::AddLink{{"one", "value", "add", "a"}}).Ok);
	View &view = *scene.Canvas;
	view.GraphChanged();
	// The wire runs from (160, 40) to (300, 40); its middle is near (230, 40).
	view.PointerMove({230.0f, 40.0f});
	CHECK(view.Hovered().Kind == HitKind::Link);
	view.PointerDown(PointerButton::Left, {230.0f, 40.0f}, {.Control = true});
	view.PointerUp(PointerButton::Left, {230.0f, 40.0f});
	CHECK(scene.Document.Links().empty());
	CHECK(view.KeyDown(Key::A, {.Control = true}));
	CHECK(view.Selection().size() == 3);
	CHECK(!view.KeyDown(Key::A));
	CHECK(view.KeyDown(Key::Delete));
	CHECK(scene.Document.Nodes().empty());
	CHECK(view.Selection().empty());
	scene.Undo();
	CHECK(scene.Document.Nodes().size() == 3);
}

TEST_CASE("a group frames its members and dragging its header moves them all", "[angview][view]") {
	{
		Scene scene;
		View &view = *scene.Canvas;
		CHECK(view.GroupSelection("empty").empty());
		CHECK(view.TakeEdits().empty());
		view.Select({"one", "add"});
		const std::string id = view.GroupSelection("inputs");
		REQUIRE(id == "group1");
		CHECK(scene.Document.FindNode("one")->Group == id);
		CHECK(scene.Document.FindNode("add")->Group == id);
		CHECK(scene.Document.FindNode("text")->Group.empty());
		CHECK(view.TakeEdits().size() == 1);
		const Rect frame = view.GroupFrame(*scene.Document.FindGroup(id));
		CHECK(frame.Min.X == -12.0f);
		CHECK(frame.Min.Y == -36.0f);
		CHECK(frame.Max.X == 472.0f);
		CHECK(tests::HasText(view.Paint(), "inputs"));
		// The header sits above the members; dragging it moves both.
		tests::Drag(view, {0.0f, -30.0f}, {50.0f, -30.0f});
		CHECK(scene.Document.FindNode("one")->Position.X == 50.0f);
		CHECK(scene.Document.FindNode("add")->Position.X == 350.0f);
		CHECK(view.GroupFrame(*scene.Document.FindGroup(id)).Min.X == 38.0f);
		scene.Undo();
		CHECK(scene.Document.FindNode("one")->Position.X == 0.0f);
	}
	{
		Scene scene;
		REQUIRE(
			scene.Document
				.Apply(
					edit::AddGroup{
						{.Id = "g", .Label = "Inputs", .Position = {-20.0f, -60.0f}, .Size = {220.0f, 160.0f}}
					}
				)
				.Ok
		);
		REQUIRE(scene.Document.Apply(edit::SetNodeGroup{"one", "g"}).Ok);
		View &view = *scene.Canvas;
		view.GraphChanged();
		CHECK(view.HitTest({0.0f, -50.0f}).Kind == HitKind::Group);
		tests::Drag(view, {0.0f, -50.0f}, {100.0f, -50.0f});
		CHECK(scene.Document.FindGroup("g")->Position.X == 80.0f);
		CHECK(scene.Document.FindNode("one")->Position.X == 100.0f);
		CHECK(scene.Document.FindNode("add")->Position.X == 300.0f);
		CHECK(view.TakeEdits().size() == 1);
	}
}

TEST_CASE("paint rebuilds only after a visible change", "[angview][view]") {
	Scene scene;
	View &view = *scene.Canvas;
	int painted = 0;
	view.CustomPaint = [&](DrawList &list, const View &) {
		++painted;
		list.push_back({.Kind = DrawKind::Text, .Text = "custom"});
	};
	const DrawList &first = view.Paint();
	CHECK(painted == 1);
	CHECK(tests::HasText(first, "custom"));
	CHECK(tests::HasText(first, "Add"));
	CHECK(first.front().Fill == Rgba{0.0f, 0.0f, 0.0f, 1.0f});
	CHECK(!view.NeedsRedraw());
	view.Paint();
	CHECK(painted == 1);
	// Hover over empty space changes nothing visible.
	view.PointerMove({900.0f, 700.0f});
	CHECK(!view.NeedsRedraw());
	view.PointerMove({50.0f, 10.0f});
	CHECK(view.NeedsRedraw());
	view.Paint();
	REQUIRE(scene.Document.Apply(edit::MoveNode{"one", {5.0f, 5.0f}}).Ok);
	CHECK(view.NeedsRedraw());
	view.SetTheme(Theme::Blueprint());
	const DrawList &blue = view.Paint();
	CHECK(blue.front().Fill == Theme::Blueprint().Background);
	CHECK(painted == 3);
}

TEST_CASE("each wire style draws its own shapes", "[angview][view]") {
	Scene scene;
	REQUIRE(scene.Document.Apply(edit::AddLink{{"one", "value", "add", "a"}}).Ok);
	View &view = *scene.Canvas;
	const auto count = [&](DrawKind kind) {
		size_t total = 0;
		for (const DrawCommand &command : view.Paint()) {
			total += command.Kind == kind ? 1 : 0;
		}
		return total;
	};
	Theme theme = Theme::Minimal();
	theme.Wires = WireStyle::Bezier;
	view.SetTheme(theme);
	CHECK(count(DrawKind::Bezier) == 1);
	CHECK(count(DrawKind::Line) == 0);
	theme.Wires = WireStyle::Straight;
	view.SetTheme(theme);
	CHECK(count(DrawKind::Line) == 1);
	theme.Wires = WireStyle::Orthogonal;
	view.SetTheme(theme);
	CHECK(count(DrawKind::Line) == 3);
}

TEST_CASE("run reports colour nodes, sum subgraph members and show bytes beside time", "[angview][view]") {
	{
		Scene scene;
		View &view = *scene.Canvas;
		engine::ang::Plan plan;
		plan.Nodes.resize(3);
		plan.Nodes[0].Id = "one";
		plan.Nodes[1].Id = "add/inner";
		plan.Nodes[2].Id = "add/other";
		engine::ang::RunReport report;
		report.Nodes = {
			{.Status = engine::ang::NodeStatus::Ran, .Milliseconds = 1.5},
			{.Status = engine::ang::NodeStatus::Ran, .Milliseconds = 2.0, .Bytes = 10},
			{.Status = engine::ang::NodeStatus::Failed, .Note = "broke", .Milliseconds = 0.5, .Bytes = 5},
		};
		view.SetRunReport(plan, report);
		const NodeStatusView *add = view.StatusOf("add");
		REQUIRE(add != nullptr);
		CHECK(add->Status == engine::ang::NodeStatus::Failed);
		CHECK(add->Milliseconds == 2.5);
		CHECK(add->Bytes == 15);
		CHECK(add->Note == "broke");
		const DrawList &list = view.Paint();
		CHECK(tests::HasText(list, "1.50 ms"));
		// A failure says why.
		CHECK(tests::HasText(list, "broke"));
		engine::ang::RunTimeline timeline;
		timeline.Push(
			{.RunNumber = 1,
			 .Milliseconds = 3.0,
			 .Samples = {{.Node = 0, .BeginNanoseconds = 0, .EndNanoseconds = 1500000}}}
		);
		view.SetTimeline(timeline);
		CHECK(tests::HasText(view.Paint(), "3.00 ms"));
		view.SetStatus("one", {.Status = engine::ang::NodeStatus::Failed, .Note = "not a node"});
		CHECK(tests::HasText(view.Paint(), "not a node"));
		view.ClearRunFeedback();
		CHECK(view.StatusOf("add") == nullptr);
		CHECK(!tests::HasText(view.Paint(), "ms"));
	}
	{
		Scene scene;
		View &view = *scene.Canvas;
		engine::ang::Plan plan;
		plan.Nodes.resize(1);
		plan.Nodes[0].Id = "one";
		engine::ang::RunReport report;
		report.Nodes = {
			{.Status = engine::ang::NodeStatus::Ran, .Milliseconds = 1.5, .Bytes = 2 * 1024 * 1024}
		};
		view.SetRunReport(plan, report);
		CHECK(tests::HasText(view.Paint(), "1.50 ms  2.0 MiB"));
		// Unmeasured but sized: the bytes show alone, never as a zero time.
		report.Nodes = {{.Status = engine::ang::NodeStatus::Idle, .Bytes = 4096}};
		view.SetRunReport(plan, report);
		const DrawList &list = view.Paint();
		CHECK(tests::HasText(list, "4.0 KiB"));
		CHECK(!tests::HasText(list, "ms"));
	}
}

TEST_CASE("a host can supply geometry and make empty drags pan", "[angview][view]") {
	Scene scene;
	View &view = *scene.Canvas;
	view.EmptyDragPans = true;
	// Host shapes: "one" is a 40x40 square at the origin with its output on the right edge.
	Layout shapes;
	shapes.Add(
		{.Id = "one",
		 .Bounds = {{0.0f, 0.0f}, {40.0f, 40.0f}},
		 .Outputs = {{"value", "number", engine::ang::Direction::Output, {40.0f, 20.0f}}}}
	);
	shapes.Add(
		{.Id = "add",
		 .Bounds = {{100.0f, 0.0f}, {140.0f, 40.0f}},
		 .Inputs = {{"a", "number", engine::ang::Direction::Input, {100.0f, 20.0f}}}}
	);
	view.SetGeometry(std::move(shapes));
	tests::Drag(view, {40.0f, 20.0f}, {100.0f, 20.0f});
	REQUIRE(scene.Document.Links().size() == 1);
	tests::Drag(view, {20.0f, 10.0f}, {30.0f, 10.0f});
	CHECK(scene.Document.FindNode("one")->Position.X == 10.0f);
	tests::Drag(view, {500.0f, 500.0f}, {520.0f, 500.0f});
	CHECK(view.Pan().X == 20.0f);
	CHECK(view.Selection() == std::vector<std::string>{"one"});
}

TEST_CASE("Ctrl+D duplicates the selection and the links inside it", "[angview][view]") {
	Scene scene;
	REQUIRE(scene.Document.Apply(edit::AddLink{{"one", "value", "add", "a"}}).Ok);
	View &view = *scene.Canvas;
	view.GraphChanged();
	CHECK(!view.KeyDown(Key::D, {.Control = true}));
	view.Select({"one", "add"});
	CHECK(!view.KeyDown(Key::D));
	REQUIRE(view.KeyDown(Key::D, {.Control = true}));
	CHECK(scene.Document.Nodes().size() == 5);
	CHECK(scene.Document.Links().size() == 2);
	CHECK(view.Selection().size() == 2);
	const auto *copy = scene.Document.FindNode(view.Selection().front());
	REQUIRE(copy != nullptr);
	CHECK(copy->Position.Y == 24.0f);
	CHECK(view.TakeEdits().size() == 1);
}

TEST_CASE("host titles, pictures and header tints decorate the theme layout", "[angview][view]") {
	{
		Scene scene;
		View &view = *scene.Canvas;
		const float plain = view.Geometry().Find("one")->Bounds.Max.Y;
		float aspect = 2.0f;
		view.NodeTitle = [](const engine::ang::NodeInstance &node) {
			return node.Id == "one" ? std::string("first pass") : std::string();
		};
		view.NodeImages = [&](const engine::ang::NodeInstance &node) {
			return node.Id == "one" ? NodeImage{.Handle = 7, .Aspect = aspect} : NodeImage{};
		};
		view.VisualsChanged();
		const NodeLayout *one = view.Geometry().Find("one");
		CHECK(one->Title == "first pass");
		CHECK(view.Geometry().Find("add")->Title == "Add");
		// Inner width 148 at aspect 2 is 74 tall, plus one padding below it.
		CHECK(one->Image == 7);
		CHECK(one->ImageBounds.Max.Y - one->ImageBounds.Min.Y == 74.0f);
		CHECK(one->Bounds.Max.Y == plain + 80.0f);
		const DrawList &list = view.Paint();
		CHECK(tests::HasText(list, "first pass"));
		CHECK(std::any_of(list.begin(), list.end(), [](const DrawCommand &command) {
			return command.Kind == DrawKind::Image && command.Image == 7;
		}));
		// A new aspect shows only after the host says so.
		aspect = 1.0f;
		CHECK(view.Geometry().Find("one")->Bounds.Max.Y == plain + 80.0f);
		view.VisualsChanged();
		CHECK(view.Geometry().Find("one")->Bounds.Max.Y == plain + 154.0f);
	}
	{
		Scene scene;
		View &view = *scene.Canvas;
		const Rgba blue{0.28f, 0.46f, 0.66f, 1.0f};
		view.NodeHeader = [&](const engine::ang::NodeInstance &node) -> std::optional<Rgba> {
			if (node.Id == "add") return blue;
			return std::nullopt;
		};
		view.GraphChanged();
		size_t tinted = 0;
		for (const DrawCommand &command : view.Paint()) {
			tinted += command.Kind == DrawKind::Rect && command.Fill == blue ? 1 : 0;
		}
		CHECK(tinted == 1);
	}
}

TEST_CASE("presses and keys that change nothing record no edit", "[angview][view]") {
	Scene scene;
	REQUIRE(scene.Document.Apply(edit::AddLink{{"one", "value", "add", "a"}}).Ok);
	View &view = *scene.Canvas;
	view.GraphChanged();
	// Inside the drag threshold a press is a click, not a move.
	tests::Drag(view, {50.0f, 10.0f}, {51.0f, 11.0f});
	CHECK(scene.Document.FindNode("one")->Position.X == 0.0f);
	// Clicking a linked input picks the wire up and drops it back where it was.
	tests::Drag(view, tests::InputPort({300.0f, 0.0f}, 0), tests::InputPort({300.0f, 0.0f}, 0));
	CHECK(scene.Document.Links().size() == 1);
	view.Select({});
	view.KeyDown(Key::Delete);
	view.KeyDown(Key::D, {.Control = true});
	view.KeyDown(Key::Escape);
	view.KeyDown(Key::F);
	CHECK(view.TakeEdits().empty());
	CHECK(scene.Document.Nodes().size() == 3);
}

TEST_CASE("H collapses the selection to headers and keeps its wires", "[angview][view]") {
	Scene scene;
	REQUIRE(scene.Document.Apply(edit::AddLink{{"one", "value", "add", "a"}}).Ok);
	View &view = *scene.Canvas;
	view.GraphChanged();
	CHECK(!view.KeyDown(Key::H));
	view.Select({"add"});
	REQUIRE(view.KeyDown(Key::H));
	CHECK(scene.Document.FindNode("add")->Collapsed);
	const NodeLayout *add = view.Geometry().Find("add");
	CHECK(add->Bounds.Max.Y - add->Bounds.Min.Y == Theme::Dark().HeaderHeight);
	CHECK(add->Inputs[0].Centre.Y == add->Inputs[1].Centre.Y);
	CHECK(!tests::HasText(view.Paint(), "sum"));
	CHECK(scene.Document.Links().size() == 1);
	view.Select({"one", "add"});
	// Mixed: collapse the rest first, then open them all.
	view.KeyDown(Key::H);
	CHECK(scene.Document.FindNode("one")->Collapsed);
	view.KeyDown(Key::H);
	CHECK(!scene.Document.FindNode("one")->Collapsed);
	CHECK(!scene.Document.FindNode("add")->Collapsed);
	scene.Undo();
	CHECK(!scene.Document.FindNode("add")->Collapsed);
}

TEST_CASE("a readable frame stops at its zoom and starts at the left of a long graph", "[angview][view]") {
	Scene scene;
	for (int index = 0; index < 40; index++) {
		tests::Add(
			scene.Document,
			"row" + std::to_string(index),
			"math.number",
			{230.0f * static_cast<float>(index), 600.0f}
		);
	}
	View &view = *scene.Canvas;
	view.GraphChanged();
	view.Frame();
	CHECK(view.Zoom() < READABLE_ZOOM);
	view.Frame(READABLE_ZOOM);
	CHECK(view.Zoom() == READABLE_ZOOM);
	// The left end sits at the frame margin; the rows still fit, so they stay centred.
	const Rect bounds = view.Geometry().Bounds();
	CHECK(view.ToView(bounds.Min).X == 40.0f);
	CHECK(view.ToView(bounds.Centre()).Y == 400.0f);

	// A graph that fits above the minimum frames as a plain fit does.
	Scene small;
	small.Canvas->Frame(READABLE_ZOOM);
	const float fitted = small.Canvas->Zoom();
	small.Canvas->Frame();
	CHECK(small.Canvas->Zoom() == fitted);
}

TEST_CASE("a run timeline takes its strip out of the graph area", "[angview][view]") {
	Scene scene;
	View &view = *scene.Canvas;
	CHECK(view.GraphArea().Max.Y == 800.0f);
	engine::ang::RunTimeline timeline;
	timeline.Push(
		{.RunNumber = 1,
		 .Milliseconds = 1.0,
		 .Samples = {{.Node = 0, .BeginNanoseconds = 0, .EndNanoseconds = 1000000}}}
	);
	view.SetTimeline(timeline);
	const float strip = view.CurrentTheme().TimelineHeight;
	CHECK(view.GraphArea().Max.Y == 800.0f - strip);
	// A node under the strip cannot be picked through it.
	REQUIRE(scene.Document.Apply(edit::MoveNode{"text", {0.0f, 790.0f}}).Ok);
	view.GraphChanged();
	CHECK(view.HitTest({20.0f, 795.0f}).Kind == HitKind::None);
	// Framing fits the graph above the strip.
	view.Frame();
	const Rect bounds = view.Geometry().Bounds();
	CHECK(view.ToView(bounds.Max).Y <= view.GraphArea().Max.Y);
	const Rect text = view.Geometry().Find("text")->Bounds;
	CHECK(view.HitTest(view.ToView(text.Centre())).Node == "text");
}
