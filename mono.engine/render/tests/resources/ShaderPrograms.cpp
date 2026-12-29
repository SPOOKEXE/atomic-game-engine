// A text is compiled once, whoever asks for it and however many ask at a time, and what the
// folder holds is taken only when it is whole.

#include "resources/ShaderPrograms.hpp"

#include <engine/core/UserCache.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/testing/JoiningThread.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.shaderprograms")
TEST_DEPENDS("engine.render.shadercompiler")

namespace fs = std::filesystem;

namespace {
	using engine::render::ShaderCompilation;
	using engine::render::ShaderCompiler;
	using engine::render::ShaderPrograms;
	using engine::render::ShaderStage;

	// Something for the optimiser to do, and another program for every number.
	std::string Text(int number) {
		return "#version 450\nlayout(location = 0) out vec4 colour;\n"
			   "float Half(float value) { return value * 0.5; }\n"
			   "void main() { float a = Half(" +
			   std::to_string(number) + ".0); colour = vec4(a, Half(gl_FragCoord.x), 0.0, 1.0); }\n";
	}

	// A folder that goes with the test.
	struct Folder {
		fs::path Root;

		Folder() {
			std::random_device seed;
			Root = fs::temp_directory_path() / ("shader-programs-" + std::to_string(seed()));
		}
		~Folder() {
			std::error_code ignored;
			fs::remove_all(Root, ignored);
		}
		std::vector<fs::path> Files() const {
			std::vector<fs::path> files;
			std::error_code failure;
			for (fs::recursive_directory_iterator entry(Root, failure), end; !failure && entry != end;
				 entry.increment(failure))
				if (entry->is_regular_file()) files.push_back(entry->path());
			return files;
		}
		uint64_t Bytes() const {
			uint64_t total = 0;
			for (const fs::path &file : Files())
				total += fs::file_size(file);
			return total;
		}
	};

	bool Same(const ShaderCompilation &left, const ShaderCompilation &right) {
		return left.Failed == right.Failed && left.SpirV == right.SpirV &&
			   left.Capabilities.Instructions == right.Capabilities.Instructions &&
			   std::ranges::equal(
				   left.Optimizations, right.Optimizations, [](const auto &one, const auto &other) {
					   return one.Kind == other.Kind && one.BeforeInstructions == other.BeforeInstructions &&
							  one.AfterInstructions == other.AfterInstructions &&
							  one.Changed == other.Changed;
				   }
			   );
	}
}

TEST_CASE("a text is compiled once, also when many threads ask for it", "[render][shaders]") {
	ShaderPrograms programs;
	const auto first = programs.Make(ShaderStage::Fragment, Text(1), "first");
	REQUIRE_FALSE(first->Failed);
	// The very words that a compiler of its own makes.
	ShaderCompiler compiler;
	compiler.SetOptimise(true);
	CHECK(Same(*first, compiler.Compile(Text(1), ShaderStage::Fragment, "another name")));

	CHECK(programs.Make(ShaderStage::Fragment, Text(1), "second") == first);
	CHECK(programs.Find(ShaderPrograms::KeyOf(ShaderStage::Fragment, Text(1))) == first);
	CHECK(programs.Compiled() == 1);

	// The stage is part of what a text is.
	CHECK(
		ShaderPrograms::KeyOf(ShaderStage::Fragment, "a") != ShaderPrograms::KeyOf(ShaderStage::Vertex, "a")
	);
	CHECK(programs.Find(ShaderPrograms::KeyOf(ShaderStage::Vertex, Text(1))) == nullptr);

	std::vector<std::shared_ptr<const ShaderCompilation>> made(8);
	{
		std::vector<engine::testing::JoiningThread> threads;
		for (size_t index = 0; index < made.size(); ++index)
			threads.emplace_back([&, index] {
				made[index] = programs.Make(ShaderStage::Fragment, Text(2 + int(index % 2)), "many");
			});
	}
	CHECK(programs.Compiled() == 3);
	for (size_t index = 0; index < made.size(); ++index)
		CHECK(made[index] == made[index % 2]);

	// One that does not compile is told to each who asks, under the name they gave it.
	for (const char *name : {"this one", "that one"}) {
		const auto broken = programs.Make(ShaderStage::Fragment, "#version 450\nnot a shader\n", name);
		CHECK(broken->Failed);
		CHECK(broken->Error.find(name) != std::string::npos);
	}
	CHECK(programs.Compiled() == 5);
}

