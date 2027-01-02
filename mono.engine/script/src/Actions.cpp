// The bound-action stack, which both VMs write and both pumps walk.
//
// **Nothing here names a VM**, which is the point: `Actions.hpp` carries the
// argument, and what is left is the ordering rules - replace by name, sort
// stably by priority, and walk the claims highest first so that the one that
// answers `Pass` can hand the key down.
//
// The two questions a pump asks about a *frame* rather than about the stack -
// what a report holds, and whether the interface already took the pointer - are
// here for the same reason. Two pumps answering either one is two answers.
//
// @tier L9 · shared

#include <engine/gui/Input.hpp>
#include <engine/gui/Services.hpp>
#include <engine/script/Actions.hpp>
#include <engine/script/InputEdges.hpp>

#include <algorithm>
#include <utility>

namespace engine::script {

	InputReport KeyReport(scene::KeyCode key, bool began) {
		InputReport report;
		report.Key = key;
		report.Source = scene::InputSource::Keyboard;
		report.State = core::Name(began ? "Begin" : "End");
		return report;
	}

	InputReport ButtonReport(const scene::InputState &input, scene::MouseButton button, bool began) {
		InputReport report;

		// `MouseButton` and `InputSource` share their first members by
		// construction - see `scene/Input.hpp` - which is what makes a button
		// ordinal an `Enum.UserInputType` member without a table in between.
		report.Source = static_cast<scene::InputSource>(button);
		report.State = core::Name(began ? "Begin" : "End");
		report.Position = core::Vector3{input.MousePosition.X, input.MousePosition.Y, 0.0f};
		return report;
	}

	InputReport MotionReport(const scene::InputState &input) {
		InputReport report;
		report.Source = scene::InputSource::MouseMovement;
		report.State = core::Name("Change");
		report.Position = core::Vector3{input.MousePosition.X, input.MousePosition.Y, 0.0f};
		report.Delta = core::Vector3{input.MouseDelta.X, input.MouseDelta.Y, 0.0f};
		return report;
	}

	InputReport WheelReport(const scene::InputState &input) {
		InputReport report;
		report.Source = scene::InputSource::MouseWheel;
		report.State = core::Name("Change");

		// **The notch count goes in `Z` of both**, which is Roblox's odd-looking
		// placement and the one a migrated script reads: a wheel has nowhere else
		// to go in a `Vector3`.
		report.Position = core::Vector3{input.MousePosition.X, input.MousePosition.Y, input.WheelDelta};
		report.Delta = core::Vector3{0.0f, 0.0f, input.WheelDelta};
		return report;
	}

	InputReport ControllerButtonReport(size_t slot, scene::ControllerButton button, bool began) {
		InputReport report;
		report.Source =
			static_cast<scene::InputSource>(static_cast<uint8_t>(scene::InputSource::Gamepad1) + slot);
		report.Key = scene::KeyOf(button);
		report.State = core::Name(began ? "Begin" : "End");
		return report;
	}

	InputReport ControllerStickReport(size_t slot, const scene::ControllerSlot &controller, bool right) {
		const size_t x =
			static_cast<size_t>(right ? scene::ControllerAxis::RightX : scene::ControllerAxis::LeftX);
		const size_t y =
			static_cast<size_t>(right ? scene::ControllerAxis::RightY : scene::ControllerAxis::LeftY);
		InputReport report;
		report.Source =
			static_cast<scene::InputSource>(static_cast<uint8_t>(scene::InputSource::Gamepad1) + slot);
		report.Key = right ? scene::KeyCode::Thumbstick2 : scene::KeyCode::Thumbstick1;
		report.State = core::Name("Change");
		report.Position = core::Vector3{controller.Axes[x], controller.Axes[y], 0.0f};
		report.Delta = core::Vector3{
			controller.Axes[x] - controller.PreviousAxes[x],
			controller.Axes[y] - controller.PreviousAxes[y],
			0.0f
		};
		return report;
	}

