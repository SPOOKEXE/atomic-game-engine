#pragma once

// What can be installed, and what the names people type mean.
//
// The installer is a window over this table plus a download and an
// extraction. Nothing here talks to the network or the filesystem beyond
// naming a platform, which is what makes the selection rules testable
// without a release to fetch.
//
// `runtime` is the RPGMV-style bundle: the client and the front door,
// installed once and then able to run any game folder exported against
// them. `cdn` is deliberately one program with no examples and no shared
// assets, so a host that only serves content stays small.
//
// @tier L13 · client
// @since v0.29

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace installer {

	// One installable program.
	struct Component {
		// Stable id used in archive names and in the install state.
		std::string Id;

		// The words on the checkbox.
		std::string Label;

		// One line under the checkbox: what the component is for.
		std::string Blurb;

		// Other components that must be installed first, in order.
		std::vector<std::string> Requires;
	};

	// Every component the installer offers, in display order.
	std::vector<Component> Components();

	// The component with this id, or nullptr.
	const Component *Find(std::string_view id);

	// The platform label release archives are named with, for this machine:
	// `windows-x86_64`, `macos-arm64` or `linux-x86_64`.
	std::string DetectPlatform();

	// The archive extension for a platform: `zip` on Windows, `tar.gz`
	// elsewhere. This matches `scripts/package-components.sh`.
	std::string ArchiveExtension(std::string_view platform);

	// The archive file name for a component of a release version.
	std::string ArchiveName(std::string_view id, std::string_view version, std::string_view platform);

	// Expand bundle aliases (`runtime`) into concrete component ids.
	// Unknown names pass through unchanged so `Resolve` can report them.
	std::vector<std::string> ExpandBundles(const std::vector<std::string> &selected);

	// Resolve a selection into components, dependencies first.
	//
	// @param[out] resolved The components to install, dependencies first.
	// @param[out] error Why nothing resolved: an unknown id, a cycle.
	// @return False when the selection cannot be resolved.
	bool Resolve(const std::vector<std::string> &selected, std::vector<Component> &resolved, std::string &error);
}
