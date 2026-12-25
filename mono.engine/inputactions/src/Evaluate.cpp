// One evaluation of one player's live actions, highest context first.
//
// Nothing here allocates: every table was sized when the plan was installed.

#include <engine/inputactions/InputActions.hpp>

#include <algorithm>
#include <cmath>

namespace engine::inputactions {

	namespace {
		using core::Vector3;

		// Where a scalar becomes a press, and where it stops being one.
		constexpr float PRESS_LEVEL = 0.5f;
		constexpr float RELEASE_LEVEL = 0.4f;

		Vector3 WithLength(const Vector3 &value, float length, float wanted) {
			return length > 0.0f ? value * (wanted / length) : Vector3{};
		}

		float CurveAt(std::span<const core::Vector2> points, float input) {
			if (input <= points.front().X) return points.front().Y;
			for (size_t index = 1; index < points.size(); index++) {
				const core::Vector2 &low = points[index - 1];
				const core::Vector2 &high = points[index];
				if (input <= high.X) return low.Y + (high.Y - low.Y) * (input - low.X) / (high.X - low.X);
			}
			return points.back().Y;
		}

		void Process(const Plan &plan, const PlanProcessor &step, ActionValue &value, bool wasDown) {
			Vector3 &at = value.Frame.Position;
			const float length = at.Magnitude();
			const bool rescale = step.Amount.X != 0.0f;
			switch (step.Kind) {
			case ProcessorKind::Deadzone: {
				const auto axis = [&](float raw) {
					const float size = std::abs(raw);
					if (size < step.Minimum) return 0.0f;
					if (!rescale) return raw;
					const float through = (size - step.Minimum) / (step.Maximum - step.Minimum);
					return std::copysign(std::min(through, 1.0f), raw);
				};
				at = {axis(at.X), axis(at.Y), axis(at.Z)};
				break;
			}
			case ProcessorKind::RadialDeadzone:
				if (length < step.Minimum)
					at = {};
				else if (rescale)
					at = WithLength(
						at, length, std::min((length - step.Minimum) / (step.Maximum - step.Minimum), 1.0f)
					);
				break;
			case ProcessorKind::Normalize:
				if (length > 1.0f) at = at * (1.0f / length);
				break;
			case ProcessorKind::Invert:
				if (step.Amount.X != 0.0f) at.X = -at.X;
				if (step.Amount.Y != 0.0f) at.Y = -at.Y;
				if (step.Amount.Z != 0.0f) at.Z = -at.Z;
				break;
			case ProcessorKind::Scale:
				at = {at.X * step.Amount.X, at.Y * step.Amount.Y, at.Z * step.Amount.Z};
				break;
			case ProcessorKind::Clamp:
				at.X = std::clamp(at.X, step.Minimum, step.Maximum);
				if (value.Kind != ValueKind::Scalar) at.Y = std::clamp(at.Y, step.Minimum, step.Maximum);
				if (value.Kind == ValueKind::Vector3) at.Z = std::clamp(at.Z, step.Minimum, step.Maximum);
				break;
			case ProcessorKind::Exponent:
				at = WithLength(at, length, std::pow(length, step.Amount.X));
				break;
			case ProcessorKind::Curve:
				at = WithLength(
					at,
					length,
					CurveAt(std::span(plan.Points).subspan(step.FirstPoint, step.PointCount), length)
				);
				break;
			case ProcessorKind::Threshold:
				value = ActionValue::Of(length >= (wasDown ? step.Minimum : step.Maximum) && length > 0.0f);
				break;
			case ProcessorKind::SwapAxes:
				std::swap(at.X, at.Y);
				break;
			case ProcessorKind::Count:
				break;
			}
			// Two large factors in a row can leave the numbers. Neutral is safer than
			// an infinity in somebody's movement.
			if (!value.Finite()) value = ActionValue::Neutral(value.Kind);
		}

