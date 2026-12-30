// The edits of a planet in a place file, packed ones too, and a file from before there were
// packs.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/CellSpill.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.planetedits")
TEST_DEPENDS("engine.scene.planetedits")

using namespace engine;
using namespace engine::scene;

namespace {
	// Every edited region of a world with its bytes.
	std::map<TerrainRegionKey, std::vector<std::byte>> EditsOf(ecs::Store &store) {
		std::map<TerrainRegionKey, std::vector<std::byte>> edits;
		for (const TerrainRegionKey &key : EditedTerrainRegions(store))
			REQUIRE(ReadTerrainRegion(store, key, edits[key]));
		return edits;
	}

	// One brick each on a square of a planet's side, no two alike.
	std::vector<TerrainPlacedBrick> Square(int32_t level, int32_t side) {
		std::vector<TerrainPlacedBrick> bricks;
		std::minstd_rand random(1);
		for (int32_t x = 0; x < side; ++x)
			for (int32_t z = 0; z < side; ++z) {
				auto brick = std::make_shared<TerrainBrick>();
				// Rough on one side, so that a pack is large enough for the disk.
				brick->Distance.fill(90);
				for (int32_t corner = 0; corner < 256; ++corner)
					brick->Distance[size_t(corner)] = int8_t(int32_t(random() % 101) - 50);
				brick->Material.fill(uint8_t(x & 7));
				bricks.push_back({{x, level, z}, std::move(brick), 0});
			}
		return bricks;
	}
}

TEST_CASE("a planet's edits are saved with their place, packed or not, and load again", "[game][terrain]") {
	game::RegisterGameClasses();
	const std::filesystem::path root =
		std::filesystem::temp_directory_path() / ("planetfile-" + std::to_string(std::random_device{}()));
	std::filesystem::create_directories(root);
	{
		world::CellSpill spill({.Root = root});
		world::Universe universe;
		const world::WorldId dug = universe.Create({.Name = core::Name("Dug")});
		std::map<TerrainRegionKey, std::vector<std::byte>> before;
		universe.Enter(dug, [&](ecs::Store &store) {
			InstallServices(store);
			const ecs::Entity terrain = TerrainInstanceOf(store);
			store.GetMutable<SmoothTerrain>(terrain)->Smooth = true;
			const ecs::Entity planet =
				store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Planet");
			store.GetMutable<TerrainPlanet>(planet)->Radius = 500'000.0f;
			store.GetMutable<TerrainPlanet>(planet)->Position = {};
			store.SetParent(planet, terrain);
			for (const int32_t level : {31'250, -31'250}) {
				REQUIRE(SetTerrainBricks(store, Square(level, 176)));
				for (int tick = 0; tick < 400; ++tick)
					PageTerrainEdits(store, &spill);
			}
			REQUIRE(SetTerrainBricks(store, Square(0, 4), TerrainMatter::Water));
			const TerrainEditsStatistics now = TerrainEditsStatisticsOf(store);
			REQUIRE(now.Packs > 0);
			REQUIRE(now.Regions > 0);
			REQUIRE(spill.Statistics().Cells > 0);
			before = EditsOf(store);
			CHECK(now.Bricks + now.PackedBricks == 2 * 176 * 176 + 16);
		});

		std::string error;
		const std::string document = game::WriteWorldDocument(universe, dug, error);
		INFO(error);
		REQUIRE_FALSE(document.empty());
		WARN(2 * 176 * 176 << " bricks take " << document.size() / 1024 << " KiB in a place file");

		const world::WorldId loaded =
			game::ReadWorldDocument(universe, document, core::Name("Loaded"), error);
		INFO(error);
		REQUIRE(loaded.IsValid());
		universe.Enter(loaded, [&](ecs::Store &store) {
			CHECK(EditsOf(store) == before);
			// It goes on as the world that was saved did.
			const TerrainRegionKey first = before.begin()->first;
			CHECK(WriteTerrainRegion(store, first, {}) == nullptr);
			for (int tick = 0; tick < 100; ++tick)
				PageTerrainEdits(store);
			CHECK(EditedTerrainRegions(store).size() == before.size() - 1);
			CHECK(TerrainEditsStatisticsOf(store).Bricks <= MAX_TERRAIN_BRICKS);
		});
	}
	std::filesystem::remove_all(root);
}

TEST_CASE("a place file from before there were packs still has its edits", "[game][terrain]") {
	game::RegisterGameClasses();
	// Written by the engine as it was before.
	constexpr const char *OLD = R"(<?xml version="1.0" encoding="UTF-8"?>
<World format="3" name="Old">
	<WorldProperties tickRate="60" />
	<Item class="Workspace" name="Workspace" id="1">
		<Item class="Terrain" name="Terrain" id="2">
			<Property name="Smooth" type="bool">true</Property>
			<Item class="TerrainRegion" name="TerrainRegion" id="3">
				<Property name="Bricks" type="string">atomic-terrain-1:KLUv/WAxAfUBADQDVFJHMQEAAAD/////AgAAACAPgQ+RD6EPsQ/BD9EP4Q/xDwEPEQ8hDzEPQQ9RD2EPcf8DAgA5EUf3UBUU</Property>
			</Item>
		</Item>
	</Item>
</World>
)";
	world::Universe universe;
	std::string error;
	const world::WorldId old = game::ReadWorldDocument(universe, OLD, core::Name("Old"), error);
	INFO(error);
	REQUIRE(old.IsValid());
	universe.Enter(old, [&](ecs::Store &store) {
		CHECK(EditedTerrainRegions(store) == std::vector{TerrainRegionKey{1, -1, 2}});
		const TerrainSnapshot ground = TerrainSnapshotOf(store);
		REQUIRE(ground.Volume->Bricks().size() == 1);
		const TerrainBrick *const brick = ground.Volume->Find({3, -2, 5});
		REQUIRE(brick != nullptr);
		size_t wrong = 0;
		for (size_t corner = 0; corner < brick->Distance.size(); ++corner)
			wrong += brick->Distance[corner] != int8_t(int(corner / 16 % 16) * 16 - 127) ||
					 brick->Material[corner] != 3;
		CHECK(wrong == 0);
	});
}