TEST_CASE("the next run reads what an earlier one compiled", "[render][shaders][files]") {
	const Folder folder;
	std::vector<std::shared_ptr<const ShaderCompilation>> made;
	{
		ShaderPrograms earlier;
		earlier.Keep(folder.Root);
		for (int number = 0; number < 3; ++number)
			made.push_back(earlier.Make(ShaderStage::Fragment, Text(number), "earlier"));
		CHECK(earlier.Make(ShaderStage::Fragment, "#version 450\nnot a shader\n", "broken")->Failed);
	}
	// A failure is no file, and nothing half written stays.
	CHECK(folder.Files().size() == 3);

	const auto next = [&](size_t compiles) {
		ShaderPrograms later;
		later.Keep(folder.Root);
		for (int number = 0; number < 3; ++number)
			CHECK(Same(*later.Make(ShaderStage::Fragment, Text(number), "later"), *made[size_t(number)]));
		CHECK(later.Compiled() == compiles);
	};
	next(0);

	// Whatever became of the files, the words are right: one cut short, one with a bit turned,
	// and one that is another text's.
	const auto files = folder.Files();
	fs::resize_file(files[0], fs::file_size(files[0]) / 2);
	next(1);
	{
		std::fstream file(files[1], std::ios::binary | std::ios::in | std::ios::out);
		file.seekg(-1, std::ios::end);
		const char last = static_cast<char>(file.get());
		file.seekp(-1, std::ios::end);
		file.put(static_cast<char>(last ^ 1));
	}
	next(1);
	fs::copy_file(files[1], files[2], fs::copy_options::overwrite_existing);
	next(1);
	std::ofstream(files[0], std::ios::binary | std::ios::trunc).close();
	next(1);
	// They were made good each time.
	next(0);

	// A folder that cannot be made costs a compile and nothing else.
	ShaderPrograms nowhere;
	std::ofstream(folder.Root / "file").put('x');
	nowhere.Keep(folder.Root / "file" / "below");
	CHECK(Same(*nowhere.Make(ShaderStage::Fragment, Text(0), "nowhere"), *made[0]));
	CHECK(nowhere.Compiled() == 1);
}

TEST_CASE(
	"neither the memory nor the folder of compiled shaders grows without end", "[render][shaders][files]"
) {
	const Folder folder;
	size_t one = 0;
	{
		ShaderPrograms measure;
		measure.Keep(folder.Root);
		one = measure.Make(ShaderStage::Fragment, Text(0), "measure")->SpirV.size() * sizeof(uint32_t);
	}
	const uint64_t file = folder.Bytes();
	REQUIRE(file > 0);

	// Room for about three in memory and four in the folder.
	const uint64_t kept = file * 4 + file / 2;
	ShaderPrograms programs({.Memory = (one + sizeof(ShaderCompilation)) * 7 / 2, .Folder = kept});
	programs.Keep(folder.Root);
	for (int number = 0; number < 12; ++number) {
		(void)programs.Make(ShaderStage::Fragment, Text(number), "bounded");
		// The newest is always there, and the one asked for all along.
		CHECK(programs.Find(ShaderPrograms::KeyOf(ShaderStage::Fragment, Text(number))) != nullptr);
		CHECK(programs.Find(ShaderPrograms::KeyOf(ShaderStage::Fragment, Text(0))) != nullptr);
		CHECK(folder.Bytes() <= kept);
	}
	CHECK(programs.Find(ShaderPrograms::KeyOf(ShaderStage::Fragment, Text(1))) == nullptr);
	CHECK(programs.Compiled() == 11);
	CHECK(folder.Files().size() >= 2);
}

TEST_CASE("the folders of what can be made again are ours alone", "[files]") {
	const fs::path kept = engine::render::KeepShaderPrograms();
	ShaderPrograms::Shared()->Keep({});
	CHECK(kept.filename() == "shaders-compiled");
	CHECK(kept.parent_path().filename() == "atomic-game-engine");

	const fs::path folder = engine::core::UserCacheFolder("driver-shaders");
	if (folder.empty()) SKIP("this system names no cache folder");
	CHECK(folder.filename() == "driver-shaders");
	CHECK(folder.string().find("tomic") != std::string::npos);
}
