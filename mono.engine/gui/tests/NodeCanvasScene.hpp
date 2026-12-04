#pragma once

// A NodeCanvas driven through the real router and compile, for the gesture and
// editing suites: every input goes through `Router::Update` or
// `Router::UpdateNodeCanvas` exactly as a host sends it.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>

#include <string_view>
#include <vector>

namespace engine::gui::testing {

	// Modifier keys and the secondary button for one pointer state.
	struct Keys {
		bool Shift = false;
		bool Control = false;
		bool Alt = false;
		bool Secondary = false;
	};

	// A 600x400 canvas at the origin with two nodes:
	//   source at (50, 50), 100x60, output "value" centred at (145, 75)
	//   sink at (300, 50), 100x60, input "value" centred at (305, 75)
	struct Scene {
		ecs::Store Data{"gui.node_canvas_gesture"};
		CompileRequest Request;
		Compiled List;
		Router Route;
		ecs::Entity Canvas;
		ecs::Entity Source;
		ecs::Entity Sink;
		ecs::Entity Output;
		ecs::Entity Input;

		explicit Scene(const char *inputType = "number", float zoom = 1.0f) {
			RegisterGuiClasses();
			InstallGuiServices(Data);
			const ecs::Entity container =
				Data.CreateInstance(ecs::Classes::Find(core::Name("Instance")), "StarterGui");
			Request.Display.Width = 800.0f;
			Request.Display.Height = 600.0f;
			const ecs::Entity screen = Make("ScreenGui", container);
			Canvas = Make("NodeCanvas", screen);
			Box(Canvas, 0.0f, 0.0f, 600.0f, 400.0f);
			NodeCanvas view;
			view.Zoom = zoom;
			Data.Set(Canvas, view);
			Source = Node("source", 50.0f);
			Sink = Node("sink", 300.0f);
			Output = Port(Source, NodePortDirection::Output, "number", 90.0f);
			Input = Port(Sink, NodePortDirection::Input, inputType, 0.0f);
		}

		ecs::Entity Make(std::string_view klass, ecs::Entity parent) {
			const ecs::Entity made = Data.CreateInstance(GuiClass(klass), klass);
			Data.SetParent(made, parent);
			return made;
		}

		void Box(ecs::Entity instance, float x, float y, float width, float height, bool active = false) {
			Element element;
			element.Position = core::UDim2{0.0f, x, 0.0f, y};
			element.Size = core::UDim2{0.0f, width, 0.0f, height};
			element.Active = active;
			Data.Set(instance, element);
		}

		ecs::Entity Node(const char *id, float x, float y = 50.0f, ecs::Entity parent = {}) {
			const ecs::Entity node = Make("NodeCanvasNode", parent == ecs::NULL_ENTITY ? Canvas : parent);
			Box(node, x, y, 100.0f, 60.0f);
			NodeCanvasNode state;
			state.Id = core::Name(id);
			Data.Set(node, state);
			return node;
		}

		ecs::Entity Port(
			ecs::Entity node, NodePortDirection direction, const char *type, float x, const char *id = "value"
		) {
			const ecs::Entity port = Make("NodeCanvasPort", node);
			Box(port, x, 20.0f, 10.0f, 10.0f, true);
			Data.Set(port, NodeCanvasPort{core::Name(id), core::Name(type), direction});
			return port;
		}

		void Rebuild() {
			Request.Hovered = Route.Hovered();
			Request.Pressed = Route.Pressed();
			Request.Wire = Route.NodeWire();
			Request.Drag = Route.NodeDrag();
			Request.Menu = Route.NodeMenu();
			const auto selection = Route.NodeSelection();
			Request.NodeSelection.assign(selection.begin(), selection.end());
			List.Rebuild(Data, Request);
		}

		std::vector<GuiEvent> Send(float x, float y, bool down, Keys keys = {}) {
			Rebuild();
			Pointer pointer;
			pointer.Position = core::Vector2{x, y};
			pointer.Down = down;
			pointer.Shift = keys.Shift;
			pointer.Control = keys.Control;
			pointer.Alt = keys.Alt;
			pointer.SecondaryDown = keys.Secondary && down;
			if (keys.Secondary) {
				pointer.Down = false;
			}
			const auto events = Route.Update(Data, List.Commands(), pointer);
			return {events.begin(), events.end()};
		}

		// Press, travel in two steps, release; returns every event seen.
		std::vector<GuiEvent> Drag(core::Vector2 from, core::Vector2 to, Keys keys = {}) {
			std::vector<GuiEvent> all;
			for (const auto &step :
				 {Send(from.X, from.Y, false, keys),
				  Send(from.X, from.Y, true, keys),
				  Send((from.X + to.X) * 0.5f, (from.Y + to.Y) * 0.5f, true, keys),
				  Send(to.X, to.Y, true, keys),
				  Send(to.X, to.Y, false, keys)}) {
				all.insert(all.end(), step.begin(), step.end());
			}
			return all;
		}

		// A press and release in place.
		std::vector<GuiEvent> Click(float x, float y, Keys keys = {}) {
			std::vector<GuiEvent> all;
			for (const auto &step :
				 {Send(x, y, false, keys), Send(x, y, true, keys), Send(x, y, false, keys)}) {
				all.insert(all.end(), step.begin(), step.end());
			}
			return all;
		}

		std::vector<GuiEvent> Command(NodeCanvasAction action) {
			std::vector<GuiEvent> events;
			Route.UpdateNodeCanvas(Data, action, events);
			return events;
		}

		size_t Links() {
			size_t count = 0;
			Data.EachChild(Canvas, [&](ecs::Entity child) {
				count += Data.Get<NodeCanvasLink>(child) != nullptr ? 1 : 0;
			});
			return count;
		}

		size_t Nodes() {
			size_t count = 0;
			Data.EachDescendant(Canvas, [&](ecs::Entity child) {
				count += Data.Get<NodeCanvasNode>(child) != nullptr ? 1 : 0;
			});
			return count;
		}

		// The node with this id under the canvas, or null.
		ecs::Entity NodeNamed(const char *id) {
			ecs::Entity found;
			Data.EachDescendant(Canvas, [&](ecs::Entity child) {
				const NodeCanvasNode *node = Data.Get<NodeCanvasNode>(child);
				if (node != nullptr && node->Id == core::Name(id)) {
					found = child;
				}
			});
			return found;
		}

		std::vector<ecs::Entity> Selection() const {
			const auto selection = Route.NodeSelection();
			return {selection.begin(), selection.end()};
		}

		void Link() {
			ecs::Entity made;
			ConnectNodePorts(Data, Canvas, Output, Input, made);
		}

		static bool Has(const std::vector<GuiEvent> &events, EventKind kind, ecs::Entity instance) {
			for (const GuiEvent &event : events) {
				if (event.Kind == kind && event.Instance == instance) {
					return true;
				}
			}
			return false;
		}

		static const GuiEvent *Find(const std::vector<GuiEvent> &events, EventKind kind) {
			for (const GuiEvent &event : events) {
				if (event.Kind == kind) {
					return &event;
				}
			}
			return nullptr;
		}
	};
}
