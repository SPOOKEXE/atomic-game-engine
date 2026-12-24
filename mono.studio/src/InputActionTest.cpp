#include "InputActionTest.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/inputactions/Control.hpp>

#include <algorithm>
#include <optional>
#include <utility>

namespace studio {
	using engine::scene::AutomationState;
	using engine::scene::InputAutomationEvent;
	using engine::scene::InputAutomationKind;
	using engine::scene::InputAutomationState;
	using engine::scene::KeyCode;
	using namespace engine::inputactions;

	namespace {
		// Ticks of a trace that are queued ahead, so that a slow frame leaves no gap.
		constexpr uint64_t TRACE_AHEAD = 30;
		// The most steps of a trace that wait at once, which leaves scripts some room.
		constexpr size_t TRACE_WAITING = engine::scene::MAXIMUM_AUTOMATION_QUEUE / 2;

		// How long a plain press is held: long enough to be seen in the monitor.
		constexpr uint64_t HELD_TICKS = 15;
		// Pixels a tick a tested pointer moves.
		constexpr float POINTER_STEP = 8.0f;

		// How one control is driven.
		struct Emulated {
			InputAutomationEvent Press;
			// Without a release the press is motion, repeated on every tick it is held.
			std::optional<InputAutomationEvent> Release;
		};

		std::optional<Emulated> EmulatedOf(std::string_view path) {
			const ControlDescription *control = DescriptionOf(FindControl(path));
			if (control == nullptr) return std::nullopt;

			InputAutomationEvent press;
			press.State = InputAutomationState::Down;
			const auto held = [&press] {
				InputAutomationEvent release = press;
				release.State = InputAutomationState::Up;
				release.X = 0.0f;
				release.Y = 0.0f;
				return Emulated{press, release};
			};
			switch (control->Device) {
			case DeviceKind::Keyboard:
				press.Kind = InputAutomationKind::Key;
				press.Code =
					static_cast<KeyCode>(control->Index % static_cast<uint8_t>(KeyCode::KeyboardCount));
				return held();
			case DeviceKind::Mouse:
				if (control->Storage == ControlStorage::Digital) {
					constexpr std::string_view BUTTONS[]{"left", "right", "middle"};
					if (control->Index >= std::size(BUTTONS)) return std::nullopt;
					press.Kind = InputAutomationKind::MouseButton;
					press.Button = BUTTONS[control->Index];
					return held();
				}
				if (!control->IsRelative()) return std::nullopt;
				// Motion is at 0 and 1, the wheel at 2 and 3. No request turns a wheel
				// sideways.
				if (control->Index >= 2) {
					if (control->Storage == ControlStorage::Relative && control->Index == 2)
						return std::nullopt;
					press.Kind = InputAutomationKind::MouseWheel;
					press.Wheel = 1.0f;
				} else {
					press.Kind = InputAutomationKind::MouseMove;
					press.Relative = true;
					(control->Index == 0 ? press.X : press.Y) = POINTER_STEP;
				}
				return Emulated{press, std::nullopt};
			case DeviceKind::Gamepad:
				if (control->Storage == ControlStorage::Digital) {
					// Both lists are in one order.
					press.Kind = InputAutomationKind::GamepadButton;
					press.Code =
						static_cast<KeyCode>(static_cast<uint8_t>(KeyCode::ButtonA) + control->Index);
					return held();
				}
				press.Kind = InputAutomationKind::GamepadAxis;
				if (control->Index >= 4) {
					press.Code = control->Index == 4 ? KeyCode::ButtonL2 : KeyCode::ButtonR2;
					press.X = 1.0f;
				} else {
					press.Code = control->Index < 2 ? KeyCode::Thumbstick1 : KeyCode::Thumbstick2;
					(control->Index % 2 == 0 ? press.X : press.Y) = 1.0f;
				}
				return held();
			default:
				return std::nullopt;
			}
		}

