#include "InputActionMaps.hpp"

#include "TextValues.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/inputactions/World.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <studio/Commands.hpp>
#include <system_error>
#include <utility>

namespace studio {
	namespace {
		using engine::core::Name;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::Store;
		using namespace engine::inputactions;

		bool IsMap(const Store &store, Entity instance) {
			const engine::ecs::ClassId wanted = engine::ecs::Classes::Find(Name(MAP_CLASS));
			return wanted.IsValid() && store.IsA(instance, wanted);
		}

		template <class Row> void Rename(std::vector<Row> &rows, std::string_view from, std::string_view to) {
			for (Row &row : rows) {
				if (row.Name == from) row.Name = to;
			}
		}

		std::string Player(uint8_t slot) {
			return slot == NO_SLOT ? std::string("nobody") : std::to_string(slot + 1);
		}

		std::string Milliseconds(double seconds) {
			char text[24];
			(void)std::snprintf(text, sizeof(text), "%.1f ms", seconds * 1000.0);
			return text;
		}

		std::string_view DescribeEvent(PhysicalEventKind kind) {
			switch (kind) {
			case PhysicalEventKind::Press:
				return "press";
			case PhysicalEventKind::Release:
				return "release";
			case PhysicalEventKind::Value:
				return "value";
			case PhysicalEventKind::Motion:
				return "motion";
			case PhysicalEventKind::Connected:
				return "connected";
			case PhysicalEventKind::Disconnected:
				return "disconnected";
			case PhysicalEventKind::Cancel:
				return "cancel";
			case PhysicalEventKind::FocusLost:
				return "focus lost";
			case PhysicalEventKind::FocusGained:
				return "focus gained";
			}
			return "";
		}
	}

	// --- the asset -------------------------------------------------------------

	Entity CreateInputActionMap(Store &store, engine::world::WorldId world, CommandLog &commands) {
		const engine::ecs::ClassId type = engine::ecs::Classes::Find(Name(MAP_CLASS));
		const Entity root = store.FindFirstRoot("ReplicatedStorage");
		if (!type.IsValid() || root == NULL_ENTITY) return NULL_ENTITY;
		const Entity instance = store.CreateInstance(type, MAP_CLASS);
		if (instance == NULL_ENTITY) return NULL_ENTITY;
		MapDefinition map;
		// A name of the project's own, so that its players' changes are not kept under
		// the engine's.
		map.Name = std::string(store.Name());
		std::vector<MapIssue> ignored;
		std::string source = NormalizeMap(map, ignored) ? WriteMap(map) : std::string();
		if (source.empty() || !store.SetParent(instance, root) ||
			!store.SetProperty(instance, Name("Value"), &source, sizeof(source))) {
			store.DestroyInstance(instance);
			return NULL_ENTITY;
		}
		commands.RecordCreate(store, world, instance, "Create an input action map");
		return instance;
	}

	bool
	ReadInputActionMap(Store &store, Entity instance, MapDefinition &map, std::vector<MapIssue> &issues) {
		issues.clear();
		std::string source;
		if (!store.Alive(instance) || !IsMap(store, instance) ||
			!store.GetProperty(instance, Name("Value"), &source, sizeof(source))) {
			issues.push_back({"", "the map is gone", true});
			return false;
		}
		// What was just inserted from the Explorer has no text yet, and is no mistake.
		if (source.empty()) {
			map = {};
			return NormalizeMap(map, issues);
		}
		std::optional<MapDefinition> read = ParseMap(source, issues);
		if (read) map = std::move(*read);
		return read.has_value();
	}

	bool EditInputActionMap(
		Store &store,
		engine::world::WorldId world,
		Entity instance,
		CommandLog &commands,
		std::string description,
		const std::function<bool(MapDefinition &)> &edit,
		std::vector<MapIssue> &issues,
		bool replace
	) {
		MapDefinition map;
		if (!ReadInputActionMap(store, instance, map, issues)) {
			if (!replace || !store.Alive(instance) || !IsMap(store, instance)) return false;
			map = {};
		}
		issues.clear();
		if (!edit(map) || !NormalizeMap(map, issues)) return false;
		bool changed = false;
		if (!WriteTextValue(store, world, instance, commands, std::move(description), WriteMap(map), changed))
			issues.push_back({"", "the map could not be written", true});
		return changed;
	}

