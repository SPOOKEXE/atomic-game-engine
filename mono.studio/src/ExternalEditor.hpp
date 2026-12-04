#pragma once

// Private file bridge behind Studio's external source-editor integration.

#include <studio/Editor.hpp>

#include <string>
#include <vector>

namespace studio {
	const char *Describe(ExternalEditorKind kind);
	std::optional<ExternalEditorKind> ExternalEditorKindOf(std::string_view text);

	std::filesystem::path ExternalDocumentPath(
		const std::filesystem::path &root,
		std::string_view world,
		uint64_t instance,
		std::string_view name,
		std::string_view extension
	);

	bool StageExternalDocument(
		const std::filesystem::path &path,
		std::string_view text,
		ExternalDocument &document,
		std::string &error
	);

	enum class ExternalRefresh { Unchanged, Reloaded, Conflict, Failed };

	ExternalRefresh RefreshExternalDocument(
		ExternalDocument &document,
		std::string_view current,
		std::string &reloaded,
		std::string &error,
		bool force = false
	);

	bool AcceptExternalDocument(ExternalDocument &document, std::string &text, std::string &error);
	bool KeepStudioDocument(ExternalDocument &document, std::string_view text, std::string &error);
	// The command line that opens `path` at a 1-based `line` and `column` in
	// the selected editor, executable first. Empty for `System`, which goes
	// through the platform's file association instead, and for a Custom editor
	// with no executable.
	std::vector<std::string> ExternalEditorCommand(
		const ExternalEditorSettings &settings, const std::filesystem::path &path, int line, int column
	);

	// Opens `path` in the selected editor, at `line` and `column` where the
	// editor takes them. Studio does not own the launched process.
	bool LaunchExternalEditor(
		const ExternalEditorSettings &settings,
		const std::filesystem::path &path,
		std::string &error,
		int line = 1,
		int column = 1
	);

	// Removes a staged document and the slot folder `StageExternalDocument`
	// reserved for it, then clears `document`.
	void ReleaseExternalDocument(ExternalDocument &document);
}
