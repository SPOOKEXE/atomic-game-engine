#pragma once

// What an importer says about a source: where in the file and why.
//
// @tier L9 · shared

#include <cstdint>
#include <string>

namespace engine::bake {

	// How bad it is. Only an `Error` stops an asset.
	enum class ImportSeverity : uint8_t {
		// Worth knowing, and the result is what the author meant.
		Info,
		// Something the source holds was left out or approximated.
		Warning,
		// The source gave no result.
		Error,
	};

	// The lowercase word a report uses.
	constexpr const char *Describe(ImportSeverity severity) {
		switch (severity) {
		case ImportSeverity::Info:
			return "info";
		case ImportSeverity::Warning:
			return "warning";
		case ImportSeverity::Error:
			break;
		}
		return "error";
	}

	// One finding. The file is the caller's to add: an importer sees bytes.
	struct ImportNote {
		ImportSeverity Severity = ImportSeverity::Error;

		// The object, material, layer or block it is about, as the source spells
		// it. Empty when it is about the whole file.
		std::string Node;

		std::string Reason;

		bool operator==(const ImportNote &) const = default;
	};

	// The note on one line, for a log or a caller that keeps no structure.
	inline std::string Text(const ImportNote &note) {
		return note.Node.empty() ? note.Reason : note.Node + ": " + note.Reason;
	}
}
