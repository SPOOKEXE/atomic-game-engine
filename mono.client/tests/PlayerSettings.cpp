#include <engine/core/Arguments.hpp>
#include <engine/core/Flags.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <client/PlayerSettings.hpp>
#include <client/Settings.hpp>
#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

TEST_SUITE_ID("client.player-settings")
TEST_DEPENDS("engine.core.flags")

using client::Options;
using client::PlayerSettings;
using client::RowContext;
using client::SettingKind;
using client::SettingRow;
using engine::scene::RayTracingChoice;
using engine::scene::Upscaler;

namespace {
	// A folder of this test's own, gone afterwards.
	struct Scratch {
		std::filesystem::path Folder = std::filesystem::temp_directory_path() /
									   ("mono-settings-" + std::to_string(std::random_device{}()));
		std::filesystem::path File = Folder / "own" / "settings.json";

		~Scratch() {
			std::error_code ignored;
			std::filesystem::remove_all(Folder, ignored);
		}
		std::string Text() const {
			std::ifstream input(File, std::ios::binary);
			std::ostringstream text;
			text << input.rdbuf();
			return text.str();
		}
		nlohmann::json Json() const {
			return nlohmann::json::parse(Text());
		}
		void Write(const std::string &text) const {
			std::filesystem::create_directories(File.parent_path());
			std::ofstream(File, std::ios::binary | std::ios::trunc) << text;
		}
		size_t Files() const {
			size_t count = 0;
			for ([[maybe_unused]] const auto &entry : std::filesystem::directory_iterator(File.parent_path()))
				count++;
			return count;
		}
		// What a client started with this file runs on.
		Options Start() const {
			Options options;
			options.PlayerSettingsFile = File;
			return options;
		}
	};

	RowContext Machine() {
		RowContext context;
		for (const Upscaler upscaler : engine::scene::Upscalers())
			context.Upscalers.push_back({upscaler, {}});
		context.Window = {2560, 1440};
		context.Locales = {"de", "fr"};
		context.SystemLocale = "en-GB";
		return context;
	}

	SettingRow RowOf(PlayerSettings &settings, std::string_view id, RowContext context = Machine()) {
		const std::vector<SettingRow> rows = settings.Rows(std::move(context));
		const auto row = std::ranges::find(rows, id, &SettingRow::Id);
		REQUIRE(row != rows.end());
		return *row;
	}

	bool Set(PlayerSettings &settings, std::string_view id, std::string_view value) {
		std::string failure;
		const bool taken = settings.Set(id, value, failure);
		CHECK(taken == failure.empty());
		return taken;
	}

	// Long enough with a picture for every trial to end and the file to be written.
	void Play(PlayerSettings &settings, double from = 0.0) {
		for (double second = from; second <= from + 12.0; second += 0.5)
			settings.Tick(second, true);
	}

	// Another value than the one a row has, which this machine allows.
	std::string Another(const SettingRow &row) {
		if (row.Kind == SettingKind::Toggle) return row.Value == "on" ? "off" : "on";
		if (row.Kind == SettingKind::Range)
			return std::to_string(static_cast<int>(row.Minimum + row.Step * 5));
		// The last, since the first upscaler has only one size to draw.
		if (!row.Choices.empty() && row.Choices.back().Value != row.Value) return row.Choices.back().Value;
		FAIL(row.Id << " offers nothing else");
		return {};
	}
}

