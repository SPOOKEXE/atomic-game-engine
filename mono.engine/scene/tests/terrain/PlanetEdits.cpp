// Edits of a planet: more of them than a world holds go into packs and come back when somebody
// comes near, each player is sent those near by, and a game may keep them somewhere of its own.

#include "terrain/EditedGround.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/planets/PlanetWait.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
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
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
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
			Store.GetMutable<TerrainPlanet>(planet)->Position = {};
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

TEST_CASE(
	"a planet has three times the edits a world holds, on six sides, and all are there again", "[slow]"
) {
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

		// Whoever goes back to the first side is held until what was dug under their feet is
		// there, which is soon, and finds the rest of it a little later.
		world.Stand(Sides()[0], player);
		const ecs::Entity root = world.Store.Get<Character>(CharacterOf(world.Store, player))->Root;
		int held = 0;
		for (StepPlanetWait(world.Store); world.Store.Has<AwaitsGround>(root) && held < 100; ++held) {
			PageTerrainEdits(world.Store, &spill);
			StepPlanetWait(world.Store);
		}
		CHECK(held > 0);
		CHECK(held < 12);
		CHECK(world.Store.CountMatching<Suspended>() == 0);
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
											<< now.Waited << " patches held somebody, who waited " << held
											<< " calls"
		);
	}
	std::filesystem::remove_all(root);
}

