#pragma once

// GitHub release shapes, parsed. No network here: the window fetches the
// JSON through `engine::net::fetch` and hands the text to these functions,
// which keeps the release rules testable against fixtures.
//
// A release may carry a `manifest-<platform>.json` asset naming every component
// archive with its SHA-256. Without one, components are synthesised from
// the archive asset names plus the digests GitHub or a `.sha256` sidecar gives.
// Releases before v0.28.0 have one archive of everything for each platform, and
// their components are folders in it. A component whose digest is missing is not
// offered rather than offered unverified.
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

		// The SHA-256 GitHub computed when it took the file, or empty.
		std::string Sha256;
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

		// The folder in the archive that holds the component. Empty means the
		// folder named after the component, at the top.
		std::string Folder;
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

	// Parse a GitHub `releases` list, newest first as the API returns it. An
	// empty list is a refusal, not a result: a repository with no releases has
	// nothing to select.
	bool ParseReleases(std::string_view json, std::vector<Release> &out, std::string &error);

	// Whether a release has anything `LoadManifest` could offer for `platform`.
	bool OffersPlatform(const Release &release, std::string_view platform);

	// Parse a `manifest-<platform>.json` asset.
	bool ParseManifest(std::string_view json, Manifest &out, std::string &error);

	// The digest from a `.sha256` sidecar (`<hex>  <filename>`), or empty
	// when the text does not start with a 64-digit hex digest.
	std::string ParseSha256Sidecar(std::string_view text);

	// Synthesise a manifest for `platform` from a release's assets, using
	// `digests` keyed by archive file name and the assets' own. Archives without a
	// digest are skipped, and the archive of everything is used only when no
	// component has its own. An empty result is an error.
	bool ComponentsFromRelease(
		const Release &release,
		std::string_view platform,
		const std::map<std::string, std::string> &digests,
		Manifest &out,
		std::string &error
	);

	// The manifest asset for a platform. Every platform's build uploads into one
	// release, so the name says which one it describes.
	std::string ManifestName(std::string_view platform);

	// The components a release offers for `platform`: from its manifest, or from
	// the archives and their digests when it has none.
	bool LoadManifest(
		const Release &release,
		std::string_view platform,
		const TextFetcher &fetch,
		Manifest &out,
		std::string &error
	);

	// Fetches the releases of `repo` that have something for `platform`, newest
	// first. None at all is a refusal.
	bool FetchReleases(
		const std::string &repo,
		std::string_view platform,
		const TextFetcher &fetch,
		std::vector<Release> &out,
		std::string &error
	);

	// The release with this tag, or nullptr.
	const Release *FindRelease(const std::vector<Release> &releases, std::string_view tag);

	// The API URL listing the releases of `owner/name`, prereleases included.
	std::string ReleasesUrl(std::string_view repo);
}
