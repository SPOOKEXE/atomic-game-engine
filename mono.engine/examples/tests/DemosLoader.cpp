#include <engine/core/Paths.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/examples/PackagedAssets.hpp>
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
			std::filesystem::create_directories(Root / "scripts" / "nested");
			std::filesystem::create_directories(Root / "worlds");
			std::filesystem::create_directories(Root / "effects");
			std::ofstream(Root / "scripts" / "Zeta.luau") << "return true\n";
			std::ofstream(Root / "scripts" / "Alpha.luau") << "return true\n";
			std::ofstream(Root / "scripts" / "Alpha.js") << "true;\n";
			for (const std::string_view name : {"TownCadence", "BufferCompute", "ForestVillage"}) {
				std::ofstream(Root / "scripts" / (std::string(name) + ".luau")) << "return true\n";
				std::ofstream(Root / "scripts" / (std::string(name) + ".js")) << "true;\n";
			}
			std::ofstream(Root / "scripts" / "notes.txt") << "not a demo\n";
			std::ofstream(Root / "scripts" / "nested" / "Hidden.luau") << "return true\n";
			std::ofstream(Root / "worlds" / "Arena.aworld") << "<World />\n";
			std::ofstream(Root / "effects" / "fox.atex") << "texture";
			std::ofstream(Root / "effects" / "rock.amesh") << "mesh";
			std::ofstream(Root / "effects" / "notes.txt") << "not packaged content";
		}

		~Fixture() {
			std::filesystem::remove_all(Root);
		}
	};
}

TEST_CASE("packaged asset discovery returns staged baked assets by relative name", "[examples][demos]") {
	const Fixture fixture;
	const std::vector<engine::examples::PackagedAsset> assets =
		engine::examples::PackagedAssets(fixture.Root);
	REQUIRE(assets.size() == 2);
	CHECK(assets[0].Name == "effects/fox.atex");
	CHECK(assets[1].Name == "effects/rock.amesh");
	CHECK(assets[0].Path == fixture.Root / "effects" / "fox.atex");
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

TEST_CASE("demo loader resolves only direct files of the requested kind", "[examples][demos]") {
	const Fixture fixture;
	const engine::examples::DemosLoader demos(fixture.Root);

	CHECK(
		demos.Resolve(engine::examples::DemoKind::Script, "Alpha.luau") ==
		fixture.Root / "scripts" / "Alpha.luau"
	);
	CHECK(
		demos.Resolve(engine::examples::DemoKind::World, "Arena.aworld") ==
		fixture.Root / "worlds" / "Arena.aworld"
	);
	CHECK(demos.Resolve(engine::examples::DemoKind::Script, "../worlds/Arena.aworld").empty());
	CHECK(demos.Resolve(engine::examples::DemoKind::Script, "nested/Hidden.luau").empty());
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
		CHECK(luau->Path == fixture.Root / "scripts" / luauName);
		CHECK(javascript->Path == fixture.Root / "scripts" / javascriptName);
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
		std::ofstream(fixture.Root / "scripts" / (std::string(name) + ".luau")) << "return true\n";
	}
	std::ofstream(fixture.Root / "worlds" / "Rally.aworld") << "<World />\n";
	CHECK(games() == std::vector<std::string>{"Island.luau", "Rally.luau", "Tuft.luau"});

	std::ofstream(fixture.Root / "scripts" / "Space Demo.luau") << "return true\n";
	CHECK(games() == std::vector<std::string>{"Island.luau", "Rally.luau", "Space Demo.luau", "Tuft.luau"});
}

TEST_CASE("staged demo tree contains script and authored world demos", "[examples][demos]") {
	const std::filesystem::path previous = engine::core::Paths::Assets();
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");

	const engine::examples::DemosLoader demos;
	CHECK(demos.Find(engine::examples::DemoKind::Script, "Rings.luau").has_value());
	CHECK(demos.Find(engine::examples::DemoKind::Script, "Workshop.luau").has_value());
	CHECK(demos.Find(engine::examples::DemoKind::Script, "PbrTextureUniqueStress.luau").has_value());
	CHECK(demos.Find(engine::examples::DemoKind::Script, "PbrTextureInstanceStress.luau").has_value());
	CHECK(demos.Find(engine::examples::DemoKind::World, "TornadoSim.aworld").has_value());
	const auto island = demos.Find(engine::examples::DemoKind::Script, "Island.luau");
	REQUIRE(island.has_value());
	CHECK(island->Game);

	engine::core::Paths::SetAssetsOverride(previous);
}
