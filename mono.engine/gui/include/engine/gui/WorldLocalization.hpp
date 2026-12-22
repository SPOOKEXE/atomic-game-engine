#pragma once

// The message catalogue of one world, built from its `LocalizationTable`s.
//
// A table counts when it is under `LocalizationService` or `ReplicatedStorage`.
// `LocalizationService` is read second, so it wins a message both hold, and
// inside one of them the table found last wins. A table named by a
// `RootLocalizationTable` counts wherever it is, for the labels under the
// element that names it.
//
// @tier L7 · shared
// @since v0.27

#include <engine/ecs/Entity.hpp>
#include <engine/gui/Localization.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::gui {

	// Resource: a world's catalogue and what it was built from. Derived from the
	// tables, so it is never saved or replicated.
	struct LocalizationCache {
		// The translations. Shared, so copying the resource copies no text.
		std::shared_ptr<const LocalizationCatalogue> Catalogue;
		// The store versions at the last check.
		uint64_t Versions = 0;
		// The tables, where they are and what they hold.
		uint64_t Tables = 0;
	};

	// The world's catalogue, rebuilt only when a table, its place in the tree or
	// a `RootLocalizationTable` changed.
	//
	// A table whose CSV does not decode is left out with one warning. The others
	// still count.
	//
	// @return Valid until the next call.
	const LocalizationCatalogue &WorldLocalization(ecs::Store &store);

	// The tables every label in the world reads, in the order they are applied.
	std::vector<ecs::Entity> LocalizationTables(const ecs::Store &store);

	// The CSV and source locale of a `LocalizationTable`, decoded.
	//
	// @param out          Replaced only when the CSV is accepted.
	// @param sourceLocale Receives the table's source locale.
	// @return Whether `table` is a table and its CSV is valid.
	bool ReadLocalizationTable(
		const ecs::Store &store,
		ecs::Entity table,
		LocalizationDocument &out,
		std::string &sourceLocale,
		DocumentReport &report
	);

	// Writes a document into a table as CSV.
	//
	// @return Whether `table` took it: a table, writable here, within
	//         `LocalizationDocument::MAXIMUM_CSV_BYTES`.
	bool WriteLocalizationTable(ecs::Store &store, ecs::Entity table, const LocalizationDocument &document);
}