TEST_CASE("every player setting survives a restart and can be put back", "[client][settings]") {
	const Scratch scratch;
	std::map<std::string, std::string> chosen;
	Options played;
	{
		PlayerSettings settings(scratch.Start());
		const std::vector<SettingRow> first = settings.Rows(Machine());
		REQUIRE(first.size() == 16);
		std::set<std::string> ids;
		for (const SettingRow &shown : first) {
			INFO(shown.Id);
			CHECK(ids.insert(shown.Id).second);
			CHECK_FALSE(shown.Label.empty());
			CHECK_FALSE(shown.Shown.empty());
			CHECK_FALSE(shown.Changed);
			// The sizes open once the upscaler above them is no longer the game's.
			const SettingRow row = RowOf(settings, shown.Id);
			// The limit does nothing under vertical sync, so it is set before that.
			if (row.Id == "vertical-sync") REQUIRE(Set(settings, "frame-limit", "144"));
			if (row.Id == "frame-limit") {
				CHECK(row.Refusal.find("vertical sync") != std::string::npos);
				chosen[row.Id] = "144";
				continue;
			}
			REQUIRE(row.Refusal.empty());
			chosen[row.Id] = Another(row);
			REQUIRE(Set(settings, row.Id, chosen[row.Id]));
			CHECK(settings.Value(row.Id) == chosen[row.Id]);
			CHECK(RowOf(settings, row.Id).Changed);
		}
		Play(settings);
		settings.Apply(played);
	}
	// The first start after it still tries what is only seen then.
	for (int start = 0; start < 3; start++) {
		INFO("start " << start);
		PlayerSettings settings(scratch.Start());
		for (const auto &[id, value] : chosen) {
			INFO(id);
			CHECK(settings.Value(id) == value);
		}
		Options options;
		settings.Apply(options);
		CHECK(options.Upscale == played.Upscale);
		CHECK(options.Graphics == played.Graphics);
		CHECK(options.Uncapped == played.Uncapped);
		CHECK(options.MaximumFrameRate == 144);
		CHECK(options.TextureStreamingBytes == played.TextureStreamingBytes);
		CHECK(options.TextureAnisotropy == played.TextureAnisotropy);
		CHECK(options.Locale == played.Locale);
		CHECK(options.MasterVolume == played.MasterVolume);
		CHECK(options.InterfaceScale == played.InterfaceScale);
		CHECK(options.TextScale == played.TextScale);
		CHECK(options.Fullscreen);
		CHECK_FALSE(options.EnableParticles);
		CHECK_FALSE(options.EnablePostProcessing);
		Play(settings);
	}
	const nlohmann::json file = scratch.Json();
	CHECK(file["version"] == 1);
	CHECK(file["settings"]["particles"] == false);
	CHECK(file["settings"]["frame-limit"] == 144);
	CHECK(file["settings"].size() == chosen.size());
	CHECK_FALSE(file.contains("trial"));
	CHECK(scratch.Files() == 1);

	{
		PlayerSettings settings(scratch.Start());
		std::string failure;
		for (const auto &[id, value] : chosen)
			CHECK(settings.Reset(id, failure));
		for (const SettingRow &row : settings.Rows(Machine()))
			CHECK_FALSE(row.Changed);
		Options options;
		options.Width = 99;
		settings.Apply(options);
		CHECK(options.Width == 99);
		CHECK(options.Uncapped);
		CHECK(options.TextureAnisotropy == 0);
		CHECK(options.TextureStreamingBytes == Options::DEFAULT_TEXTURE_STREAMING_BYTES);
		CHECK(options.TextureBudgetBytes == 0);
		CHECK(options.Upscale == engine::scene::UpscaleOptions{});
	}
	CHECK(scratch.Json()["settings"].empty());
}

TEST_CASE("a damaged settings file gives start values and is kept until a change", "[client][settings]") {
	const Scratch scratch;
	const std::string text = GENERATE(
		std::string("{\"version\": 1, \"settings\": {\"particles\": fal"),
		std::string(),
		std::string("[1, 2]"),
		std::string("{\"settings\": 5}"),
		std::string(2u * 1024u * 1024u, ' ')
	);
	scratch.Write(text);
	{
		PlayerSettings settings(scratch.Start());
		CHECK(settings.Problem().find("damaged") != std::string::npos);
		for (const SettingRow &row : settings.Rows(Machine()))
			CHECK_FALSE(row.Changed);
		Play(settings);
		settings.Leave();
	}
	CHECK(scratch.Text() == text);
	{
		PlayerSettings settings(scratch.Start());
		REQUIRE(Set(settings, "master-volume", "60"));
		settings.Flush();
		CHECK(settings.Problem().empty());
	}
	CHECK(scratch.Json()["settings"]["master-volume"] == 60);
	std::filesystem::path aside = scratch.File;
	aside += ".damaged";
	CHECK(std::filesystem::file_size(aside) == text.size());
}

