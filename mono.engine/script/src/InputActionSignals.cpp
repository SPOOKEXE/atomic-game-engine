#include "InputActionLayer.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/inputactions/Names.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/script/InputActionSignals.hpp>
#include <engine/script/Signals.hpp>

#include <algorithm>
#include <string>
#include <utility>

namespace engine::script {
	namespace {
		using inputactions::ActionTransition;
		using inputactions::InputActions;
		using inputactions::TransitionKind;
		using inputactions::ValueKind;
	}

	ScriptValue InputText(std::string_view value) {
		ScriptValue out(ValueTag::String);
		out.Text = value;
		return out;
	}

	ScriptValue InputNumber(double value) {
		ScriptValue out(ValueTag::Number);
		out.Number = value;
		return out;
	}

	ScriptValue InputTruth(bool value) {
		ScriptValue out(value ? ValueTag::True : ValueTag::False);
		out.Boolean = value;
		return out;
	}

	ScriptValue InputTexts(const std::vector<std::string> &values) {
		ScriptValue out(ValueTag::Array);
		for (const std::string &value : values)
			out.Items.push_back(InputText(value));
		return out;
	}

	std::string InputActionLayer(uint64_t runtimeIdentity) {
		return std::string(inputactions::RUNTIME_LAYER) + " " + std::to_string(runtimeIdentity);
	}

	ScriptValue InputActionValue(const inputactions::ActionValue &value) {
		switch (value.Kind) {
		case ValueKind::Boolean:
			return InputTruth(value.AsBoolean());
		case ValueKind::Scalar:
			return InputNumber(value.AsScalar());
		case ValueKind::Vector2:
			return ScriptValue::Of(value.AsVector2());
		case ValueKind::Vector3: {
			ScriptValue out(ValueTag::Vector3);
			out.Vector = value.AsVector3();
			return out;
		}
		default:
			break;
		}
		if (!value.PositionValid && !value.OrientationValid) return {};
		ScriptValue out(ValueTag::CFrame);
		out.Frame = value.Frame;
		return out;
	}

	ScriptValue LocalPlayerNumber(uint8_t slot) {
		return slot == inputactions::NO_SLOT ? ScriptValue() : InputNumber(slot + 1.0);
	}

	ScriptValue RebindRecord(const inputactions::RebindSession &session) {
		ScriptValue conflicts(ValueTag::Array);
		for (const inputactions::BindingConflict &conflict : session.Conflicts) {
			ScriptValue row(ValueTag::Map);
			row.Entries = {
				{"Control", InputText(conflict.Control)},
				{"Action", InputText(conflict.OtherAction)},
				{"Binding", InputText(conflict.OtherBinding)},
			};
			conflicts.Items.push_back(std::move(row));
		}
		ScriptValue out(ValueTag::Map);
		out.Entries = {
			{"State", InputText(Describe(session.Phase))},
			{"Action", InputText(session.Action)},
			{"Binding", InputText(session.Binding)},
			{"Part", InputNumber(session.Part + 1.0)},
			{"Control", InputText(session.Captured)},
			{"Modifiers", InputTexts(session.Modifiers)},
			{"Model", InputText(session.Model)},
			{"Conflicts", std::move(conflicts)},
		};
		return out;
	}

	ScriptValue InputDeviceRecord(const inputactions::DeviceRecord &device) {
		ScriptValue out(ValueTag::Map);
		out.Entries = {
			{"Id", InputNumber(InputDeviceNumber(device.Handle))},
			{"Kind", InputText(Describe(device.Kind))},
			{"Name", InputText(device.DisplayName)},
			{"Model", InputText(ModelOf(device))},
			{"Player", LocalPlayerNumber(device.Slot)},
			{"Buttons", InputNumber(device.ButtonCount)},
			{"Axes", InputNumber(device.AxisCount)},
			{"Hats", InputNumber(device.HatCount)},
			{"Rumble", InputTruth(device.Can(inputactions::DeviceCapability::Rumble))},
			{"TriggerRumble", InputTruth(device.Can(inputactions::DeviceCapability::TriggerRumble))},
		};
		if (device.BatteryPercent >= 0)
			out.Entries.emplace_back("Battery", InputNumber(device.BatteryPercent));
		return out;
	}

