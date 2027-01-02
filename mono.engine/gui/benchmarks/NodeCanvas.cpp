// What a large NodeCanvas costs per frame: 1,000 nodes with four ports, a
// title and a label per port each, joined by 2,000 wires, on a 1080p screen
// with real fonts, so text is shaped as a client shapes it.
//
// Rows cover the frames a person spends most time in: a canvas sitting still
// (the signature hit, measured as two calls), a pan with every node on screen
// and with most of them culled, the pointer moving over it, a press, a node
// drag step and a wire pull step. Run with `just bench suite.engine.gui.bench.nodecanvas`.
//
// Bench preset, 2026-12-03, about 10k gui elements in all:
//   unchanged frame, two calls     1.3 ms
//   pan, every node on screen      5.0 ms  (labels and ports below 0.35 zoom are
//                                           not compiled; 14.6 ms before)
//   pan, zoomed in                 4.1 ms  (off-screen nodes and wires culled)
//   pointer moving                 0.8 ms  (1.4 ms before the router stopped
//                                           looking for modal scopes per command)
//   press and release              6.1 ms
//   node drag step                 4.4 ms  (197 ms when every step relaid the
//                                           interface and reshaped every label)
//   wire pull step                 4.8 ms
//
#include <engine/core/Name.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/NodeCanvas.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/testing/Bench.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.gui.bench.nodecanvas")

using engine::core::Name;
using engine::core::UDim2;
using engine::core::Vector2;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::testing::Consume;
using namespace engine::gui;

namespace node_canvas_bench {
	constexpr size_t NODES = 1000;
	constexpr size_t COLUMNS = 40;
	constexpr float SPACING_X = 200.0f;
	constexpr float SPACING_Y = 120.0f;

	void Require(bool condition) {
		if (!condition) {
			std::abort();
		}
	}

	// One canvas filling a 1080p screen, built once and reused by every row.
	struct Graph {
		std::unique_ptr<Store> Data;
		Entity Canvas;
		std::vector<Entity> Nodes;
		std::vector<Entity> Outputs;
		std::vector<Entity> Inputs;
		CompileRequest Request;
		Compiled List;
		Router Route;
		FontPackage Fonts;
	};

	// The shipped interface face, so labels are shaped rather than skipped. The
	// bench directory stages no fonts, so the client's staged copy is read.
	void LoadFonts(FontPackage &fonts) {
		std::ifstream file(
			engine::core::Paths::Base() / ".." / "client" / "fonts" / "Inter.ttf", std::ios::binary
		);
		std::vector<std::byte> bytes;
		for (char byte; file.get(byte);) {
			bytes.push_back(static_cast<std::byte>(byte));
		}
		Require(!bytes.empty() && fonts.Add(Name("fonts/Inter.ttf"), FontFace::Regular, bytes));
	}

	Entity Caption(Store &store, Entity parent, std::string_view name, std::string text, float x, float y) {
		const Entity made = store.CreateInstance(GuiClass("TextLabel"), name);
		store.SetParent(made, parent);
		Element element = *store.Get<Element>(made);
		element.Position = UDim2{0.0f, x, 0.0f, y};
		element.Size = UDim2{0.0f, 70.0f, 0.0f, 18.0f};
		store.Set(made, element);
		Label label = *store.Get<Label>(made);
		label.Text = std::move(text);
		label.Size = 12;
		store.Set(made, label);
		return made;
	}

	Entity Make(Store &store, std::string_view klass, Entity parent, std::string_view name) {
		const Entity made = store.CreateInstance(GuiClass(klass), name);
		store.SetParent(made, parent);
		return made;
	}

	void Box(Store &store, Entity entity, float x, float y, float width, float height, bool active = false) {
		Element element = *store.Get<Element>(entity);
		element.Position = UDim2{0.0f, x, 0.0f, y};
		element.Size = UDim2{0.0f, width, 0.0f, height};
		element.Active = active;
		store.Set(entity, element);
	}

