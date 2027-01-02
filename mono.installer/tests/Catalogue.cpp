#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <installer/Catalogue.hpp>
#include <set>

TEST_SUITE_ID("installer.catalogue")

using namespace installer;

TEST_CASE("the catalogue offers each component once", "[installer]") {
	const auto components = Components();
	REQUIRE_FALSE(components.empty());
	std::set<std::string> ids;
	for (const Component &component : components) {
		CHECK_FALSE(component.Id.empty());
		CHECK_FALSE(component.Label.empty());
		CHECK_FALSE(component.Blurb.empty());
		CHECK(ids.insert(component.Id).second);
	}
	CHECK(Find("client") != nullptr);
	CHECK(Find("cdn") != nullptr);
	CHECK(Find("nonsense") == nullptr);
	// `Find` points into the catalogue itself, so a caller may keep the pointer.
	CHECK(Find("client") == &Components()[1]);
}

TEST_CASE("a component's program carries this platform's suffix", "[installer]") {
	const std::filesystem::path root = "root";
#if defined(_WIN32)
	const std::string suffix = ".exe";
#else
	const std::string suffix;
#endif
	CHECK(ExecutableOf(root, "client") == root / "client" / ("client" + suffix));
	CHECK(ExecutableOf(root, "runtime") == root / "runtime" / "launcher" / ("launcher" + suffix));
}

TEST_CASE("runtime is one component with its own archive", "[installer]") {
	REQUIRE(Find("runtime") != nullptr);
	std::vector<Component> resolved;
	std::string error;
	REQUIRE(Resolve({"runtime"}, resolved, error));
	REQUIRE(resolved.size() == 1);
	CHECK(resolved[0].Id == "runtime");
	CHECK(ArchiveName("runtime", "0.29.0", "linux-x86_64") == "atomic-runtime-0.29.0-linux-x86_64.tar.gz");
}

TEST_CASE("resolving an unknown component is an error", "[installer]") {
	std::vector<Component> resolved;
	std::string error;
	CHECK_FALSE(Resolve({"nonsense"}, resolved, error));
	CHECK_FALSE(error.empty());
}

TEST_CASE("archive names carry id, version and platform", "[installer]") {
	CHECK(ArchiveName("client", "0.29.0", "linux-x86_64") == "atomic-client-0.29.0-linux-x86_64.tar.gz");
	CHECK(ArchiveName("cdn", "0.29.0", "windows-x86_64") == "atomic-cdn-0.29.0-windows-x86_64.zip");
	CHECK(ArchiveExtension("macos-arm64") == "tar.gz");
}

TEST_CASE("the detected platform is one releases are named for", "[installer]") {
	const std::string platform = DetectPlatform();
	CHECK(
		(platform.starts_with("windows") || platform.starts_with("macos") || platform.starts_with("linux"))
	);
}
