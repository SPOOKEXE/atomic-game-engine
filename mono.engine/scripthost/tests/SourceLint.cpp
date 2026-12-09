// The script editor's live check, through the language-neutral entry point.

#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>

TEST_SUITE_ID("engine.scripthost.source-lint")

using engine::script::Language;
using engine::script::LintSource;

TEST_CASE("the live check reports syntax and unknown names and passes clean code", "[scripthost][lint]") {
	// A missing end is a syntax error on the block it leaves open.
	auto found = LintSource(Language::Luau, "local ready = true\nif ready then\n\tprint(1)\n");
	REQUIRE_FALSE(found.empty());
	CHECK(found.front().Syntax);
	CHECK(found.front().Message.find("end") != std::string::npos);

	// An unknown name is reported with the closest known one.
	found = LintSource(Language::Luau, "pirnt(1)\n");
	REQUIRE(found.size() == 1);
	CHECK_FALSE(found.front().Syntax);
	CHECK(found.front().Line == 1);
	CHECK(found.front().Column == 1);
	CHECK(found.front().Message == "unknown name 'pirnt', did you mean 'print'?");

	// A local the script declared is a candidate as well as the globals.
	found = LintSource(Language::Luau, "local counter = 0\nprint(countre)\n");
	REQUIRE(found.size() == 1);
	CHECK(found.front().Line == 2);
	CHECK(found.front().Message.find("did you mean 'counter'") != std::string::npos);

	// Nothing close is just unknown.
	found = LintSource(Language::Luau, "zzzqqq()\n");
	REQUIRE(found.size() == 1);
	CHECK(found.front().Message == "unknown name 'zzzqqq'");

	// Engine globals and an ordinary script check clean, and JavaScript has no
	// live check, so it reports nothing.
	found = LintSource(
		Language::Luau,
		"local part = Instance.new(\"Part\")\npart.Parent = workspace\nprint(game, script, Vector3.new(1, 2, "
		"3))\n"
		"task.wait(1)\n"
	);
	for (const auto &diagnostic : found)
		UNSCOPED_INFO(diagnostic.Line << ": " << diagnostic.Message);
	CHECK(found.empty());
	CHECK(LintSource(Language::JavaScript, "pirnt(").empty());
}

// Wall-clock, so hidden: run it by hand on an idle machine with `[bench]`.
TEST_CASE("a warm check is fast enough to run after a pause in typing", "[scripthost][lint][.][bench]") {
	(void)LintSource(Language::Luau, "print(1)\n");
	std::string source;
	for (int line = 0; line < 300; line++)
		source += "local value" + std::to_string(line) + " = " + std::to_string(line) + "\n";
	const auto start = std::chrono::steady_clock::now();
	(void)LintSource(Language::Luau, source);
	const auto took = std::chrono::steady_clock::now() - start;
	WARN(
		"300-line lint took " << std::chrono::duration_cast<std::chrono::milliseconds>(took).count() << " ms"
	);
	CHECK(took < std::chrono::milliseconds(250));
}