		// How often a control is pressed for an interaction to complete, and for how
		// many ticks each time.
		std::pair<uint32_t, uint64_t> PressesOf(const InteractionDefinition &interaction) {
			switch (interaction.Kind) {
			case InteractionKind::Hold:
			case InteractionKind::SlowPress:
				return {1, interaction.Ticks + HELD_TICKS};
			case InteractionKind::Tap:
				return {1, 1};
			case InteractionKind::MultiTap:
				return {std::max(interaction.Count, 1u), 1};
			case InteractionKind::Repeat:
				return {1, uint64_t{interaction.Ticks} + uint64_t{interaction.IntervalTicks} * 3 + 1};
			default:
				return {1, HELD_TICKS};
			}
		}
	}

	std::vector<AutomationState::Step> TestStepsOf(const BindingDefinition &binding) {
		std::vector<AutomationState::Step> steps;
		if (binding.Shape == BindingShape::Action) return steps;

		std::vector<Emulated> modifiers;
		for (const std::string &path : binding.Modifiers) {
			auto modifier = EmulatedOf(path);
			if (!modifier || !modifier->Release) return steps;
			modifiers.push_back(std::move(*modifier));
		}
		std::vector<Emulated> parts;
		for (const std::string &path : binding.Controls) {
			// A direction may be left out.
			if (path.empty()) continue;
			auto part = EmulatedOf(path);
			if (!part) return steps;
			parts.push_back(std::move(*part));
		}
		if (parts.empty()) return steps;

		uint64_t at = 1;
		for (const Emulated &modifier : modifiers)
			steps.push_back({at, modifier.Press});
		if (!modifiers.empty()) at++;

		const auto [presses, wanted] = PressesOf(binding.Interaction);
		for (size_t index = 0; index < parts.size(); index++) {
			const Emulated &part = parts[index];
			// Only the last step of a sequence is held.
			const bool last = binding.Shape != BindingShape::Sequence || index + 1 == parts.size();
			const uint64_t held =
				std::min(last ? wanted : uint64_t{1}, engine::scene::MAXIMUM_AUTOMATION_TICKS);
			for (uint32_t press = 0; press < (last ? presses : 1); press++) {
				if (part.Release) {
					steps.push_back({at, part.Press});
					steps.push_back({at + held, *part.Release});
				} else {
					for (uint64_t tick = 0; tick < std::min(held, HELD_TICKS); tick++)
						steps.push_back({at + tick, part.Press});
				}
				at += held + 1;
			}
		}
		for (const Emulated &modifier : modifiers)
			steps.push_back({at, *modifier.Release});
		return steps;
	}

	std::vector<BindingTest> BindingTestsOf(const MapDefinition &map, std::string_view action) {
		std::vector<BindingTest> tests;
		const ActionDefinition *found = map.FindAction(action);
		if (found == nullptr) return tests;
		for (const BindingDefinition &binding : found->Bindings) {
			auto steps = TestStepsOf(binding);
			if (steps.empty()) continue;
			std::string label = binding.Id;
			label.append(label.empty() ? "" : ": ").append(DisplayOf(binding));
			tests.push_back({std::move(label), std::move(steps)});
		}
		return tests;
	}

	engine::scene::AutomationRefusal QueueBindingTest(engine::ecs::Store &store, BindingTest test) {
		AutomationState &state = engine::scene::EnsureAutomation(store);
		const uint64_t tick = store.Time().Tick;
		const auto refusal = state.Admit(tick, test.Steps.size());
		if (refusal == engine::scene::AutomationRefusal::None)
			state.Queue("input actions panel", std::move(test.Steps), 1, tick, {});
		return refusal;
	}