	InputReport ControllerTriggerReport(
		size_t slot, const scene::ControllerSlot &controller, scene::ControllerAxis axis
	) {
		InputReport report;
		report.Source =
			static_cast<scene::InputSource>(static_cast<uint8_t>(scene::InputSource::Gamepad1) + slot);
		report.Key =
			axis == scene::ControllerAxis::LeftTrigger ? scene::KeyCode::ButtonL2 : scene::KeyCode::ButtonR2;
		report.State = core::Name("Change");
		const size_t index = static_cast<size_t>(axis);
		report.Position.Z = controller.Axes[index];
		report.Delta.Z = controller.Axes[index] - controller.PreviousAxes[index];
		return report;
	}

	std::vector<ControllerEvent>
	TakeControllerEvents(InputEdges &edges, const scene::ControllerState &controllers) {
		std::vector<ControllerEvent> events;
		for (size_t index = 0; index < scene::MAX_CONTROLLERS; index++) {
			scene::ControllerSlot slot = controllers.Slots[index];
			scene::ControllerSlot &seen = edges.SeenControllers.Slots[index];
			if (!edges.ControllersPrimed) {
				// A runtime that starts late does not hear of a pad that was there, or a
				// button that was held, before it.
				seen.Connected = slot.PreviousConnected;
				seen.Buttons = slot.PreviousButtons & ~slot.PressedButtons;
				std::ranges::copy(slot.PreviousAxes, seen.Axes);
			}

			if (slot.Connected != seen.Connected) {
				ControllerEvent event;
				event.Signal = core::Name(slot.Connected ? "GamepadConnected" : "GamepadDisconnected");
				event.Report.Source = static_cast<scene::InputSource>(
					static_cast<uint8_t>(scene::InputSource::Gamepad1) + index
				);
				event.Connection = true;
				events.push_back(event);
			}

			// The latch stands until the host clears it, so only a new bit is a press.
			const uint32_t pressed = slot.PressedButtons & ~seen.PressedButtons;
			for (size_t at = 0; at < static_cast<size_t>(scene::ControllerButton::Count); at++) {
				const auto button = static_cast<scene::ControllerButton>(at);
				const uint32_t bit = 1u << at;
				const bool held = (seen.Buttons & bit) != 0, down = (slot.Buttons & bit) != 0;
				const bool again = (pressed & bit) != 0;
				const auto tell = [&](bool began) {
					events.push_back(
						{core::Name(began ? "InputBegan" : "InputEnded"),
						 ControllerButtonReport(index, button, began)}
					);
				};
				if (held && (!down || again)) tell(false);
				if (again || (!held && down)) tell(true);
				if (again && !down) tell(false);
			}

			// How far a stick came is measured from what was told last.
			std::ranges::copy(seen.Axes, slot.PreviousAxes);
			const auto moved = [&slot](scene::ControllerAxis axis) {
				const auto at = static_cast<size_t>(axis);
				return slot.Axes[at] != slot.PreviousAxes[at];
			};
			using enum scene::ControllerAxis;
			const core::Name changed("InputChanged");
			if (moved(LeftX) || moved(LeftY))
				events.push_back({changed, ControllerStickReport(index, slot, false)});
			if (moved(RightX) || moved(RightY))
				events.push_back({changed, ControllerStickReport(index, slot, true)});
			for (const scene::ControllerAxis trigger : {LeftTrigger, RightTrigger})
				if (moved(trigger))
					events.push_back({changed, ControllerTriggerReport(index, slot, trigger)});

			seen = slot;
		}
		edges.ControllersPrimed = true;
		return events;
	}

	InputReport TouchReport(const scene::TouchEvent &event) {
		InputReport report;
		report.Source = scene::InputSource::Touch;
		report.State = core::Name(
			event.Kind == scene::TouchEventKind::Started ? "Begin"
			: event.Kind == scene::TouchEventKind::Moved ? "Change"
														 : "End"
		);
		report.Position = core::Vector3{event.Position.X, event.Position.Y, 0.0f};
		report.Delta = core::Vector3{event.Delta.X, event.Delta.Y, 0.0f};
		report.Contact = event.Contact;
		return report;
	}

