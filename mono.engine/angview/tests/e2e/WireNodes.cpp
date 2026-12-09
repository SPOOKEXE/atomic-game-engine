// Wiring nodes together on the canvas, end to end: a wire pulled from an
// output onto a compatible input links them as one undoable edit, an
// incompatible port refuses with a reason, a wire runs from an input as well,
// a full one-wire input is replaced, a linked input is picked up and re-seated
// or dropped, and a wire dropped on empty space opens a palette filtered by
// type that adds and links the chosen node. The palette also opens on Tab
// and right click and is driven by keys and clicks.

#include "../Fixture.hpp"

#include <engine/testing/Suite.hpp>

TEST_SUITE_ID("engine.angview.e2e.wirenodes")
TEST_DEPENDS("engine.angview.layout")
TEST_DEPENDS("engine.ang.compile")
TEST_DEPENDS("engine.angview.view")
TEST_TIER("e2e")

using namespace engine::angview;
using engine::ang::Link;
using engine::core::Vector2;
namespace edit = engine::ang::edit;
using tests::Scene;

TEST_CASE("wires are pulled, refused, replaced, picked up and finished from the palette", "[angview][view]") {
	{
		Scene scene;
		View &view = *scene.Canvas;
		const Vector2 from = tests::OutputPort({0.0f, 0.0f}, 0);
		const Vector2 to = tests::InputPort({300.0f, 0.0f}, 1);
		view.PointerDown(PointerButton::Left, from);
		CHECK(view.Dragging() == DragKind::Wire);
		view.PointerMove(to);
		REQUIRE(view.Wire().has_value());
		CHECK(view.Wire()->TargetAccepts);
		view.PointerUp(PointerButton::Left, to);
		REQUIRE(scene.Document.Links().size() == 1);
		CHECK(scene.Document.Links()[0] == Link{"one", "value", "add", "b"});
		scene.Undo();
		CHECK(scene.Document.Links().empty());
	}
	{
		Scene scene;
		View &view = *scene.Canvas;
		const Vector2 from = tests::OutputPort({0.0f, 0.0f}, 0);
		const Vector2 to = tests::InputPort({0.0f, 300.0f}, 0);
		view.PointerDown(PointerButton::Left, from);
		view.PointerMove(to);
		REQUIRE(view.Wire().has_value());
		CHECK(!view.Wire()->TargetAccepts);
		view.PointerUp(PointerButton::Left, to);
		CHECK(scene.Document.Links().empty());
		CHECK(view.LastError().find("does not connect") != std::string::npos);
	}
	{
		Scene scene;
		View &view = *scene.Canvas;
		tests::Drag(view, tests::InputPort({300.0f, 0.0f}, 0), tests::OutputPort({0.0f, 0.0f}, 0));
		REQUIRE(scene.Document.Links().size() == 1);
		CHECK(scene.Document.Links()[0] == Link{"one", "value", "add", "a"});
	}
	{
		Scene scene;
		tests::Add(scene.Document, "two", "math.number", {0.0f, 150.0f});
		REQUIRE(scene.Document.Apply(edit::AddLink{{"one", "value", "add", "a"}}).Ok);
		View &view = *scene.Canvas;
		view.GraphChanged();
		tests::Drag(view, tests::OutputPort({0.0f, 150.0f}, 0), tests::InputPort({300.0f, 0.0f}, 0));
		REQUIRE(scene.Document.Links().size() == 1);
		CHECK(scene.Document.Links()[0] == Link{"two", "value", "add", "a"});
		CHECK(view.TakeEdits().size() == 1);
	}
	{
		Scene scene;
		REQUIRE(scene.Document.Apply(edit::AddLink{{"one", "value", "add", "a"}}).Ok);
		View &view = *scene.Canvas;
		view.GraphChanged();
		// Re-seat on the other input: one move, one record.
		tests::Drag(view, tests::InputPort({300.0f, 0.0f}, 0), tests::InputPort({300.0f, 0.0f}, 1));
		REQUIRE(scene.Document.Links().size() == 1);
		CHECK(scene.Document.Links()[0] == Link{"one", "value", "add", "b"});
		CHECK(view.TakeEdits().size() == 1);
		// Drop on nothing: disconnect.
		tests::Drag(view, tests::InputPort({300.0f, 0.0f}, 1), {700.0f, 600.0f});
		CHECK(scene.Document.Links().empty());
		CHECK(!view.AddPalette().Open);
		// Ctrl keeps the old wire and starts a fresh one from the input.
		REQUIRE(scene.Document.Apply(edit::AddLink{{"one", "value", "add", "a"}}).Ok);
		view.PointerDown(PointerButton::Left, tests::InputPort({300.0f, 0.0f}, 0), {.Control = true});
		CHECK(view.Wire()->Dir == engine::ang::Direction::Input);
		view.KeyDown(Key::Escape);
		CHECK(scene.Document.Links().size() == 1);
	}
	{
		Scene scene;
		View &view = *scene.Canvas;
		tests::Drag(view, tests::OutputPort({0.0f, 0.0f}, 0), {600.0f, 500.0f});
		const Palette &palette = view.AddPalette();
		REQUIRE(palette.Open);
		REQUIRE(palette.Wire.has_value());
		// Number output: only nodes taking a number input.
		CHECK(palette.Matches == std::vector<std::string>{"math.add", "math.total"});
		view.TextInput("tot");
		CHECK(view.AddPalette().Matches == std::vector<std::string>{"math.total"});
		view.KeyDown(Key::Enter);
		CHECK(!view.AddPalette().Open);
		const engine::ang::NodeInstance *made = scene.Document.FindNode("total1");
		REQUIRE(made != nullptr);
		CHECK(made->Position.X == 600.0f);
		REQUIRE(scene.Document.Links().size() == 1);
		CHECK(scene.Document.Links()[0] == Link{"one", "value", "total1", "values"});
		CHECK(view.Selection() == std::vector<std::string>{"total1"});
		// Node and link arrive as one undo step.
		CHECK(view.TakeEdits().size() == 1);
	}
	{
		Scene scene;
		View &view = *scene.Canvas;
		view.PointerMove({700.0f, 600.0f});
		view.KeyDown(Key::Tab);
		REQUIRE(view.AddPalette().Open);
		CHECK(view.AddPalette().Matches.size() == 4);
		view.KeyDown(Key::Down);
		view.KeyDown(Key::Down);
		view.KeyDown(Key::Up);
		CHECK(view.AddPalette().Highlighted == 1);
		view.TextInput("zz");
		CHECK(view.AddPalette().Matches.empty());
		view.KeyDown(Key::Backspace);
		view.KeyDown(Key::Backspace);
		CHECK(view.AddPalette().Matches.size() == 4);
		view.KeyDown(Key::Escape);
		CHECK(!view.AddPalette().Open);
		view.PointerDown(PointerButton::Right, {700.0f, 600.0f});
		REQUIRE(view.AddPalette().Open);
		// Second row of the palette: the second match.
		const float row = 13.0f + 6.0f;
		view.PointerDown(PointerButton::Left, {710.0f, 600.0f + row * 2.0f + 2.0f});
		CHECK(!view.AddPalette().Open);
		CHECK(scene.Document.FindNode("add1") != nullptr);
		// Clicking away closes without adding.
		view.KeyDown(Key::Tab);
		view.PointerDown(PointerButton::Left, {5.0f, 790.0f});
		view.PointerUp(PointerButton::Left, {5.0f, 790.0f});
		CHECK(!view.AddPalette().Open);
		CHECK(scene.Document.Nodes().size() == 4);
	}
}
