#pragma once

// The installer without its window: what `--list`, `--install` and `--remove`
// do, for a machine with no display and for a script.
//
// @tier L13 · client
// @since v0.29

#include <filesystem>
#include <installer/Download.hpp>
#include <string>
#include <vector>

namespace installer {

	// One run without a window.
	struct CommandRequest {
		// `owner/name` on GitHub.
		std::string Repo;

		// The release tag to read. Empty means the newest for the platform.
		std::string Release;

		std::filesystem::path Root;
		std::string Platform;

		// What to do, in this order.
		std::vector<std::string> Remove;
		std::vector<std::string> Install;
		bool List = false;

		// Whether installed components get a shortcut.
		bool Shortcuts = true;
	};

	// Splits `a,b,c`. Empty parts are dropped.
	std::vector<std::string> SplitNames(const std::string &names);

	// Runs the request and prints what it does to standard output.
	//
	// @return The exit code: zero when everything was done.
	int RunCommands(const CommandRequest &request, const Asker &ask);
}
