#include <engine/core/Paths.hpp>
#include <engine/core/Version.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <fstream>

TEST_SUITE_ID("engine.core.paths")

namespace fs = std::filesystem;
using engine::core::Paths;

namespace {
	// The override is process-wide state set once at startup. A test that
	// leaves it set breaks every later one, so every case that touches it
	// restores.
	struct Override {
		explicit Override(const fs::path &path) {
			Paths::SetAssetsOverride(path);
		}
		~Override() {
			Paths::SetAssetsOverride({});
		}
	};
}

TEST_CASE(
	"the base path is the binary's directory, cached, and assets and per-module shaders sit under it",
	"[paths]"
) {
	{
		const fs::path &base = Paths::Base();

		REQUIRE_FALSE(base.empty());
		REQUIRE(fs::is_directory(base));
		// The test binary stages into <build>/tests/, and everything resolves
		// relative to the executable rather than the working directory.
		REQUIRE(fs::exists(base));
	}

	{
		// Resolved once and cached: the answer cannot change while the process
		// lives, and callers hold the reference.
		const fs::path *first = &Paths::Base();
		const fs::path *second = &Paths::Base();

		REQUIRE(first == second);
		REQUIRE(*first == *second);
	}

	{ REQUIRE(Paths::Assets() == Paths::Base()); }

	{
		// Two modules must not be able to collide on fullscreen.vert, which is why
		// the module name is part of the path rather than one flat directory.
		REQUIRE(Paths::Shaders("render") == Paths::Assets() / "shaders" / "render");
		REQUIRE(Paths::Shaders("vfx") == Paths::Assets() / "shaders" / "vfx");
		REQUIRE(Paths::Shaders("render") != Paths::Shaders("vfx"));
	}
}

TEST_CASE(
	"an override redirects assets and shaders, need not exist, and clearing it restores the base", "[paths]"
) {
	{
		const fs::path elsewhere = fs::temp_directory_path() / "atomic-assets-probe";
		Override guard(elsewhere);

		REQUIRE(Paths::Assets() == elsewhere);
		// Shaders has to follow the override, or pointing a release binary at a
		// working tree moves the data and leaves the shaders behind.
		REQUIRE(Paths::Shaders("render") == elsewhere / "shaders" / "render");
		REQUIRE(Paths::Assets() != Paths::Base());
	}

	{
		{
			Override guard(fs::temp_directory_path() / "atomic-assets-probe");
			REQUIRE(Paths::Assets() != Paths::Base());
		}
		REQUIRE(Paths::Assets() == Paths::Base());
	}

	{
		// Resolving a path is not opening it. The client reports a missing shader
		// with the full path it looked at, which is only possible if building the
		// path succeeds first.
		Override guard("/nonexistent/atomic");

		REQUIRE(Paths::Assets() == fs::path("/nonexistent/atomic"));
		REQUIRE(Paths::Shaders("render") == fs::path("/nonexistent/atomic/shaders/render"));
	}
}

TEST_CASE("a program finds itself under any name, and its siblings in both shapes a release has", "[paths]") {
	REQUIRE(fs::equivalent(Paths::Executable().parent_path(), Paths::Base()));
	REQUIRE(fs::is_regular_file(Paths::Executable()));

	const fs::path root = Paths::Base() / "paths-sibling-test";
	fs::remove_all(root);
	const fs::path here = root / "launcher";
	fs::create_directories(here);
	const fs::path staged = root / "client" / Paths::Program("client");

	// Nowhere yet, and the answer still says where it looked, with or without a separator.
	CHECK(Paths::Sibling("client", here) == staged);
	CHECK(Paths::Sibling("client", here / "") == staged);
	CHECK(
		Paths::Sibling("client", root / "gone" / "launcher") == root / "gone" / "client" / staged.filename()
	);

	const std::string version(engine::core::Version());
	const auto touch = [](const fs::path &file) { std::ofstream(file) << "x"; };
	// None of these is the client of this version.
	touch(here / Paths::Program("atomic-client-0.0.1-any"));
	touch(here / Paths::Program("atomic-studio-" + version + "-any"));
	touch(here / ("atomic-client-" + version + "-any.tar.gz"));
	touch(here / ("atomic-client-" + version + "-any.sha256"));
	fs::create_directories(here / Paths::Program("atomic-client-" + version + "-folder"));
	CHECK(Paths::Sibling("client", here) == staged);

	const fs::path download = here / Paths::Program("atomic-client-" + version + "-any");
	touch(download);
	CHECK(Paths::Sibling("client", here) == download);

	// The staged tree wins: it was built with this program.
	fs::create_directories(staged.parent_path());
	touch(staged);
	CHECK(Paths::Sibling("client", here) == staged);
	fs::remove_all(root);
}