TEST_CASE("a game keeps the edits of a planet itself, and a world saved with its packs has them again") {
	World world;
	ecs::Store &store = world.Store;
	const std::filesystem::path root =
		std::filesystem::temp_directory_path() / ("planetkeep-" + std::to_string(std::random_device{}()));
	std::filesystem::create_directories(root);
	{
		world::CellSpill spill({.Root = root});
		std::vector<TerrainPlacedBrick> bricks;
		for (size_t side = 0; side < 2; ++side) {
			const std::vector<TerrainPlacedBrick> site = Site(Sides()[side], 130);
			bricks.insert(bricks.end(), site.begin(), site.end());
		}
		REQUIRE(bricks.size() > MAX_TERRAIN_BRICKS);
		uint64_t heard = NextTerrainRegionChange(store);
		for (size_t from = 0; from < bricks.size(); from += 6760)
			REQUIRE(SetTerrainBricks(store, std::span(bricks).subspan(from, 6760)));
		// Painted water in patches that have ground too.
		std::vector<TerrainPlacedBrick> water;
		for (size_t index = 0; index < bricks.size(); index += 997)
			water.push_back(bricks[index]);
		REQUIRE(SetTerrainBricks(store, water, TerrainMatter::Water));
		for (int tick = 0; tick < 600; ++tick)
			PageTerrainEdits(store, &spill);
		TerrainEditsStatistics now = TerrainEditsStatisticsOf(store);
		REQUIRE(now.Packs > 100);
		REQUIRE(now.Regions > 0);
		REQUIRE(spill.Statistics().Cells > 0);

		// Whoever listens hears of each region once, and of none because it was moved.
		std::vector<TerrainRegionKey> told;
		TakeTerrainRegionChanges(store, heard, told);
		const std::vector<TerrainRegionKey> all = EditedTerrainRegions(store);
		CHECK(told == all);
		TakeTerrainRegionChanges(store, heard, told);
		CHECK(told.empty());

		// A game reads all of it.
		std::map<TerrainRegionKey, std::vector<std::byte>> kept;
		for (const TerrainRegionKey &key : all)
			REQUIRE(ReadTerrainRegion(store, key, kept[key]));
		const auto wrongOf = [&](ecs::Store &where, size_t step) {
			size_t wrong = EditedTerrainRegions(where) == all ? 0 : 1;
			std::vector<std::byte> bytes;
			for (size_t index = 0; index < all.size(); index += step)
				wrong += !ReadTerrainRegion(where, all[index], bytes) || bytes != kept[all[index]] ? 1 : 0;
			return wrong;
		};

		// The world saved while most of it is on the disk, and loaded into another.
		{
			core::ByteWriter saved;
			REQUIRE(store.Save(saved));
			World other(false);
			core::ByteReader reader(saved.Bytes());
			REQUIRE(other.Store.Load(reader));
			CHECK(wrongOf(other.Store, 11) == 0);
			CHECK(TerrainEditsStatisticsOf(other.Store).Packs == now.Packs);
			// Its packs find a place on the disk of their own.
			const size_t cells = spill.Statistics().Cells;
			for (int tick = 0; tick < 300; ++tick)
				PageTerrainEdits(other.Store, &spill);
			CHECK(spill.Statistics().Cells > cells);
			CHECK(wrongOf(other.Store, 1) == 0);
		}

		// The ground wiped, and the water after it.
		CHECK(ClearTerrainEdits(store, TerrainMatter::Ground));
		size_t ponds = 0;
		for (const TerrainRegionKey &key : all)
			ponds += key.Matter == TerrainMatter::Water ? 1 : 0;
		REQUIRE(ponds > 0);
		CHECK(EditedTerrainRegions(store).size() == ponds);
		std::vector<std::byte> bytes;
		for (const auto &[key, was] : kept)
			if (key.Matter == TerrainMatter::Water)
				CHECK((ReadTerrainRegion(store, key, bytes) && bytes == was));
		TakeTerrainRegionChanges(store, heard, told);
		CHECK(told.size() == all.size() - ponds);
		CHECK(ClearTerrainEdits(store, TerrainMatter::Water));
		CHECK_FALSE(ClearTerrainEdits(store, TerrainMatter::Water));
		CHECK(EditedTerrainRegions(store).empty());
		now = TerrainEditsStatisticsOf(store);
		CHECK((now.Bricks == 0 && now.Regions == 0 && now.Packs == 0));
		CHECK((now.PackedBricks == 0 && now.PackedRegions == 0 && now.PackedBytes == 0));

		// Written back in one go, which is more than the world holds unpacked. Nobody is told, as
		// it was the game that did it.
		TakeTerrainRegionChanges(store, heard, told);
		for (const auto &[key, was] : kept)
			REQUIRE(WriteTerrainRegion(store, key, was) == nullptr);
		CHECK(TerrainEditsStatisticsOf(store).Bricks <= MAX_TERRAIN_BRICKS);
		TakeTerrainRegionChanges(store, heard, told);
		CHECK(told.empty());
		CHECK(wrongOf(store, 1) == 0);

		// No bytes take one region away, packed or not, and leave those beside it.
		for (const TerrainRegionKey &key : {all.front(), all[all.size() / 2], all.back()}) {
			CHECK(WriteTerrainRegion(store, key, {}) == nullptr);
			CHECK_FALSE(ReadTerrainRegion(store, key, bytes));
			CHECK(EditedTerrainRegions(store).size() == all.size() - 1);
			CHECK(WriteTerrainRegion(store, key, kept[key]) == nullptr);
		}
		CHECK(wrongOf(store, 11) == 0);

		// Without its planet the world is flat and takes what it has room for out of the packs.
		// The rest is not lost.
		const ecs::Entity planet = store.FindFirstChild(world.Terrain, "Planet");
		REQUIRE(planet != ecs::NULL_ENTITY);
		store.DestroyInstance(planet);
		for (int tick = 0; tick < 400; ++tick)
			PageTerrainEdits(store, &spill);
		now = TerrainEditsStatisticsOf(store);
		CHECK(now.Bricks <= MAX_TERRAIN_BRICKS);
		CHECK(now.Bricks > MAX_TERRAIN_BRICKS - 1000);
		CHECK(wrongOf(store, 11) == 0);
	}
	std::filesystem::remove_all(root);
}