	core::Name TouchSignalOf(scene::TouchEventKind kind) {
		switch (kind) {
		case scene::TouchEventKind::Pinch:
			return core::Name("TouchPinch");
		case scene::TouchEventKind::Rotate:
			return core::Name("TouchRotate");
		case scene::TouchEventKind::Pan:
			return core::Name("TouchPan");
		case scene::TouchEventKind::Swipe:
			return core::Name("TouchSwipe");
		case scene::TouchEventKind::LongPress:
			return core::Name("TouchLongPress");
		default:
			return core::Name("TouchTap");
		}
	}

	void FollowTouch(InputReport &held, const InputReport &now) {
		const core::Vector3 moved = now.Position - held.Position;
		const core::Vector3 delta = held.Delta;
		held = now;
		if (now.Delta != core::Vector3{}) return;
		held.Delta = moved == core::Vector3{} ? delta : moved;
	}

	size_t PressesBeforeInput(std::span<const gui::GuiEvent> events) {
		for (size_t count = events.size(); count > 0; count--) {
			const gui::EventKind kind = events[count - 1].Kind;
			if (kind == gui::EventKind::InputBegan || kind == gui::EventKind::MouseButton2Began) return count;
		}
		return 0;
	}

	uint64_t InputEdges::TouchUntil(const scene::TouchState &touches) const {
		const uint64_t from = TouchFrom(touches);
		for (uint64_t index = from; index < touches.Written; index++) {
			const scene::TouchEvent &lift = touches.At(index);
			if (lift.Kind != scene::TouchEventKind::Ended) continue;
			for (uint64_t landed = from; landed < index; landed++) {
				const scene::TouchEvent &event = touches.At(landed);
				if (event.Kind == scene::TouchEventKind::Started && event.Contact == lift.Contact)
					return index;
			}
		}
		return touches.Written;
	}

	bool TouchForgotten(const InputReport &held, uint32_t landed) {
		return held.State == core::Name("End") && landed - held.Contact > LIFTED_TOUCHES_KEPT;
	}

	InputReport GuiReport(const gui::GuiEvent &event, const scene::InputState *input) {
		InputReport report;
		report.Position = core::Vector3{event.Position.X, event.Position.Y, 0.0f};
		const bool touched = event.Finger != 0;
		report.Contact = event.Finger;
		const scene::InputSource primary =
			touched ? scene::InputSource::Touch : scene::InputSource::MouseButton1;
		switch (event.Kind) {
		case gui::EventKind::InputBegan:
			report.Source = primary;
			report.State = core::Name("Begin");
			break;
		case gui::EventKind::InputEnded:
			report.Source = primary;
			report.State = core::Name("End");
			break;
		case gui::EventKind::MouseButton2Began:
			report.Source = scene::InputSource::MouseButton2;
			report.State = core::Name("Begin");
			break;
		case gui::EventKind::MouseButton2Ended:
			report.Source = scene::InputSource::MouseButton2;
			report.State = core::Name("End");
			break;
		case gui::EventKind::Scrolled:
			report.Source = scene::InputSource::MouseWheel;
			report.State = core::Name("Change");
			report.Position.Z = event.Wheel;
			report.Delta.Z = event.Wheel;
			break;
		default:
			report.Source = touched ? scene::InputSource::Touch : scene::InputSource::MouseMovement;
			report.State = core::Name("Change");
			if (input != nullptr && !touched) {
				report.Delta = core::Vector3{input->MouseDelta.X, input->MouseDelta.Y, 0.0f};
			}
			break;
		}
		return report;
	}

	bool TouchTaken(const ecs::Store &store, const scene::TouchEvent &event) {
		if (event.Kind == scene::TouchEventKind::Pinch || event.Kind == scene::TouchEventKind::Rotate) {
			return gui::ScreenTakesInputAt(store, event.Position) ||
				   gui::ScreenTakesInputAt(store, event.Other);
		}
		return gui::ScreenTakesInputAt(store, event.StartPosition);
	}