	bool RenameAction(MapDefinition &map, std::string_view from, std::string_view to) {
		ActionDefinition *action = map.FindAction(from);
		if (action == nullptr || !IsValidName(to) || map.FindAction(to) != nullptr) return false;
		// Nobody else may go by the name, or a saved binding would have two homes.
		for (const ActionDefinition &other : map.Actions) {
			if (&other != action && std::ranges::count(other.Aliases, to) != 0) return false;
		}
		const std::string old(from);
		std::erase(action->Aliases, std::string(to));
		if (action->Aliases.size() < MAXIMUM_ALIASES) action->Aliases.push_back(old);
		action->Name = to;
		if (map.Join && map.Join->Action == old) map.Join->Action = to;
		for (engine::inputactions::TouchControlDefinition &control : map.Touch)
			if (control.Action == old) control.Action = to;
		for (ActionDefinition &other : map.Actions) {
			for (BindingDefinition &binding : other.Bindings) {
				if (binding.Shape == BindingShape::Action)
					std::ranges::replace(binding.Controls, old, std::string(to));
			}
		}
		return true;
	}

	bool RemoveAction(MapDefinition &map, std::string_view name) {
		const std::string gone(name);
		if (std::erase_if(map.Actions, [&](const ActionDefinition &row) { return row.Name == gone; }) == 0)
			return false;
		if (map.Join && map.Join->Action == gone) map.Join.reset();
		return true;
	}

	std::vector<std::string> JoinActions(const MapDefinition &map) {
		std::vector<std::string> names;
		for (const ActionDefinition &action : map.Actions) {
			if (std::ranges::any_of(action.Bindings, IsJoinBinding)) names.push_back(action.Name);
		}
		return names;
	}

	bool RenameContext(MapDefinition &map, std::string_view from, std::string_view to) {
		if (map.FindContext(from) == nullptr || !IsValidName(to) || map.FindContext(to) != nullptr)
			return false;
		const std::string old(from);
		Rename(map.Contexts, old, to);
		for (ActionDefinition &action : map.Actions)
			std::ranges::replace(action.Contexts, old, std::string(to));
		return true;
	}

	bool RemoveContext(MapDefinition &map, std::string_view name) {
		const std::string old(name);
		if (std::erase_if(map.Contexts, [&](const ContextDefinition &row) { return row.Name == old; }) == 0)
			return false;
		for (ActionDefinition &action : map.Actions)
			std::erase(action.Contexts, old);
		return true;
	}

	std::string FreeName(std::string_view base, const std::function<bool(std::string_view)> &taken) {
		std::string name(base);
		for (size_t count = 2; taken(name); count++)
			name = std::string(base) + std::to_string(count);
		return name;
	}

	void ReshapeBinding(BindingDefinition &binding, BindingShape shape, std::string_view action) {
		if (binding.Shape == shape) return;
		// An action's name is not a control, whichever way it goes.
		if (binding.Shape == BindingShape::Action || shape == BindingShape::Action) binding.Controls.clear();
		binding.Shape = shape;
		const size_t parts = PartCountOf(shape);
		if (parts != 0) binding.Controls.resize(parts);
		if (binding.Controls.empty()) binding.Controls.emplace_back();
		if (shape == BindingShape::Action)
			binding.Controls[0] = action;
		else if (std::ranges::all_of(binding.Controls, &std::string::empty))
			SetBindingControl(binding, 0, "keyboard/space");
	}

	void SetBindingControl(BindingDefinition &binding, size_t part, std::string_view path) {
		if (part >= binding.Controls.size()) return;
		binding.Controls[part] = path;
		constexpr std::array<std::string_view, 5> OWN{"KeyboardMouse", "Gamepad", "Touch", "Pen", "Virtual"};
		if (std::ranges::count(OWN, binding.Scheme) != 0) binding.Scheme.clear();
	}

	std::string ActionOfIssue(std::string_view where) {
		constexpr std::string_view START = "actions.";
		if (!where.starts_with(START)) return {};
		where.remove_prefix(START.size());
		return std::string(where.substr(0, where.find_first_of(".[")));
	}

