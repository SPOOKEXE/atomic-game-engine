#include <engine/core/DriverShaders.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#if defined(__linux__)
#include <cstdlib>
#include <optional>
#include <string>
#include <unistd.h>
#endif

TEST_SUITE_ID("engine.core.drivershaders")

#if defined(__linux__)
namespace {
	// One variable, put back as it was at the end.
	struct Variable {
		const char *Name;
		std::optional<std::string> Before;

		explicit Variable(const char *name) : Name(name) {
			if (const char *held = std::getenv(name)) Before = held;
			unsetenv(name);
		}
		~Variable() {
			if (Before)
				setenv(Name, Before->c_str(), 1);
			else
				unsetenv(Name);
		}
		std::string Value() const {
			const char *held = std::getenv(Name);
			return held != nullptr ? held : "";
		}
	};
}

TEST_CASE("the driver keeps our shaders in a folder of ours", "[files]") {
	Variable path("__GL_SHADER_DISK_CACHE_PATH");
	Variable size("__GL_SHADER_DISK_CACHE_SIZE");
	Variable cache("XDG_CACHE_HOME");
	Variable home("HOME");

	// Nowhere to put it.
	CHECK(engine::core::KeepDriverShaders().empty());
	CHECK(path.Value().empty());

	const auto root = std::filesystem::temp_directory_path() / ("driver-shaders-" + std::to_string(getpid()));
	setenv("HOME", root.c_str(), 1);
	const auto kept = engine::core::KeepDriverShaders();
	CHECK(kept == root / ".cache/atomic-game-engine/driver-shaders");
	CHECK(std::filesystem::is_directory(kept));
	CHECK(path.Value() == kept.string());
	CHECK(size.Value() == std::to_string(engine::core::DRIVER_SHADER_BYTES));

	// The user's own choice stands, and so does what a parent process set.
	CHECK(engine::core::KeepDriverShaders().empty());
	CHECK(path.Value() == kept.string());

	unsetenv("__GL_SHADER_DISK_CACHE_PATH");
	setenv("XDG_CACHE_HOME", (root / "cache").c_str(), 1);
	CHECK(engine::core::KeepDriverShaders() == root / "cache/atomic-game-engine/driver-shaders");

	// A folder that cannot be made changes nothing.
	unsetenv("__GL_SHADER_DISK_CACHE_PATH");
	setenv("XDG_CACHE_HOME", "/dev/null", 1);
	CHECK(engine::core::KeepDriverShaders().empty());
	CHECK(path.Value().empty());
	std::filesystem::remove_all(root);
}
#else
TEST_CASE("the driver keeps our shaders where it likes", "[files]") {
	CHECK(engine::core::KeepDriverShaders().empty());
}
#endif
