#include <engine/core/Arguments.hpp>
#include <engine/core/Flags.hpp>
#include <engine/core/Paths.hpp>
#include <engine/parallel/Capture.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <client/Settings.hpp>
#include <string>
#include <vector>

TEST_SUITE_ID("client.settings")
TEST_DEPENDS("engine.core.flags")

namespace {
	struct FlagScope {
		FlagScope() {
			engine::core::Flags::Reset();
		}
		~FlagScope() {
			engine::core::Flags::Reset();
		}
	};
}

TEST_CASE("client defaults remove presentation pacing while retaining the fixed tick", "[client][settings]") {
	const FlagScope flags;
	CHECK(client::OptionsFromFlags().Uncapped);
	REQUIRE(client::DeclareFlags());
	const client::Options settings = client::OptionsFromFlags();
	CHECK(settings.Uncapped);
	CHECK(settings.MaximumFrameRate == 0);
	CHECK(settings.TickRate == 60.0);
	CHECK_FALSE(settings.ShaderEditsBehind);
	REQUIRE(
		engine::core::Flags::Set(
			"client.shader-edits-behind", "true", engine::core::FlagSource::CommandLine
		) == engine::core::FlagStatus::Applied
	);
	CHECK(client::OptionsFromFlags().ShaderEditsBehind);
}

TEST_CASE("persisted frame pacing follows configuration precedence", "[client][settings]") {
	using engine::core::Flags;
	using engine::core::FlagSource;
	using engine::core::FlagStatus;
	const FlagScope flags;
	REQUIRE(client::DeclareFlags());
	REQUIRE(Flags::Set("client.uncapped", "false", FlagSource::ConfigFile) == FlagStatus::Applied);
	REQUIRE(Flags::Set("client.max-fps", "144", FlagSource::ConfigFile) == FlagStatus::Applied);
	CHECK_FALSE(client::OptionsFromFlags().Uncapped);
	CHECK(client::OptionsFromFlags().MaximumFrameRate == 144);

	REQUIRE(Flags::Set("client.uncapped", "true", FlagSource::Environment) == FlagStatus::Applied);
	REQUIRE(Flags::Set("client.max-fps", "240", FlagSource::CommandLine) == FlagStatus::Applied);
	CHECK(client::OptionsFromFlags().Uncapped);
	CHECK(client::OptionsFromFlags().MaximumFrameRate == 240);
	CHECK(Flags::Set("client.max-fps", "30", FlagSource::ConfigFile) == FlagStatus::Outranked);
	CHECK(client::OptionsFromFlags().MaximumFrameRate == 240);
	CHECK(client::OptionsFromFlags().TickRate == 60.0);
}

TEST_CASE("a timed run opens the frame graph only for somebody who sees it", "[client][settings]") {
	client::Options options;
	CHECK_FALSE(options.OpensFrameGraph());
	options.ProfileSeconds = 5.0;
	CHECK(options.OpensFrameGraph());
	// Its spans are recorded for the file without the panel among them.
	options.Headless = true;
	options.ProfileSnapshot = "frame.txt";
	CHECK_FALSE(options.OpensFrameGraph());
	CHECK(options.RecordsSpans());
	options.Headless = false;
	options.BenchmarkReport = "report.json";
	CHECK_FALSE(options.OpensFrameGraph());

	client::Options page;
	CHECK_FALSE(page.RecordsSpans());
	page.DashboardPort = 0;
	CHECK(page.RecordsSpans());
}

TEST_CASE(
	"client CLI documents VSync and rejects conflicting present modes before startup", "[client][settings]"
) {
	const auto program =
		engine::core::Paths::Base().parent_path() / "client" / engine::core::Paths::Program("client");
	REQUIRE(std::filesystem::exists(program));
	const auto help = engine::parallel::Capture({program.string(), "--help"});
	REQUIRE(help.Started);
	REQUIRE(help.ExitCode == 0);
	CHECK(help.Output.find("--vsync") != std::string::npos);
	CHECK(help.Output.find("--max-fps") != std::string::npos);
	for (const char *option : {"--ray-tracing", "--quality", "--fullscreen", "--master-volume", "--settings"})
		CHECK(help.Output.find(option) != std::string::npos);

	const auto conflict = engine::parallel::Capture({program.string(), "--uncapped", "--vsync"});
	REQUIRE(conflict.Started);
	CHECK(conflict.ExitCode == 2);
	CHECK(conflict.Output.find("--uncapped and --vsync cannot be combined") != std::string::npos);

	const auto wrong = engine::parallel::Capture({program.string(), "--ray-tracing", "sometimes"});
	REQUIRE(wrong.Started);
	CHECK(wrong.ExitCode == 2);
	CHECK(wrong.Output.find("Game, Off, Performance, Quality, PathTraced") != std::string::npos);
}

