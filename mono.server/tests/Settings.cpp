// The persisted server data-factory option reaches the same Options field the
// command-line entry point uses. A flag that only appears in a config table is
// an inert setting, so this stays beside the host lifecycle tests.

#include <engine/core/Arguments.hpp>
#include <engine/core/Flags.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/environment/UpscaleOptions.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <server/Settings.hpp>
#include <string>
#include <vector>

TEST_SUITE_ID("server.settings")
TEST_DEPENDS("engine.core.flags")
TEST_TIER("fast")

using engine::core::Flags;
using engine::core::FlagSource;

TEST_CASE("data factory host mode is available through server settings", "[server][settings][data-factory]") {
	Flags::Reset();
	REQUIRE(server::DeclareFlags());
	CHECK_FALSE(server::OptionsFromFlags().DataFactory);
	REQUIRE(
		Flags::Set("server.data-factory", "true", FlagSource::ConfigFile) == engine::core::FlagStatus::Applied
	);
	REQUIRE(
		Flags::Set("server.control-port", "8734", FlagSource::CommandLine) ==
		engine::core::FlagStatus::Applied
	);
	const server::Options options = server::OptionsFromFlags();
	CHECK(options.DataFactory);
	CHECK(options.ControlPort == 8734);
	Flags::Reset();
}

TEST_CASE(
	"the server's upscaling words reach every world's Lighting, and only what they name",
	"[server][settings][upscale]"
) {
	using engine::core::FlagStatus;
	using engine::scene::Upscaler;
	Flags::Reset();
	REQUIRE(server::DeclareFlags());
	CHECK(server::UpscaleArguments(server::OptionsFromFlags().Upscale).empty());
	REQUIRE(Flags::Set("server.upscaler", "fsr2", FlagSource::ConfigFile) == FlagStatus::Applied);
	REQUIRE(Flags::Set("server.upscale-target", "1440p", FlagSource::ConfigFile) == FlagStatus::Applied);
	server::Options options = server::OptionsFromFlags();

	const auto read = [&](std::vector<std::string> words) {
		words.insert(words.begin(), "server");
		std::vector<char *> argv;
		for (std::string &word : words)
			argv.push_back(word.data());
		engine::core::Arguments arguments("server", "test");
		server::DeclareUpscaleOptions(arguments);
		REQUIRE(arguments.Parse(static_cast<int>(argv.size()), argv.data()).Ok);
		std::string error;
		const bool taken = server::ReadUpscaleOptions(arguments, options.Upscale, error);
		CHECK(taken == error.empty());
		return error;
	};
	CHECK(read({"--render-scale", "50%"}).empty());
	// A child host is told the same.
	CHECK(
		server::UpscaleArguments(options.Upscale) ==
		std::vector<std::string>{"--upscaler", "fsr2", "--render-scale", "50%", "--upscale-target", "1440p"}
	);

	options.Entities = 1;
	options.Worlds = 1;
	options.MaximumTicks = 1;
	options.Unpaced = true;
	{
		server::Server host;
		REQUIRE(host.Initialise(options));
		REQUIRE(host.Worlds().Enter(host.Primary(), [](engine::ecs::Store &store) {
			const auto upscale = engine::scene::UpscaleOptionsOf(store);
			REQUIRE(upscale);
			CHECK(upscale->Method == Upscaler::FSR2);
			CHECK(upscale->RenderScale == 0.5f);
			CHECK(upscale->TargetLines == 1440);
			CHECK(upscale->Sharpness == engine::scene::UpscaleOptions{}.Sharpness);
		}) == engine::world::WorldStatus::Ok);
		host.Shutdown();
	}
	{
		options.Upscale = {};
		server::Server host;
		REQUIRE(host.Initialise(options));
		REQUIRE(host.Worlds().Enter(host.Primary(), [](engine::ecs::Store &store) {
			CHECK_FALSE(engine::scene::UpscaleOptionsOf(store));
		}) == engine::world::WorldStatus::Ok);
		host.Shutdown();
	}

	CHECK(read({"--upscaler", "xess"}).find("FSR1, FSR2, Neural, DLSS") != std::string::npos);
	REQUIRE(Flags::Set("server.upscaler", "xess", FlagSource::Environment) == FlagStatus::Applied);
	CHECK(server::UpscaleArguments(server::OptionsFromFlags().Upscale).empty());
	Flags::Reset();
}