TEST_CASE("names and values of another version stay in the settings file", "[client][settings]") {
	const Scratch scratch;
	scratch.Write(R"({
		"version": 7,
		"somebody": {"else": [1, 2]},
		"settings": {
			"model-detail": "Ultra", "quality": "Ultra", "interface-size": 900, "texture-sharpness": "much",
			"master-volume": 62, "particles": false, "text-size": null, "frame-limit": "no-limit",
			"language": "../fr"
		}
	})");
	const std::string before = scratch.Text();
	PlayerSettings settings(scratch.Start());
	// What does not fit gives that row's start value, and the rest of the file counts.
	CHECK(settings.Value("quality") == "Game");
	CHECK(settings.Value("interface-size") == "100");
	CHECK(settings.Value("texture-sharpness") == "4");
	CHECK(settings.Value("text-size") == "100");
	CHECK(settings.Value("language") == "system");
	CHECK(settings.Value("particles") == "off");
	CHECK(settings.Value("master-volume") == "60");
	CHECK_FALSE(settings.Value("model-detail"));
	for (const char *id : {"quality", "interface-size", "texture-sharpness", "text-size", "language"})
		CHECK(settings.Problem().find(id) != std::string::npos);
	Play(settings);
	settings.Leave();
	CHECK(scratch.Text() == before);

	REQUIRE(Set(settings, "particles", "on"));
	settings.Flush();
	const nlohmann::json file = scratch.Json();
	CHECK(file["version"] == 7);
	CHECK(file["somebody"] == nlohmann::json::parse(R"({"else": [1, 2]})"));
	CHECK(file["settings"]["model-detail"] == "Ultra");
	CHECK(file["settings"]["quality"] == "Ultra");
	CHECK(file["settings"]["interface-size"] == 900);
	CHECK(file["settings"]["particles"] == true);

	// Two clients of one person keep each other's changes.
	PlayerSettings other(scratch.Start());
	REQUIRE(Set(other, "text-size", "150"));
	other.Flush();
	REQUIRE(Set(settings, "quality", "Low"));
	settings.Leave();
	CHECK(scratch.Json()["settings"]["text-size"] == 150);
	CHECK(scratch.Json()["settings"]["quality"] == "Low");
}

