// A stack frame from a transpiled scene names the line the author wrote.
//
// **What this suite is really guarding is a number nobody checks.** A stack
// frame is read once, by a person, at the moment something is already wrong -
// and a *plausible* wrong line is worse than no line, because it sends them to
// code that is fine. Nothing about a wrong mapping looks wrong from the outside,
// so the mapping is asserted here rather than trusted.
//
// The maps are written by hand rather than by running `tsc`, so the cases hold
// on a checkout with no `node_modules`: `just check` must not depend on whether
// somebody has run `bun install`.

#include "SourceMap.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scriptjs/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>

TEST_SUITE_ID("engine.scriptjs.sourcemap")
// A map is only read when a stack frame is, and a frame comes out of a running
// chunk. Rerun this when the VM that produces one changes.
TEST_DEPENDS("engine.scriptjs.runtime")

using engine::script::LoadSourceMap;
using engine::script::MakeJavaScriptRuntime;
using engine::script::MapStackFrames;

namespace {

	// A directory of this suite's own, emptied on the way in so a rerun cannot
	// read a file an earlier run left behind.
	std::filesystem::path Scratch(const std::string &name) {
		const std::filesystem::path directory =
			std::filesystem::temp_directory_path() / "mono-sourcemap-tests" / name;
		std::filesystem::remove_all(directory);
		std::filesystem::create_directories(directory);
		return directory;
	}

	void Write(const std::filesystem::path &path, std::string_view text) {
		std::ofstream out(path, std::ios::binary);
		out << text;
	}

	// Opens every name a frame holds.
	std::filesystem::path Anywhere(std::string_view file) {
		return file;
	}
}

TEST_CASE("a source map answers which line a generated line came from", "[script][sourcemap]") {
	const std::filesystem::path directory = Scratch("decode");
	const std::filesystem::path map = directory / "thing.js.map";

	// Four generated lines. A segment is four VLQ fields - generated column,
	// source index, source line, source column - so the **third** letter is the
	// one that moves a line. `AAAA` is four zero deltas; `AACA` is source line
	// +1, because `C` decodes as 2 and the low bit of the first digit is the
	// sign, leaving 1.
	//
	//   generated 1 -> source 1   (AAAA, all deltas zero)
	//   generated 2 -> nothing    (empty group between two semicolons)
	//   generated 3 -> source 2   (AACA, source line +1)
	//   generated 4 -> source 3   (AACA again)
	Write(
		map,
		R"({"version":3,"file":"thing.js","sources":["thing.ts"],"names":[],)"
		R"("mappings":"AAAA;;AACA;AACA"})"
	);

	const auto loaded = LoadSourceMap(map);
	REQUIRE(loaded.has_value());

	CHECK(loaded->LineFor(1) == 1);
	CHECK(loaded->LineFor(2) == 0);
	CHECK(loaded->LineFor(3) == 2);
	CHECK(loaded->LineFor(4) == 3);

	// Past the end of the map is not an error and is not line one.
	CHECK(loaded->LineFor(99) == 0);
	CHECK(loaded->LineFor(0) == 0);

	// Resolved against the map's own directory, so what comes back can be
	// opened rather than only printed.
	CHECK(loaded->Source == (directory / "thing.ts").string());
}

TEST_CASE("a negative source-line delta is read as a step back", "[script][sourcemap]") {
	const std::filesystem::path directory = Scratch("negative");
	const std::filesystem::path map = directory / "back.js.map";

	// `AAEA` steps the source line forward by two, `AADA` steps it back by one.
	// **The sign lives in the low bit of the first digit**, so a decoder that
	// signs the assembled number instead reads `AADA` as +1 and produces a
	// stack frame that is plausible and wrong.
	Write(
		map,
		R"({"version":3,"file":"back.js","sources":["back.ts"],"names":[],)"
		R"("mappings":"AAAA;AAEA;AADA"})"
	);

	const auto loaded = LoadSourceMap(map);
	REQUIRE(loaded.has_value());

	CHECK(loaded->LineFor(1) == 1);
	CHECK(loaded->LineFor(2) == 3);
	CHECK(loaded->LineFor(3) == 2);
}

TEST_CASE("an unreadable map is nothing rather than a failure", "[script][sourcemap]") {
	const std::filesystem::path directory = Scratch("bad");

	CHECK_FALSE(LoadSourceMap(directory / "absent.js.map").has_value());

	Write(directory / "truncated.js.map", "{\"version\":3,\"mappings\":");
	CHECK_FALSE(LoadSourceMap(directory / "truncated.js.map").has_value());

	Write(directory / "nomappings.js.map", R"({"version":3,"sources":["x.ts"]})");
	CHECK_FALSE(LoadSourceMap(directory / "nomappings.js.map").has_value());

	// Valid JSON whose mappings are not base64 VLQ. Rejected rather than
	// silently decoded into whatever the alphabet lookup makes of it.
	Write(directory / "junk.js.map", R"({"version":3,"sources":["x.ts"],"mappings":"!!!!"})");
	CHECK_FALSE(LoadSourceMap(directory / "junk.js.map").has_value());
}