TEST_CASE("patches move in the same ticks however busy the machine is") {
	const std::filesystem::path root =
		std::filesystem::temp_directory_path() / ("planetsame-" + std::to_string(std::random_device{}()));
	std::filesystem::create_directories(root);
	// What stands after each tick, by entity and content.
	const auto play = [&](world::CellSpill *spill, bool dawdles) {
		World world;
		std::vector<uint64_t> ticks;
		const ecs::Entity player = world.Stand(Sides()[0]);
		for (size_t side = 0; side < 2; ++side)
			REQUIRE(SetTerrainBricks(world.Store, Site(Sides()[side], 130)));
		for (int tick = 0; tick < 240; ++tick) {
			// Off to the other side, and back before all of the first has been put away.
			if (tick == 60) world.Stand(Sides()[1], player);
			if (tick == 150) world.Stand(Sides()[0], player);
			if (tick == 100) REQUIRE(SetTerrainBricks(world.Store, Site(Sides()[2], 8)));
			PageTerrainEdits(world.Store, spill);
			if (dawdles && tick % 9 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(2));
			uint64_t sum = 0;
			world.Store.Each<const TerrainRegion>([&](ecs::Entity entity, const TerrainRegion &region) {
				sum += (entity.Id * 0x9E3779B97F4A7C15ull) ^ region.Key;
			});
			world.Store.Each<const TerrainPack>([&](ecs::Entity entity, const TerrainPack &pack) {
				sum += (entity.Id * 0xC2B2AE3D27D4EB4Full) ^ pack.Key;
			});
			ticks.push_back(sum);
			world.Store.ClearChanges();
		}
		CHECK(TerrainEditsStatisticsOf(world.Store).Brought > 0);
		return ticks;
	};
	const bool idle = parallel::Jobs::WorkerCount() == 0;
	const std::vector<uint64_t> alone = play(nullptr, false);
	if (idle) parallel::Jobs::Start(4);
	{
		world::CellSpill spill({.Root = root});
		CHECK(play(&spill, true) == alone);
	}
	if (idle) parallel::Jobs::Stop();
	std::filesystem::remove_all(root);
}

