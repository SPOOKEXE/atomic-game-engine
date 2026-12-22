#pragma once

// What the Localization panel remembers between frames. The tables themselves
// are always read from the world.

#include <engine/ecs/Entity.hpp>
#include <engine/gui/LocalizationDocument.hpp>

#include <cstdint>
#include <string>

namespace studio {
	struct LocalizationPanel {
		// The table shown, or a null entity for the first one.
		engine::ecs::Entity Table;

		// `Table` decoded, kept while nothing it is made of changed.
		engine::gui::LocalizationDocument Document;
		engine::gui::DocumentReport Report;
		uint64_t Store = 0;
		engine::ecs::Entity Decoded;
		uint64_t Version = 0;

		// The cell being typed in, as row id and column, and its text.
		std::string DraftRow;
		int DraftColumn = -1;
		std::string Draft;

		std::string Filter;
		bool OnlyMissing = false;
		std::string NewText;
		std::string NewLocale;
		std::string ImportPath;
		std::string ExportPath;
		std::string Status;
	};
}