	TracePlayback PlaybackOf(const InputTrace &trace) {
		TracePlayback playback;
		// What is down, and how it is let go. A key is said twice, by its letter and by its
		// place, and is pressed once.
		struct Held {
			std::string Control;
			InputAutomationEvent Release;
		};
		std::vector<Held> held;
		constexpr std::string_view PLACE = "keyboard/scancode/";
		const TraceStep *before = nullptr;
		uint64_t last = 0;
		for (const TraceStep &step : trace.Steps) {
			const TraceStep *earlier = std::exchange(before, &step);
			last = step.Tick;
			if (step.Control.starts_with(PLACE) && earlier != nullptr && earlier->Tick == step.Tick &&
				earlier->Value == step.Value && earlier->Control.starts_with("keyboard/") &&
				!earlier->Control.starts_with(PLACE))
				continue;
			// Where the pointer is follows from its motion.
			if (step.Control == "mouse/position") continue;
			// A trigger says that it was pulled, and that it clicks.
			if (step.Control == "gamepad/button/lefttrigger" || step.Control == "gamepad/button/righttrigger")
				continue;
			std::optional<Emulated> emulated = EmulatedOf(step.Control);
			if (!emulated) {
				playback.LeftOut++;
				continue;
			}
			const ControlDescription &control = *DescriptionOf(FindControl(step.Control));
			const engine::core::Vector2 at = step.Value.AsVector2();
			InputAutomationEvent &press = emulated->Press;
			if (press.Kind == InputAutomationKind::MouseWheel) {
				press.Wheel = control.Storage == ControlStorage::RelativePair ? at.Y : at.X;
			} else if (press.Kind == InputAutomationKind::MouseMove) {
				press.X = control.Index == 0 ? at.X : 0.0f;
				press.Y = control.Storage == ControlStorage::RelativePair ? at.Y
						  : control.Index == 1							  ? at.X
																		  : 0.0f;
			} else if (press.Kind == InputAutomationKind::GamepadAxis) {
				// Up is positive for a control and negative for a pad.
				press.X = at.X;
				press.Y = 0.0f - at.Y;
			}
			if (emulated->Release) {
				const auto down = std::ranges::find(held, step.Control, &Held::Control);
				if (step.Value.Magnitude() == 0.0f) {
					// The start of a trace may have missed the press.
					if (down == held.end()) continue;
					held.erase(down);
					press = *emulated->Release;
				} else if (down == held.end()) {
					held.push_back({step.Control, *emulated->Release});
				}
			}
			playback.Steps.push_back({step.Tick, press});
		}
		for (const Held &control : held)
			playback.Steps.push_back({last + 1, control.Release});
		return playback;
	}

	engine::scene::AutomationRefusal FeedTrace(engine::ecs::Store &store, TracePlayback &playback) {
		using engine::scene::AutomationRefusal;
		AutomationState &state = engine::scene::EnsureAutomation(store);
		if (state.Blocked() != AutomationRefusal::None) return state.Blocked();
		const uint64_t tick = store.Time().Tick;
		const uint64_t start = playback.Start.value_or(tick);
		const size_t room = TRACE_WAITING - std::min(TRACE_WAITING, state.Waiting());
		std::vector<AutomationState::Step> next;
		for (size_t at = playback.Next; at < playback.Steps.size() && next.size() < room; at++) {
			const uint64_t due = std::max(start + playback.Steps[at].Offset, tick);
			if (due > tick + TRACE_AHEAD) break;
			next.push_back({due - tick, playback.Steps[at].What});
		}
		if (next.empty()) return AutomationRefusal::None;
		const AutomationRefusal refusal = state.Admit(tick, next.size());
		// Somebody else's requests are in the way for now.
		if (refusal == AutomationRefusal::QueueFull || refusal == AutomationRefusal::RateLimited)
			return AutomationRefusal::None;
		if (refusal != AutomationRefusal::None) return refusal;
		// A lane of its own each time, so that no part waits for the one before to end.
		const std::string lane = "input trace " + std::to_string(playback.Next);
		playback.Start = start;
		playback.Next += next.size();
		state.Queue(lane, std::move(next), 0, tick, {});
		return AutomationRefusal::None;
	}
}
