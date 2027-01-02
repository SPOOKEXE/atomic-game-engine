#pragma once

// Desktop shortcuts for installed components.
//
// On Windows a shortcut is a shell link on the user's desktop. Elsewhere it is
// an XDG `.desktop` entry: on Linux in the user's applications directory, where
// a desktop environment picks it up, and on macOS in `~/.atomic/shortcuts`. It
// names the program `ExecutableOf` finds for the component. Creation is opt-in per run and never required for the
// install itself to count as done.
//
// @tier L13 · client
// @since v0.29

#include <filesystem>
#include <string>

namespace installer {

	// The `.desktop` entry text for a component, or empty when the
	// component has no executable at `executable`.
	std::string DesktopEntryContent(const std::string &id, const std::string &label,
									const std::filesystem::path &executable);

	// Write the shortcut for one component. Returns false (with `error`)
	// when the executable is missing or the file cannot be written. The file is
	// `Atomic <label>.lnk` on Windows and `atomic-<id>.desktop` elsewhere.
	bool InstallDesktopShortcut(const std::string &id, const std::string &label,
								const std::filesystem::path &executable, const std::filesystem::path &applicationsDir,
								std::string &error);

	// Where shortcuts go by default for this user.
	std::filesystem::path DefaultApplicationsDir();

	// Start `executable` detached from this process, so it keeps running
	// when the installer exits. The child is not supervised: this is the
	// "open on exit" hand-off, not a service.
	bool LaunchDetached(const std::filesystem::path &executable);
}