		// A value as an action's kind, or neutral when it is something else.
		ActionValue Cast(const ActionValue &value, ValueKind kind) {
			if (value.Kind == kind) return value;
			if (kind == ValueKind::Boolean) return ActionValue::Of(value.AsBoolean());
			if (kind == ValueKind::Scalar && value.Kind == ValueKind::Boolean)
				return ActionValue::Of(value.AsScalar());
			return ActionValue::Neutral(kind);
		}

		std::span<const uint16_t> ModifiersOf(const Plan &plan, const PlanBinding &binding) {
			return std::span(plan.Parts)
				.subspan(binding.FirstPart + binding.PartCount, binding.ModifierCount);
		}

		uint8_t Saturated(uint8_t count, uint32_t more) {
			return static_cast<uint8_t>(std::min<uint32_t>(count + more, MAXIMUM_TICK_COUNT));
		}
	}

	void InputActions::FollowModifier(
		ActionView &view, const Plan &plan, uint16_t control, const ActionValue &level, bool cancelled
	) const {
		ModifierState &state = view.Modifiers[plan.Controls[control].Modifier];
		const bool down = level.Magnitude() >= RELEASE_LEVEL;
		if (down == (view.Levels[control].Magnitude() >= RELEASE_LEVEL)) return;
		// One that did its work, that somebody typed with, or that was tapped to let go
		// of it is simply up.
		const bool kept = !down && !state.Used && !state.Stuck && !cancelled && view.Processed[control] == 0;
		if (!down) state.Stuck = kept && plan.StickyModifiers;
		state.LeftAt = kept && plan.ChordSeconds > 0.0 ? TickEnd : -1.0;
		state.Used = false;
	}

	void InputActions::SpendModifiers(ActionView &view, const Plan &plan, const PlanBinding &binding) {
		if (view.Modifiers.empty()) return;
		for (const uint16_t control : ModifiersOf(plan, binding)) {
			if (control == NO_INDEX) continue;
			// One that is still down has done its work, so letting go of it keeps nothing.
			view.Modifiers[plan.Controls[control].Modifier] = {
				-1.0, false, view.Levels[control].Magnitude() >= RELEASE_LEVEL
			};
		}
	}

	// The working set of one pass.
	struct InputActions::Evaluation {
		const Plan &Map;
		ActionView &View;
		uint64_t Tick;
		// The end of that tick, in simulation time.
		double Now;
		Edge Cause;
		uint32_t &NextOrder;
		// Whether something here needs another look next tick.
		bool Busy = false;

		// One control as one binding sees it.
		struct Reading {
			ActionValue Value;
			// Whether the control is used, whoever may see it.
			bool Raw = false;
			// Whether another context or the interface has it.
			bool Hidden = false;
		};

		// What one binding gives its action.
		struct Contribution {
			ActionValue Value;
			ControlId Control;
			uint8_t Performed = 0;
			bool On = false;
			bool Ongoing = false;
			bool Cancelled = false;
		};

		Reading ReadPart(uint16_t control, uint8_t entry, bool whileProcessed) const {
			Reading reading;
			if (control == NO_INDEX) return reading;
			const ControlDescription *row = Map.Controls[control].Row;
			reading.Value = row != nullptr && row->IsRelative() ? View.Motion[control] : View.Levels[control];
			if (View.Tapped[control] != 0) reading.Value = ActionValue::Of(true);
			reading.Raw = reading.Value.Magnitude() >= RELEASE_LEVEL;
			const uint8_t taken = View.Consumed[control];
			reading.Hidden =
				(taken != 0 && taken != entry + 1) || (View.Processed[control] != 0 && !whileProcessed);
			return reading;
		}

		// Whether a modifier that is up counts as held, for a person who may let go of
		// it early.
		bool Kept(uint16_t control) {
			const uint16_t place = Map.Controls[control].Modifier;
			if (place == NO_INDEX) return false;
			const ModifierState &state = View.Modifiers[place];
			if (state.Stuck) return true;
			if (state.LeftAt < 0.0) return false;
			if (state.Used) return true;
			// Two sums of the same steps may differ in the last digits.
			if (Now - state.LeftAt > Map.ChordSeconds + 1e-6) return false;
			// It ends by itself, so somebody has to look.
			Busy = true;
			return true;
		}