	core::Name InputActionSignal(std::string_view action, TransitionKind kind) {
		return core::Name(std::string(Describe(kind)) + ":" + std::string(action));
	}

	InputActionCursor FirstInputActionNews(const ecs::Store &store) {
		InputActionCursor cursor;
		const InputActions *actions = inputactions::ActionsOf(store);
		if (actions == nullptr) return cursor;
		cursor.Transitions = actions->Transitions().Written;
		cursor.Notices = actions->Notices().Written;
		cursor.Map = actions->MapRevision();
		for (uint8_t slot = 0; slot < inputactions::MAXIMUM_SLOTS; slot++) {
			const inputactions::SlotState *state = actions->Slot(slot);
			if (state == nullptr) continue;
			cursor.Profiles[slot] = state->ProfileRevision;
			cursor.Models[slot] = state->ModelRevision;
			cursor.Rebinds[slot] = state->Rebind.Revision;
		}
		return cursor;
	}

	std::vector<InputActionNews>
	TakeInputActionNews(ecs::Store &store, const SignalTable &signals, InputActionCursor &cursor) {
		std::vector<InputActionNews> news;
		const InputActions *actions = inputactions::ActionsOf(store);
		if (actions == nullptr) return news;
		const InputActionCursor heard = std::exchange(cursor, FirstInputActionNews(store));
		if (!signals.Connected(SignalKind::InputAction, ecs::NULL_ENTITY)) return news;
		cursor.Names = inputactions::InputNames(store).Revision();

		// Prompts first, so a handler of a press reads the new ones.
		bool rebound = heard.Map != cursor.Map || (heard.Names != 0 && heard.Names != cursor.Names);
		for (size_t slot = 0; slot < cursor.Profiles.size(); slot++)
			rebound = rebound || heard.Profiles[slot] != cursor.Profiles[slot] ||
					  heard.Models[slot] != cursor.Models[slot];
		if (rebound) news.push_back({core::Name("BindingsChanged"), {}});

		const auto &notices = actions->Notices();
		for (uint64_t at = std::max(heard.Notices, notices.Oldest()); at < notices.Written; at++) {
			const inputactions::DeviceNotice &notice = notices.At(at);
			const inputactions::DeviceRecord &record = actions->Devices().At(notice.Device.Index);
			// The place may have a new device by now, which this is not about.
			if (record.Handle != notice.Device) continue;
			constexpr std::array NAMES{"DeviceAssigned", "DeviceUnassigned", "DeviceActivated"};
			news.push_back(
				{core::Name(NAMES[static_cast<size_t>(notice.Change)]),
				 {InputDeviceRecord(record), LocalPlayerNumber(notice.Slot)}}
			);
		}

		constexpr std::array NAMES{
			"ActionStarted", "ActionPerformed", "ActionChanged", "ActionCompleted", "ActionCancelled"
		};
		static_assert(NAMES.size() == static_cast<size_t>(TransitionKind::Count));
		const auto &transitions = actions->Transitions();
		for (uint64_t at = std::max(heard.Transitions, transitions.Oldest()); at < transitions.Written;
			 at++) {
			const ActionTransition &happened = transitions.At(at);
			const ScriptValue value = InputActionValue(happened.Value);
			const ScriptValue player = LocalPlayerNumber(happened.Slot);
			news.push_back(
				{core::Name(NAMES[static_cast<size_t>(happened.Kind)]),
				 {InputText(happened.Action.Text()), value, player}}
			);
			news.push_back({InputActionSignal(happened.Action.Text(), happened.Kind), {value, player}});
		}

		for (uint8_t slot = 0; slot < inputactions::MAXIMUM_SLOTS; slot++) {
			const inputactions::SlotState *state = actions->Slot(slot);
			if (state != nullptr && heard.Rebinds[slot] != cursor.Rebinds[slot])
				news.push_back(
					{core::Name("RebindChanged"), {RebindRecord(state->Rebind), LocalPlayerNumber(slot)}}
				);
		}
		return news;
	}
}
