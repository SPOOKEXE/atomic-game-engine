#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <installer/Releases.hpp>

TEST_SUITE_ID("installer.releases")

using namespace installer;

namespace {
	const char *ReleaseJson = R"({
		"tag_name": "v0.29.0",
		"assets": [
			{"name": "atomic-client-0.29.0-linux-x86_64.tar.gz", "browser_download_url": "https://example.invalid/client.tar.gz", "size": 42},
			{"name": "atomic-client-0.29.0-linux-x86_64.tar.gz.sha256", "browser_download_url": "https://example.invalid/client.sha256", "size": 71},
			{"name": "atomic-cdn-0.29.0-linux-x86_64.tar.gz", "browser_download_url": "https://example.invalid/cdn.tar.gz", "size": 7},
			{"name": "atomic-cdn-0.29.0-linux-x86_64.tar.gz.sha256", "browser_download_url": "https://example.invalid/cdn.sha256", "size": 71},
			{"name": "atomic-client-0.29.0-windows-x86_64.zip", "browser_download_url": "https://example.invalid/client.zip", "size": 42}
		]
	})";

	const std::string DigestA(64, 'a');
	const std::string DigestB(64, 'b');
} // namespace

TEST_CASE("a release parses into a tag and its assets", "[installer]") {
	Release release;
	std::string error;
	REQUIRE(ParseRelease(ReleaseJson, release, error));
	CHECK(release.Tag == "v0.29.0");
	CHECK(release.Version == "0.29.0");
	CHECK(release.Assets.size() == 5);
	CHECK(release.Assets[0].Name == "atomic-client-0.29.0-linux-x86_64.tar.gz");
}

TEST_CASE("a release without a tag is refused", "[installer]") {
	Release release;
	std::string error;
	CHECK_FALSE(ParseRelease(R"({"assets": []})", release, error));
	CHECK_FALSE(error.empty());
}

TEST_CASE("a sha256 sidecar yields its digest", "[installer]") {
	CHECK(ParseSha256Sidecar(DigestA + "  atomic-client.tar.gz\n") == DigestA);
	CHECK(ParseSha256Sidecar("not a digest").empty());
}

TEST_CASE("components come from verified assets for one platform only", "[installer]") {
	Release release;
	std::string error;
	REQUIRE(ParseRelease(ReleaseJson, release, error));
	Manifest manifest;
	const std::map<std::string, std::string> digests{
		{"atomic-client-0.29.0-linux-x86_64.tar.gz", DigestA},
		// The CDN digest is deliberately missing: it must not be offered.
	};
	REQUIRE(ComponentsFromRelease(release, "linux-x86_64", digests, manifest, error));
	REQUIRE(manifest.Components.size() == 1);
	CHECK(manifest.Components[0].Id == "client");
	CHECK(manifest.Components[0].Sha256 == DigestA);
	CHECK(manifest.Version == "0.29.0");
}

TEST_CASE("a manifest parses and rejects a bad digest", "[installer]") {
	std::string error;
	Manifest manifest;
	const std::string good = R"({"version": "0.29.0", "platform": "linux-x86_64", "components": [
		{"id": "client", "archive": "atomic-client-0.29.0-linux-x86_64.tar.gz",
		 "url": "https://example.invalid/client.tar.gz", "sha256": ")" + DigestA + R"("}]})";
	REQUIRE(ParseManifest(good, manifest, error));
	CHECK(manifest.Components.size() == 1);
	CHECK(manifest.Components[0].Id == "client");

	const std::string bad = R"({"version": "0.29.0", "platform": "linux-x86_64", "components": [
		{"id": "client", "archive": "a.tar.gz", "url": "https://example.invalid/a", "sha256": "short"}]})";
	CHECK_FALSE(ParseManifest(bad, manifest, error));
}

TEST_CASE("release URLs are built from the repository and tag", "[installer]") {
	CHECK(LatestReleaseUrl("SPOOKEXE/atomic-game-engine") ==
		  "https://api.github.com/repos/SPOOKEXE/atomic-game-engine/releases/latest");
	CHECK(ReleaseUrl("SPOOKEXE/atomic-game-engine", "v0.28.0") ==
		  "https://api.github.com/repos/SPOOKEXE/atomic-game-engine/releases/tags/v0.28.0");
	CHECK(ReleasesUrl("SPOOKEXE/atomic-game-engine") ==
		  "https://api.github.com/repos/SPOOKEXE/atomic-game-engine/releases?per_page=30");
	CHECK(DownloadUrl("SPOOKEXE/atomic-game-engine", "v0.29.0", "manifest.json") ==
		  "https://github.com/SPOOKEXE/atomic-game-engine/releases/download/v0.29.0/manifest.json");
}

TEST_CASE("release tags come from a releases list answer", "[installer]") {
	std::vector<std::string> tags;
	std::string error;
	REQUIRE(ParseReleaseTags(R"([{"tag_name": "v0.29.0"}, {"tag_name": "v0.28.0", "draft": false}, {}])",
							 tags, error));
	REQUIRE(tags.size() == 2);
	CHECK(tags[0] == "v0.29.0");
	CHECK(tags[1] == "v0.28.0");
	CHECK_FALSE(ParseReleaseTags("[]", tags, error));
	CHECK_FALSE(ParseReleaseTags("not json", tags, error));
}
