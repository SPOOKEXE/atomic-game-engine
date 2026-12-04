#include "ExternalEditor.hpp"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_misc.h>
#include <SDL3/SDL_process.h>
#include <SDL3/SDL_properties.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <vector>

namespace studio {
	namespace {
		bool
		WriteDocument(const std::filesystem::path &path, const std::string_view text, std::string &error) {
			std::error_code failure;
			std::filesystem::create_directories(path.parent_path(), failure);
			if (failure) {
				error = "could not create " + path.parent_path().string() + ": " + failure.message();
				return false;
			}

			std::ofstream output(path, std::ios::binary | std::ios::trunc);
			if (!output) {
				error = "could not write " + path.string();
				return false;
			}
			output.write(text.data(), static_cast<std::streamsize>(text.size()));
			output.close();
			if (!output) {
				error = "could not finish writing " + path.string();
				return false;
			}
			return true;
		}

		bool ReadDocument(const std::filesystem::path &path, std::string &text, std::string &error) {
			std::ifstream input(path, std::ios::binary);
			if (!input) {
				error = "could not read " + path.string();
				return false;
			}
			std::string contents;
			std::array<char, 8192> buffer;
			for (;;) {
				input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
				contents.append(buffer.data(), static_cast<size_t>(input.gcount()));
				if (input.bad() || (input.fail() && !input.eof())) {
					error = "could not finish reading " + path.string();
					return false;
				}
				if (input.eof()) break;
			}
			text = std::move(contents);
			return true;
		}

		std::string SafePart(const std::string_view text, const std::string_view fallback) {
			std::string safe;
			safe.reserve(std::min<size_t>(text.size(), 64));
			for (const unsigned char character : text) {
				if (safe.size() >= 64) {
					break;
				}
				safe.push_back(
					std::isalnum(character) || character == '-' || character == '_'
						? static_cast<char>(character)
						: '_'
				);
			}
			return safe.empty() ? std::string(fallback) : safe;
		}

		std::string FileUrl(const std::filesystem::path &path) {
			const std::string source = std::filesystem::absolute(path).generic_string();
			constexpr std::array<char, 16> HEX{
				'0',
				'1',
				'2',
				'3',
				'4',
				'5',
				'6',
				'7',
				'8',
				'9',
				'A',
				'B',
				'C',
				'D',
				'E',
				'F',
			};
			std::string url = source.starts_with('/') ? "file://" : "file:///";
			for (const unsigned char character : source) {
				if (std::isalnum(character) || character == '/' || character == ':' || character == '-' ||
					character == '_' || character == '.') {
					url.push_back(static_cast<char>(character));
					continue;
				}
				url.push_back('%');
				url.push_back(HEX[character >> 4u]);
				url.push_back(HEX[character & 0x0fu]);
			}
			return url;
		}
	}

	const char *Describe(const ExternalEditorKind kind) {
		switch (kind) {
		case ExternalEditorKind::System:
			return "System default";
		case ExternalEditorKind::VisualStudioCode:
			return "Visual Studio Code";
		case ExternalEditorKind::Notepad:
			return "Notepad";
		case ExternalEditorKind::Custom:
			return "Custom";
		case ExternalEditorKind::Zed:
			return "Zed";
		case ExternalEditorKind::SublimeText:
			return "Sublime Text";
		}
		return "System default";
	}

	std::optional<ExternalEditorKind> ExternalEditorKindOf(const std::string_view text) {
		for (size_t index = 0; index < EXTERNAL_EDITOR_KIND_COUNT; index++) {
			const auto candidate = static_cast<ExternalEditorKind>(index);
			if (text == Describe(candidate)) {
				return candidate;
			}
		}
		return std::nullopt;
	}

	std::filesystem::path ExternalDocumentPath(
		const std::filesystem::path &root,
		const std::string_view world,
		const std::string_view name,
		const std::string_view extension
	) {
		return root / SafePart(world, "World") /
			   (SafePart(name, "Source") + "." + SafePart(extension, "txt"));
	}

