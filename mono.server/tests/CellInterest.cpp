// Who is sent which cells of a streamed world: a player by where its character
// is, and a connection with no player by what another world sees of this one.

#include "../src/CellInterest.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <random>
#include <string>
#include <vector>

TEST_SUITE_ID("server.cellinterest")
TEST_DEPENDS("engine.scene.portalinterest")
TEST_DEPENDS("engine.replication.spatialinterest")

namespace {
	using namespace engine::scene;
	using engine::core::CFrame;
	using engine::core::Name;
	using engine::core::Vector3;
	using engine::ecs::Classes;
	using engine::ecs::Entity;
	using engine::ecs::Store;
	using engine::replication::ClientId;

	struct Street {
		Store World{"Street"};
		Entity Workspace;
		std::vector<Entity> Houses;

		Street() {
			RegisterSceneClasses();
			Workspace = InstallServices(World);
			auto &settings = *World.GetMutable<StreamingSettings>(WorldStreamingServiceOf(World));
			settings.Enabled = true;
			settings.CellSize = {32.0f, 256.0f, 32.0f};
			settings.NearRange = 8.0f;
			settings.StreamingRange = 40.0f;
			settings.LeaveRange = 48.0f;
			for (int index = 0; index < 40; index++)
				Houses.push_back(Make(
					"Part",
					"House" + std::to_string(index),
					{static_cast<float>(index) * 32.0f + 16.0f, 4.0f, 4.0f}
				));
		}
		Entity Make(const char *klass, const std::string &name, Vector3 at) {
			const Entity made = World.CreateInstance(Classes::Find(Name(klass)), name);
			REQUIRE(World.SetParent(made, Workspace));
			World.Set(made, Transform{CFrame{at}});
			return made;
		}
		Entity Mouth(const std::string &name, float x) {
			return Make("Wormhole", name, {x, 4.0f, 16.0f});
		}
		// The houses a client is sent.
		std::vector<int> SentTo(const server::CellInterest &cells, ClientId client) {
			std::vector<Entity> sorted = Houses;
			std::sort(sorted.begin(), sorted.end(), [](Entity left, Entity right) {
				return left.Id < right.Id;
			});
			std::vector<uint8_t> accepted(sorted.size(), 1);
			cells.Narrow(client, sorted, accepted);
			std::vector<int> sent;
			for (size_t index = 0; index < sorted.size(); index++)
				if (accepted[index] != 0)
					sent.push_back(
						static_cast<int>(
							std::find(Houses.begin(), Houses.end(), sorted[index]) - Houses.begin()
						)
					);
			return sent;
		}
	};
}

TEST_CASE("a window from another world shows the cells around its mouth", "[server][streaming]") {
	Street street;
	Store &store = street.World;
	const Entity player = AddPlayer(store, "Player1");
	const Entity body = LoadCharacter(store, player, CFrame{Vector3{16.0f, 4.0f, 16.0f}});
	REQUIRE(body != engine::ecs::NULL_ENTITY);
	const ClientId client{0, 1};
	const ClientId visitor{1, 1};
	const std::array viewers{server::CellViewer{client, player, false}};

	server::CellInterest cells;
	cells.Prepare(store, viewers, 1);
	CHECK(street.SentTo(cells, client) == std::vector{0, 1});
	CHECK(street.SentTo(cells, visitor).empty());

	// This world's mouth of a pair that leads elsewhere, and a doorway in view of
	// it that does not.
	const Entity mouth = street.Mouth("ToTheHub", 20.5f * 32.0f);
	const Entity standIn = street.Mouth("Hub", 0.0f);
	store.GetMutable<Wormhole>(mouth)->Destination = standIn;
	store.GetMutable<Wormhole>(mouth)->DestinationWorld = Name("Hub");
	const Entity door = street.Mouth("Door", 20.9f * 32.0f);
	store.GetMutable<Wormhole>(door)->Destination = street.Mouth("Beyond", 30.5f * 32.0f);

	cells.Prepare(store, viewers, 2);
	CHECK(street.SentTo(cells, client) == std::vector{0, 1});
	CHECK(street.SentTo(cells, visitor) == std::vector{19, 20, 21, 29, 30, 31});

	// The player walks up to the doorway.
	const Entity root = store.Get<Character>(CharacterOf(store, player))->Root;
	store.GetMutable<Transform>(root)->Frame.Position = {20.5f * 32.0f, 4.0f, 16.0f};
	cells.Prepare(store, viewers, 3);
	CHECK(street.SentTo(cells, client) == std::vector{19, 20, 21, 29, 30, 31});
}

