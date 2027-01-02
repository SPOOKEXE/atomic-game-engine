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
// The downloader is injected: `Download.hpp` has the real one, and tests use a
// function that copies local files.
// Archives are SHA-256 verified before extraction and extracted safely;
// see `Archives.hpp`.
//
// @tier L13 · client
// @since v0.29

#include <filesystem>
#include <functional>
#include <installer/Download.hpp>
#include <installer/Releases.hpp>
#include <map>
#include <string>
#include <vector>

namespace installer {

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
	// one; it may be empty. What was installed before stays in place until its
	// replacement is whole, and comes back when the exchange fails.
	bool Install(
		const Manifest &manifest,
		const std::vector<std::string> &selected,
		const std::filesystem::path &root,
		const Downloader &downloader,
		const std::function<void(const std::string &)> &progress,
		std::string &error
	);

	// One component next to what a release offers, in words: `Not installed`,
	// `Installed 0.28.0`, `Installed 0.27.0, can change to 0.28.0`. `manifest` may be null.
	std::string DescribeComponent(const InstallState &state, const Manifest *manifest, const std::string &id);

	// What `manifest` offers for `id`, or nullptr.
	const ManifestComponent *FindOffer(const Manifest &manifest, const std::string &id);

	// Remove components from `root` and from the state. Returns how many
	// component folders were actually removed.
	bool Uninstall(
		const std::filesystem::path &root,
		const std::vector<std::string> &ids,
		size_t &removed,
		std::string &error
	);
}
