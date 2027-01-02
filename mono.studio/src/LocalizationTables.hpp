#pragma once

// The edits the Localization panel makes to a `LocalizationTable`.
//
// Each is called inside `Universe::Enter` while a Studio recording is open, and
// records the table's whole CSV before and after, so undo restores it exactly.

#include <engine/ecs/Entity.hpp>
#include <engine/gui/LocalizationDocument.hpp>

#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}
namespace engine::world {
	struct WorldId;
}

namespace studio {
	class CommandLog;

	// Every `LocalizationTable` in the world, in path order.
	std::vector<engine::ecs::Entity> LocalizationTablesOf(engine::ecs::Store &store);

	// Creates an empty table under `LocalizationService`.
	//
	// @return A null entity when the world has no such service.
	engine::ecs::Entity
	CreateLocalizationTable(engine::ecs::Store &store, engine::world::WorldId world, CommandLog &commands);

	// Reads a table, changes it and writes it back.
	//
	// @param edit   Changes the rows. False leaves the table as it was.
	// @param report Why a table was not read or written.
	// @return Whether the table changed.
	bool EditLocalizationTable(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity table,
		CommandLog &commands,
		std::string description,
		const std::function<bool(engine::gui::LocalizationDocument &)> &edit,
		engine::gui::DocumentReport &report
	);

	// Adds a row for every message the world's labels show and the table lacks:
	// the label's `LocalizationKey` when it has one, and its text otherwise. The
	// row's context is where the label is. So are the display names and categories of the
	// actions in the project's input action maps.
	//
	// Left out are labels that do not localize and texts with no letter in them.
	//
	// @return How many rows were added.
	size_t CaptureLabelText(engine::ecs::Store &store, engine::gui::LocalizationDocument &document);

	// Reads or writes one CSV file.
	//@{
	bool ReadLocalizationFile(
		const std::filesystem::path &path,
		engine::gui::LocalizationDocument &document,
		engine::gui::DocumentReport &report
	);
	bool WriteLocalizationFile(
		const std::filesystem::path &path,
		const engine::gui::LocalizationDocument &document,
		engine::gui::DocumentReport &report
	);
	//@}
}