TEST_CASE("the command line goes before the player and is never written down", "[client][settings]") {
	using engine::core::Flags;
	using engine::core::FlagSource;
	using engine::core::FlagStatus;
	struct FlagScope {
		FlagScope() {
			Flags::Reset();
		}
		~FlagScope() {
			Flags::Reset();
		}
	} const scope;
	REQUIRE(client::DeclareFlags());
	REQUIRE(Flags::Set("client.particles", "false", FlagSource::ConfigFile) == FlagStatus::Applied);
	REQUIRE(Flags::Set("client.post-processing", "false", FlagSource::Environment) == FlagStatus::Applied);
	REQUIRE(Flags::Set("client.upscaler", "FSR2", FlagSource::CommandLine) == FlagStatus::Applied);

	const auto read = [](std::vector<std::string> words, Options &options) {
		words.insert(words.begin(), "client");
		std::vector<char *> argv;
		for (std::string &word : words)
			argv.push_back(word.data());
		engine::core::Arguments arguments("client", "test");
		client::DeclareSettingOptions(arguments);
		arguments.Value("max-fps", "N", "");
		arguments.Value("rendering-profile", "NAME", "");
		REQUIRE(arguments.Parse(static_cast<int>(argv.size()), argv.data()).Ok);
		std::string error;
		const bool taken = client::ReadSettingOptions(arguments, options, error);
		CHECK(taken == error.empty());
		return error;
	};
	Options wrong;
	CHECK(read({"--quality", "ultra"}, wrong).find("Game, Low, Medium, High") != std::string::npos);
	CHECK(read({"--master-volume", "101"}, wrong).find("0 to 100") != std::string::npos);
	CHECK(read({"--master-volume", "nan"}, wrong).find("0 to 100") != std::string::npos);
	CHECK(wrong.PinnedSettings.empty());

	Options options = client::OptionsFromFlags();
	REQUIRE(
		read({"--max-fps", "7", "--fullscreen", "--quality", "low", "--rendering-profile", "Mine"}, options)
			.empty()
	);
	options.MaximumFrameRate = 7;
	std::map<std::string, std::string> pins;
	for (const client::SettingPin &pin : options.PinnedSettings)
		pins[pin.Id] = pin.Reason;
	const std::string typed = "set on the command line";
	CHECK(
		pins == std::map<std::string, std::string>{
					{"ray-tracing", typed},
					{"upscaler", typed},
					{"quality", typed},
					{"post-processing", "set in the environment"},
					{"frame-limit", typed},
					{"fullscreen", typed},
				}
	);

	const Scratch scratch;
	scratch.Write(R"({"version": 1, "settings": {"frame-limit": 240, "quality": "High", "text-size": 125}})");
	const std::string before = scratch.Text();
	options.PlayerSettingsFile = scratch.File;
	PlayerSettings settings(options);
	// A value this run was told holds, though a menu could not choose it.
	CHECK(settings.Value("frame-limit") == "7");
	CHECK(settings.Value("quality") == "Low");
	CHECK(settings.Value("text-size") == "125");
	CHECK(settings.Value("particles") == "off");
	const SettingRow limit = RowOf(settings, "frame-limit");
	CHECK(limit.Refusal == typed);
	CHECK(limit.Shown == "7");
	CHECK_FALSE(limit.Changed);
	std::string failure;
	CHECK_FALSE(settings.Set("frame-limit", "60", failure));
	CHECK(failure == typed);
	CHECK_FALSE(settings.Reset("quality", failure));
	// The settings file of a deployment is only where the player starts.
	CHECK(Set(settings, "particles", "on"));
	settings.Apply(options);
	CHECK(options.MaximumFrameRate == 7);
	CHECK(options.Graphics.Quality == engine::scene::QualityLevel::Low);
	CHECK(options.EnableParticles);
	CHECK(options.TextScale == 1.25f);
	Play(settings);
	const nlohmann::json file = scratch.Json();
	CHECK(file["settings"]["frame-limit"] == 240);
	CHECK(file["settings"]["quality"] == "High");
	CHECK_FALSE(file["settings"].contains("fullscreen"));
	// The next run without them has the player's own again.
	PlayerSettings next(scratch.Start());
	CHECK(next.Value("frame-limit") == "240");
	CHECK(next.Value("quality") == "High");
	CHECK(before != scratch.Text());
}

