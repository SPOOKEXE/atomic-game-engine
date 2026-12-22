// The flag table, and that what it declares is what `Options` defaults to.
//
// **The failure this catches is a flag that was parsed into a field nothing
// read.** `server/tests` has the same case for the same reason: a load test run
// with `--clients 200` that silently opened eight is a measurement of the wrong
// thing, and nothing about the run says so.

#include <engine/core/Arguments.hpp>
#include <engine/core/Flags.hpp>
#include <engine/net/ConditionOptions.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <loadtest/Options.hpp>
#include <string>
#include <vector>

TEST_SUITE_ID("tools.loadtest.options")

using engine::core::Flags;
using engine::core::FlagSource;

namespace {
	// The flag table is process-wide, so a case starts from an empty one.
	void Fresh() {
		Flags::Reset();
		REQUIRE(loadtest::DeclareFlags());
	}
}

TEST_CASE("every option is reachable by its flag", "[loadtest]") {
	Fresh();

	REQUIRE(
		Flags::Set("loadtest.clients", "64", FlagSource::CommandLine) == engine::core::FlagStatus::Applied
	);
	REQUIRE(
		Flags::Set("loadtest.address", "10.0.0.2", FlagSource::CommandLine) ==
		engine::core::FlagStatus::Applied
	);
	REQUIRE(
		Flags::Set("loadtest.port", "9999", FlagSource::CommandLine) == engine::core::FlagStatus::Applied
	);
	REQUIRE(
		Flags::Set("loadtest.tick-rate", "60", FlagSource::CommandLine) == engine::core::FlagStatus::Applied
	);
	REQUIRE(
		Flags::Set("loadtest.seconds", "12.5", FlagSource::CommandLine) == engine::core::FlagStatus::Applied
	);
	REQUIRE(
		Flags::Set("loadtest.ticks", "900", FlagSource::CommandLine) == engine::core::FlagStatus::Applied
	);
	REQUIRE(
		Flags::Set("loadtest.connects-per-tick", "3", FlagSource::CommandLine) ==
		engine::core::FlagStatus::Applied
	);
	REQUIRE(
		Flags::Set("loadtest.input-every-ticks", "4", FlagSource::CommandLine) ==
		engine::core::FlagStatus::Applied
	);
	REQUIRE(
		Flags::Set("loadtest.random-heading-seed", "12345", FlagSource::CommandLine) ==
		engine::core::FlagStatus::Applied
	);
	REQUIRE(
		Flags::Set("loadtest.random-heading-every-ticks", "7", FlagSource::CommandLine) ==
		engine::core::FlagStatus::Applied
	);
	REQUIRE(
		Flags::Set("loadtest.stall-seconds", "5.5", FlagSource::CommandLine) ==
		engine::core::FlagStatus::Applied
	);
	REQUIRE(
		Flags::Set("loadtest.profile-out", "out.folded", FlagSource::CommandLine) ==
		engine::core::FlagStatus::Applied
	);

	const loadtest::Options options = loadtest::OptionsFromFlags();
	REQUIRE(options.Clients == 64);
	REQUIRE(options.Address == "10.0.0.2");
	REQUIRE(options.Port == 9999);
	REQUIRE(options.TickRate == 60.0);
	REQUIRE(options.Seconds == 12.5);
	REQUIRE(options.Ticks == 900);
	REQUIRE(options.ConnectsPerTick == 3);
	REQUIRE(options.InputEveryTicks == 4);
	REQUIRE(options.RandomHeadingSeed == 12345);
	REQUIRE(options.RandomHeadingEveryTicks == 7);
	REQUIRE(options.StallSeconds == 5.5);
	REQUIRE(options.ProfilePath == "out.folded");

	Flags::Reset();
}

TEST_CASE("declared or not, the defaults are the header's defaults", "[loadtest]") {
	Flags::Reset();

	// A program that never declared them still runs, on the member initialisers
	// in the header. Reading a dead flag would answer zero for every one of
	// them, which is a hundred clients turning into none.
	const loadtest::Options undeclared = loadtest::OptionsFromFlags();
	CHECK(undeclared.Clients == 200);
	CHECK(undeclared.TickRate == 30.0);

	// The table is built from a default-constructed `Options`. It is checked
	// because the way it stops holding is somebody typing a literal into the
	// table beside a member that says something else.
	Fresh();
	const loadtest::Options declared = loadtest::OptionsFromFlags();
	const loadtest::Options defaults;
	CHECK(declared.Clients == defaults.Clients);
	CHECK(declared.TickRate == defaults.TickRate);
	CHECK(declared.ConnectsPerTick == defaults.ConnectsPerTick);
	CHECK(declared.InputEveryTicks == defaults.InputEveryTicks);
	CHECK(declared.RandomHeadingSeed == defaults.RandomHeadingSeed);
	CHECK(declared.RandomHeadingEveryTicks == defaults.RandomHeadingEveryTicks);
	CHECK(declared.StallSeconds == defaults.StallSeconds);
	CHECK(declared.Address == defaults.Address);

	Flags::Reset();
}

TEST_CASE("each --net-profile is one more network for the clients to share", "[loadtest]") {
	const auto read = [](std::vector<std::string> words, loadtest::Options &into, std::string &error) {
		engine::core::Arguments arguments("loadtest", "");
		engine::net::DeclareConditionOptions(arguments);
		words.insert(words.begin(), "loadtest");
		std::vector<char *> raw;
		for (std::string &word : words)
			raw.push_back(word.data());
		REQUIRE(arguments.Parse(static_cast<int>(raw.size()), raw.data()).Ok);
		return loadtest::ReadNetworks(arguments, into, error);
	};

	loadtest::Options options;
	std::string error;
	REQUIRE(read({}, options, error));
	CHECK(options.Networks.empty());
	REQUIRE(read(
		{"--net-profile", "wifi", "--net-profile", "poor,latency-ms=300", "--net-seed", "9"}, options, error
	));
	REQUIRE(options.Networks.size() == 2);
	CHECK(options.Networks[0].Name == "wifi");
	CHECK(options.Networks[1].Down.LatencySeconds == 0.3);
	CHECK(options.NetworkSeed == 9);

	CHECK_FALSE(read({"--net-profile", "wifi", "--net-profile", "nowhere"}, options, error));
	CHECK(error.starts_with("--net-profile: "));
	CHECK(options.Networks.size() == 2);
}
