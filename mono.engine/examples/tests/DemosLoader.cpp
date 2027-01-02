#include <engine/core/Paths.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/script/Language.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.examples.demos-loader")

namespace {
	struct Fixture {
		std::filesystem::path Root = std::filesystem::temp_directory_path() / "atomic-engine-demos-loader";

		Fixture() {
			std::filesystem::remove_all(Root);
			Write("Zeta/Zeta.luau");
			Write("Alpha/Alpha.luau");
			Write("Alpha/Alpha.js");
			Write("Alpha/Alpha.client.luau");
			for (const std::string_view name : {"TownCadence", "BufferCompute", "ForestVillage"}) {
				Write(Beside(name, ".luau"));
				Write(Beside(name, ".js"));
			}
			Write("Arena/ArenaPad.luau");
			Write("Arena/notes.txt");
			Write("Arena/libraries/Hidden.luau");
			Write("Arena/Arena.aworld");
			Write("Loose.luau");
		}

		static std::string Beside(std::string_view demo, std::string_view extension) {
			return std::string(demo) + "/" + std::string(demo) + std::string(extension);
		}

		void Write(const std::string &name) const {
			std::filesystem::create_directories((Root / name).parent_path());
			std::ofstream(Root / name) << "true\n";
		}

		~Fixture() {
			std::filesystem::remove_all(Root);
		}
	};
}

TEST_CASE("demo loader lists scripts and worlds by kind", "[examples][demos]") {
	const Fixture fixture;
	const engine::examples::DemosLoader demos(fixture.Root);

	const auto scripts = demos.List(engine::examples::DemoKind::Script);
	REQUIRE(scripts.size() == 8);
	CHECK(scripts[0].Name == "Alpha.luau");
	CHECK(scripts[1].Name == "BufferCompute.js");
	CHECK(scripts[2].Name == "BufferCompute.luau");
	CHECK(scripts[3].Name == "ForestVillage.js");
	CHECK(scripts[4].Name == "ForestVillage.luau");
	CHECK(scripts[5].Name == "TownCadence.js");
	CHECK(scripts[6].Name == "TownCadence.luau");
	CHECK(scripts[7].Name == "Zeta.luau");
	CHECK(scripts[0].Kind == engine::examples::DemoKind::Script);

	const auto worlds = demos.List(engine::examples::DemoKind::World);
	REQUIRE(worlds.size() == 1);
	CHECK(worlds[0].Name == "Arena.aworld");
	CHECK(worlds[0].Kind == engine::examples::DemoKind::World);

	const auto all = demos.List();
	REQUIRE(all.size() == 9);
	CHECK(all[0].Kind == engine::examples::DemoKind::Script);
	CHECK(all[8].Kind == engine::examples::DemoKind::World);
}

TEST_CASE("demo loader names every demo once and finds each without its kind", "[examples][demos]") {
	const Fixture fixture;
	fixture.Write("beta/beta.luau");
	const engine::examples::DemosLoader demos(fixture.Root);

	const std::vector<std::string> names = demos.Names();
	CHECK(
		names == std::vector<std::string>{
					 "Alpha.luau",
					 "Arena.aworld",
					 "beta.luau",
					 "BufferCompute.js",
					 "BufferCompute.luau",
					 "ForestVillage.js",
					 "ForestVillage.luau",
					 "TownCadence.js",
					 "TownCadence.luau",
					 "Zeta.luau"
				 }
	);
	for (const std::string &name : names) {
		INFO(name);
		const auto found = demos.Find(name);
		REQUIRE(found.has_value());
		CHECK(found->Name == name);
	}
	CHECK_FALSE(demos.Find("missing.luau").has_value());
	CHECK_FALSE(demos.Find("").has_value());
}