TEST_CASE("who is sent which cells does not change when the origin moves", "[server][streaming]") {
	Street street;
	Store &store = street.World;
	engine::world::WorldOrigin origin;
	origin.Step = 16.0f;
	store.SetResource(origin);
	const Entity player = AddPlayer(store, "Player1");
	REQUIRE(
		LoadCharacter(store, player, CFrame{Vector3{20.5f * 32.0f, 4.0f, 16.0f}}) != engine::ecs::NULL_ENTITY
	);
	const ClientId client{0, 1};
	const std::array viewers{server::CellViewer{client, player, false}};
	server::CellInterest cells;
	cells.Prepare(store, viewers, 1);
	REQUIRE(street.SentTo(cells, client) == std::vector{19, 20, 21});

	REQUIRE(engine::world::ShiftWorldOrigin(store, {37, 0, -3}));
	cells.Prepare(store, viewers, 2);
	CHECK(street.SentTo(cells, client) == std::vector{19, 20, 21});

	// A player waiting to respawn keeps what it was looking at, wherever the
	// origin has gone since.
	REQUIRE(RemoveCharacter(store, player));
	REQUIRE(engine::world::ShiftWorldOrigin(store, {-21, 0, 1}));
	cells.Prepare(store, viewers, 3);
	CHECK(street.SentTo(cells, client) == std::vector{19, 20, 21});
}

TEST_CASE(
	"a dungeon is sent to those who go in, and lets them in once it is there", "[server][streaming][region]"
) {
	Street street;
	Store &store = street.World;
	// Under the second house, in the same cell.
	const Entity floor = street.Make("Part", "Floor", {48.0f, -20.0f, 4.0f});
	const Entity region = street.Make("StreamingRegion", "Dungeon", {48.0f, -16.0f, 4.0f});
	store.GetMutable<Bounds>(region)->HalfExtent = {10.0f, 6.0f, 10.0f};
	auto settings = *store.Get<StreamingRegion>(region);
	settings.Group = true;
	settings.Load = RegionLoad::Inside;
	store.Set(region, settings);
	(void)DeclareCells(store);

	const Entity player = AddPlayer(store, "Player1");
	REQUIRE(LoadCharacter(store, player, CFrame{Vector3{48.0f, 4.0f, 16.0f}}) != engine::ecs::NULL_ENTITY);
	const Entity root = store.Get<Character>(CharacterOf(store, player))->Root;
	server::CellInterest::Welcome(store, player);
	const ClientId client{0, 1};
	const std::array viewers{server::CellViewer{client, player, false}};
	server::CellInterest cells;
	const auto sent = [&](Entity what) {
		std::array<uint8_t, 1> accepted{1};
		cells.Narrow(client, std::array{what}, accepted);
		return accepted[0] != 0;
	};
	uint64_t tick = 0;
	const auto look = [&](const Vector3 &at) {
		store.GetMutable<Transform>(root)->Frame.Position = at;
		cells.Prepare(store, viewers, ++tick);
	};
	look({48.0f, 4.0f, 4.0f});
	CHECK(street.SentTo(cells, client) == std::vector{0, 1, 2});
	CHECK_FALSE(sent(floor));
	// The region itself is everybody's, so a client knows its edge.
	CHECK(sent(region));
	// Past its wall on the outside, and then at its door.
	look({63.0f, -16.0f, 4.0f});
	CHECK_FALSE(sent(floor));
	look({61.0f, -16.0f, 4.0f});
	CHECK(sent(floor));
	// The player's own body is always theirs, and the row that lets them in is not
	// there before their machine has the floor.
	look({48.0f, -16.0f, 4.0f});
	CHECK(sent(root));
	engine::replication::Authority authority{engine::replication::AuthoritySettings{}};
	cells.WritePasses(store, viewers, authority);
	CHECK(*store.Get<RegionPasses>(player) == RegionPasses{});
	const StreamingRegions regions = StreamingRegionsOf(store);
	REQUIRE(regions.Rows.size() == 1);
	CHECK_FALSE(IsRegionOpen(store, regions.Rows[0], player));
	CHECK(IsRegionOpen(store, regions.Rows[0], engine::ecs::NULL_ENTITY));
	look({48.0f, 4.0f, 4.0f});
	CHECK_FALSE(sent(floor));
}

