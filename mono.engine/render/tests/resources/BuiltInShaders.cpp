// What a program compiles from the shipped GLSL is what the build compiled and checked.

#include "resources/BuiltInShaders.hpp"

#include "resources/ShaderPrograms.hpp"

#include <engine/core/Paths.hpp>
#include <engine/resources/Shaders.hpp>
#include <engine/testing/JoiningThread.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.builtinshaders")
TEST_DEPENDS("engine.render.shaderprograms")

namespace fs = std::filesystem;
using namespace engine;

namespace {
	std::vector<uint32_t> Words(const fs::path &path) {
		std::ifstream file(path, std::ios::binary);
		const std::string bytes{std::istreambuf_iterator<char>(file), {}};
		std::vector<uint32_t> words(bytes.size() / sizeof(uint32_t));
		std::memcpy(words.data(), bytes.data(), words.size() * sizeof(uint32_t));
		return words;
	}

	std::vector<std::string> Names() {
		std::vector<std::string> names;
		for (const auto &entry : fs::directory_iterator(resources::ShaderSettings().parent_path())) {
			const std::string extension = entry.path().extension().string();
			if (extension == ".vert" || extension == ".frag" || extension == ".comp")
				names.push_back(entry.path().filename().string());
		}
		std::ranges::sort(names);
		return names;
	}

	// A shader folder of the test's own, and the staged one again afterwards.
	struct Staged {
		fs::path Root = core::Paths::Base() / "builtin-shaders-test";

		Staged() {
			fs::create_directories(Root / "shaders/resources/deep");
			core::Paths::SetAssetsOverride(Root);
		}
		~Staged() {
			core::Paths::SetAssetsOverride({});
			std::error_code ignored;
			fs::remove_all(Root, ignored);
		}
		void Write(const char *name, std::string_view text) const {
			std::ofstream(Root / "shaders/resources" / name, std::ios::binary) << text;
		}
	};
}

TEST_CASE("every built-in compiles to what the build made of it", "[render][shaders]") {
	const fs::path compiled = core::Paths::Base().parent_path() / "shaderstage/resources";
	const std::vector<std::string> names = Names();
	REQUIRE(names.size() > 200);

	std::atomic<size_t> next{0};
	std::mutex mutex;
	std::vector<std::string> wrong;
	size_t full = 0;
	{
		std::vector<engine::testing::JoiningThread> threads;
		for (int count = 0; count < 4; ++count)
			threads.emplace_back([&] {
				for (size_t index; (index = next++) < names.size();) {
					const std::string &name = names[index];
					const auto program = render::MakeBuiltInShader(name);
					const bool optimised =
						render::ReadBuiltInShader(name).Effort == render::ShaderEffort::Full;
					const auto expected = Words(compiled / (name + ".spv"));
					// The build leaves names in the optimised ones, for its Metal check.
					const bool same = optimised ? !expected.empty() : program->SpirV == expected;
					const std::scoped_lock lock(mutex);
					full += optimised ? 1 : 0;
					if (program->Failed || !same)
						wrong.push_back(name + (program->Failed ? ": " + program->Error : ": other words"));
				}
			});
	}
	for (const std::string &line : wrong)
		UNSCOPED_INFO(line);
	CHECK(wrong.empty());
	CHECK(full == 4);
}

TEST_CASE("a built-in is its file, what it includes and what the build defines", "[render][shaders]") {
	const Staged staged;
	staged.Write("settings.txt", "optimise fast.frag\ndefine COUNT 3\n");
	staged.Write("deep/inner.glsl", "const float INNER = 0.25;\n");
	staged.Write("deep/outer.glsl", "  #  include \"inner.glsl\"\nconst float OUTER = INNER * COUNT;");
	const std::string text =
		"#version 450\n#include \"deep/outer.glsl\"\n#if 0\n#include \"absent.h\"\n#endif\n"
		"layout(location = 0) out vec4 colour;\nvoid main() { colour = vec4(OUTER); }\n";
	staged.Write("plain.frag", text);
	staged.Write("fast.frag", text);

	const render::BuiltInText plain = render::ReadBuiltInShader("plain.frag");
	CHECK(plain.Error.empty());
	CHECK(plain.Stage == render::ShaderStage::Fragment);
	CHECK(plain.Effort == render::ShaderEffort::None);
	CHECK(plain.Source.starts_with("#version 450\n#define COUNT 3\nconst float INNER"));
	CHECK(render::ReadBuiltInShader("fast.frag").Effort == render::ShaderEffort::Full);

	// One text, two efforts, two programs.
	const auto slow = render::MakeBuiltInShader("plain.frag");
	const auto fast = render::MakeBuiltInShader("fast.frag");
	INFO(slow->Error << fast->Error);
	REQUIRE_FALSE(slow->Failed);
	REQUIRE_FALSE(fast->Failed);
	CHECK(fast->SpirV.size() < slow->SpirV.size());
	CHECK(render::BuiltInShaderCode("plain.frag").size() == slow->SpirV.size() * sizeof(uint32_t));

	// What is not there, is no shader, or does not compile says so and is no crash.
	staged.Write("broken.frag", "#version 450\n#include \"absent.h\"\nvoid main() {}\n");
	staged.Write("itself.frag", "#version 450\n#include \"itself.frag\"\nvoid main() {}\n");
	for (const char *name :
		 {"absent.frag", "../plain.frag", "deep", "settings.txt", "", "broken.frag", "itself.frag"}) {
		INFO(name);
		CHECK(render::MakeBuiltInShader(name)->Failed);
		CHECK_FALSE(render::MakeBuiltInShader(name)->Error.empty());
		CHECK(render::BuiltInShaderCode(name).empty());
	}
}