	Graph &Built() {
		static Graph graph = [] {
			RegisterGuiClasses();
			Graph made;
			made.Data = std::make_unique<Store>("gui_bench_node_canvas");
			Store &store = *made.Data;
			InstallGuiServices(store);
			const Entity container =
				store.CreateInstance(engine::ecs::Classes::Find(Name("Instance")), "StarterGui");
			const Entity screen = Make(store, "ScreenGui", container, "Screen");
			made.Canvas = Make(store, "NodeCanvas", screen, "Canvas");
			Box(store, made.Canvas, 0.0f, 0.0f, 1920.0f, 1080.0f);
			for (size_t index = 0; index < NODES; index++) {
				const std::string id = "n" + std::to_string(index);
				const Entity node = Make(store, "NodeCanvasNode", made.Canvas, id);
				const float x = static_cast<float>(index % COLUMNS) * SPACING_X;
				const float y = static_cast<float>(index / COLUMNS) * SPACING_Y;
				Box(store, node, x, y, 160.0f, 80.0f);
				NodeCanvasNode state;
				state.Id = Name(id);
				state.Title = id;
				store.Set(node, state);
				Caption(store, node, "Title", "Node " + id, 6.0f, 2.0f);
				for (int port = 0; port < 2; port++) {
					const std::string suffix = std::to_string(port);
					const Entity input = Make(store, "NodeCanvasPort", node, "in" + suffix);
					Box(store, input, 0.0f, 30.0f + 20.0f * static_cast<float>(port), 10.0f, 10.0f, true);
					store.Set(
						input, NodeCanvasPort{Name("in" + suffix), Name("number"), NodePortDirection::Input}
					);
					const Entity output = Make(store, "NodeCanvasPort", node, "out" + suffix);
					Box(store, output, 150.0f, 30.0f + 20.0f * static_cast<float>(port), 10.0f, 10.0f, true);
					store.Set(
						output,
						NodeCanvasPort{Name("out" + suffix), Name("number"), NodePortDirection::Output}
					);
					const float row = 26.0f + 20.0f * static_cast<float>(port);
					Caption(store, node, "label:in" + suffix, "input " + suffix, 14.0f, row);
					Caption(store, node, "label:out" + suffix, "output " + suffix, 76.0f, row);
					if (port == 0) {
						made.Inputs.push_back(input);
						made.Outputs.push_back(output);
					}
				}
				made.Nodes.push_back(node);
			}
			// Two wires out of every node, each to a later node so the graph stays
			// acyclic: the next one and the one a row below.
			for (size_t index = 0; index < NODES; index++) {
				for (const size_t step : {size_t{1}, COLUMNS}) {
					const size_t to = index + step;
					if (to >= NODES) {
						continue;
					}
					const Entity link = Make(store, "NodeCanvasLink", made.Canvas, "Link");
					NodeCanvasLink wire;
					wire.FromNode = Name("n" + std::to_string(index));
					wire.FromPort = Name(step == 1 ? "out0" : "out1");
					wire.ToNode = Name("n" + std::to_string(to));
					wire.ToPort = Name(step == 1 ? "in0" : "in1");
					store.Set(link, wire);
				}
			}
			made.Request.Display.Width = 1920.0f;
			made.Request.Display.Height = 1080.0f;
			LoadFonts(made.Fonts);
			return made;
		}();
		return graph;
	}

	void View(Graph &graph, Vector2 pan, float zoom) {
		NodeCanvas view = *graph.Data->Get<NodeCanvas>(graph.Canvas);
		view.Pan = pan;
		view.Zoom = zoom;
		view.MinimumZoom = 0.1f;
		graph.Data->Set(graph.Canvas, view);
	}

	size_t Compile(Graph &graph) {
		graph.Request.Fonts = &graph.Fonts;
		graph.Request.Hovered = graph.Route.Hovered();
		graph.Request.Wire = graph.Route.NodeWire();
		graph.Request.Drag = graph.Route.NodeDrag();
		const auto selection = graph.Route.NodeSelection();
		graph.Request.NodeSelection.assign(selection.begin(), selection.end());
		graph.List.Rebuild(*graph.Data, graph.Request);
		return graph.List.Commands().Commands.size();
	}