	std::optional<std::string>
	ReadPickedFile(const std::filesystem::path &path, size_t most, std::vector<MapIssue> &issues) {
		std::ifstream input(path, std::ios::binary);
		std::string text(most + 1, '\0');
		input.read(text.data(), static_cast<std::streamsize>(text.size()));
		if (!input.is_open() || input.bad()) {
			issues.push_back({path.string(), "could not be read", true});
			return std::nullopt;
		}
		text.resize(static_cast<size_t>(input.gcount()));
		if (text.size() <= most) return text;
		issues.push_back({path.string(), "is larger than " + std::to_string(most) + " bytes", true});
		return std::nullopt;
	}

	bool WritePickedFile(const std::filesystem::path &path, std::string_view text, std::string &error) {
		std::filesystem::path temporary = path;
		temporary += ".tmp";
		std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
		output << text;
		output.close();
		std::error_code failure;
		if (output) std::filesystem::rename(temporary, path, failure);
		if (output && !failure) return true;
		std::filesystem::remove(temporary, failure);
		error = "could not write " + path.string();
		return false;
	}

	bool ReadInputActionFile(
		const std::filesystem::path &path, MapDefinition &map, std::vector<MapIssue> &issues
	) {
		issues.clear();
		const std::optional<std::string> text = ReadPickedFile(path, MAXIMUM_MAP_BYTES, issues);
		std::optional<MapDefinition> read = text ? ParseMap(*text, issues) : std::nullopt;
		if (read) map = std::move(*read);
		return read.has_value();
	}

	bool
	WriteInputActionFile(const std::filesystem::path &path, const MapDefinition &map, std::string &error) {
		return WritePickedFile(path, WriteMap(map), error);
	}

	ConflictTable ConflictTableOf(const MapDefinition &map, const std::vector<BindingConflict> &conflicts) {
		// Where a pair meets, and with what.
		struct Meeting {
			std::vector<std::string> Contexts;
			std::string Scheme;
		};
		std::vector<Meeting> meetings;
		std::vector<std::string> met;
		ConflictTable table;
		const auto add = [](std::vector<std::string> &names, const std::string &name) {
			if (std::ranges::count(names, name) == 0) names.push_back(name);
		};
		for (const BindingConflict &conflict : conflicts) {
			Meeting &meeting = meetings.emplace_back();
			const ActionDefinition *one = map.FindAction(conflict.Action);
			const ActionDefinition *other = map.FindAction(conflict.OtherAction);
			if (one == nullptr || other == nullptr) continue;
			std::ranges::copy_if(
				one->Contexts, std::back_inserter(meeting.Contexts), [other](const std::string &name) {
					return std::ranges::count(other->Contexts, name) != 0;
				}
			);
			if (meeting.Contexts.empty()) {
				meeting.Contexts = one->Contexts;
				for (const std::string &name : other->Contexts)
					add(meeting.Contexts, name);
			}
			const auto binding = std::ranges::find(one->Bindings, conflict.Binding, &BindingDefinition::Id);
			if (binding != one->Bindings.end()) meeting.Scheme = binding->Scheme;
			for (const std::string &name : meeting.Contexts)
				add(met, name);
			add(table.Schemes, meeting.Scheme);
		}
		// Contexts in the map's order, which is how the map tab lists them.
		for (const ContextDefinition &context : map.Contexts) {
			if (std::ranges::count(met, context.Name) != 0) table.Contexts.push_back(context.Name);
		}
		std::ranges::sort(table.Schemes);
		table.Cells.resize(table.Contexts.size() * table.Schemes.size());
		for (size_t index = 0; index < meetings.size(); index++) {
			std::vector<size_t> &cells = table.CellsOf.emplace_back();
			const auto scheme = std::ranges::find(table.Schemes, meetings[index].Scheme);
			for (const std::string &name : meetings[index].Contexts) {
				const auto context = std::ranges::find(table.Contexts, name);
				if (context == table.Contexts.end()) continue;
				const size_t cell =
					static_cast<size_t>(context - table.Contexts.begin()) * table.Schemes.size() +
					static_cast<size_t>(scheme - table.Schemes.begin());
				(conflicts[index].Hard ? table.Cells[cell].Hard : table.Cells[cell].Soft)++;
				cells.push_back(cell);
			}
		}
		return table;
	}

	// --- the monitor -----------------------------------------------------------

