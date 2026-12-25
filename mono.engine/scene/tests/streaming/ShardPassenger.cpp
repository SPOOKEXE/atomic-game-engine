// A player at the border of its shard: it waits for its client, and goes with all it has.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardCrossing.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.scene.shardpassenger")
TEST_DEPENDS("engine.scene.cellsimulation")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::world::CellTable;
using namespace engine::scene;

namespace {
	// Ticks in which the shard looks at its borders once.
	constexpr int LOOKS = static_cast<int>(CELL_SIMULATION_INTERVAL);

	// Cells of ten metres, and three shards: west of zero, up to thirty, and the rest.
	struct Shard {
		Store World;
		engine::ecs::Scheduler Systems;

		Shard(std::string_view name, uint32_t shard) : World(name) {
			RegisterSceneComponents();
			RegisterSceneClasses();
			(void)InstallServices(World);
			const Entity service = WorldStreamingServiceOf(World);
			const Vector3 size{10.0f, 10.0f, 10.0f};
			const bool enabled = true;
			REQUIRE(World.SetProperty(service, Name("CellSize"), &size, sizeof(size)));
			REQUIRE(World.SetProperty(service, Name("Enabled"), &enabled, sizeof(enabled)));
			WorldShard is;
			is.Table = *CellTable::Create(Name("Town"), {.Axis = 0, .Cuts = {0, 3}});
			is.Shard = shard;
			World.SetResource(is);
			RegisterCellSimulationSystem(Systems, {});
		}
		void Run(int ticks) {
			for (int tick = 0; tick < ticks; tick++)
				Systems.Tick(World, 1.0f / 60.0f);
		}
		Entity RootOf(Entity player) const {
			const auto *rig = World.Get<Character>(CharacterOf(World, player));
			return rig == nullptr ? NULL_ENTITY : rig->Root;
		}
		void Put(Entity player, float x) {
			World.Set(RootOf(player), Transform{CFrame(Vector3{x, 5.0f, 5.0f})});
		}
		std::vector<engine::world::ShardOffer> Sealed() {
			std::vector<engine::world::ShardOffer> offers;
			SealLeavingSets(World, engine::world::shard_transfer_limits::OFFER_BYTES, offers);
			return offers;
		}
	};
}

TEST_CASE("a player waits at the border until its client can follow", "[scene][streaming][shards]") {
	Shard west("Town", 0);
	Store &store = west.World;
	const Entity player = AddPlayer(store, "walker");
	(void)LoadCharacter(store, player, CFrame(Vector3{-25.0f, 5.0f, 5.0f}));
	const Entity body = CharacterOf(store, player);
	REQUIRE(body != NULL_ENTITY);

	// Shards are found by the border nearest first, and only within reach.
	CHECK(ShardsNear(store, {-25.0f, 5.0f, 5.0f}, 16.0f).empty());
	CHECK(ShardsNear(store, {-5.0f, 5.0f, 5.0f}, 16.0f) == std::vector<uint32_t>{1});
	CHECK(ShardsNear(store, {-5.0f, 5.0f, 5.0f}, 40.0f) == std::vector<uint32_t>{1, 2});
	CHECK(ShardsNear(store, {-5.0f, 5.0f, 5.0f}, 0.0f).empty());

	ShardPassenger passenger;
	passenger.Token.fill(std::byte{5});
	passenger.Identity.fill(6);
	passenger.InputThrough = 70;
	passenger.InputsTaken = 60;
	store.Set(player, passenger);
	west.Run(LOOKS);
	CHECK_FALSE(store.Has<Suspended>(west.RootOf(player)));

	// Nobody is ready, and then it is for the wrong shard.
	west.Put(player, 5.0f);
	for (const uint32_t ready : {0u, 1u, 3u}) {
		passenger.ReadyFor = ready;
		store.Set(player, passenger);
		west.Run(LOOKS);
		CHECK(west.Sealed().empty());
		CHECK(store.Has<Suspended>(west.RootOf(player)));
		CHECK(IsHere(store, player));
	}
	// It can still come back.
	west.Put(player, -5.0f);
	west.Run(LOOKS);
	CHECK_FALSE(store.Has<Suspended>(west.RootOf(player)));

	passenger.ReadyFor = 2;
	store.Set(player, passenger);
	west.Put(player, 5.0f);
	west.Run(LOOKS);
	const auto offers = west.Sealed();
	REQUIRE(offers.size() == 1);
	CHECK(offers.front().To == 1);
	CHECK(CheckShardOffer(offers.front()));
	for (const Entity goes : {player, body}) {
		CHECK(IsSealed(store, goes));
		CHECK_FALSE(IsHere(store, goes));
	}

	// The other shard has the same player, and gives it to whoever has both its token
	// and its key.
	Shard east("Town~1", 1);
	engine::world::ShardTransfer arrives;
	arrives.World = "Town~1";
	arrives.Sequence = 1;
	arrives.Arriving = true;
	arrives.Handles = offers.front().Handles;
	arrives.Payload = offers.front().Payload;
	REQUIRE(TakeShardTransfer(east.World, arrives));
	CHECK(IsHere(east.World, player));
	CHECK(IsHere(east.World, body));
	CHECK(CharacterOf(east.World, player) == body);
	CHECK(east.World.ParentOf(player) == PlayersOf(east.World));
	CHECK(PassengerOf(east.World, passenger.Token, passenger.Identity) == player);
	auto token = passenger.Token;
	token.back() ^= std::byte{1};
	CHECK(PassengerOf(east.World, token, passenger.Identity) == NULL_ENTITY);
	auto identity = passenger.Identity;
	identity.front() ^= 1;
	CHECK(PassengerOf(east.World, passenger.Token, identity) == NULL_ENTITY);
	CHECK(*east.World.Get<ShardPassenger>(player) == passenger);

	// It is gone from the first one, though its handles are never used again there.
	engine::world::ShardTransfer leaves = arrives;
	leaves.World = "Town";
	leaves.Arriving = false;
	leaves.Payload.clear();
	REQUIRE(TakeShardTransfer(store, leaves));
	CHECK_FALSE(IsSealed(store, player));
	CHECK_FALSE(IsHere(store, player));
	CHECK(PassengerOf(store, passenger.Token, passenger.Identity) == NULL_ENTITY);
}