	bool InterfaceHasPointer(
		const ecs::Store &store, std::span<const gui::GuiEvent> events, const scene::InputState *input
	) {
		if (input != nullptr && input->PointerElsewhere) return true;
		for (const gui::GuiEvent &event : events) {
			// A finger's events say nothing of the mouse. `TouchTaken` answers for it.
			if (event.Kind != gui::EventKind::MouseLeave && !event.Passive && event.Finger == 0) {
				return true;
			}
		}
		return input != nullptr && input->WheelDelta != 0.0f &&
			   gui::ScreenTakesInputAt(store, input->MousePosition);
	}

	bool InterfaceHasKeyboard(const ecs::Store &store) {
		return gui::FocusedTextBox(store) != ecs::NULL_ENTITY;
	}

	bool IsPointerReport(const InputReport &report) {
		return report.Source != scene::InputSource::Keyboard &&
			   report.Source <= scene::InputSource::MouseWheel;
	}

	bool ActionStack::Bind(BoundAction action, CallbackRef &released) {
		const auto existing = std::find_if(Bound.begin(), Bound.end(), [&action](const BoundAction &bound) {
			return bound.Name == action.Name;
		});

		bool replaced = false;
		if (existing != Bound.end()) {
			released = existing->Callback;
			replaced = true;
			Orphans.push_back(existing->Button);
			*existing = std::move(action);
		} else {
			Bound.push_back(std::move(action));
		}

		// Stable, so two actions at one priority stay in bind order - see the
		// declaration for why that is the only reproducible tie-break.
		std::stable_sort(Bound.begin(), Bound.end(), [](const BoundAction &left, const BoundAction &right) {
			return left.Priority > right.Priority;
		});
		return replaced;
	}

	bool ActionStack::Unbind(std::string_view name, CallbackRef &released) {
		const auto found = std::find_if(Bound.begin(), Bound.end(), [name](const BoundAction &bound) {
			return bound.Name == name;
		});
		if (found == Bound.end()) {
			return false;
		}

		released = found->Callback;
		Orphans.push_back(found->Button);
		Bound.erase(found);
		return true;
	}

	bool ActionStack::DropCallback(CallbackRef callback) {
		const size_t previous = Bound.size();
		std::erase_if(Bound, [this, callback](const BoundAction &action) {
			if (action.Callback != callback) return false;
			Orphans.push_back(action.Button);
			return true;
		});
		return Bound.size() != previous;
	}

	void ActionStack::UnbindAll(std::vector<CallbackRef> &released) {
		for (const BoundAction &action : Bound) {
			released.push_back(action.Callback);
			Orphans.push_back(action.Button);
		}
		Bound.clear();
	}

	bool ActionStack::Admit(const InputReport &report, bool taken) {
		const auto held = std::find_if(Held.begin(), Held.end(), [&report](const InputClaim &claim) {
			return claim.Key == report.Key && claim.Source == report.Source &&
				   claim.Contact == report.Contact;
		});
		const bool heard = held != Held.end();
		if (report.State == core::Name("Begin")) {
			if (!taken && !heard)
				Held.push_back({.Key = report.Key, .Source = report.Source, .Contact = report.Contact});
			return !taken;
		}
		if (heard && report.State == core::Name("End")) Held.erase(held);
		return heard || !taken;
	}

	const BoundAction *ActionStack::ClaimingFrom(const InputReport &report, size_t &position) const {
		for (size_t index = position; index < Bound.size(); index++) {
			const BoundAction &action = Bound[index];
			if (std::ranges::any_of(action.Claims, [&report](const InputClaim &claim) {
					return claim.Covers(report);
				})) {
				position = index + 1;
				return &action;
			}
		}

		// **Left past the end rather than reset**, so a caller that keeps asking
		// after an empty answer keeps getting one.
		position = Bound.size();
		return nullptr;
	}

	const BoundAction *ActionStack::Find(std::string_view name) const {
		for (const BoundAction &action : Bound) {
			if (action.Name == name) {
				return &action;
			}
		}
		return nullptr;
	}

	BoundAction *ActionStack::FindMutable(std::string_view name) {
		return const_cast<BoundAction *>(Find(name));
	}

	std::vector<ecs::Entity> ActionStack::TakeOrphans() {
		return std::exchange(Orphans, {});
	}

	std::span<const BoundAction> ActionStack::Entries() const {
		return Bound;
	}
}
