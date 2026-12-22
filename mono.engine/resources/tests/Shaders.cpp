#include <engine/core/Paths.hpp>
#include <engine/resources/Shaders.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.resources.shaders")

namespace fs = std::filesystem;
using engine::core::Paths;
using engine::resources::Shader;
using engine::resources::ShaderForm;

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

// A built-in shader is the staged module directory plus the form's suffix,
// added here and nowhere else: a caller that spelled it as well would ask for
// `opaque.vert.spv.spv`. The two forms are staged side by side and differ only
// in the suffix, and the whole tree follows the assets override.
TEST_CASE("a built-in shader resolves under the staged directory in either form", "[resources]") {
	const fs::path beside = Shader("shadow.frag", ShaderForm::SpirV);

	{
		const Override elsewhere("/elsewhere");
		REQUIRE(
			Shader("opaque.vert", ShaderForm::SpirV) == fs::path("/elsewhere") / STAGED / "opaque.vert.spv"
		);
		REQUIRE(
			Shader("opaque.frag", ShaderForm::Msl) == fs::path("/elsewhere") / STAGED / "opaque.frag.msl"
		);
		REQUIRE(Shader("shadow.frag", ShaderForm::SpirV) != beside);
	}

	REQUIRE(Shader("shadow.frag", ShaderForm::SpirV) == beside);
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
		CHECK(Shader(name, ShaderForm::SpirV).empty());
		CHECK(Shader(name, ShaderForm::Msl).empty());
	}
}