TEST_CASE("demo loader resolves only a demo's own files of the requested kind", "[examples][demos]") {
	const Fixture fixture;
	const engine::examples::DemosLoader demos(fixture.Root);

	CHECK(
		demos.Resolve(engine::examples::DemoKind::Script, "Alpha.luau") ==
		fixture.Root / "Alpha" / "Alpha.luau"
	);
	CHECK(
		demos.Resolve(engine::examples::DemoKind::World, "Arena.aworld") ==
		fixture.Root / "Arena" / "Arena.aworld"
	);
	CHECK(demos.Resolve(engine::examples::DemoKind::Script, "../Arena/Arena.aworld").empty());
	CHECK(demos.Resolve(engine::examples::DemoKind::Script, "Hidden.luau").empty());
	CHECK(demos.Resolve(engine::examples::DemoKind::Script, "Loose.luau").empty());
	CHECK(demos.Resolve(engine::examples::DemoKind::Script, "Alpha.client.luau").empty());
	// A script for another demo's world is on no list, and a place still finds it.
	CHECK(
		demos.Resolve(engine::examples::DemoKind::Script, "ArenaPad.luau") ==
		fixture.Root / "Arena" / "ArenaPad.luau"
	);
	CHECK(demos.Resolve(engine::examples::DemoKind::Script, "Alpha.js").empty());
	CHECK(demos.Resolve(engine::examples::DemoKind::World, "Alpha.luau").empty());
	CHECK_FALSE(demos.Find(engine::examples::DemoKind::Script, "Alpha.js").has_value());
	CHECK_FALSE(demos.Find(engine::examples::DemoKind::World, "missing.aworld").has_value());
}

TEST_CASE("demo loader pairs only admitted JavaScript scripts with Luau", "[examples][demos]") {
	const Fixture fixture;
	const engine::examples::DemosLoader demos(fixture.Root);
	for (const std::string_view name : {"TownCadence", "BufferCompute", "ForestVillage"}) {
		const std::string luauName = std::string(name) + ".luau";
		const std::string javascriptName = std::string(name) + ".js";
		const auto luau = demos.Find(engine::examples::DemoKind::Script, luauName);
		const auto javascript = demos.Find(engine::examples::DemoKind::Script, javascriptName);
		REQUIRE(luau.has_value());
		REQUIRE(javascript.has_value());
		CHECK(luau->Path == fixture.Root / name / luauName);
		CHECK(javascript->Path == fixture.Root / name / javascriptName);
		CHECK(engine::script::LanguageOf(luau->Path.string()) == engine::script::Language::Luau);
		CHECK(engine::script::LanguageOf(javascript->Path.string()) == engine::script::Language::JavaScript);
	}
	CHECK(demos.Resolve(engine::examples::DemoKind::Script, "Alpha.js").empty());
}

TEST_CASE("demo loader marks exactly the listed scripts as games", "[examples][demos]") {
	const Fixture fixture;
	const engine::examples::DemosLoader demos(fixture.Root);
	const auto games = [&] {
		std::vector<std::string> names;
		for (const engine::examples::DemoEntry &demo : demos.List()) {
			INFO(demo.Name);
			const auto found = demos.Find(demo.Kind, demo.Name);
			REQUIRE(found.has_value());
			CHECK(found->Game == demo.Game);
			if (demo.Game) names.push_back(demo.Name);
		}
		return names;
	};
	CHECK(games().empty());

	// A longer name, a world of the same name and a game that is not staged are no games.
	for (const std::string_view name : {"Tuft", "Rally", "RallyTest", "Island"}) {
		fixture.Write(Fixture::Beside(name, ".luau"));
	}
	fixture.Write("Rally/Rally.aworld");
	CHECK(games() == std::vector<std::string>{"Island.luau", "Rally.luau", "Tuft.luau"});

	fixture.Write("Space Demo/Space Demo.luau");
	CHECK(games() == std::vector<std::string>{"Island.luau", "Rally.luau", "Space Demo.luau", "Tuft.luau"});
}

TEST_CASE("staged demo tree contains the script demos", "[examples][demos]") {
	const std::filesystem::path previous = engine::core::Paths::Assets();
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");

	const engine::examples::DemosLoader demos;
	CHECK(demos.Find(engine::examples::DemoKind::Script, "Rings.luau").has_value());
	CHECK(demos.Find(engine::examples::DemoKind::Script, "Workshop.luau").has_value());
	CHECK(demos.Find(engine::examples::DemoKind::Script, "PbrTextureUniqueStress.luau").has_value());
	CHECK(demos.Find(engine::examples::DemoKind::Script, "PbrTextureInstanceStress.luau").has_value());
	const auto island = demos.Find(engine::examples::DemoKind::Script, "Island.luau");
	REQUIRE(island.has_value());
	CHECK(island->Game);

	engine::core::Paths::SetAssetsOverride(previous);
}
