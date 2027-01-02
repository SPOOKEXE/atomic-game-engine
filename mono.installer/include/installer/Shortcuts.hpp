#pragma once

// Desktop shortcuts for installed components.
//
// On Windows a shortcut is a shell link on the user's desktop, and on macOS a
// `.command` file there. On Linux it is an XDG `.desktop` entry in the user's
// applications directory, where a desktop environment puts it in its menu. It
// names the program `ExecutableOf` finds for the component. Creation is opt-in
// per run and never required for the install itself to count as done.
//
// @tier L13 · client
// @since v0.29

#include <filesystem>
#include <string>

namespace installer {

	// The `.desktop` entry text for a component, or empty when the
	// component has no executable at `executable`.
	std::string DesktopEntryContent(
		const std::string &id, const std::string &label, const std::filesystem::path &executable
	);

	// Write the shortcut for one component. Returns false (with `error`)
	// when the executable is missing or the file cannot be written.
	bool InstallDesktopShortcut(
		const std::string &id,
		const std::string &label,
		const std::filesystem::path &executable,
		const std::filesystem::path &applicationsDir,
		std::string &error
	);

	// Delete the shortcut of a catalogue component, if it has one.
	void RemoveDesktopShortcut(const std::string &id, const std::filesystem::path &applicationsDir);

	// Where shortcuts go by default for this user.
	std::filesystem::path DefaultApplicationsDir();

	// Where components go by default: `atomic` in the user's home folder. The same
	// for every copy of the installer, so a newer one finds what an older one did.
	std::filesystem::path DefaultRoot();

	// Whether a component is a program with a window, rather than one that is run
	// from a terminal.
	bool HasWindow(const std::string &id);

	// Start `executable` detached from this process, so it keeps running
	// when the installer exits. The child is not supervised.
	bool LaunchDetached(const std::filesystem::path &executable);
}