TEST_CASE("a graphics change that ends the client is gone at the next start", "[client][settings]") {
	const Scratch scratch;
	{
		PlayerSettings settings(scratch.Start());
		REQUIRE(Set(settings, "ray-tracing", "Performance"));
		Play(settings);
	}
	// What the file holds when a client hangs is all a next one gets.
	const auto hung = [&](PlayerSettings &settings) {
		const std::string text = scratch.Text();
		settings.Flush();
		return text;
	};
	SECTION("it hangs before or after the first picture") {
		const bool pictured = GENERATE(false, true);
		std::string left;
		{
			PlayerSettings settings(scratch.Start());
			REQUIRE(Set(settings, "ray-tracing", "PathTraced"));
			REQUIRE(Set(settings, "text-size", "150"));
			settings.Tick(100.0, pictured);
			settings.Tick(100.25, pictured);
			CHECK(scratch.Json()["settings"]["ray-tracing"] == "Performance");
			settings.Tick(100.5, pictured);
			CHECK(scratch.Json()["settings"]["ray-tracing"] == "PathTraced");
			CHECK(scratch.Json()["trial"]["ray-tracing"]["before"] == "Performance");
			settings.Tick(109.75, pictured);
			left = hung(settings);
		}
		scratch.Write(left);
		PlayerSettings next(scratch.Start());
		CHECK(next.Value("ray-tracing") == "Performance");
		CHECK(next.Value("text-size") == "150");
		CHECK(RowOf(next, "ray-tracing").Note.find("Put back") == 0);
		CHECK_FALSE(scratch.Json().contains("trial"));
		CHECK(scratch.Json()["settings"]["ray-tracing"] == "Performance");
		REQUIRE(Set(next, "ray-tracing", "Off"));
		CHECK(RowOf(next, "ray-tracing").Note.empty());
	}
	SECTION("ten seconds of pictures keep it, and a change of a change starts again") {
		PlayerSettings settings(scratch.Start());
		REQUIRE(Set(settings, "ray-tracing", "Quality"));
		settings.Tick(0.0, false);
		settings.Tick(50.0, true);
		settings.Tick(55.0, true);
		REQUIRE(Set(settings, "ray-tracing", "PathTraced"));
		settings.Tick(58.0, true);
		settings.Tick(67.75, true);
		settings.Flush();
		CHECK(scratch.Json()["trial"]["ray-tracing"]["before"] == "Performance");
		settings.Tick(68.0, true);
		settings.Flush();
		CHECK_FALSE(scratch.Json().contains("trial"));
		// Back to the proved value needs no proof.
		REQUIRE(Set(settings, "ray-tracing", "Off"));
		REQUIRE(Set(settings, "ray-tracing", "PathTraced"));
		settings.Flush();
		CHECK_FALSE(scratch.Json().contains("trial"));
		// Neither do the start values, whatever they replace.
		std::string failure;
		REQUIRE(Set(settings, "ray-tracing", "Off"));
		REQUIRE(settings.Reset("ray-tracing", failure));
		settings.Flush();
		CHECK_FALSE(scratch.Json().contains("trial"));
		CHECK_FALSE(scratch.Json()["settings"].contains("ray-tracing"));
	}
	SECTION("a person who leaves keeps what they saw") {
		const bool pictured = GENERATE(false, true);
		{
			PlayerSettings settings(scratch.Start());
			REQUIRE(Set(settings, "ray-tracing", "PathTraced"));
			REQUIRE(Set(settings, "particles", "off"));
			settings.Tick(0.0, pictured);
			settings.Leave();
		}
		PlayerSettings next(scratch.Start());
		CHECK(next.Value("ray-tracing") == (pictured ? "PathTraced" : "Performance"));
		CHECK(next.Value("particles") == (pictured ? "off" : "on"));
	}
	SECTION("what is seen at the next start is tried there") {
		{
			PlayerSettings settings(scratch.Start());
			REQUIRE(Set(settings, "texture-memory", "4000"));
			CHECK(settings.Value("texture-memory") == "3968");
			CHECK(RowOf(settings, "texture-memory").Note == "Seen at the next start");
			Play(settings);
			settings.Leave();
			CHECK(scratch.Json()["trial"]["texture-memory"]["tried"] == false);
		}
		const bool hangs = GENERATE(false, true);
		{
			// A run that was told another size says nothing about this one.
			Options told = scratch.Start();
			told.PinnedSettings = {{"texture-memory", "set on the command line"}};
			PlayerSettings settings(told);
			CHECK(settings.Value("texture-memory") == "384");
			Play(settings);
		}
		{
			PlayerSettings settings(scratch.Start());
			CHECK(settings.Value("texture-memory") == "3968");
			// Said before the renderer starts.
			CHECK(scratch.Json()["trial"]["texture-memory"]["tried"] == true);
			Options options;
			settings.Apply(options);
			CHECK(options.TextureStreamingBytes == 3968u * 1024u * 1024u);
			CHECK(options.TextureBudgetBytes > options.TextureStreamingBytes);
			if (!hangs) Play(settings);
		}
		PlayerSettings next(scratch.Start());
		CHECK(next.Value("texture-memory") == (hangs ? "384" : "3968"));
	}
}

