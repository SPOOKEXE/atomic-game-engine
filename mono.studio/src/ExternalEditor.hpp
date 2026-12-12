#pragma once

// Private file bridge behind Studio's external source-editor integration.

#include <string>
#include <studio/Editor.hpp>
#include <vector>

namespace studio {
	const char *Describe(ExternalEditorKind kind);
	std::optional<ExternalEditorKind> ExternalEditorKindOf(std::string_view text);

	// Where a script is staged: `<root>/<world>/<name>.<extension>`, with every
	// part reduced to characters that cannot climb out of `root`.
	std::filesystem::path ExternalDocumentPath(
		const std::filesystem::path &root,
		std::string_view world,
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
	// with no executable. VS Code also opens `folder`, when given, as its
	// workspace; a Custom template names it as `{folder}`.
	std::vector<std::string> ExternalEditorCommand(
		const ExternalEditorSettings &settings,
		const std::filesystem::path &path,
		int line,
		int column,
		const std::filesystem::path &folder = {}
	);

	// Opens `path` in the selected editor, at `line` and `column` where the
	// editor takes them, inside `folder` where it opens one. Studio does not
	// own the launched process.
	bool LaunchExternalEditor(
		const ExternalEditorSettings &settings,
		const std::filesystem::path &path,
		std::string &error,
		int line = 1,
		int column = 1,
		const std::filesystem::path &folder = {}
	);

	// Removes a staged document, and its world's folder once that is empty,
	// then clears `document`.
	void ReleaseExternalDocument(ExternalDocument &document);
}
