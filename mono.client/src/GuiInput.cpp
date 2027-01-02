#include "GuiActions.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/gui/Services.hpp>
#include <engine/gui/Typing.hpp>
#include <engine/render/interface/SpatialCanvas.hpp>

#include <client/GuiInput.hpp>

namespace client {

	std::vector<engine::gui::GuiEvent> GuiFrameEvents::Ordered() const {
		std::vector<engine::gui::GuiEvent> all;
		all.reserve(Typed.size() + Semantic.size() + Pointer.size());
		all.insert(all.end(), Typed.begin(), Typed.end());
		all.insert(all.end(), Semantic.begin(), Semantic.end());
		all.insert(all.end(), Pointer.begin(), Pointer.end());
		return all;
	}

	std::optional<engine::gui::NodeCanvasAction>
	NodeCanvasActionFor(engine::scene::KeyCode key, bool shift, bool control) {
		using engine::gui::NodeCanvasAction;
		using engine::scene::KeyCode;
		if (control) {
			switch (key) {
			case KeyCode::D:
				return NodeCanvasAction::Duplicate;
			case KeyCode::A:
				return NodeCanvasAction::SelectAll;
			case KeyCode::Z:
				return shift ? NodeCanvasAction::Redo : NodeCanvasAction::Undo;
			case KeyCode::Y:
				return NodeCanvasAction::Redo;
			case KeyCode::C:
				return NodeCanvasAction::Copy;
			case KeyCode::X:
				return NodeCanvasAction::Cut;
			case KeyCode::V:
				return NodeCanvasAction::Paste;
			default:
				return std::nullopt;
			}
		}
		switch (key) {
		case KeyCode::Backspace:
			return NodeCanvasAction::Delete;
		case KeyCode::F:
			return NodeCanvasAction::Frame;
		case KeyCode::Escape:
			return NodeCanvasAction::Cancel;
		case KeyCode::Tab:
			return NodeCanvasAction::Insert;
		default:
			return std::nullopt;
		}
	}

	void RouteGuiKeyboard(
		engine::ecs::Store &store,
		const engine::gui::DrawList &list,
		engine::gui::Router &router,
		const GuiFrameInput &input,
		GuiFrameEvents &out
	) {
		// Navigation, one key at a time so two presses in one frame move twice.
		// The router's span is reused by its next call, so each is copied out.
		const auto routeActions = [&](const engine::scene::InputState &keyboard,
									  const engine::scene::ControllerState &controllers) {
			const bool textEditing = engine::gui::FocusedTextBox(store) != engine::ecs::NULL_ENTITY;
			for (const engine::gui::SemanticAction action : GuiActions(keyboard, controllers, textEditing)) {
				const auto events = router.UpdateSemantic(store, list, action);
				out.Semantic.insert(out.Semantic.end(), events.begin(), events.end());
			}
		};
		const engine::scene::ControllerState noControllers;
		const bool typing = engine::gui::FocusedTextBox(store) != engine::ecs::NULL_ENTITY;
		for (const engine::scene::KeyCode key : input.KeyPresses) {
			// A NodeCanvas the person last pressed in takes its editing keys
			// first, unless a text box has the keyboard.
			if (const auto action = NodeCanvasActionFor(key, input.Pointer.Shift, input.Pointer.Control);
				action && !typing && router.UpdateNodeCanvas(store, *action, out.Semantic)) {
				continue;
			}
			engine::scene::InputState oneKey;
			oneKey.Down.Set(key, true);
			routeActions(oneKey, noControllers);
		}
		routeActions(engine::scene::InputState{}, input.Controllers);

		// Typing, in SDL order.
		engine::gui::Typing composing;
		composing.Preedit = input.Composition.Text;
		composing.PreeditStart = input.Composition.Start;
		composing.PreeditLength = input.Composition.Length;
		composing.PreeditRevision = input.Composition.Revision;
		const auto applyTyping = [&](const engine::gui::Typing &edit) {
			if (const engine::gui::TypeResult typed = engine::gui::Type(store, edit); typed.Released) {
				engine::gui::GuiEvent released;
				released.Kind = engine::gui::EventKind::FocusReleased;
				released.Instance = typed.Instance;
				released.Entered = true;
				out.Typed.push_back(released);
			}
		};
		for (const engine::input::PresentationEditEvent &event : input.Edits) {
			engine::gui::Typing edit = composing;
			switch (event.Kind) {
			case engine::input::PresentationEditKind::Text:
				edit.Text = event.Text;
				break;
			case engine::input::PresentationEditKind::Backspace:
				edit.Backspace = true;
				break;
			case engine::input::PresentationEditKind::Submit:
				edit.Submit = true;
				break;
			case engine::input::PresentationEditKind::CaretLeft:
				edit.Caret = -1;
				edit.Extend = event.Extend;
				break;
			case engine::input::PresentationEditKind::CaretRight:
				edit.Caret = 1;
				edit.Extend = event.Extend;
				break;
			}
			applyTyping(edit);
		}
		applyTyping(composing);
	}

	void RouteGuiPointerFrame(
		engine::ecs::Store &store,
		const engine::gui::DrawList &list,
		const engine::gui::Screen &screen,
		engine::gui::Router &router,
		const GuiFrameInput &input,
		GuiFrameEvents &out,
		const engine::scene::Camera *camera,
		const engine::core::CFrame *cameraFrame,
		float projectionAspect,
		const engine::core::CFrame *geometryFrame
	) {
		// Every press and release edge of the mouse and each finger, then the
		// mouse's level. The router is level
		// based, so without the samples a click that went down and up between
		// two frames would never reach it.
		const auto routePointer = [&](engine::gui::Pointer pointer) {
			pointer = engine::render::RouteGuiPointer(
				store, list, screen, router, pointer, camera, cameraFrame, projectionAspect, geometryFrame
			);
			engine::render::RouteHeldTool(store, list, router, pointer);
			const auto events = router.Update(store, list, pointer);
			out.Pointer.insert(out.Pointer.end(), events.begin(), events.end());
		};
		for (const engine::input::PrimaryPointerSample &sample : input.Samples) {
			engine::gui::Pointer edge = input.Pointer;
			edge.Position = sample.Position;
			edge.Down = sample.Down;
			edge.Cancelled = sample.Cancelled;
			edge.Tapped = sample.Tapped;
			edge.Finger = sample.Finger;
			edge.Inside = edge.Inside || sample.Finger != 0;
			edge.Wheel = 0.0f;
			routePointer(edge);
		}
		routePointer(input.Pointer);
	}

	GuiFrameEvents RouteGuiFrame(
		engine::ecs::Store &store,
		const engine::gui::DrawList &list,
		const engine::gui::Screen &screen,
		engine::gui::Router &router,
		const GuiFrameInput &input
	) {
		ENGINE_PROFILE_CAT("gui input", engine::core::ProfileCategory::Interface);
		GuiFrameEvents out;
		RouteGuiKeyboard(store, list, router, input, out);
		RouteGuiPointerFrame(store, list, screen, router, input, out);
		return out;
	}
}
