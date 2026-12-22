#pragma once

// One localization table as rows and columns, and the CSV it is stored in.
//
// A row is a message and a column is a locale, which is the sheet a translator
// is sent. A `LocalizationTable` instance stores the CSV text; a script, the
// Studio grid and the catalogue all go through this document to read or change
// it, so there is one parser and one writer.
//
// Two headers are read:
//
//     Key,Source,Context,Example,fr,pt-BR      what is written back
//     locale,key,text                          one translation per line
//
// @tier L7 · shared
// @since v0.27

#include <engine/gui/Document.hpp>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace engine::gui {

	// One message and its translations.
	struct LocalizationRow {
		// What code names the message by. Empty for a row found by `Source` alone.
		std::string Key;
		// The text as authored, in the table's source locale.
		std::string Source;
		// Where the text appears, for whoever translates it.
		std::string Context;
		// The text with its arguments filled in, for whoever translates it.
		std::string Example;
		// One cell for each of `LocalizationDocument::Locales`. Empty is missing.
		std::vector<std::string> Values;

		// `Key`, or `Source` when there is none. No two rows of one table share it.
		std::string_view Id() const {
			return Key.empty() ? std::string_view(Source) : std::string_view(Key);
		}
	};

	// A whole table. Every function here keeps `Values` the length of `Locales`
	// and refuses a change past the limits, leaving the document as it was.
	struct LocalizationDocument {
		// Most rows in one table.
		static constexpr size_t MAXIMUM_ROWS = 16384;
		// Most locale columns in one table.
		static constexpr size_t MAXIMUM_LOCALES = 64;
		// Longest key, in bytes.
		static constexpr size_t MAXIMUM_KEY_BYTES = 256;
		// Longest source, translation, context or example, in bytes.
		static constexpr size_t MAXIMUM_TEXT_BYTES = 4096;
		// Largest CSV read or written, in bytes.
		static constexpr size_t MAXIMUM_CSV_BYTES = 4u * 1024u * 1024u;

		// Canonical locale tags, in column order.
		std::vector<std::string> Locales;
		// Messages, in authored order.
		std::vector<LocalizationRow> Rows;

		// The column of a locale, or `Locales.size()` when there is none.
		size_t Column(std::string_view locale) const;
		// The row with this id, or null.
		LocalizationRow *Find(std::string_view id);
		const LocalizationRow *Find(std::string_view id) const;

		// Adds a column, or finds the one already there.
		//
		// @param locale Any spelling `core::NormalizeLocale` accepts.
		// @return Whether the document has the column now.
		bool AddLocale(std::string_view locale);
		// Removes a column and every translation in it.
		bool RemoveLocale(std::string_view locale);

		// Adds a row, or changes the source, context and example of the one with
		// the same id. Translations already there stay.
		bool SetRow(
			std::string_view key,
			std::string_view source,
			std::string_view context = {},
			std::string_view example = {}
		);
		// Renames a row's key. Refused when another row has that id.
		bool RenameRow(std::string_view id, std::string_view key);
		// Writes one cell, adding the column when it is new. An empty text
		// removes the translation.
		bool SetValue(std::string_view id, std::string_view locale, std::string_view text);
		// Removes a row and its translations.
		bool RemoveRow(std::string_view id);
	};

	// Reads either CSV form. An empty text is an empty table.
	//
	// @param source RFC 4180 text, with or without a byte order mark.
	// @param out    Replaced only when the whole text is accepted.
	// @param report Why not, with the line each problem is on.
	bool DecodeLocalizationCsv(std::string_view source, LocalizationDocument &out, DocumentReport &report);

	// Writes `Key,Source,Context,Example` and one column per locale. Reading the
	// result gives back an equal document.
	std::string EncodeLocalizationCsv(const LocalizationDocument &document);
}