TEST_CASE("a large hole of a planet lands whole some ticks later, and at once for who asks") {
	const auto way = Place{0.0, 0.6, 0.8};
	// On the ground, `side` metres from the first place.
	const auto placeAt = [&](ecs::Store &store, double side) {
		const TerrainSnapshot ground = TerrainSnapshotOf(store);
		REQUIRE(ground.Round != nullptr);
		const double turn = side / RADIUS;
		const Place out{std::sin(turn), way[1] * std::cos(turn), way[2] * std::cos(turn)};
		const double high = RADIUS + ground.Round->Bodies()[0].Land->HeightAt(out);
		return Place{out[0] * high, out[1] * high, out[2] * high};
	};
	const auto ball = [](const Place &at, float radius, TerrainEditKind kind = TerrainEditKind::Subtract) {
		return TerrainEdit{.Kind = kind, .Centre = at, .Extent = {radius, radius, radius}, .Material = 3};
	};
	const auto sumOf = [](ecs::Store &store) {
		uint64_t sum = 0;
		const TerrainSnapshot ground = TerrainSnapshotOf(store);
		for (const TerrainPlacedBrick &brick : ground.Volume->Bricks())
			sum += TerrainMix(
				TerrainMix(uint32_t(brick.Key.X), uint32_t(brick.Key.Y)),
				TerrainMix(uint32_t(brick.Key.Z), brick.Signature)
			);
		return sum;
	};
	const auto lateIn = [](ecs::Store &store) { return store.CountMatching<TerrainLateEdits>() != 0; };
	const auto step = [](ecs::Store &store) {
		store.AdvanceTick(1.0f / 60.0f);
		StepLateTerrainEdits(store);
		PageTerrainEdits(store);
	};

	// What it all comes to if every edit is made at once: a hole, one beside it that runs into it,
	// a heap in the first, small digs, and one far off.
	World plain;
	const std::array<Place, 5> places{
		placeAt(plain.Store, 0.0),
		placeAt(plain.Store, 70.0),
		placeAt(plain.Store, 20.0),
		placeAt(plain.Store, 45.0),
		placeAt(plain.Store, 900.0),
	};
	const std::array<TerrainEdit, 5> edits{
		ball(places[0], 60.0f),
		ball(places[1], 45.0f),
		ball(places[2], 40.0f, TerrainEditKind::Add),
		ball(places[3], 4.0f),
		ball(places[4], 60.0f),
	};
	std::vector<uint64_t> after;
	for (const TerrainEdit &edit : edits) {
		// Nobody steps this world, so nothing in it may wait for a tick.
		REQUIRE(EditTerrainSoon(plain.Store, edit));
		REQUIRE_FALSE(lateIn(plain.Store));
		after.push_back(sumOf(plain.Store));
	}
	{
		World same;
		for (const TerrainEdit &edit : edits)
			REQUIRE(EditTerrain(same.Store, edit));
		REQUIRE(sumOf(same.Store) == after.back());
	}

	const auto play = [&] {
		World world;
		ecs::Store &store = world.Store;
		(void)placeAt(store, 0.0);
		step(store);
		const auto before = sumOf(store);
		REQUIRE(EditTerrainSoon(store, edits[0]));
		int ticks = 0;
		// Old ground for everybody until all of the hole is there.
		for (; lateIn(store); ++ticks) {
			CHECK(sumOf(store) == before);
			REQUIRE(ticks < 60);
			step(store);
		}
		CHECK(sumOf(store) == after[0]);
		CHECK(ticks > 1);

		// Each edit that touches a late one is made on top of it.
		for (size_t index = 1; index < edits.size(); ++index)
			REQUIRE(EditTerrainSoon(store, edits[index]));
		CHECK(sumOf(store) == after[3]);
		CHECK(lateIn(store));
		// Whoever asks elsewhere waits for nothing, and who asks there reads what was done.
		BringTerrainEdits(store, places[0], places[0]);
		CHECK(lateIn(store));
		{
			// A world that is saved and loaded meanwhile loses none.
			core::ByteWriter saved;
			REQUIRE(store.Save(saved));
			World other(false);
			core::ByteReader reader(saved.Bytes());
			REQUIRE(other.Store.Load(reader));
			(void)placeAt(other.Store, 0.0);
			CHECK(sumOf(other.Store) == after[3]);
			for (int tick = 0; tick < 60 && lateIn(other.Store); ++tick)
				step(other.Store);
			CHECK(sumOf(other.Store) == after[4]);
		}
		BringTerrainEdits(store, places[4], places[4]);
		CHECK_FALSE(lateIn(store));
		CHECK(sumOf(store) == after[4]);

		// A planet that becomes another one meanwhile has the hole in the ground it has then.
		const auto reseed = [](World &of) {
			of.Store.Each<TerrainPlanet>([](ecs::Entity, TerrainPlanet &planet) { planet.Seed = 77; });
			(void)TerrainSnapshotOf(of.Store);
		};
		World turned, other;
		(void)placeAt(turned.Store, 0.0);
		step(turned.Store);
		REQUIRE(EditTerrainSoon(turned.Store, edits[0]));
		CHECK(lateIn(turned.Store));
		reseed(turned), reseed(other);
		while (lateIn(turned.Store))
			step(turned.Store);
		REQUIRE(EditTerrain(other.Store, edits[0]));
		CHECK(sumOf(turned.Store) == sumOf(other.Store));
		CHECK(sumOf(turned.Store) != after[0]);

		// More than are kept waiting at a time, and all of them listed for who saves them itself.
		World crowd;
		(void)placeAt(crowd.Store, 0.0);
		step(crowd.Store);
		for (int at = 0; at < 6; ++at)
			REQUIRE(EditTerrainSoon(crowd.Store, ball(placeAt(crowd.Store, at * 400.0), 40.0f)));
		CHECK(lateIn(crowd.Store));
		const size_t regions = EditedTerrainRegions(crowd.Store).size();
		CHECK_FALSE(lateIn(crowd.Store));
		CHECK(regions > 6);
		return std::tuple{ticks, regions, sumOf(crowd.Store)};
	};
	const bool idle = parallel::Jobs::WorkerCount() == 0;
	const auto alone = play();
	if (idle) parallel::Jobs::Start(4);
	CHECK(play() == alone);
	if (idle) parallel::Jobs::Stop();
}

