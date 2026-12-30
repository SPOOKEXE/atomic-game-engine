// Edits of a planet: more of them than a world holds go into packs and come back when somebody
// comes near, each player is sent those near by, and a game may keep them somewhere of its own.

#include "terrain/EditedGround.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/CellSpill.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.scene.planetedits");
TEST_TIER("fast");

using namespace engine;
using namespace engine::scene;

namespace {
	using Place = std::array<double, 3>;
	constexpr double RADIUS = 500'000.0;

	// Milliseconds this thread worked, as others may keep it waiting.
	double Worked() {
#if defined(__linux__)
		timespec now{};
		clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now);
		return double(now.tv_sec) * 1000.0 + double(now.tv_nsec) * 1.0e-6;
#else
		const auto now = std::chrono::steady_clock::now().time_since_epoch();
		return std::chrono::duration<double, std::milli>(now).count();
#endif
	}

	struct World {
		ecs::Store Store{"planet edits"};
		ecs::Entity Terrain;

		explicit World(bool round = true) {
			RegisterSceneComponents();
			RegisterSceneClasses();
			InstallServices(Store);
			Terrain = TerrainInstanceOf(Store);
			REQUIRE(Terrain != ecs::NULL_ENTITY);
			Store.GetMutable<SmoothTerrain>(Terrain)->Smooth = true;
			Store.GetMutable<scene::Terrain>(Terrain)->Enabled = false;
			if (!round) return;
			const ecs::Entity planet =
				Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Planet");
			REQUIRE(planet != ecs::NULL_ENTITY);
			Store.GetMutable<TerrainPlanet>(planet)->Radius = float(RADIUS);
			Store.SetParent(planet, Terrain);
		}

		// Somebody who stands at a place, or walks to it.
		ecs::Entity Stand(const Place &place, ecs::Entity player = ecs::NULL_ENTITY) {
			const core::Vector3 at{float(place[0]), float(place[1]), float(place[2])};
			if (player == ecs::NULL_ENTITY) {
				player = AddPlayer(Store, "somebody");
				REQUIRE(LoadCharacter(Store, player, core::CFrame(at)) != ecs::NULL_ENTITY);
			}
			const auto *character = Store.Get<Character>(CharacterOf(Store, player));
			REQUIRE(character != nullptr);
			Transform moved = *Store.Get<Transform>(character->Root);
			moved.Frame = core::CFrame(at);
			Store.Set(character->Root, moved);
			return player;
		}
	};

	// Six sides of the planet, by the way out of its middle.
	std::vector<Place> Sides() {
		std::vector<Place> sides;
		for (const double sign : {-1.0, 1.0})
			for (size_t axis = 0; axis < 3; ++axis) {
				Place way{};
				way[axis] = sign * RADIUS;
				sides.push_back(way);
			}
		return sides;
	}

	// The brick somebody made at a place, told from the place alone. Like a dug one it is a
	// slanted wall between full and empty.
	std::shared_ptr<const TerrainBrick> BrickAt(const TerrainBrickKey &key) {
		auto brick = std::make_shared<TerrainBrick>();
		const int32_t slant = 1 + (key.X & 3), lift = (key.Y * 7 + key.Z * 3) & 15;
		for (int32_t z = 0; z < TERRAIN_BRICK; ++z)
			for (int32_t y = 0; y < TERRAIN_BRICK; ++y)
				for (int32_t x = 0; x < TERRAIN_BRICK; ++x)
					brick->Distance[TerrainCornerOf(x, y, z)] =
						int8_t(std::clamp((y - lift) * 32 + x * slant - z * 2, -127, 127));
		brick->Material.fill(uint8_t((key.X ^ key.Z) & 7));
		return brick;
	}

	// The bricks of a square of `side` bricks on a side of the planet, two deep.
	std::vector<TerrainPlacedBrick> Site(const Place &way, int32_t side) {
		std::vector<TerrainPlacedBrick> bricks;
		size_t out = 0;
		for (size_t axis = 0; axis < 3; ++axis)
			if (way[axis] != 0.0) out = axis;
		const int32_t level = int32_t(std::floor(way[out] / TERRAIN_BRICK));
		for (int32_t deep = 0; deep < 2; ++deep)
			for (int32_t one = 0; one < side; ++one)
				for (int32_t other = 0; other < side; ++other) {
					std::array<int32_t, 3> at{};
					at[out] = level + deep;
					at[(out + 1) % 3] = one - side / 2;
					at[(out + 2) % 3] = other - side / 2;
					const TerrainBrickKey key{at[0], at[1], at[2]};
					bricks.push_back({key, BrickAt(key), 0});
				}
		return bricks;
	}

	// Counts bricks that are not what `BrickAt` says, read as a script reads them.
	size_t WrongOf(ecs::Store &store, const std::vector<TerrainPlacedBrick> &bricks) {
		size_t wrong = 0;
		std::vector<std::byte> bytes;
		TerrainRegion region;
		TerrainRegionKey held{INT32_MIN};
		std::vector<const TerrainPlacedBrick *> sorted;
		for (const TerrainPlacedBrick &brick : bricks)
			sorted.push_back(&brick);
		std::ranges::sort(sorted, {}, [](const TerrainPlacedBrick *brick) {
			return detail::RegionOf(brick->Key, TerrainMatter::Ground);
		});
		for (const TerrainPlacedBrick *const brick : sorted) {
			const TerrainRegionKey key = detail::RegionOf(brick->Key, TerrainMatter::Ground);
			if (key != held) {
				held = key;
				region = {};
				if (!ReadTerrainRegion(store, key, bytes) || detail::UnpackRegion(bytes, region) != nullptr) {
					++wrong;
					continue;
				}
			}
			const auto &there = region.Bricks[detail::BrickInRegion(brick->Key)];
			wrong += there == nullptr || !(*there == *brick->Brick) ? 1 : 0;
		}
		return wrong;
	}
}

