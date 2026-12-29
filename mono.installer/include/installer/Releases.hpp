#pragma once

// GitHub release shapes, parsed. No network here: the window fetches the
// JSON through `engine::net::fetch` and hands the text to these functions,
// which keeps the release rules testable against fixtures.
//
// A release may carry a `manifest-<platform>.json` asset naming every component
// archive with its SHA-256. Without one, components are synthesised from
// the archive asset names plus their `.sha256` sidecars, and a component
// whose digest is missing is not offered rather than offered unverified.
//
// @tier L13 · client
// @since v0.29

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace installer {

	// One asset of a GitHub release.
	struct ReleaseAsset {
		std::string Name;
		std::string Url;
		uint64_t Size = 0;
	};

	// The parts of a GitHub release API answer the installer reads.
	struct Release {
		// `v0.29.0`.
		std::string Tag;

		// `0.29.0`, without the leading `v`.
		std::string Version;

		std::vector<ReleaseAsset> Assets;
	};

	// One downloadable component of a release.
	struct ManifestComponent {
		std::string Id;
		std::string Archive;
		std::string Url;
		std::string Sha256;
		uint64_t Size = 0;
		std::vector<std::string> Requires;
	};

	// A parsed `manifest-<platform>.json`, or one synthesised from release assets.
	struct Manifest {
		std::string Version;
		std::string Platform;
		std::string Repo;
		std::string ReleaseTag;
		std::vector<ManifestComponent> Components;
	};

	// Fetch `url` as text. Returns false and fills `error` on failure.
	using TextFetcher = std::function<bool(const std::string &url, std::string &body, std::string &error)>;

	// Parse a GitHub release API answer: one release, or a list whose first
	// entry is taken.
	bool ParseRelease(std::string_view json, Release &out, std::string &error);

	// Parse a `manifest-<platform>.json` asset.
	bool ParseManifest(std::string_view json, Manifest &out, std::string &error);

	// The digest from a `.sha256` sidecar (`<hex>  <filename>`), or empty
	// when the text does not start with a 64-digit hex digest.
	std::string ParseSha256Sidecar(std::string_view text);

	// Synthesise a manifest for `platform` from a release's assets, using
	// `digests` keyed by archive file name. Archives without a digest are
	// skipped; an empty result is an error.
	bool ComponentsFromRelease(const Release &release, std::string_view platform,
							   const std::map<std::string, std::string> &digests, Manifest &out,
							   std::string &error);

	// The manifest asset for a platform. Every platform's build uploads into one
	// release, so the name says which one it describes.
	std::string ManifestName(std::string_view platform);

	// The components a release offers for `platform`: from its manifest, or from
	// the archives' digest sidecars when it has none.
	bool LoadManifest(const Release &release, std::string_view platform, const TextFetcher &fetch, Manifest &out,
					  std::string &error);

	// Parse the tag names from a `releases` list answer, in the order the
	// API returned them (newest first). An empty list is a refusal, not a
	// result: a repository with no releases has nothing to select.
	bool ParseReleaseTags(std::string_view json, std::vector<std::string> &tags, std::string &error);

	// The API URL for the latest release of `owner/name`, as a list of one. Not
	// `/releases/latest`, which leaves out prereleases and answers 404 for a
	// repository that has published nothing else.
	std::string LatestReleaseUrl(std::string_view repo);

	// The API URL for one tagged release of `owner/name`.
	std::string ReleaseUrl(std::string_view repo, std::string_view tag);

	// The API URL listing the releases of `owner/name`.
	std::string ReleasesUrl(std::string_view repo);

	// The direct download URL of an asset in a tagged release.
	std::string DownloadUrl(std::string_view repo, std::string_view tag, std::string_view asset);
}