		bool ModifiersHeld(const PlanBinding &binding, uint8_t entry) {
			const std::span<const uint16_t> wanted = ModifiersOf(Map, binding);
			for (const uint16_t control : wanted) {
				const Reading reading = ReadPart(control, entry, binding.WhileProcessed);
				if (reading.Hidden || control == NO_INDEX || (!reading.Raw && !Kept(control))) return false;
			}
			if (!binding.Exact) return true;
			return std::ranges::none_of(Map.KeyboardModifiers, [&](uint16_t control) {
				if (control == NO_INDEX || (!View.Levels[control].AsBoolean() && !Kept(control)))
					return false;
				// A binding to Shift itself does not forbid it.
				const auto own = std::span(Map.Parts).subspan(binding.FirstPart, binding.PartCount);
				return std::ranges::count(wanted, control) == 0 && std::ranges::count(own, control) == 0;
			});
		}

		// Marks the modifiers of a chord that is on.
		void UseModifiers(const PlanBinding &binding) {
			if (View.Modifiers.empty()) return;
			for (const uint16_t control : ModifiersOf(Map, binding)) {
				if (control != NO_INDEX) View.Modifiers[Map.Controls[control].Modifier].Used = true;
			}
		}

		// One direction less its opposite.
		float Opposed(
			const std::array<Reading, 6> &parts,
			const uint16_t *controls,
			size_t positive,
			size_t negative,
			bool latest
		) const {
			const float ahead = parts[positive].Value.AsScalar();
			const float back = parts[negative].Value.AsScalar();
			if (latest && ahead > 0.0f && back > 0.0f && controls[positive] != NO_INDEX &&
				controls[negative] != NO_INDEX)
				return View.PressOrder[controls[positive]] > View.PressOrder[controls[negative]] ? ahead
																								 : -back;
			return ahead - back;
		}

		// Moves a sequence on by this pass's press.
		//
		// @return Whether the last step was just made.
		bool StepSequence(const PlanBinding &binding, BindingState &state, uint8_t entry) {
			if (state.Count > 0 && Tick - state.MarkTick > binding.StepTicks) state.Count = 0;
			if (Cause.Cancelling) state.Count = 0;
			if (Cause.Control == NO_INDEX || Cause.Cancelling) return false;
			const std::span<const uint16_t> steps =
				std::span(Map.Parts).subspan(binding.FirstPart, binding.PartCount);
			if (std::ranges::count(steps, Cause.Control) == 0) return false;
			const Reading pressed = ReadPart(Cause.Control, entry, binding.WhileProcessed);
			if (!pressed.Raw) return false;
			if (pressed.Hidden || !ModifiersHeld(binding, entry)) {
				state.Count = 0;
				return false;
			}
			// A step out of turn starts over, and may itself be the first.
			state.Count = steps[state.Count] == Cause.Control ? static_cast<uint8_t>(state.Count + 1)
						  : steps[0] == Cause.Control		  ? uint8_t{1}
															  : uint8_t{0};
			state.MarkTick = Tick;
			if (state.Count < steps.size()) return false;
			state.Count = 0;
			return true;
		}

