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

TEST_CASE("the release list parses into tags and assets", "[installer]") {
	std::vector<Release> releases;
	std::string error;
	REQUIRE(
		ParseReleases("[" + std::string(ReleaseJson) + R"(, {"tag_name": "v0.28.0"}, {}])", releases, error)
	);
	REQUIRE(releases.size() == 2);
	CHECK(releases[0].Tag == "v0.29.0");
	CHECK(releases[0].Version == "0.29.0");
	CHECK(releases[0].Assets.size() == 5);
	CHECK(releases[0].Assets[0].Name == "atomic-client-0.29.0-linux-x86_64.tar.gz");
	CHECK(releases[1].Tag == "v0.28.0");
	CHECK(FindRelease(releases, "v0.28.0") == &releases[1]);
	CHECK(FindRelease(releases, "v0.1.0") == nullptr);

	CHECK_FALSE(ParseReleases("[]", releases, error));
	CHECK_FALSE(ParseReleases("{}", releases, error));
	CHECK_FALSE(ParseReleases("not json", releases, error));
}

TEST_CASE("a release from before component archives offers the folders of its one archive", "[installer]") {
	const std::string json = R"([
		{"tag_name": "v0.27.0", "assets": [
			{"name": "atomic-0.27.0-linux-x86_64-dev.tar.gz", "browser_download_url": "dev", "digest": "sha256:)" +
							 DigestB + R"("},
			{"name": "atomic-0.27.0-linux-x86_64.tar.gz", "browser_download_url": "all", "size": 9, "digest": "sha256:)" +
							 DigestA + R"("},
			{"name": "atomic-client-0.27.0-linux-x86_64.AppImage", "browser_download_url": "app"}]},
		{"tag_name": "v0.20.0", "assets": [
			{"name": "atomic-0.20.0-windows-x86_64.zip", "browser_download_url": "windows"}]}])";
	const TextFetcher fetch = [&json](const std::string &url, std::string &body, std::string &error) {
		body = json;
		error = "only the list may be fetched";
		return url == ReleasesUrl("a/b");
	};
	std::vector<Release> releases;
	std::string error;
	REQUIRE(FetchReleases("a/b", "linux-x86_64", fetch, releases, error));
	// The other one has nothing for this platform.
	REQUIRE(releases.size() == 1);
	Manifest manifest;
	REQUIRE(LoadManifest(releases[0], "linux-x86_64", fetch, manifest, error));
	CHECK(manifest.Version == "0.27.0");
	REQUIRE(manifest.Components.size() == 5);
	for (const ManifestComponent &component : manifest.Components) {
		CHECK(component.Id != "runtime");
		CHECK(component.Url == "all");
		CHECK(component.Sha256 == DigestA);
		CHECK(component.Folder == "atomic-0.27.0-linux-x86_64/" + component.Id);
	}
	CHECK_FALSE(FetchReleases("a/b", "macos-arm64", fetch, releases, error));

	// An archive nobody gave a digest for is not offered.
	REQUIRE(FetchReleases("a/b", "windows-x86_64", fetch, releases, error));
	CHECK_FALSE(LoadManifest(releases[0], "windows-x86_64", fetch, manifest, error));
}

TEST_CASE("a sha256 sidecar yields its digest", "[installer]") {
	CHECK(ParseSha256Sidecar(DigestA + "  atomic-client.tar.gz\n") == DigestA);
	CHECK(ParseSha256Sidecar("not a digest").empty());
}

TEST_CASE("components come from verified assets for one platform only", "[installer]") {
	std::vector<Release> releases;
	std::string error;
	REQUIRE(ParseReleases("[" + std::string(ReleaseJson) + "]", releases, error));
	const Release &release = releases[0];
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
		 "url": "https://example.invalid/client.tar.gz", "sha256": ")" +
							 DigestA + R"("}]})";
	REQUIRE(ParseManifest(good, manifest, error));
	CHECK(manifest.Components.size() == 1);
	CHECK(manifest.Components[0].Id == "client");

	const std::string bad = R"({"version": "0.29.0", "platform": "linux-x86_64", "components": [
		{"id": "client", "archive": "a.tar.gz", "url": "https://example.invalid/a", "sha256": "short"}]})";
	CHECK_FALSE(ParseManifest(bad, manifest, error));

	// The archive's name becomes a file on this machine.
	std::string escaping = good;
	escaping.replace(escaping.find("atomic-client-"), 6, "../../");
	CHECK_FALSE(ParseManifest(escaping, manifest, error));
}

TEST_CASE("a release offers only what was built for this platform", "[installer]") {
	const auto manifestFor = [](const std::string &platform) {
		return R"({"version": "0.29.0", "platform": ")" + platform + R"(", "components": [
			{"id": "client", "archive": "atomic-client-0.29.0-)" +
			   platform + R"(.zip",
			 "url": "https://example.invalid/)" +
			   platform + R"(", "sha256": ")" + DigestA + R"("}]})";
	};
	std::map<std::string, std::string> pages = {
		{"manifest-linux", manifestFor("linux-x86_64")},
		{"manifest-windows", manifestFor("windows-x86_64")},
		{"client-windows.sha256", DigestB + "  atomic-client-0.29.0-windows-x86_64.zip\n"},
	};
	const TextFetcher fetch = [&pages](const std::string &url, std::string &body, std::string &error) {
		const auto page = pages.find(url);
		if (page == pages.end()) {
			error = "no page at " + url;
			return false;
		}
		body = page->second;
		return true;
	};
	Release release;
	release.Tag = "v0.29.0";
	release.Version = "0.29.0";
	release.Assets = {
		{"manifest-linux-x86_64.json", "manifest-linux", 0, {}},
		{"manifest-windows-x86_64.json", "manifest-windows", 0, {}},
		{"atomic-client-0.29.0-windows-x86_64.zip", "client-windows", 0, {}},
		{"atomic-client-0.29.0-windows-x86_64.zip.sha256", "client-windows.sha256", 0, {}},
		{"atomic-client-0.29.0-linux-x86_64.tar.gz.sha256", "must not be fetched", 0, {}}
	};
	Manifest manifest;
	std::string error;
	REQUIRE(LoadManifest(release, "windows-x86_64", fetch, manifest, error));
	CHECK(manifest.Platform == "windows-x86_64");
	CHECK(manifest.Components.at(0).Sha256 == DigestA);

	// A manifest that describes another platform is refused, not installed.
	pages["manifest-windows"] = manifestFor("linux-x86_64");
	CHECK_FALSE(LoadManifest(release, "windows-x86_64", fetch, manifest, error));

	// Without a manifest the digest sidecars decide.
	release.Assets.erase(release.Assets.begin(), release.Assets.begin() + 2);
	REQUIRE(LoadManifest(release, "windows-x86_64", fetch, manifest, error));
	CHECK(manifest.Components.at(0).Sha256 == DigestB);
	CHECK_FALSE(LoadManifest(release, "macos-arm64", fetch, manifest, error));
}

TEST_CASE("the release list is asked for by repository", "[installer]") {
	CHECK(
		ReleasesUrl("SPOOKEXE/atomic-game-engine") ==
		"https://api.github.com/repos/SPOOKEXE/atomic-game-engine/releases?per_page=100"
	);
}
