// Who is sent which cells of a streamed world: a player by where its character
// is, and a connection with no player by what another world sees of this one.

#include "../src/CellInterest.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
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