		// Decides when a level counts.
		void Interact(
			const InteractionDefinition &rule,
			BindingState &state,
			bool level,
			bool cancelled,
			Contribution &out
		) const {
			const bool rose = level && !state.Down;
			const bool fell = !level && state.Down;
			const auto pulse = [&] {
				state.PulseTick = Tick;
				out.Performed++;
			};
			if (rose) state.DownTick = Tick;
			switch (rule.Kind) {
			case InteractionKind::Press:
				out.On = level;
				break;
			case InteractionKind::Release:
				if (fell && !cancelled) pulse();
				out.Ongoing = level;
				break;
			case InteractionKind::Hold:
				out.On = level && Tick - state.DownTick >= rule.Ticks;
				out.Ongoing = level && !out.On;
				break;
			case InteractionKind::Tap: {
				const bool quick = Tick - state.DownTick <= rule.Ticks;
				if (fell && !cancelled && quick) pulse();
				out.Ongoing = level && quick;
				break;
			}
			case InteractionKind::SlowPress:
				if (fell && !cancelled && Tick - state.DownTick > rule.Ticks) pulse();
				out.Ongoing = level;
				break;
			case InteractionKind::MultiTap: {
				if (state.Count > 0 && Tick - state.MarkTick > rule.Ticks && !level) state.Count = 0;
				if (rose && state.Count > 0 && Tick - state.MarkTick > rule.Ticks) state.Count = 0;
				if (fell) {
					const bool quick = !cancelled && Tick - state.DownTick <= rule.Ticks;
					state.Count = quick ? static_cast<uint8_t>(state.Count + 1) : uint8_t{0};
					state.MarkTick = Tick;
					if (state.Count >= rule.Count) {
						state.Count = 0;
						pulse();
					}
				}
				out.Ongoing = level || state.Count > 0;
				break;
			}
			case InteractionKind::Repeat:
				out.On = level;
				if (rose) state.MarkTick = Tick + rule.Ticks;
				if (level && !rose && Tick >= state.MarkTick) {
					state.MarkTick = Tick + rule.IntervalTicks;
					out.Performed++;
				}
				break;
			case InteractionKind::Count:
				break;
			}
			state.Down = level;
			out.On = out.On || (state.PulseTick == Tick && Tick != 0);
		}

