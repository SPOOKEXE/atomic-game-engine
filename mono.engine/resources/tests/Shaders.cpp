#include <engine/core/Paths.hpp>
#include <engine/resources/Shaders.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.resources.shaders")

namespace fs = std::filesystem;
using engine::core::Paths;
using engine::resources::Shader;
using engine::resources::ShaderSettings;

namespace {
	// The staged tree the build writes, spelled out rather than derived from
	// the header, so that a change to either end has to be made here too.
	constexpr const char *STAGED = "shaders/resources";

	// The override is process-wide state; a case that leaves it set breaks
	// every later one - `engine.core.paths` carries the same guard.
	struct Override {
		explicit Override(const fs::path &path) {
			Paths::SetAssetsOverride(path);
		}
		~Override() {
			Paths::SetAssetsOverride({});
		}
	};
}

// A built-in shader is a file of the staged module directory, and the whole tree
// follows the assets override.
TEST_CASE("a built-in shader resolves under the staged directory", "[resources]") {
	const fs::path beside = Shader("shadow.frag");

	{
		const Override elsewhere("/elsewhere");
		REQUIRE(Shader("opaque.vert") == fs::path("/elsewhere") / STAGED / "opaque.vert");
		REQUIRE(ShaderSettings() == fs::path("/elsewhere") / STAGED / "settings.txt");
		REQUIRE(Shader("shadow.frag") != beside);
	}

	REQUIRE(Shader("shadow.frag") == beside);
}

TEST_CASE("a shader name from a game file cannot leave the staged directory", "[resources]") {
	using namespace std::string_view_literals;
	for (const std::string_view name :
		 {""sv,
		  "../../secret"sv,
		  "/etc/passwd"sv,
		  "a/b.frag"sv,
		  "..\\b.frag"sv,
		  "\\\\host\\share\\x.frag"sv,
		  "C:x.frag"sv,
		  "opaque.vert\0.frag"sv}) {
		INFO("name " << name);
		CHECK(Shader(name).empty());
	}
}