TEST_CASE("a setting refuses what it cannot be and counts what changed", "[client][settings]") {
	const Scratch scratch;
	PlayerSettings settings(scratch.Start());
	CHECK(settings.ChangedSince(0).size() == settings.Rows(Machine()).size());
	const uint64_t start = settings.Revision();
	CHECK(settings.ChangedSince(start).empty());

	RowContext weak = Machine();
	weak.Upscalers.back().Refusal = "needs an NVIDIA card";
	weak.RayTracing = {{RayTracingChoice::PathTraced, "this card traces no rays"}};
	weak.RayTracingDrawn = "Drawn: RasterUpscaled";
	weak.FullscreenRefusal = "a panel has no screen of its own";
	(void)settings.Rows(weak);
	const std::vector<std::pair<std::string_view, std::string_view>> refused{
		{"upscaler", "DLSS"},	  {"upscaler", "xess"},		 {"ray-tracing", "PathTraced"},
		{"drawn-size", "50%"},	  {"shown-size", "1440p"},	 {"fullscreen", "on"},
		{"particles", "maybe"},	  {"interface-size", "nan"}, {"interface-size", "inf"},
		{"interface-size", "49"}, {"interface-size", "201"}, {"interface-size", "100 "},
		{"interface-size", ""},	  {"frame-limit", "29"},	 {"frame-limit", "1001"},
		{"frame-limit", "60.5"},  {"language", "../fr"},	 {"nobody", "on"},
		{"master-volume", "-1"},
	};
	for (const auto &[id, value] : refused) {
		INFO(id << " = " << value);
		CHECK_FALSE(Set(settings, id, value));
	}
	std::string failure;
	CHECK_FALSE(settings.Set("upscaler", "DLSS", failure));
	CHECK(failure == "needs an NVIDIA card");
	CHECK_FALSE(settings.Reset("nobody", failure));
	CHECK(settings.Revision() == start);
	CHECK(RowOf(settings, "ray-tracing", weak).Note == "Drawn: RasterUpscaled");
	CHECK(RowOf(settings, "drawn-size", weak).Shown == "Set by the game");
	CHECK(RowOf(settings, "drawn-size", weak).Refusal == "set by the game");

	// Choosing what is chosen is no change, and nothing so far was worth a file.
	CHECK(Set(settings, "particles", "on"));
	CHECK(settings.Reset("particles", failure));
	Play(settings);
	settings.Leave();
	CHECK(settings.Revision() == start);
	CHECK_FALSE(std::filesystem::exists(scratch.File));

	// Numbers snap to the step, and words are read in any case.
	CHECK(Set(settings, "interface-size", "123"));
	CHECK(RowOf(settings, "interface-size").Shown == "125 %");
	CHECK(settings.Revision() == start + 1);
	CHECK(settings.ChangedSince(start) == std::vector<std::string_view>{"interface-size"});
	CHECK(Set(settings, "language", "pt_br"));
	CHECK(RowOf(settings, "language").Choices.back().Value == "pt-BR");
	CHECK(Set(settings, "frame-limit", "157"));
	CHECK(RowOf(settings, "frame-limit").Shown == "157");

	// The sizes follow the upscaler: a size it does not take is fitted, and the menu says which.
	CHECK(Set(settings, "upscaler", "fsr2"));
	CHECK(Set(settings, "drawn-size", "67%"));
	CHECK(RowOf(settings, "drawn-size").Shown == "1707 x 960 (67%)");
	CHECK(RowOf(settings, "shown-size").Shown == "Window 2560 x 1440");
	CHECK_FALSE(Set(settings, "drawn-size", "77%"));
	CHECK(Set(settings, "shown-size", "1080"));
	CHECK(RowOf(settings, "drawn-size").Shown == "1280 x 720 (67%)");
	const uint64_t sized = settings.Revision();
	CHECK(Set(settings, "upscaler", "Neural"));
	CHECK(settings.ChangedSince(sized) == std::vector<std::string_view>{"upscaler", "drawn-size"});
	CHECK(RowOf(settings, "drawn-size").Shown == "960 x 540 (50%)");
	CHECK(RowOf(settings, "drawn-size").Choices.size() == 1);

	// A choice from another machine stays, and the row says what becomes of it.
	(void)settings.Rows(Machine());
	CHECK(Set(settings, "upscaler", "DLSS"));
	CHECK(RowOf(settings, "upscaler", weak).Note == "The next best draws in place of DLSS");

	// With nothing new to say the file is left alone.
	Play(settings);
	settings.Leave();
	const auto written = std::filesystem::last_write_time(scratch.File);
	const std::string text = scratch.Text();
	for (int run = 0; run < 2; run++) {
		PlayerSettings again(scratch.Start());
		(void)again.Rows(Machine());
		Play(again);
		again.Leave();
	}
	CHECK(std::filesystem::last_write_time(scratch.File) == written);
	CHECK(scratch.Text() == text);

	// One without a file works for as long as it lives.
	PlayerSettings memory{Options{}};
	CHECK(Set(memory, "master-volume", "30"));
	Play(memory);
	Options options;
	memory.Apply(options);
	CHECK(options.MasterVolume == 0.3f);
}
