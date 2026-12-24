#include "Json.hpp"

#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/InputActions.hpp>
#include <engine/inputactions/Trace.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace engine::inputactions {

	using namespace json;

	namespace {
		// A trace holds a control's level as the hardware has it, so nothing in it is
		// larger than a screen or a fast hand.
		constexpr float MAXIMUM_LEVEL = 1e6f;

		std::optional<float> LevelOf(const Json &value) {
			const double number = value.is_number() ? value.get<double>() : NAN;
			if (!std::isfinite(number) || std::abs(number) > MAXIMUM_LEVEL) return std::nullopt;
			return static_cast<float>(number);
		}

		// A value of the kind its control has.
		std::optional<ActionValue> ValueOf(const Json &value, ValueKind kind) {
			if (kind == ValueKind::Boolean) {
				if (!value.is_boolean()) return std::nullopt;
				return ActionValue::Of(value.get<bool>());
			}
			if (kind == ValueKind::Scalar) {
				const std::optional<float> level = LevelOf(value);
				return level ? std::optional(ActionValue::Of(*level)) : std::nullopt;
			}
			if (kind != ValueKind::Vector2 || !value.is_array() || value.size() != 2) return std::nullopt;
			const std::optional<float> x = LevelOf(value[0]);
			const std::optional<float> y = LevelOf(value[1]);
			if (!x || !y) return std::nullopt;
			return ActionValue::Of(core::Vector2{*x, *y});
		}
	}

	InputTrace CaptureTrace(const InputActions &actions, uint8_t slot) {
		InputTrace trace;
		trace.Map = SignatureOf(actions.Map());

		struct Held {
			DeviceHandle Device;
			ControlId Control;
			bool operator==(const Held &) const = default;
		};
		std::vector<Held> held;
		const std::vector<TracedEvent> &events = actions.Trace();
		const uint64_t written = actions.TraceWritten();
		const uint64_t count = std::min<uint64_t>(events.size(), written);
		std::optional<uint64_t> first;
		uint64_t tick = 0;
		const auto say = [&](ControlId control, const ActionValue &value) {
			if (!first) first = tick;
			const uint64_t since = tick - *first;
			if (since > MAXIMUM_TRACE_TICKS || trace.Steps.size() >= MAXIMUM_TRACE_ROWS) return;
			trace.Steps.push_back({static_cast<uint32_t>(since), PathOf(control), value});
		};
		for (uint64_t back = count; back > 0; back--) {
			const TracedEvent &traced = events[(written - back) % events.size()];
			const PhysicalEvent &event = traced.Event;
			tick = traced.Tick;
			// Everything of a device that left, or of every device.
			if (!event.Control.IsValid()) {
				const bool all = event.Kind == PhysicalEventKind::FocusLost;
				const bool one =
					event.Kind == PhysicalEventKind::Disconnected || event.Kind == PhysicalEventKind::Cancel;
				std::erase_if(held, [&](const Held &row) {
					if (!all && !(one && row.Device == event.Device)) return false;
					say(row.Control, ActionValue::Neutral(DescriptionOf(row.Control)->Kind));
					return true;
				});
				continue;
			}
			const ControlDescription *control = DescriptionOf(event.Control);
			// What a script publishes is the script's to do again.
			if (control == nullptr || traced.Slot != slot) continue;
			const bool typed = control->Device == DeviceKind::Keyboard && traced.Processed;
			if (typed && event.Kind == PhysicalEventKind::Press) continue;

			const Held row{event.Device, event.Control};
			const auto known = std::ranges::find(held, row);
			ActionValue value = event.Value;
			if (event.Kind == PhysicalEventKind::Cancel) value = ActionValue::Neutral(control->Kind);
			if (!control->IsRelative()) {
				const bool level = value.Magnitude() > 0.0f;
				if (!level && known == held.end()) continue;
				if (level && known == held.end()) held.push_back(row);
				if (!level) held.erase(known);
			}
			say(event.Control, value);
		}
		return trace;
	}

	std::optional<InputTrace> ParseTrace(std::string_view source, std::vector<MapIssue> &issues) {
		Reporter report(issues);
		const std::optional<Json> root = ReadJson(source, report);
		if (!root) return std::nullopt;
		if (!root->is_object() || !root->contains("trace")) {
			report.Fail("trace", "is missing, so this is not a trace of input");
			return std::nullopt;
		}
		InputTrace trace;
		uint32_t version = 0;
		Fields fields(*root, "", report);
		fields.Whole("trace", version, 1, InputTrace::VERSION);
		fields.Text("map", trace.Map, MAXIMUM_NAME_BYTES);
		fields.Rows("steps", MAXIMUM_TRACE_ROWS, [&](const Json &row, size_t index) {
			const std::string where = Indexed("steps", index);
			if (!row.is_array() || row.size() != 3 || !row[0].is_number_unsigned() || !row[1].is_string())
				return report.Fail(where, "must be a tick, a control and a value");
			const uint64_t tick = row[0].get<uint64_t>();
			const uint32_t before = trace.Steps.empty() ? 0 : trace.Steps.back().Tick;
			if (tick < before || tick > MAXIMUM_TRACE_TICKS)
				return report.Fail(where, "has a tick before the last one, or past ten minutes");
			const std::string &path = row[1].get_ref<const std::string &>();
			const ControlDescription *control = DescriptionOf(FindControl(path));
			if (control == nullptr) return report.Fail(where, "names no control of a device");
			const std::optional<ActionValue> value = ValueOf(row[2], control->Kind);
			if (!value) return report.Fail(where, "has a value that " + control->Path + " cannot have");
			trace.Steps.push_back({static_cast<uint32_t>(tick), control->Path, *value});
		});
		fields.RefuseTheRest();
		if (report.Fatal) return std::nullopt;
		return trace;
	}

	std::string WriteTrace(const InputTrace &trace) {
		std::string text = "{\n  \"trace\": " + std::to_string(InputTrace::VERSION) +
						   ",\n  \"map\": " + Json(trace.Map).dump() + ",\n  \"steps\": [";
		for (size_t index = 0; index < trace.Steps.size(); index++) {
			const TraceStep &step = trace.Steps[index];
			Json row = Json::array({step.Tick, step.Control});
			const core::Vector2 pair = step.Value.AsVector2();
			if (step.Value.Kind == ValueKind::Boolean)
				row.push_back(step.Value.AsBoolean());
			else if (step.Value.Kind == ValueKind::Scalar)
				row.push_back(Shortest(pair.X));
			else
				row.push_back(Json::array({Shortest(pair.X), Shortest(pair.Y)}));
			text.append(index == 0 ? "\n    " : ",\n    ").append(row.dump());
		}
		return text + "\n  ]\n}\n";
	}
}
