#pragma once

// Desktop shortcuts for installed components.
//
// A shortcut is an XDG `.desktop` entry naming the staged executable at
// `<root>/<component>/<component>`. On Linux it lands in the user's
// applications directory so a desktop environment picks it up; elsewhere
// it is written under `<root>/shortcuts/` where the user can drop it on
// the desktop. Creation is opt-in per run and never required for the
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
	// when the executable is missing or the file cannot be written.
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