TEST_CASE("bytes of a region from anywhere are one region or are refused with a reason") {
	World world;
	ecs::Store &store = world.Store;
	TerrainRegion region;
	region.X = 15'625, region.Y = -3, region.Z = 40;
	for (const size_t index : {0, 3, 6}) {
		region.Bricks[index] = BrickAt(detail::BrickOfRegion(detail::PlaceOf(region), index));
		region.Signatures[index] = TerrainBrickSignature(*region.Bricks[index]);
	}
	detail::SignRegion(region);
	const TerrainRegionKey key = detail::PlaceOf(region);
	const std::vector<std::byte> good = detail::PackRegion(region);
	const auto refused = [&](const TerrainRegionKey &where, std::span<const std::byte> bytes) {
		const char *const why = WriteTerrainRegion(store, where, bytes);
		return why != nullptr && *why != 0 && EditedTerrainRegions(store).empty();
	};

	// Cut anywhere, or with more after it.
	size_t taken = 0;
	for (size_t size = 1; size < good.size(); ++size)
		taken += refused(key, std::span(good).first(size)) ? 0 : 1;
	std::vector<std::byte> bytes = good;
	bytes.push_back(std::byte{0});
	taken += refused(key, bytes) ? 0 : 1;
	bytes.assign(MAXIMUM_TERRAIN_REGION_BYTES + 1, std::byte{'A'});
	taken += refused(key, bytes) ? 0 : 1;
	// Whole, but of somewhere else, or put outside the ground.
	taken += refused({key.X, key.Y, key.Z, TerrainMatter::Water}, good) ? 0 : 1;
	taken += refused({key.X + 1, key.Y, key.Z}, good) ? 0 : 1;
	taken += refused({detail::MAXIMUM_REGION, 0, 0}, good) ? 0 : 1;
	taken += refused({0, INT32_MIN, 0}, {}) ? 0 : 1;
	CHECK(taken == 0);
	// Any bit turned over. The few that zstd does not mind say the same region.
	size_t same = 0, other = 0;
	for (size_t bit = 0; bit < good.size() * 8; ++bit) {
		bytes = good;
		bytes[bit / 8] ^= std::byte(1u << (bit % 8));
		TerrainRegion read;
		if (detail::UnpackRegion(bytes, read) != nullptr) continue;
		++same;
		other += read.Key != region.Key || detail::PlaceOf(read) != key ? 1 : 0;
	}
	CHECK(other == 0);
	CHECK(same < 64);

	// The same for what is inside, as whoever forges a region packs it properly.
	core::ByteWriter plain;
	detail::WriteRegion(plain, region);
	const std::vector<std::byte> inside(plain.Bytes().begin(), plain.Bytes().end());
	size_t whole = 0;
	for (size_t size = 0; size < inside.size(); ++size) {
		core::ByteReader reader{std::span(inside).first(size)};
		TerrainRegion read;
		whole += detail::ReadRegion(reader, read) ? 1 : 0;
	}
	CHECK(whole == 0);
	size_t outside = 0;
	for (size_t at = 0; at < inside.size(); ++at) {
		bytes = inside;
		bytes[at] ^= std::byte(1u << (at % 8));
		core::ByteReader reader(bytes);
		TerrainRegion read;
		if (detail::ReadRegion(reader, read) && !detail::InLattice(detail::PlaceOf(read))) ++outside;
	}
	CHECK(outside == 0);

	// As it travels: a region that has its packed bytes goes as those, is the same one there and
	// still has them. One that was changed has none.
	TerrainRegion packed = region;
	packed.Packed = std::make_shared<const std::vector<std::byte>>(good);
	core::ByteWriter sent;
	detail::WriteHeldRegion(sent, region);
	CHECK(std::ranges::equal(sent.Bytes(), inside));
	sent.Clear();
	detail::WriteHeldRegion(sent, packed);
	CHECK(sent.Bytes().size() == good.size() + 8);
	CHECK(sent.Bytes().size() <= detail::MAXIMUM_HELD_REGION_BYTES);
	core::ByteReader arrives(sent.Bytes());
	TerrainRegion there;
	REQUIRE(detail::ReadHeldRegion(arrives, there));
	CHECK(arrives.Remaining() == 0);
	CHECK(there.Key == region.Key);
	REQUIRE(there.Packed != nullptr);
	CHECK(*there.Packed == good);
	whole = 0;
	for (size_t size = 0; size < sent.Bytes().size(); ++size) {
		core::ByteReader reader(sent.Bytes().first(size));
		TerrainRegion read;
		whole += detail::ReadHeldRegion(reader, read) ? 1 : 0;
	}
	CHECK(whole == 0);
	there.Bricks[1] = there.Bricks[0];
	there.Signatures[1] = there.Signatures[0];
	detail::SignRegion(there);
	CHECK(there.Packed == nullptr);

	// Names.
	for (const char *const name :
		 {"",
		  ",",
		  "1,2",
		  "1,2,3,",
		  "1,2,3,4",
		  "01,2,3",
		  "-0,2,3",
		  "+1,2,3",
		  " 1,2,3",
		  "1,2,3 ",
		  "1, 2,3",
		  "1,2,3,Water",
		  "1,2,3,ground",
		  ",water",
		  "1,2,3,water,water",
		  "99999999999,0,0",
		  "2147483647,0,0",
		  "1.5,2,3",
		  "a,b,c"}) {
		INFO(name);
		CHECK_FALSE(ParseTerrainRegionName(name).has_value());
	}
	for (const TerrainRegionKey &one :
		 {key,
		  TerrainRegionKey{-1, 0, 7, TerrainMatter::Water},
		  TerrainRegionKey{-detail::MAXIMUM_REGION, detail::MAXIMUM_REGION - 1, 0, TerrainMatter::Water}}) {
		const std::string name = TerrainRegionName(one);
		CHECK(name.size() <= 40);
		CHECK(ParseTerrainRegionName(name) == std::optional(one));
	}

	// It still takes what is whole.
	CHECK(WriteTerrainRegion(store, key, good) == nullptr);
	CHECK((ReadTerrainRegion(store, key, bytes) && bytes == good));
}