	std::string ShowValue(const ActionValue &value) {
		const engine::core::Vector3 &at = value.Frame.Position;
		char text[96];
		switch (value.Kind) {
		case ValueKind::Boolean:
			return value.AsBoolean() ? "on" : "off";
		case ValueKind::Scalar:
			(void)std::snprintf(text, sizeof(text), "%.2f", static_cast<double>(at.X));
			return text;
		case ValueKind::Vector2:
			(void)std::snprintf(
				text, sizeof(text), "%.2f, %.2f", static_cast<double>(at.X), static_cast<double>(at.Y)
			);
			return text;
		case ValueKind::Pose:
			if (!value.PositionValid) return value.OrientationValid ? "turned only" : "lost";
			[[fallthrough]];
		default:
			(void)std::snprintf(
				text,
				sizeof(text),
				"%.2f, %.2f, %.2f",
				static_cast<double>(at.X),
				static_cast<double>(at.Y),
				static_cast<double>(at.Z)
			);
			return text;
		}
	}

	uint64_t MonitorVersion(const InputActions &actions, uint8_t slot) {
		const InputCounters &counts = actions.Counters();
		const SlotState *state = actions.Slot(slot);
		uint64_t version = 0xcbf29ce484222325ull;
		for (const uint64_t part :
			 {counts.Passes,
			  counts.Events,
			  counts.Stale + counts.Refused + counts.Overflows + counts.OverLimit + counts.Released,
			  uint64_t{counts.HighWater},
			  actions.Transitions().Written,
			  actions.Notices().Written,
			  actions.TraceWritten(),
			  uint64_t{actions.MapRevision()},
			  uint64_t{actions.CalibrationRevision()},
			  uint64_t{slot},
			  state == nullptr ? uint64_t{0} : uint64_t{state->ProfileRevision} + 1,
			  state == nullptr ? uint64_t{0} : uint64_t{state->Rebind.Revision},
			  uint64_t{actions.Devices().ConnectedCount()}})
			version = (version ^ part) * 0x100000001b3ull;
		return version;
	}

	std::vector<ActionMonitorRow> ActionMonitorRows(const InputActions &actions, uint8_t slot) {
		std::vector<ActionMonitorRow> rows;
		const SlotState *state = actions.Slot(slot);
		if (state == nullptr) return rows;
		const auto live = [&](const ActionDefinition &action) {
			return std::ranges::any_of(state->Live, [&](const ContextEntry &entry) {
				return std::ranges::count(action.Contexts, entry.Name.Text()) != 0;
			});
		};
		for (const ActionDefinition &action : actions.Map().Actions) {
			const ActionReading now = actions.ReadTick(slot, Name(action.Name));
			rows.push_back(
				{action.Name,
				 std::string(Describe(action.Kind)),
				 ShowValue(now.Value),
				 std::string(Describe(now.Phase)),
				 now.Control.IsValid() ? PathOf(now.Control) : std::string(),
				 std::string(now.Binding),
				 live(action)}
			);
		}
		return rows;
	}

	std::vector<std::string> ActiveContextRows(const InputActions &actions, uint8_t slot) {
		std::vector<std::string> rows;
		const SlotState *state = actions.Slot(slot);
		if (state == nullptr) return rows;
		for (const ContextEntry &entry : state->Live) {
			std::string row = std::string(entry.Name.Text()) + "  " + std::to_string(entry.Priority);
			if (entry.Token != 0)
				row += "  pushed by " + (entry.OwnerName.empty() ? std::string("a script") : entry.OwnerName);
			rows.push_back(std::move(row));
		}
		return rows;
	}