TEST_CASE(
	"the locale setting is read canonical, and a bad one follows the system", "[client][localization]"
) {
	using engine::core::Flags;
	const FlagScope flags;
	REQUIRE(client::DeclareFlags());
	CHECK(client::OptionsFromFlags().Locale.empty());
	REQUIRE(
		Flags::Set("client.locale", "PT_br", engine::core::FlagSource::ConfigFile) ==
		engine::core::FlagStatus::Applied
	);
	CHECK(client::OptionsFromFlags().Locale == "pt-BR");
	REQUIRE(
		Flags::Set("client.locale", "../fr", engine::core::FlagSource::CommandLine) ==
		engine::core::FlagStatus::Applied
	);
	CHECK(client::OptionsFromFlags().Locale.empty());
}

TEST_CASE(
	"upscaling comes from the settings, and the command line goes over them", "[client][settings][upscale]"
) {
	using engine::core::Flags;
	using engine::core::FlagSource;
	using engine::core::FlagStatus;
	using engine::scene::Upscaler;
	const FlagScope flags;
	REQUIRE(client::DeclareFlags());
	CHECK(client::OptionsFromFlags().Upscale == engine::scene::UpscaleOptions{});
	REQUIRE(Flags::Set("client.upscaler", "fsr2", FlagSource::ConfigFile) == FlagStatus::Applied);
	REQUIRE(Flags::Set("client.render-scale", "50%", FlagSource::ConfigFile) == FlagStatus::Applied);
	REQUIRE(Flags::Set("client.upscale-target", "1440p", FlagSource::ConfigFile) == FlagStatus::Applied);
	REQUIRE(Flags::Set("client.upscale-sharpness", "0.5", FlagSource::ConfigFile) == FlagStatus::Applied);
	const engine::scene::UpscaleOptions configured = client::OptionsFromFlags().Upscale;
	CHECK(configured.Method == Upscaler::FSR2);
	CHECK(configured.RenderScale == 0.5f);
	CHECK(configured.TargetLines == 1440);
	CHECK(configured.Sharpness == 0.5f);

	const auto read = [&](std::vector<std::string> words, engine::scene::UpscaleOptions &options) {
		words.insert(words.begin(), "client");
		std::vector<char *> argv;
		for (std::string &word : words)
			argv.push_back(word.data());
		engine::core::Arguments arguments("client", "test");
		client::DeclareUpscaleOptions(arguments);
		REQUIRE(arguments.Parse(static_cast<int>(argv.size()), argv.data()).Ok);
		std::string error;
		const bool taken = client::ReadUpscaleOptions(arguments, options, error);
		CHECK(taken == error.empty());
		return error;
	};
	engine::scene::UpscaleOptions options = configured;
	CHECK(read({}, options).empty());
	CHECK(options == configured);
	CHECK(read({"--upscaler", "FSR1", "--upscale-target", "window"}, options).empty());
	CHECK(options.Method == Upscaler::FSR1);
	CHECK(options.TargetLines == 0);
	CHECK(options.RenderScale == 0.5f);
	CHECK(read({"--upscaler", "xess"}, options).find("Default, None, Temporal") != std::string::npos);

	// A settings file with a word nobody knows keeps the default and the rest of the file.
	REQUIRE(Flags::Set("client.upscaler", "xess", FlagSource::Environment) == FlagStatus::Applied);
	CHECK(client::OptionsFromFlags().Upscale.Method == Upscaler::Default);
	CHECK(client::OptionsFromFlags().Upscale.TargetLines == 1440);
}

TEST_CASE("the player settings of the settings file are start values", "[client][settings]") {
	using engine::core::Flags;
	using engine::core::FlagSource;
	using engine::core::FlagStatus;
	const FlagScope flags;
	REQUIRE(client::DeclareFlags());
	const client::Options untouched = client::OptionsFromFlags();
	CHECK(untouched.Graphics == engine::scene::PlayerGraphics{});
	CHECK(untouched.MasterVolume == 1.0f);
	CHECK_FALSE(untouched.Fullscreen);
	REQUIRE(Flags::Set("client.ray-tracing", "pathtraced", FlagSource::ConfigFile) == FlagStatus::Applied);
	REQUIRE(Flags::Set("client.quality", "ultra", FlagSource::ConfigFile) == FlagStatus::Applied);
	REQUIRE(Flags::Set("client.master-volume", "40", FlagSource::ConfigFile) == FlagStatus::Applied);
	REQUIRE(Flags::Set("client.fullscreen", "true", FlagSource::ConfigFile) == FlagStatus::Applied);
	const client::Options configured = client::OptionsFromFlags();
	CHECK(configured.Graphics.RayTracing == engine::scene::RayTracingChoice::PathTraced);
	CHECK(configured.Graphics.Quality == engine::scene::QualityLevel::Game);
	CHECK(configured.MasterVolume == 0.4f);
	CHECK(configured.Fullscreen);
}