TEST_CASE("a forged or torn pack costs a world no more than what was in it") {
	std::vector<TerrainRegion> regions;
	for (int32_t at = 0; at < 3; ++at) {
		TerrainRegion region;
		region.X = 15'624 + at;
		region.Bricks[1] = BrickAt(detail::BrickOfRegion(detail::PlaceOf(region), 1));
		region.Signatures[1] = TerrainBrickSignature(*region.Bricks[1]);
		detail::SignRegion(region);
		regions.push_back(std::move(region));
	}
	detail::PackedPatch packed = detail::PackRegions(regions);
	TerrainPack pack;
	pack.Patch = detail::PatchOf(detail::PlaceOf(regions.front()));
	pack.Regions = packed.Regions;
	pack.Bytes = std::make_shared<const TerrainPackBytes>(std::move(packed.Bytes));
	detail::SignPack(pack);
	core::ByteWriter writer;
	detail::WritePack(writer, pack);
	const std::vector<std::byte> good(writer.Bytes().begin(), writer.Bytes().end());

	size_t whole = 0;
	for (size_t size = 0; size < good.size(); ++size) {
		core::ByteReader reader{std::span(good).first(size)};
		TerrainPack read;
		whole += detail::ReadPack(reader, read) ? 1 : 0;
	}
	CHECK(whole == 0);

	// Every byte turned over, one at a time, and what is not refused put into a world where
	// somebody stands, twice over.
	size_t worlds = 0;
	const size_t rows = 20 + pack.Regions.size() * 26;
	for (size_t at = 0; at < good.size(); at += at < rows ? 1 : 41) {
		std::vector<std::byte> bytes = good;
		bytes[at] ^= std::byte{0x15};
		core::ByteReader reader(bytes);
		TerrainPack read;
		if (!detail::ReadPack(reader, read)) continue;
		++worlds;
		World world;
		world.Stand({500'000.0, 0.0, 0.0});
		for (int copy = 0; copy < 2; ++copy) {
			const ecs::Entity made =
				world.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPack")), "TerrainPack");
			world.Store.Set(made, read);
			world.Store.SetParent(made, world.Terrain);
		}
		for (int tick = 0; tick < 40; ++tick)
			PageTerrainEdits(world.Store);
		std::vector<std::byte> out;
		size_t right = 0;
		for (const TerrainRegion &region : regions)
			if (ReadTerrainRegion(world.Store, detail::PlaceOf(region), out)) {
				TerrainRegion back;
				right += detail::UnpackRegion(out, back) == nullptr && back.Key == region.Key ? 1 : 0;
			}
		INFO("the byte at " << at);
		// A row that lies may take the rows after it with it, as they say where theirs begin.
		CHECK((at < rows || right >= 2));
		const TerrainEditsStatistics now = TerrainEditsStatisticsOf(world.Store);
		CHECK(now.Packs == 0);
		CHECK(now.PackedBricks == 0);
		CHECK(now.PackedBytes == 0);
		CHECK(now.Bricks == EditedTerrainRegions(world.Store).size());
	}
	CHECK(worlds > 10);
}
