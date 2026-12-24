#pragma once

// The edits the Input Actions panel makes to an `InputActionMap`, and what it reads
// out of a world that is being played. None of it draws.
//
// The world edits are called inside `Universe::Enter` while a Studio recording is
// open, and record the map's whole source before and after.

#include <engine/ecs/Entity.hpp>
#include <engine/inputactions/InputActions.hpp>
#include <engine/inputactions/Map.hpp>
#include <engine/inputactions/Profile.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}
namespace engine::world {
	struct WorldId;
}

namespace studio {
	class CommandLog;

	// --- the asset -------------------------------------------------------------

	// Creates a map with no rows under `ReplicatedStorage`.
	//
	// @return A null entity when the world has no such service.
	engine::ecs::Entity
	CreateInputActionMap(engine::ecs::Store &store, engine::world::WorldId world, CommandLog &commands);

	// Reads a map's rows.
	//
	// @return False, with the reasons, when its source is not a map.
	bool ReadInputActionMap(
		engine::ecs::Store &store,
		engine::ecs::Entity instance,
		engine::inputactions::MapDefinition &map,
		std::vector<engine::inputactions::MapIssue> &issues
	);

	// Reads a map, changes it and writes it back, when what comes out is a map.
	//
	// @param edit Changes the rows. False leaves the map as it was. A source that is
	//             not a map comes in as an empty one only when `replace` is set.
	// @return Whether the map changed.
	bool EditInputActionMap(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity instance,
		CommandLog &commands,
		std::string description,
		const std::function<bool(engine::inputactions::MapDefinition &)> &edit,
		std::vector<engine::inputactions::MapIssue> &issues,
		bool replace = false
	);

	// Gives an action another name everywhere the map says it, and keeps the old one as
	// an alias so that saved bindings follow.
	//
	// @return False when the new name is taken or is not one.
	bool RenameAction(engine::inputactions::MapDefinition &map, std::string_view from, std::string_view to);

	// Takes an action away, and the join rule that asked for it.
	bool RemoveAction(engine::inputactions::MapDefinition &map, std::string_view name);

	// The actions a join rule can ask for.
	std::vector<std::string> JoinActions(const engine::inputactions::MapDefinition &map);

	// The same for a context, which has no aliases: profiles never name one.
	bool RenameContext(engine::inputactions::MapDefinition &map, std::string_view from, std::string_view to);

	// Takes a context away, and out of every action that was live in it. An action left
	// with none is live in the default one.
	bool RemoveContext(engine::inputactions::MapDefinition &map, std::string_view name);

	// A name like `base` that is not taken: `Action`, `Action2`.
	std::string FreeName(std::string_view base, const std::function<bool(std::string_view)> &taken);

	// Gives a binding another shape and keeps the controls that still have a place. One
	// that would be left with no control starts from the space bar.
	//
	// @param action The action whose value it takes, for `BindingShape::Action`.
	void ReshapeBinding(
		engine::inputactions::BindingDefinition &binding,
		engine::inputactions::BindingShape shape,
		std::string_view action = {}
	);

	// Puts another control at one part of a binding. Its scheme follows the control,
	// unless the author named one of their own.
	void
	SetBindingControl(engine::inputactions::BindingDefinition &binding, size_t part, std::string_view path);

	// The action an issue is about, from the path it was reported under, or empty.
	std::string ActionOfIssue(std::string_view where);

	// Reads or writes a map's JSON as a file.
	//@{
	bool ReadInputActionFile(
		const std::filesystem::path &path,
		engine::inputactions::MapDefinition &map,
		std::vector<engine::inputactions::MapIssue> &issues
	);
	bool WriteInputActionFile(
		const std::filesystem::path &path, const engine::inputactions::MapDefinition &map, std::string &error
	);
	//@}

	// Reads a small text file that somebody picked.
	//
	// @return Nothing, with the reason, when it cannot be read or is over `most` bytes.
	std::optional<std::string> ReadPickedFile(
		const std::filesystem::path &path, size_t most, std::vector<engine::inputactions::MapIssue> &issues
	);

	// Writes one, whole or not at all.
	bool WritePickedFile(const std::filesystem::path &path, std::string_view text, std::string &error);

	// How many pairs of bindings share a control where one context is live, by the scheme
	// of the control: a row for each context that has any, a column for each scheme.
	struct ConflictTable {
		// The pairs of one cell.
		struct Cell {
			size_t Hard = 0;
			size_t Soft = 0;
		};
		std::vector<std::string> Contexts;
		std::vector<std::string> Schemes;
		// `Contexts.size()` rows of `Schemes.size()`.
		std::vector<Cell> Cells;
		// The cells each conflict is counted in, in the order they were given. A pair that
		// is never live together is in the contexts of both.
		std::vector<std::vector<size_t>> CellsOf;
	};
	ConflictTable ConflictTableOf(
		const engine::inputactions::MapDefinition &map,
		const std::vector<engine::inputactions::BindingConflict> &conflicts
	);

	// --- the monitor -----------------------------------------------------------

	// One action as the live monitor shows it.
	struct ActionMonitorRow {
		std::string Name;
		std::string Kind;
		std::string Value;
		std::string Phase;
		std::string Control;
		std::string Binding;
		// Whether its context is live. An action that is not reads as neutral.
		bool Live = false;
	};

	// One binding a player changed.
	struct ChangedBinding {
		// The model of pad it is kept for, and its name. Empty for every device.
		//@{
		std::string Model;
		std::string Pad;
		//@}
		std::string Action;
		std::string Binding;
		// What a person reads for its controls.
		std::string Controls;
		// Why it plays nothing now, or empty.
		std::string Problem;
	};

	// One line of the event trace.
	struct TraceRow {
		uint64_t Tick = 0;
		std::string Control;
		std::string Event;
		std::string Value;
		// The player, or "nobody".
		std::string Player;
		// What became of it: "bound", "no binding" or "taken by the interface".
		std::string Route;
		// Milliseconds from the event to the end of its tick, empty when it came
		// without a time.
		std::string Waited;
	};

	// One line of percentiles over the events the trace holds.
	struct WaitRow {
		std::string_view Name;
		// Events counted, the 50th, 95th and 99th percentile, and the longest.
		std::array<std::string, 5> Cells;
	};

	// Moves when anything the monitor shows does, so a panel in front of a quiet world
	// writes no text.
	uint64_t MonitorVersion(const engine::inputactions::InputActions &actions, uint8_t slot);

	// The rows, in the map's order.
	//@{
	std::vector<ActionMonitorRow>
	ActionMonitorRows(const engine::inputactions::InputActions &actions, uint8_t slot);
	std::vector<std::string>
	ActiveContextRows(const engine::inputactions::InputActions &actions, uint8_t slot);
	std::vector<std::string> DeviceRows(const engine::inputactions::InputActions &actions);
	std::vector<ChangedBinding>
	ChangedBindings(const engine::inputactions::InputActions &actions, uint8_t slot);
	// The newest first.
	std::vector<TraceRow> TraceRows(const engine::inputactions::InputActions &actions, size_t most);
	// How long the traced events waited: until a tick could take them, and until the end
	// of the time that tick stands for.
	std::array<WaitRow, 2> WaitRows(const engine::inputactions::InputActions &actions);
	// What was dropped or refused, as "name count", leaving out the zeroes.
	std::string CounterText(const engine::inputactions::InputCounters &counters);
	//@}

	// A value as a person reads it: "on", "0.52", "0.10, -0.98".
	std::string ShowValue(const engine::inputactions::ActionValue &value);
}