	bool StageExternalDocument(
		const std::filesystem::path &path,
		const std::string_view text,
		ExternalDocument &document,
		std::string &error
	) {
		error.clear();
		if (path.empty() || !path.has_filename()) {
			error = "external document path names no file";
			return false;
		}

		std::filesystem::path staged = path;
		bool claimed = false;
		if (!document.Active() || path != document.Path) {
			std::error_code failure;
			std::filesystem::create_directories(path.parent_path(), failure);
			if (failure) {
				error = "could not create " + path.parent_path().string() + ": " + failure.message();
				return false;
			}
			// Claim the name by creating the file exclusively, so two tabs or two
			// Studio processes holding scripts with one name never truncate each
			// other's draft: the second becomes `Name-2`, then `Name-3`.
			const std::string stem = path.stem().string();
			const std::string extension = path.extension().string();
			for (int attempt = 1;; attempt++) {
				staged =
					path.parent_path() / (attempt == 1 ? path.filename().string()
													   : stem + "-" + std::to_string(attempt) + extension);
				if (std::FILE *file = std::fopen(staged.string().c_str(), "wx"); file != nullptr) {
					std::fclose(file);
					claimed = true;
					break;
				}
				if (!std::filesystem::exists(staged, failure) || attempt >= 1000) {
					error = "could not create " + staged.string();
					return false;
				}
			}
		}

		if (!WriteDocument(staged, text, error)) {
			if (claimed) {
				std::error_code ignored;
				std::filesystem::remove(staged, ignored);
			}
			return false;
		}
		std::error_code failure;
		const auto written = std::filesystem::last_write_time(staged, failure);
		if (failure) {
			error = "could not inspect " + staged.string() + ": " + failure.message();
			if (claimed) {
				std::error_code ignored;
				std::filesystem::remove(staged, ignored);
			}
			return false;
		}
		document.Path = staged;
		document.Baseline.assign(text);
		document.Written = written;
		document.Conflict = false;
		std::string{}.swap(document.ConflictingText);
		return true;
	}

	ExternalRefresh RefreshExternalDocument(
		ExternalDocument &document,
		const std::string_view current,
		std::string &reloaded,
		std::string &error,
		bool force
	) {
		error.clear();
		reloaded.clear();
		if (!document.Active()) {
			return ExternalRefresh::Unchanged;
		}

		std::error_code failure;
		const auto written = std::filesystem::last_write_time(document.Path, failure);
		if (failure) {
			error = "could not inspect " + document.Path.string() + ": " + failure.message();
			return ExternalRefresh::Failed;
		}
		if (!force && written == document.Written &&
			(!document.Conflict || (current != document.ConflictingText && current != document.Baseline))) {
			return document.Conflict ? ExternalRefresh::Conflict : ExternalRefresh::Unchanged;
		}

		std::string external;
		if (!ReadDocument(document.Path, external, error)) {
			return ExternalRefresh::Failed;
		}
		document.Written = written;
		if (external == document.Baseline) {
			document.Conflict = false;
			std::string{}.swap(document.ConflictingText);
			return ExternalRefresh::Unchanged;
		}
		if (document.Conflict && current == external) {
			document.Baseline = std::move(external);
			document.Conflict = false;
			std::string{}.swap(document.ConflictingText);
			return ExternalRefresh::Unchanged;
		}
		if (current != document.Baseline && current != external) {
			document.ConflictingText = std::move(external);
			document.Conflict = true;
			return ExternalRefresh::Conflict;
		}

		document.Baseline = external;
		document.Conflict = false;
		std::string{}.swap(document.ConflictingText);
		reloaded = std::move(external);
		return ExternalRefresh::Reloaded;
	}

	bool AcceptExternalDocument(ExternalDocument &document, std::string &text, std::string &error) {
		std::string external;
		if (!document.Active() || !ReadDocument(document.Path, external, error)) {
			return false;
		}
		std::error_code failure;
		const auto written = std::filesystem::last_write_time(document.Path, failure);
		if (failure) {
			error = "could not inspect " + document.Path.string() + ": " + failure.message();
			return false;
		}
		text = external;
		document.Baseline = std::move(external);
		document.Written = written;
		document.Conflict = false;
		std::string{}.swap(document.ConflictingText);
		return true;
	}

	bool KeepStudioDocument(ExternalDocument &document, const std::string_view text, std::string &error) {
		return document.Active() && StageExternalDocument(document.Path, text, document, error);
	}