TEST_CASE(
	"stack frames are rewritten to the source line only where a map covers them", "[script][sourcemap]"
) {
	// Stack frames are rewritten only where a map exists.
	{
		const std::filesystem::path directory = Scratch("frames");
		const std::filesystem::path mapped = directory / "mapped.js";
		const std::filesystem::path plain = directory / "plain.js";

		Write(
			std::filesystem::path(mapped.string() + ".map"),
			R"({"version":3,"file":"mapped.js","sources":["mapped.ts"],"names":[],)"
			R"("mappings":"AAAA;AACA;AACA"})"
		);

		const std::string text = "Error: broke\n"
								 "    at go (" +
								 mapped.string() + ":3)\n" + "    at <eval> (" + plain.string() + ":7)\n";

		const std::string rewritten = MapStackFrames(text, Anywhere);

		// The mapped frame names the TypeScript file and its line.
		CHECK(rewritten.find((directory / "mapped.ts").string() + ":3") != std::string::npos);
		CHECK(rewritten.find("mapped.js:3") == std::string::npos);

		// **The unmapped frame is untouched**, which is what makes it safe to run
		// this over every exception rather than only over transpiled ones.
		CHECK(rewritten.find(plain.string() + ":7") != std::string::npos);

		// Everything that is not a frame survives, including the message.
		CHECK(rewritten.find("Error: broke") != std::string::npos);
		CHECK(rewritten.find("at go (") != std::string::npos);
		CHECK(rewritten.find("at <eval> (") != std::string::npos);
	}

	// A rewritten frame drops the generated column.
	{
		const std::filesystem::path directory = Scratch("columns");
		const std::filesystem::path mapped = directory / "col.js";
		const std::filesystem::path plain = directory / "raw.js";

		Write(
			std::filesystem::path(mapped.string() + ".map"),
			R"({"version":3,"file":"col.js","sources":["col.ts"],"names":[],)"
			R"("mappings":"AAAA;AACA;AACA"})"
		);

		// QuickJS prints `file:line:column`. **The column belongs to the generated
		// file**, so carrying it onto a source line names a character that is
		// somewhere else - which reads as precision and is not.
		const std::string text =
			"    at go (" + mapped.string() + ":3:15)\n" + "    at raw (" + plain.string() + ":4:22)\n";

		const std::string rewritten = MapStackFrames(text, Anywhere);

		CHECK(rewritten.find((directory / "col.ts").string() + ":3)") != std::string::npos);
		CHECK(rewritten.find(":3:15") == std::string::npos);

		// The frame that was not rewritten keeps its column, because nothing about
		// it has moved.
		CHECK(rewritten.find(plain.string() + ":4:22") != std::string::npos);
	}

	// A line the map does not cover keeps the frame it had.
	{
		const std::filesystem::path directory = Scratch("uncovered");
		const std::filesystem::path generated = directory / "sparse.js";

		// Two generated lines mapped, and the frame below asks about the ninth.
		Write(
			std::filesystem::path(generated.string() + ".map"),
			R"({"version":3,"file":"sparse.js","sources":["sparse.ts"],"names":[],)"
			R"("mappings":"AAAA;AACA"})"
		);

		const std::string text = "    at <eval> (" + generated.string() + ":9)";
		CHECK(MapStackFrames(text, Anywhere) == text);
	}
}

TEST_CASE("a TypeScript scene that throws names its own line", "[script][sourcemap][js]") {
	const std::filesystem::path directory = Scratch("thrown");
	const std::filesystem::path generated = directory / "scene.js";

	// Three generated lines, the third of which throws. The map sends generated
	// line 3 back to source line 12 - the shape a stripped block of type
	// annotations produces, where the generated file is far shorter than the
	// file somebody wrote.
	const std::string program = "const a = 1;\nconst b = 2;\nthrow new Error('deliberate');\n";
	Write(generated, program);
	Write(
		std::filesystem::path(generated.string() + ".map"),
		R"({"version":3,"file":"scene.js","sources":["scene.ts"],"names":[],)"
		R"("mappings":"AAAA;AACA;AAUA"})"
	);

	engine::ecs::Store store("sourcemap.thrown");
	const auto runtime = MakeJavaScriptRuntime(store);
	REQUIRE(runtime != nullptr);

	REQUIRE_FALSE(runtime->Run(program, generated.string()));

	const std::string &error = runtime->LastError();
	INFO(error);

	// The message itself is untouched.
	CHECK(error.find("deliberate") != std::string::npos);

	// **The frame names `scene.ts:12` and not `scene.js:3`**, which is the whole
	// of what this feature is. Asserting the absence matters as much as the
	// presence: a rewriter that appended rather than replaced would pass the
	// first check and still leave a reader two line numbers to choose between.
	CHECK(error.find((directory / "scene.ts").string() + ":12") != std::string::npos);
	CHECK(error.find("scene.js:3") == std::string::npos);
}
