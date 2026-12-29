#pragma once

// Text and file helpers that the Roblox importer's source files share.

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace studio {
	// ASCII lower case, for names that must compare without case.
	std::string Lowercase(std::string_view text);

	// Whether `text` holds `filter` in any case. An empty filter matches all.
	bool ContainsFolded(std::string_view text, std::string_view filter);

	// Reads a whole file. False with the reason in `error`.
	bool ReadBytes(const std::filesystem::path &path, std::vector<std::byte> &out, std::string &error);

	// Whether a name can be a file name on every system Rojo runs on, and is no
	// name Rojo gives a meaning of its own.
	bool IsPortableRojoName(std::string_view name);
}