	namespace {
		// Splits an argument template on spaces, keeping double-quoted runs
		// together, and fills in the placeholders word by word so a path with
		// spaces stays one argument.
		std::vector<std::string> ExpandArguments(
			const std::string_view pattern,
			const std::string &file,
			const std::string &folder,
			const int line,
			const int column
		) {
			std::vector<std::string> words;
			std::string word;
			bool quoted = false;
			bool started = false;
			for (const char character : pattern) {
				if (character == '"') {
					quoted = !quoted;
					started = true;
					continue;
				}
				if (character == ' ' && !quoted) {
					if (started) words.push_back(std::move(word));
					word.clear();
					started = false;
					continue;
				}
				word.push_back(character);
				started = true;
			}
			if (started) words.push_back(std::move(word));

			const auto replace = [](std::string &text, const std::string_view key, const std::string &value) {
				for (size_t at = text.find(key); at != std::string::npos;
					 at = text.find(key, at + value.size())) {
					text.replace(at, key.size(), value);
				}
			};
			for (std::string &argument : words) {
				replace(argument, "{file}", file);
				replace(argument, "{folder}", folder);
				replace(argument, "{line}", std::to_string(line));
				replace(argument, "{column}", std::to_string(column));
			}
			return words;
		}
	}

	std::vector<std::string> ExternalEditorCommand(
		const ExternalEditorSettings &settings,
		const std::filesystem::path &path,
		int line,
		int column,
		const std::filesystem::path &folder
	) {
		line = std::max(line, 1);
		column = std::max(column, 1);
		const std::string file = path.string();
		const std::string at = file + ":" + std::to_string(line) + ":" + std::to_string(column);

		std::string executable = settings.Executable;
		switch (settings.Kind) {
		case ExternalEditorKind::System:
			return {};
		case ExternalEditorKind::VisualStudioCode: {
			// The folder opens as the workspace, so every staged script sits in
			// its explorer; VS Code focuses a window that already has it open
			// rather than replacing whatever the author was working on.
			std::vector<std::string> command{executable.empty() ? "code" : executable};
			if (!folder.empty()) command.push_back(folder.string());
			command.emplace_back("--goto");
			command.push_back(at);
			return command;
		}
		case ExternalEditorKind::Notepad:
			return {executable.empty() ? "notepad" : executable, file};
		case ExternalEditorKind::Zed: {
			// Linux packages ship Zed's launcher as `zeditor`; plain `zed` there
			// is usually the ZFS event daemon, which is not something to start.
#if defined(__linux__)
			constexpr const char *ZED = "zeditor";
#else
			constexpr const char *ZED = "zed";
#endif
			return {executable.empty() ? ZED : executable, at};
		}
		case ExternalEditorKind::SublimeText:
			return {executable.empty() ? "subl" : executable, at};
		case ExternalEditorKind::Custom:
			break;
		}
		if (executable.empty()) return {};
		std::vector<std::string> command{executable};
		// Both arms are views: a `"{file}" : Arguments` conditional would make a
		// temporary string and leave the view pointing at freed memory.
		const std::string_view pattern =
			settings.Arguments.empty() ? std::string_view("{file}") : std::string_view(settings.Arguments);
		for (std::string &argument : ExpandArguments(pattern, file, folder.string(), line, column)) {
			command.push_back(std::move(argument));
		}
		return command;
	}

	bool LaunchExternalEditor(
		const ExternalEditorSettings &settings,
		const std::filesystem::path &path,
		std::string &error,
		const int line,
		const int column,
		const std::filesystem::path &folder
	) {
		error.clear();
		if (settings.Kind == ExternalEditorKind::System) {
			if (SDL_OpenURL(FileUrl(path).c_str())) {
				return true;
			}
			error = SDL_GetError();
			return false;
		}

		const std::vector<std::string> owned = ExternalEditorCommand(settings, path, line, column, folder);
		if (owned.empty()) {
			error = "the custom external editor has no executable";
			return false;
		}

		std::vector<const char *> arguments;
		arguments.reserve(owned.size() + 1);
		for (const std::string &argument : owned) {
			arguments.push_back(argument.c_str());
		}
		arguments.push_back(nullptr);

		// In the background, so the editor outlives this handle and its exit is
		// reaped rather than left as a zombie of Studio. Studio watches the
		// staged file and does not own the application's lifetime.
		const SDL_PropertiesID properties = SDL_CreateProperties();
		SDL_SetPointerProperty(properties, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, arguments.data());
		SDL_SetBooleanProperty(properties, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
		SDL_Process *process = SDL_CreateProcessWithProperties(properties);
		SDL_DestroyProperties(properties);
		if (process == nullptr) {
			error = SDL_GetError();
			return false;
		}
		SDL_DestroyProcess(process);
		return true;
	}

	void ReleaseExternalDocument(ExternalDocument &document) {
		if (document.Active()) {
			std::error_code ignored;
			std::filesystem::remove(document.Path, ignored);
			// The world's folder goes too once nothing else is in it; `remove`
			// refuses a folder that is not empty, which is the check.
			std::filesystem::remove(document.Path.parent_path(), ignored);
		}
		document = {};
	}
}
