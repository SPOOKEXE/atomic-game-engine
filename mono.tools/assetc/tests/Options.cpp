// The cook's command line: what each option reaches, and what a mistyped one
// says.

#include <engine/core/Arguments.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <assetc/Options.hpp>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <nlohmann/json.hpp>
#include <random>
#include <string>
#include <vector>

TEST_SUITE_ID("tools.assetc.options")

namespace {
	using engine::assets::DeliveryProfile;

	engine::core::Arguments Parsed(std::initializer_list<const char *> words) {
		engine::core::Arguments arguments("cook", "test");
		assetc::DeclareCookOptions(arguments);
		static std::vector<std::string> held;
		held.assign(words.begin(), words.end());
		held.insert(held.begin(), "cook");
		std::vector<char *> argv;
		for (std::string &word : held)
			argv.push_back(word.data());
		REQUIRE(arguments.Parse(static_cast<int>(argv.size()), argv.data()).Ok);
		return arguments;
	}
}

TEST_CASE("the cook options reach the settings and name what they refuse", "[assetc][options]") {
	std::string failure;
	assetc::Settings settings;
	settings.Cache = "kept";
	REQUIRE(assetc::ReadCookOptions(Parsed({}), settings, failure));
	CHECK(settings.Cache == "kept");
	CHECK(settings.Profiles.empty());
	CHECK(settings.MobileTexture == 1024);
	CHECK_FALSE(settings.MeshLods);
	CHECK(settings.MapShrink == 1);

	REQUIRE(
		assetc::ReadCookOptions(
			Parsed(
				{"--cache", "none", "--profiles", "vr,desktop,vr", "--mobile-texture", "256", "--mesh-lods"}
			),
			settings,
			failure
		)
	);
	CHECK(settings.Cache.empty());
	CHECK(settings.Profiles == std::vector{DeliveryProfile::Desktop, DeliveryProfile::Vr});
	CHECK(settings.MobileTexture == 256);
	CHECK(settings.MeshLods);
	REQUIRE(assetc::ReadCookOptions(Parsed({"--profiles", "all"}), settings, failure));
	CHECK(settings.Profiles.size() == 3);

	for (const char *wrong : {"phone", "desktop,,vr", "base"}) {
		failure.clear();
		CHECK_FALSE(assetc::ReadCookOptions(Parsed({"--profiles", wrong}), settings, failure));
		CHECK(failure.find("--profiles") != std::string::npos);
	}
	CHECK_FALSE(assetc::ReadCookOptions(Parsed({"--mobile-texture", "-1"}), settings, failure));
	CHECK_FALSE(assetc::ReadCookOptions(Parsed({"--mobile-texture", "99999"}), settings, failure));
	CHECK(failure.find("--mobile-texture") != std::string::npos);

	REQUIRE(assetc::ReadCookOptions(Parsed({"--shrink-maps", "4"}), settings, failure));
	CHECK(settings.MapShrink == 4);
	for (const char *wrong : {"0", "3", "8", "-2"}) {
		failure.clear();
		CHECK_FALSE(assetc::ReadCookOptions(Parsed({"--shrink-maps", wrong}), settings, failure));
		CHECK(failure.find("--shrink-maps") != std::string::npos);
	}
}

TEST_CASE("the report file holds the counts and every finding", "[assetc][options]") {
	std::random_device device;
	const auto folder = std::filesystem::temp_directory_path() / ("cook-report-" + std::to_string(device()));
	const std::string path = (folder / "deep/report.json").string();
	assetc::Report report;
	report.Cooked = 3;
	report.Removed = 1;
	report.Notes.push_back({engine::bake::ImportSeverity::Error, "a.glb", "Body \xff", "no vertices"});
	REQUIRE(assetc::FinishCook(Parsed({"--report", path.c_str()}), report));
	std::ifstream file(path);
	const auto held = nlohmann::json::parse(file);
	CHECK(held["cooked"] == 3);
	CHECK(held["removed"] == 1);
	CHECK(held["notes"][0]["file"] == "a.glb");
	CHECK(held["notes"][0]["reason"] == "no vertices");
	std::filesystem::remove_all(folder);
}
