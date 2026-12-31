// The edits of a planet in a place file, packed ones too, and a file from before there were
// packs.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetWait.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/CellSpill.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <thread>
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

namespace {
	// Twelve people on a planet of 3 km, who all go at once to where somebody built a mound
	// or dug a pit, one or the other in turns. All of that lies in packs by then.
	struct Crowd {
		static constexpr double RADIUS = 3'000.0, SIZE = 10.0;
		static constexpr size_t PEOPLE = 12;
		ecs::Store Store{"crowd"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		std::shared_ptr<const PlanetGround> Land;
		std::vector<ecs::Entity> Roots, Humanoids;
		std::vector<uint32_t> Leases;

		static std::array<double, 3> WayTo(size_t place) {
			const double high = 1.0 - (2.0 * double(place) + 1.0) / double(PEOPLE * 2);
			const double round = double(place) * 2.399963, wide = std::sqrt(1.0 - high * high);
			return {std::cos(round) * wide, high, std::sin(round) * wide};
		}
		// So many metres over the land of before the edits.
		core::Vector3 Over(size_t place, double metres) const {
			const std::array<double, 3> way = WayTo(place);
			const double high = RADIUS + Land->HeightAt(way) + metres;
			return {float(way[0] * high), float(way[1] * high), float(way[2] * high)};
		}
		double HeightOver(size_t place, const core::Vector3 &at) const {
			const std::array<double, 3> way = WayTo(place);
			return at.X * way[0] + at.Y * way[1] + at.Z * way[2] - RADIUS - Land->HeightAt(way);
		}

		Crowd() {
			game::RegisterGameClasses();
			InstallServices(Store);
			Store.SetResource(script::SourceCache{});
			REQUIRE(script::InstallDefaultPlayerScripts(Store) != ecs::NULL_ENTITY);
			physics::PreparePhysicsWorld(Store);
			PrepareGravity(Store);
			RegisterTerrainSystem(Systems);
			physics::RegisterPhysicsSystems(Systems);
			physics::RegisterCharacterSystems(Systems);
			RegisterGravitySystem(Systems);
			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfServer();
			std::string error;
			Runtime = game::StartWorldScripts(Store, Systems, limits, error);
			INFO(error);
			REQUIRE(Runtime != nullptr);
			const ecs::Entity terrain = TerrainInstanceOf(Store);
			Store.GetMutable<Terrain>(terrain)->ViewDistance = 64.0f;
			Store.GetMutable<SmoothTerrain>(terrain)->Smooth = true;
			TerrainPlanet planet;
			planet.Position = {};
			planet.Radius = float(RADIUS);
			planet.Relief = 40.0f;
			planet.HasSea = false;
			Land = PlanetGround::Make(planet, nullptr);
			const ecs::Entity body =
				Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Planet");
			Store.Set(body, planet);
			REQUIRE(Store.SetParent(body, terrain));
			CompletePlanetMaps(Store);
			for (size_t place = 0; place < PEOPLE; ++place) {
				const core::Vector3 at = Over(PlaceOf(place), 0.0);
				REQUIRE(EditTerrain(
					Store,
					{.Kind = Dug(place) ? TerrainEditKind::Subtract : TerrainEditKind::Add,
					 .Centre = {at.X, at.Y, at.Z},
					 .Extent = {float(SIZE), float(SIZE), float(SIZE)}}
				));
			}
			// Longer without anybody than what comes after them, so they go first.
			PageTerrainEdits(Store);
			// More than a world keeps, high over a place where nobody goes.
			for (int32_t level = 0; level < 2; ++level) {
				std::vector<TerrainPlacedBrick> bricks = Square(400 + level * 8, 176);
				REQUIRE(SetTerrainBricks(Store, bricks));
				for (int tick = 0; tick < 200; ++tick)
					PageTerrainEdits(Store);
			}
			for (size_t person = 0; person < PEOPLE; ++person) {
				CharacterDesc desc;
				desc.Frame = core::CFrame(Over(person, 4.0));
				desc.Name = "Walker";
				const ecs::Entity model = MakeCharacter(Store, desc);
				REQUIRE(AddRosterCharacter(Store, AddPlayer(Store, "Walker"), model));
				Roots.push_back(Store.Get<Character>(model)->Root);
				Humanoids.push_back(Store.Get<Character>(model)->Humanoid);
				Leases.push_back(
					AcquireDriver(Store, Humanoids.back(), DriverKind::Script, ecs::NULL_ENTITY)
				);
				REQUIRE(Leases.back() != 0);
			}
		}
		static size_t PlaceOf(size_t person) {
			return PEOPLE + person;
		}
		static bool Dug(size_t person) {
			return person % 2 != 0;
		}

		// Whether solid ground was made of the cube a place is in.
		size_t ChunksAt(const core::Vector3 &at) {
			constexpr double SIDE = TERRAIN_CHUNK_CELLS;
			size_t found = 0;
			Store.Each<const TerrainChunk>([&](ecs::Entity, const TerrainChunk &chunk) {
				found += chunk.X == int32_t(std::floor(at.X / SIDE)) &&
						 chunk.Y == int32_t(std::floor(at.Y / SIDE)) &&
						 chunk.Z == int32_t(std::floor(at.Z / SIDE));
			});
			return found;
		}

		void Tick() {
			for (size_t person = 0; person < PEOPLE; ++person)
				REQUIRE(WriteIntent(Store, Humanoids[person], Leases[person], {}, false, {}));
			Systems.Tick(Store, 1.0f / 30.0f);
		}

		// Where everybody was in each tick after the jump.
		std::vector<core::CFrame> Jump(bool dawdles) {
			for (int tick = 0; tick < 5; ++tick)
				Tick();
			const TerrainEditsStatistics before = TerrainEditsStatisticsOf(Store);
			REQUIRE(before.Packs > PEOPLE);
			for (size_t person = 0; person < PEOPLE; ++person)
				Store.GetMutable<Transform>(Roots[person])->Frame =
					core::CFrame(Over(PlaceOf(person), Dug(person) ? -SIZE + 3.5 : SIZE + 3.5));
			std::vector<core::CFrame> path;
			int longest = 0;
			size_t off = 0, other = 0;
			for (int tick = 0; tick < 60; ++tick) {
				Tick();
				if (dawdles && tick % 3 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(2));
				for (size_t person = 0; person < PEOPLE; ++person) {
					path.push_back(Store.Get<Transform>(Roots[person])->Frame);
					if (Store.Has<AwaitsGround>(Roots[person])) {
						longest = std::max(longest, tick + 1);
						// The land of before the edits is not there in their place.
						const core::Vector3 &at = path.back().Position;
						const auto brick = [](float metres) {
							return int32_t(std::floor(metres / float(TERRAIN_BRICK)));
						};
						if (TerrainSnapshotOf(Store).Volume->Find({brick(at.X), brick(at.Y), brick(at.Z)}) ==
							nullptr)
							other += ChunksAt(at);
					}
					// Neither through the mound nor up out of the pit.
					const double high = HeightOver(PlaceOf(person), path.back().Position);
					const double floor = Dug(person) ? -SIZE : SIZE;
					off += high < floor + 0.5 || high > floor + 4.5 ? 1 : 0;
				}
			}
			CHECK(off == 0);
			CHECK(other == 0);
			CHECK(longest > 0);
			CHECK(longest < 15);
			for (size_t person = 0; person < PEOPLE; ++person) {
				INFO("person " << person);
				CHECK(Store.Get<Humanoid>(Humanoids[person])->Grounded);
			}
			const TerrainEditsStatistics after = TerrainEditsStatisticsOf(Store);
			INFO("patches packed " << before.Packs << ", then " << after.Packs);
			WARN("held for " << longest << " ticks");
			CHECK(after.Waited >= before.Waited + PEOPLE / 2);
			return path;
		}
	};
}

TEST_CASE(
	"a crowd that jumps to edited ground that was put away stands on it and on no other",
	"[game][terrain][planet][slow]"
) {
	const std::vector<core::CFrame> first = Crowd().Jump(false);
	const std::vector<core::CFrame> again = Crowd().Jump(true);
	REQUIRE(first.size() == again.size());
	CHECK(std::memcmp(first.data(), again.data(), first.size() * sizeof(core::CFrame)) == 0);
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