	std::vector<ChangedBinding> ChangedBindings(const InputActions &actions, uint8_t slot) {
		std::vector<ChangedBinding> rows;
		const SlotState *state = actions.Slot(slot);
		if (state == nullptr) return rows;
		// The orphans are of the profile as it counts on the pad in use, so a row that is
		// kept for another model, or that one kept for this model hides, has none.
		const InputProfile counts = state->Profile.For(state->Model);
		const auto add = [&](const std::vector<BindingOverride> &overrides, const PadProfile *pad) {
			for (const BindingOverride &changed : overrides) {
				BindingDefinition shown;
				shown.Controls = changed.Controls;
				shown.Modifiers = changed.Modifiers;
				ChangedBinding row{{}, {}, changed.Action, changed.Binding, DisplayOf(shown), {}};
				if (row.Controls.empty()) row.Controls = "unbound";
				if (pad != nullptr) {
					row.Model = pad->Model;
					row.Pad = pad->Name.empty() ? pad->Model : pad->Name;
				}
				const auto orphan = std::ranges::find_if(state->Orphans, [&](const OrphanedOverride &one) {
					return one.Index < counts.Overrides.size() && counts.Overrides[one.Index] == changed;
				});
				if (orphan != state->Orphans.end()) row.Problem = orphan->Reason;
				rows.push_back(std::move(row));
			}
		};
		add(state->Profile.Overrides, nullptr);
		for (const PadProfile &pad : state->Profile.Pads)
			add(pad.Overrides, &pad);
		return rows;
	}

	std::vector<std::string> DeviceRows(const InputActions &actions) {
		std::vector<std::string> rows;
		for (const DeviceRecord &device : actions.Devices().All()) {
			if (!device.Connected) continue;
			std::string row = std::string(Describe(device.Kind)) + "  " + device.DisplayName + "  player " +
							  Player(device.Slot);
			const std::string model = ModelOf(device);
			if (!model.empty()) row += "  model " + model;
			if (std::ranges::count(actions.Calibrations(), model, &PadCalibration::Model) != 0)
				row += "  calibrated";
			if (device.BatteryPercent >= 0) row += "  " + std::to_string(device.BatteryPercent) + "%";
			rows.push_back(std::move(row));
		}
		return rows;
	}

	std::vector<TraceRow> TraceRows(const InputActions &actions, size_t most) {
		std::vector<TraceRow> rows;
		const std::vector<TracedEvent> &held = actions.Trace();
		const uint64_t written = actions.TraceWritten();
		const size_t count = std::min<size_t>({most, held.size(), static_cast<size_t>(written)});
		for (size_t back = 1; back <= count; back++) {
			const TracedEvent &traced = held[(written - back) % held.size()];
			const PhysicalEvent &event = traced.Event;
			const bool valued =
				event.Kind == PhysicalEventKind::Value || event.Kind == PhysicalEventKind::Motion;
			const DeviceRecord *device = actions.Devices().Find(event.Device);
			std::string from = event.Control.IsValid() ? PathOf(event.Control)
							   : device != nullptr	   ? device->DisplayName
													   : std::string();
			rows.push_back(
				{traced.Tick,
				 std::move(from),
				 std::string(DescribeEvent(event.Kind)),
				 valued ? ShowValue(event.Value) : std::string(),
				 Player(traced.Slot),
				 !event.Control.IsValid() ? ""
				 : traced.Processed		  ? "taken by the interface"
				 : traced.Bound			  ? "bound"
										  : "no binding",
				 traced.WaitedSeconds < 0.0 ? std::string() : Milliseconds(traced.WaitedSeconds)}
			);
		}
		return rows;
	}

	std::array<WaitRow, 2> WaitRows(const InputActions &actions) {
		const auto row = [](std::string_view name, const WaitSpread &spread) {
			WaitRow out{name, {std::to_string(spread.Events)}};
			const std::array waits{spread.P50, spread.P95, spread.P99, spread.Worst};
			for (size_t cell = 0; cell < waits.size() && spread.Events > 0; cell++)
				out.Cells[cell + 1] = Milliseconds(waits[cell]);
			return out;
		};
		const TracedWaits waits = actions.TraceWaits();
		return {row("to its tick", waits.ToTick), row("to the tick's end", waits.ToTickEnd)};
	}

	std::string CounterText(const InputCounters &counters) {
		std::string text;
		const auto add = [&text](std::string_view name, uint64_t count) {
			if (count == 0) return;
			if (!text.empty()) text += "  ";
			text += std::string(name) + " " + std::to_string(count);
		};
		add("events", counters.Events);
		add("passes", counters.Passes);
		add("most waiting", counters.HighWater);
		add("stale", counters.Stale);
		add("refused", counters.Refused);
		add("overflows", counters.Overflows);
		add("over a limit", counters.OverLimit);
		add("taken back", counters.Released);
		return text;
	}
}
