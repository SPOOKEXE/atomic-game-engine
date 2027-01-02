// What counts as a program that can be started.

#include <engine/core/Paths.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <launcher/Description.hpp>
#include <launcher/Programs.hpp>

TEST_SUITE_ID("launcher.programs")

using namespace launcher;

TEST_CASE("only a file is a program, and one never asked for is nowhere", "[launcher]") {
	CHECK(ProgramPresent(engine::core::Paths::Executable()));
	CHECK_FALSE(ProgramPresent("/nowhere-at-all/client/client"));

	// A directory is not a program: a staged tree where the build was interrupted can leave the
	// directory without the binary, and "the folder is there" is not the question being asked.
	CHECK_FALSE(ProgramPresent(std::filesystem::temp_directory_path()));

	// A path is kept even when nothing is there, so that the button can say where it looked.
	Descriptions programs;
	CHECK(programs.Path("no-such-program").empty());
	programs.Load({"no-such-program"});
	CHECK(programs.Find("no-such-program") == nullptr);
	CHECK(programs.Path("no-such-program") == engine::core::Paths::Sibling("no-such-program"));
	CHECK_FALSE(programs.Failure("no-such-program").empty());
}
