#pragma once

// What the Input Actions panel remembers between frames. The maps are always read
// from the world, and the monitor's rows from the world that is being played.

#include "InputActionMaps.hpp"
#include "InputActionTest.hpp"

#include <engine/core/types/Vector2.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/inputactions/Profile.hpp>
#include <engine/world/World.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace studio {
	struct InputActionsPanel {
		// The map shown, or a null entity for the first one.
		engine::ecs::Entity Map;

		// `Map` read, kept while nothing it is made of changed.
		engine::inputactions::MapDefinition Rows;
		std::vector<engine::inputactions::MapIssue> Issues;
		uint64_t Store = 0;
		engine::ecs::Entity Read;
		uint64_t Version = 0;
		bool Readable = false;

		// The pairs of bindings one control drives in `Rows` over the engine's own map.
		std::vector<engine::inputactions::BindingConflict> Conflicts;
		// The same by context and scheme, and the cell the list is narrowed to.
		//@{
		ConflictTable ConflictCells;
		std::optional<size_t> ConflictCell;
		//@}
		std::string Signature;

		// What the detail pane shows: an action or a context.
		std::string Action;
		std::string Context;

		// The field being typed in, and its text.
		std::string DraftField;
		std::string Draft;

		std::string Filter;
		std::string ControlFilter;
		std::string FilePath;
		std::string TracePath;
		std::string Status;

		// The player the monitor, the trace and the profile show.
		uint8_t Slot = 0;
		// The monitor's rows, and what they were made from.
		uint64_t Seen = 0;
		engine::world::WorldId SeenWorld;
		std::vector<ActionMonitorRow> Actions;
		std::vector<std::string> Contexts;
		std::vector<std::string> Devices;
		std::vector<TraceRow> Trace;
		std::array<WaitRow, 2> Waits;
		std::string Counters;
		engine::inputactions::InputProfile Profile;
		std::vector<ChangedBinding> Changed;

		// The world that records its events for this panel, so that closing it stops.
		std::optional<engine::world::WorldId> Tracing;

		// The binding being tested, until its world's view has the focus and takes it.
		//@{
		std::optional<BindingTest> Test;
		engine::world::WorldId TestWorld;
		uint8_t TestFrames = 0;
		//@}

		// The trace file being played, once its world's view has the focus. `TestWorld` and
		// `TestFrames` are the same as a test's: only one of them runs.
		std::optional<TracePlayback> Playback;

		// The Touch tab: the control that is picked, and the screen it is shown on.
		//@{
		std::string TouchControl;
		size_t TouchPreset = 0;
		bool TouchUpright = false;
		// Whether a change is for that sort of screen alone.
		bool TouchOnly = false;
		// Whether the places of the buttons scripts ask for are shown.
		bool TouchButtons = false;
		// From the pointer to the centre of the control it holds, and whether it moved.
		std::optional<engine::core::Vector2> TouchDrag;
		bool TouchDragged = false;
		//@}
	};

	// One change somebody made to the map shown, applied once its world is entered to
	// write.
	struct MapEdit {
		std::string Description;
		std::function<bool(engine::inputactions::MapDefinition &)> Apply;
	};

	// A text field that answers once somebody is done with it.
	//
	// @param id Which field it is, among all of the panel's.
	std::optional<std::string>
	DraftText(InputActionsPanel &panel, const char *label, const std::string &id, const std::string &held);
}