		Contribution Contribute(const PlanBinding &binding, ValueKind kind, uint8_t entry) {
			BindingState &state = View.Bindings[static_cast<size_t>(&binding - Map.Bindings.data())];
			Contribution out;
			const uint16_t *controls = Map.Parts.data() + binding.FirstPart;
			const size_t width = std::min<size_t>(binding.PartCount, 6);

			bool raw = false;
			bool hidden = false;
			std::array<Reading, 6> parts;
			if (binding.Shape != BindingShape::Sequence) {
				for (size_t part = 0; part < width; part++) {
					parts[part] = ReadPart(controls[part], entry, binding.WhileProcessed);
					raw = raw || parts[part].Raw;
					if (!parts[part].Hidden) continue;
					hidden = hidden || parts[part].Raw;
					parts[part].Value = ActionValue::Neutral(parts[part].Value.Kind);
				}
			}

			ActionValue value;
			bool stepped = false;
			switch (binding.Shape) {
			case BindingShape::Control:
				value = parts[0].Value;
				break;
			case BindingShape::Axis:
				value = ActionValue::Of(Opposed(parts, controls, 0, 1, binding.LatestWins));
				break;
			case BindingShape::Composite2D:
				value = ActionValue::Of(
					core::Vector2{
						Opposed(parts, controls, 3, 2, binding.LatestWins),
						Opposed(parts, controls, 0, 1, binding.LatestWins)
					}
				);
				break;
			case BindingShape::Composite3D:
				value = ActionValue::Of(
					core::Vector3{
						Opposed(parts, controls, 0, 1, binding.LatestWins),
						Opposed(parts, controls, 2, 3, binding.LatestWins),
						Opposed(parts, controls, 4, 5, binding.LatestWins)
					}
				);
				break;
			case BindingShape::Sequence:
				stepped = StepSequence(binding, state, entry);
				break;
			case BindingShape::Action:
				// Its source was evaluated first.
				value = View.Actions[binding.Source].Value;
				raw = value.Magnitude() >= RELEASE_LEVEL;
				out.Control = View.Actions[binding.Source].Control;
				break;
			case BindingShape::Count:
				break;
			}
			const bool composite =
				binding.Shape == BindingShape::Composite2D || binding.Shape == BindingShape::Composite3D;
			if (const float length = value.Magnitude(); composite && !binding.Unbounded && length > 1.0f)
				value.Frame.Position = value.Frame.Position * (1.0f / length);
			if (binding.ModifierCount > 0 || binding.Exact) {
				if (!ModifiersHeld(binding, entry)) value = ActionValue::Neutral(value.Kind);
			}
			if (value.Kind != ValueKind::Pose && value.Kind != ValueKind::Boolean) {
				for (const PlanProcessor &step :
					 std::span(Map.Processors).subspan(binding.FirstProcessor, binding.ProcessorCount)) {
					Process(Map, step, value, state.Down);
					if (value.Kind == ValueKind::Boolean) break;
				}
			}

			if (binding.Shape == BindingShape::Sequence) {
				if (stepped) {
					SpendModifiers(View, Map, binding);
					state.PulseTick = Tick;
					out.Performed = 1;
				}
				out.On = state.PulseTick == Tick && Tick != 0;
				out.Ongoing = state.Count > 0;
				if (out.On || out.Ongoing) out.Control = Map.Controls[controls[0]].Id;
				value = ActionValue::Of(out.On);
			} else {
				bool level = false;
				if (kind == ValueKind::Boolean) {
					level = value.Kind == ValueKind::Boolean
								? value.AsBoolean()
								: value.Magnitude() >= (state.Down ? RELEASE_LEVEL : PRESS_LEVEL);
					// Held while something else had it, so it must be let go first.
					if (hidden) state.Gated = true;
					if (state.Gated) {
						state.Gated = raw;
						level = level && !raw;
					}
				} else {
					// A stick or a pose has no press to wait for, so it is never gated.
					state.Gated = false;
					value = Cast(value, kind);
					level = value.Magnitude() > 0.0f;
				}
				const bool cancelled = Cause.Cancelling || hidden || state.Gated;
				out.Cancelled = cancelled && state.Down && !level;
				if (level)
					UseModifiers(binding);
				else if (state.Down)
					SpendModifiers(View, Map, binding);
				Interact(binding.Interaction, state, level, cancelled, out);
				if (binding.Shape != BindingShape::Action) {
					for (size_t part = 0; part < width && !out.Control.IsValid(); part++) {
						if (parts[part].Value.Magnitude() > 0.0f)
							out.Control = Map.Controls[controls[part]].Id;
					}
				}
			}
			if (out.On && !state.On) state.ChangedOrder = NextOrder++;
			state.On = out.On;
			out.Value = out.On ? Cast(value, kind) : ActionValue::Neutral(kind);
			Busy = Busy || out.Ongoing || state.Count > 0 || state.PulseTick == Tick ||
				   (binding.Interaction.Kind == InteractionKind::Repeat && state.Down);
			return out;
		}

		void Take(const PlanBinding &binding, uint8_t entry) {
			const size_t count = size_t{binding.PartCount} + binding.ModifierCount;
			for (size_t part = 0; part < count; part++) {
				const uint16_t control = Map.Parts[binding.FirstPart + part];
				if (control == NO_INDEX || View.Consumed[control] != 0) continue;
				if (ReadPart(control, entry, true).Value.Magnitude() > 0.0f ||
					(part >= binding.PartCount && Kept(control)))
					View.Consumed[control] = static_cast<uint8_t>(entry + 1);
			}
		}
	};