TEST_CASE("a planet has three times the edits a world holds, on six sides, and all are there again") {
	World world;
	const std::filesystem::path root =
		std::filesystem::temp_directory_path() / ("planetedits-" + std::to_string(std::random_device{}()));
	std::filesystem::create_directories(root);
	{
		world::CellSpill spill({.Root = root});
		std::vector<std::vector<TerrainPlacedBrick>> sites;
		size_t all = 0;
		for (const Place &way : Sides()) {
			sites.push_back(Site(way, 130));
			all += sites.back().size();
		}
		REQUIRE(all > 200'000);

		// Somebody digs on one side after the other, ten rows of a site a tick.
		const ecs::Entity player = world.Stand(Sides()[0]);
		double longest = 0.0, digging = 0.0;
		size_t most = 0;
		for (size_t side = 0; side < sites.size(); ++side) {
			world.Stand(Sides()[side], player);
			const std::vector<TerrainPlacedBrick> &site = sites[side];
			for (size_t from = 0; from < site.size(); from += 1300) {
				const double dug = Worked();
				REQUIRE(SetTerrainBricks(
					world.Store, std::span(site).subspan(from, std::min<size_t>(1300, site.size() - from))
				));
				digging += Worked() - dug;
				const double began = Worked();
				PageTerrainEdits(world.Store, &spill);
				world.Store.ClearChanges();
				longest = std::max(longest, Worked() - began);
				most = std::max(most, TerrainEditsStatisticsOf(world.Store).Bricks);
			}
		}
		for (int tick = 0; tick < 1500; ++tick)
			PageTerrainEdits(world.Store, &spill);
		TerrainEditsStatistics now = TerrainEditsStatisticsOf(world.Store);
		CHECK(most <= MAX_TERRAIN_BRICKS);
		CHECK(now.Bricks <= TERRAIN_BRICKS_KEPT);
		CHECK(now.Bricks + now.PackedBricks == all);
		CHECK(spill.Statistics().Cells > now.Packs / 2);
		WARN(
			all << " bricks, " << most << " at the most in the world, " << now.Packs << " packs of "
				<< now.PackedBytes / 1024 << " KiB, digging " << digging / double(all) * 1000.0
				<< " us a brick, the slowest call " << longest << " ms"
		);

		// Everything is there, packed or not, and reading it moves nothing.
		size_t wrong = 0;
		for (const auto &site : sites)
			wrong += WrongOf(world.Store, site);
		CHECK(wrong == 0);
		CHECK(TerrainEditsStatisticsOf(world.Store).Brought == now.Brought);
		CHECK(EditedTerrainRegions(world.Store).size() == now.Regions + now.PackedRegions);

		// Whoever goes back to the first side finds what was dug under their feet at once, and
		// the rest of it soon.
		world.Stand(Sides()[0], player);
		PageTerrainEdits(world.Store, &spill);
		const auto volume = TerrainSnapshotOf(world.Store).Volume;
		size_t missing = 0;
		for (const TerrainPlacedBrick &brick : sites[0]) {
			const bool near = std::abs(brick.Key.Y) < 5 && std::abs(brick.Key.Z) < 5;
			const TerrainBrick *const there = volume->Find(brick.Key);
			if (near) missing += there == nullptr || !(*there == *brick.Brick) ? 1 : 0;
		}
		CHECK(missing == 0);
		int calls = 0;
		const auto standing = [&] {
			const auto bricks = TerrainSnapshotOf(world.Store).Volume;
			return std::ranges::all_of(sites[0], [&](const TerrainPlacedBrick &brick) {
				return bricks->Find(brick.Key) != nullptr;
			});
		};
		longest = 0.0;
		while (calls < 2000 && !standing()) {
			const double began = Worked();
			PageTerrainEdits(world.Store, &spill);
			longest = std::max(longest, Worked() - began);
			++calls;
		}
		CHECK(calls < 2000);
		now = TerrainEditsStatisticsOf(world.Store);
		CHECK(now.Bricks <= MAX_TERRAIN_BRICKS);
		CHECK(now.Bricks + now.PackedBricks == all);
		CHECK(WrongOf(world.Store, sites[0]) == 0);
		WARN(
			"the first side is back after " << calls << " calls, the slowest of " << longest << " ms, "
											<< now.Waited << " patches were waited for"
		);
	}
	std::filesystem::remove_all(root);
}