	std::span<const GuiEvent> Point(Graph &graph, Vector2 at, bool down) {
		Pointer pointer;
		pointer.Position = at;
		pointer.Down = down;
		return graph.Route.Update(*graph.Data, graph.List.Commands(), pointer);
	}

	// Where node `index`'s first output shows at the canvas's current view.
	Vector2 OnScreen(Graph &graph, Entity port) {
		const NodeCanvas *view = graph.Data->Get<NodeCanvas>(graph.Canvas);
		const Resolved *where = graph.Data->Get<Resolved>(port);
		const Vector2 centre = where->AbsolutePosition + where->AbsoluteSize * 0.5f;
		return (centre - view->Pan) * view->Zoom;
	}
}

using namespace node_canvas_bench;

BENCH("NodeCanvas 1k nodes 2k wires · unchanged frame", 1) {
	Graph &graph = Built();
	View(graph, {0.0f, 0.0f}, 0.24f);
	Compile(graph);
	Consume(Compile(graph));
}

BENCH("NodeCanvas 1k nodes 2k wires · pan, every node on screen", 1) {
	Graph &graph = Built();
	static float step = 0.0f;
	step = step > 10.0f ? 0.0f : step + 1.0f;
	View(graph, {step, 0.0f}, 0.24f);
	Consume(Compile(graph));
}

BENCH("NodeCanvas 1k nodes 2k wires · pan, zoomed in on a corner", 1) {
	Graph &graph = Built();
	static float step = 0.0f;
	step = step > 10.0f ? 0.0f : step + 1.0f;
	View(graph, {step, 0.0f}, 1.0f);
	Consume(Compile(graph));
}

BENCH("NodeCanvas 1k nodes 2k wires · pointer moving over it", 1) {
	Graph &graph = Built();
	static float step = 0.0f;
	step = step > 600.0f ? 0.0f : step + 7.0f;
	View(graph, {0.0f, 0.0f}, 1.0f);
	Compile(graph);
	Consume(Point(graph, {200.0f + step, 300.0f}, false).size());
}

BENCH("NodeCanvas 1k nodes 2k wires · press and release on a node", 1) {
	// The press mirrors the whole canvas into ang for the gesture it may become.
	Graph &graph = Built();
	View(graph, {0.0f, 0.0f}, 1.0f);
	Compile(graph);
	const Vector2 at{80.0f, 70.0f};
	Point(graph, at, false);
	Point(graph, at, true);
	Consume(Point(graph, at, false).size());
}

BENCH("NodeCanvas 1k nodes 2k wires · node drag step", 1) {
	Graph &graph = Built();
	static bool held = false;
	static float step = 0.0f;
	if (!held) {
		View(graph, {0.0f, 0.0f}, 1.0f);
		Compile(graph);
		Point(graph, {80.0f, 70.0f}, false);
		Point(graph, {80.0f, 70.0f}, true);
		held = true;
	}
	step = step > 200.0f ? 10.0f : step + 3.0f;
	Point(graph, {80.0f + step, 70.0f}, true);
	Consume(Compile(graph));
}

BENCH("NodeCanvas 1k nodes 2k wires · wire pull step", 1) {
	Graph &graph = Built();
	static bool held = false;
	static float step = 0.0f;
	if (!held) {
		Point(graph, {0.0f, 0.0f}, false);
		View(graph, {0.0f, 0.0f}, 1.0f);
		Compile(graph);
		const Vector2 from = OnScreen(graph, graph.Outputs[2]);
		Point(graph, from, false);
		Point(graph, from, true);
		Point(graph, from + Vector2{20.0f, 40.0f}, true);
		Require(graph.Route.NodeWire().Canvas == graph.Canvas);
		held = true;
	}
	step = step > 300.0f ? 0.0f : step + 5.0f;
	const Vector2 from = OnScreen(graph, graph.Outputs[2]);
	Point(graph, from + Vector2{40.0f + step, 200.0f}, true);
	Consume(Compile(graph));
}