	void InputActions::Pass(uint8_t index, bool frame, const Edge &edge) {
		SlotState &slot = Slots[index];
		const Plan &plan = *slot.Compiled;
		ActionView &view = frame ? slot.Frame : slot.Tick;
		Counts.Passes++;
		std::ranges::fill(view.Consumed, uint8_t{0});
		if (!frame) slot.Frame.Settled = false;

		Evaluation run{plan, view, TickNumber, TickEnd, edge, NextOrder};
		for (const uint16_t at : slot.Order) {
			const PlanAction &action = plan.Actions[at];
			ActionState &state = view.Actions[at];
			const uint8_t entry = slot.Entry[at];

			ActionValue total = ActionValue::Neutral(action.Kind);
			uint16_t winner = NO_INDEX;
			ControlId control;
			float greatest = 0.0f;
			uint32_t newest = 0;
			uint8_t performed = 0;
			bool asked = false;
			bool ongoing = false;
			bool cancelled = edge.Cancelling;
			for (uint8_t offset = 0; offset < action.BindingCount; offset++) {
				const auto number = static_cast<uint16_t>(action.FirstBinding + offset);
				const PlanBinding &binding = plan.Bindings[number];
				const Evaluation::Contribution given = run.Contribute(binding, action.Kind, entry);
				performed = Saturated(performed, given.Performed);
				ongoing = ongoing || given.Ongoing;
				cancelled = cancelled || given.Cancelled;
				const bool takes = action.Consume == ConsumeMode::Active
									   ? given.On || given.Ongoing
									   : action.Consume == ConsumeMode::Performed && given.On;
				if (takes) run.Take(binding, entry);
				if (!given.On) {
					if (given.Ongoing && winner == NO_INDEX) control = given.Control;
					continue;
				}
				asked = true;
				const float size = given.Value.Magnitude();
				bool wins = winner == NO_INDEX;
				switch (action.Combine) {
				case Aggregation::Highest:
					wins = wins || size > greatest;
					break;
				case Aggregation::Latest: {
					const uint32_t order = view.Bindings[number].ChangedOrder;
					wins = wins || order > newest;
					if (wins) newest = order;
					break;
				}
				default:
					// A pose cannot be added, so the first one stands.
					if (action.Kind != ValueKind::Pose && winner != NO_INDEX)
						total.Frame.Position = total.Frame.Position + given.Value.Frame.Position;
					if (wins) total = given.Value;
					wins = wins || size > greatest;
					break;
				}
				greatest = std::max(greatest, size);
				if (!wins) continue;
				if (action.Combine != Aggregation::Sum) total = given.Value;
				winner = number;
				control = given.Control;
			}
			if (action.Combine == Aggregation::Sum && action.Kind != ValueKind::Pose) {
				// Two devices together are no faster than one at full travel, while
				// motion, which has no travel, adds up as it is.
				const float length = total.Magnitude();
				const float most = std::max(greatest, 1.0f);
				if (length > most) total.Frame.Position = total.Frame.Position * (most / length);
			}

			bool active = asked && total.Magnitude() > 0.0f;
			if (action.Kind == ValueKind::Boolean) {
				active = asked;
				if (action.Toggled) {
					// Ticks turn it. A frame that saw the same press must not turn it back.
					if (!frame && asked && !state.Asked) state.Latched = !state.Latched;
					state.Asked = asked;
					active = state.Latched;
					performed = 0;
				}
				total = ActionValue::Of(active);
			}

			const ActionPhase before = state.Phase;
			state.Value = total;
			state.Control = control;
			state.Binding = winner;
			state.Phase = active	? ActionPhase::Performed
						  : ongoing ? ActionPhase::Started
									: ActionPhase::Waiting;
			if (frame) continue;

			if (before == ActionPhase::Performed && !active) {
				// Nobody lets go of a pose: its tracking is lost.
				cancelled = cancelled || action.Kind == ValueKind::Pose;
				state.Completed = Saturated(state.Completed, 1);
				Emit(index, action, state, cancelled ? TransitionKind::Cancelled : TransitionKind::Completed);
				if (ongoing) Emit(index, action, state, TransitionKind::Started);
			}
			if (before == ActionPhase::Started && state.Phase == ActionPhase::Waiting)
				Emit(index, action, state, TransitionKind::Cancelled);
			if (before == ActionPhase::Waiting && state.Phase != ActionPhase::Waiting)
				Emit(index, action, state, TransitionKind::Started);
			if (active) {
				const uint32_t times =
					before != ActionPhase::Performed ? std::max<uint32_t>(performed, 1) : uint32_t{performed};
				for (uint32_t time = 0; time < times; time++)
					Emit(index, action, state, TransitionKind::Performed);
				state.Performed = Saturated(state.Performed, times);
			}
		}
		view.Settled = !run.Busy;
	}
}
