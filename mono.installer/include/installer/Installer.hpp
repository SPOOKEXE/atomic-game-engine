#pragma once

// Install and remove components under one root, recording what is there.
//
// Layout is the staged-tree contract the launcher already relies on:
// `<root>/<component>/<component>`, so a runtime installed here and a
// launcher installed beside it find each other with no configuration.
// State lives in `<root>/.atomic-install.json` and is written after each
// component lands, so a failed download never records a component that is
// not there.
//
// The downloader is injected: the window uses `MakeFetchDownloader`
// (engine::net::fetch), and tests use a function that copies local files.
// Archives are SHA-256 verified before extraction and extracted safely;
// see `Archives.hpp`.
//
// @tier L13 · client
// @since v0.29

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include <installer/Releases.hpp>

namespace installer {

	// Download `url` to `dest`. Returns false and fills `error` on failure.
	using Downloader = std::function<bool(const std::string &url, const std::filesystem::path &dest, std::string &error)>;

	// What the install state records about one component.
	struct InstalledRecord {
		std::string Version;
		std::string Platform;
		std::string Archive;
		std::string Sha256;
	};

	// The parsed install state file.
	struct InstallState {
		std::string Version;
		std::string Platform;
		std::map<std::string, InstalledRecord> Components;
	};

	// Load `<root>/.atomic-install.json`. A missing file is an empty state.
	bool LoadState(const std::filesystem::path &root, InstallState &out, std::string &error);

	// Write the state atomically (temp file, then rename).
	bool SaveState(const std::filesystem::path &root, const InstallState &state, std::string &error);

	// Install `selected` (plus their dependencies) from `manifest` into
	// `root`. `progress` is called with a human-readable step before each
	// component; it may be empty.
	bool Install(const Manifest &manifest, const std::vector<std::string> &selected,
				 const std::filesystem::path &root, const Downloader &downloader,
				 const std::function<void(const std::string &)> &progress, std::string &error);

	// Remove components from `root` and from the state. Returns how many
	// component folders were actually removed.
	bool Uninstall(const std::filesystem::path &root, const std::vector<std::string> &ids, size_t &removed,
				   std::string &error);

	// A downloader over `engine::net::fetch`, trusting the operating
	// system's certificate roots. Raises the answer limits so component
	// archives of several hundred megabytes fit in one answer.
	Downloader MakeFetchDownloader();
}