TEST_CASE(
	"what a player is sent follows every change as if the world had been read again", "[server][streaming]"
) {
	Street street;
	Store &store = street.World;
	const Entity player = AddPlayer(store, "Player1");
	REQUIRE(
		LoadCharacter(store, player, CFrame{Vector3{20.5f * 32.0f, 4.0f, 16.0f}}) != engine::ecs::NULL_ENTITY
	);
	const ClientId client{0, 1};
	const std::array viewers{server::CellViewer{client, player, false}};
	const Entity elsewhere = store.CreateInstance(Classes::Find(Name("Folder")), "Elsewhere");
	std::vector<Entity> folders{street.Workspace, elsewhere};
	for (int index = 0; index < 4; index++)
		folders.push_back(street.Make("Folder", "Folder" + std::to_string(index), {}));
	std::vector<Entity> things = street.Houses;
	std::vector<engine::core::ByteWriter> away;
	const Entity region = street.Make("StreamingRegion", "Cellar", {21.0f * 32.0f, 4.0f, 4.0f});
	const bool group = true;
	REQUIRE(store.SetProperty(region, Name("Group"), &group, sizeof(group)));
	(void)DeclareCells(store);

	server::CellInterest kept;
	std::mt19937 random(7);
	const auto any = [&](const std::vector<Entity> &of) { return of[random() % of.size()]; };
	const auto place = [&] { return Vector3{static_cast<float>(random() % 1'280), 4.0f, 4.0f}; };
	size_t sent = 0;
	for (uint64_t step = 1; step <= 400; step++) {
		CAPTURE(step);
		std::erase_if(things, [&](Entity thing) { return !store.Alive(thing); });
		const Entity thing = any(things);
		switch (random() % 11) {
		case 0:
		case 1: {
			const Entity model = store.CreateInstance(Classes::Find(Name("Model")), "Shed");
			const Entity part = store.CreateInstance(Classes::Find(Name("Part")), "Plank");
			REQUIRE(store.SetParent(part, model));
			store.Set(part, Transform{CFrame{place()}});
			REQUIRE(store.SetParent(model, any(folders)));
			things.insert(things.end(), {model, part});
			break;
		}
		case 2:
			store.Destroy(thing);
			break;
		case 3:
			(void)store.SetParent(thing, any(folders));
			break;
		// Into another, which may be inside the first and is refused then.
		case 4:
			(void)store.SetParent(thing, any(things));
			break;
		case 5:
			(void)store.SetParent(folders[2 + random() % 4], folders[random() % 2]);
			break;
		case 6:
			if (store.Has<Transform>(thing)) store.GetMutable<Transform>(thing)->Frame.Position = place();
			break;
		case 7: {
			const Name mode(std::array{"Automatic", "AlwaysLoaded", "Children"}[random() % 3]);
			(void)store.SetProperty(thing, Name("StreamingMode"), &mode, sizeof(mode));
			break;
		}
		case 8: {
			engine::core::ByteWriter bytes;
			if (store.ParentOf(thing) == street.Workspace && store.Shelve(std::array{thing}, bytes))
				away.push_back(std::move(bytes));
			break;
		}
		case 9:
			if (!away.empty()) {
				std::vector<Entity> back;
				engine::core::ByteReader reader(away.back().Bytes());
				REQUIRE(store.Unshelve(reader, back));
				away.pop_back();
				things.insert(things.end(), back.begin(), back.end());
			}
			break;
		case 10:
			store.GetMutable<Transform>(region)->Frame.Position = place();
			break;
		}
		// Writes that were cleared before anybody looked count too.
		if (random() % 3 == 0) store.ClearChanges();
		if (random() % 4 == 0) continue;

		kept.Prepare(store, viewers, step);
		server::CellInterest read;
		read.Prepare(store, viewers, step);
		std::vector<Entity> all;
		store.Each<const engine::ecs::Hierarchy>([&](Entity entity, const engine::ecs::Hierarchy &) {
			all.push_back(entity);
		});
		std::sort(all.begin(), all.end(), [](Entity left, Entity right) { return left.Id < right.Id; });
		std::vector<uint8_t> follows(all.size(), 1);
		std::vector<uint8_t> again(all.size(), 1);
		kept.Narrow(client, all, follows);
		read.Narrow(client, all, again);
		REQUIRE(follows == again);
		sent += static_cast<size_t>(std::count(again.begin(), again.end(), uint8_t{0}));
	}
	CHECK(sent > 0);
}
