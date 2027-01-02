// Players of a split town are where their spawn is.
//
// The driver serves the west half and a host the east half, which has the spawn.
// The host is killed with a player on it, and then its driver goes quiet.

#include "../fixtures/ShardTown.hpp"

#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/testing/Suite.hpp>

TEST_SUITE_ID("server.e2e.shardplayers")
TEST_TIER("e2e")
TEST_DEPENDS("server.e2e.worldshards")
TEST_DEPENDS("server.teleport-handoff")

namespace {
	using namespace engine;
	using namespace shard_town;

	// Counts, and says which world the script was told it is in.
	constexpr const char *CLOCK = R"(
local part = script.Parent
part:SetAttribute("World", game.JobId)
part:SetAttribute("Place", game.PlaceId)
part:SetAttribute("Starts", (part:GetAttribute("Starts") or 0) + 1)
game:GetService("RunService").Heartbeat:Connect(function()
	part:SetAttribute("Count", (part:GetAttribute("Count") or 0) + 1)
end)
)";
	// In the home shard, which everybody passes on their way in.
	constexpr const char *CENSUS = R"(
local Players = game:GetService("Players")
local joined, left = 0, 0
Players.PlayerAdded:Connect(function()
	joined += 1
	script:SetAttribute("Joined", joined)
end)
Players.PlayerRemoving:Connect(function()
	left += 1
	script:SetAttribute("Left", left)
end)
)";
}

TEST_CASE(
	"players of a split town go to the shard of their spawn and back when its host dies",
	"[server][hosts][shards]"
) {
	if (!std::filesystem::exists(ServerProgram())) SKIP("the server program was not built into this preset");
	const auto game = SaveTown("server-e2e-shard-players.agame", [](Store &store, Entity workspace) {
		for (int cell = -2; cell < 2; cell++)
			(void)Block(
				store,
				"floor" + std::to_string(cell + 2),
				workspace,
				{static_cast<float>(cell) * 20.0f + 10.0f, 1.0f, 10.0f},
				{18.0f, 1.0f, 18.0f}
			);
		const Entity pad = Make(store, "SpawnLocation", "pad", workspace);
		Put(store, pad, "Size", Vector3{4.0f, 1.0f, 4.0f});
		Put(store, pad, "Position", Vector3{30.0f, 2.0f, 10.0f});
		Put(store, pad, "Anchored", true);
		const Entity clock = Block(store, "clock", workspace, {24.0f, 4.0f, 4.0f}, {1.0f, 1.0f, 1.0f});
		Script(store, clock, "clock.luau", CLOCK);
		Script(store, store.FindFirstRoot("ServerScriptService"), "census.luau", CENSUS);
	});

	server::Options options = TownOptions(game);
	options.Listening = true;
	{
		// A server that listens serves one world.
		server::Server crowded;
		CHECK_FALSE(crowded.Initialise(options));
	}
	options.RemoteWorlds = {"Town~1"};
	server::Server driver;
	REQUIRE(driver.Initialise(options));
	parallel::Process first, second;
	Join(first, driver, "first", game, true);

	// Dialled before the shard has a host, so it waits in the half it came to.
	Player player(driver.ListeningOn().Port);
	const auto whole = [&] {
		return player.World == "Town~1" && player.Stands() && player.Count("floor2") == 1 &&
			   player.Count("floor3") == 1 && player.Count("clock") == 1 && player.Count("pad") == 1;
	};
	const auto counted = [&] { return player.Attribute("clock", "Count").Double; };
	// While it waits it names a shard nobody has. A name is kept for ever, so none is
	// made of that text.
	game::ShardFollowMessage ready;
	ready.Kind = game::ShardFollowKind::Ready;
	ready.World = "a shard nobody has~1";
	ready.Token.fill(std::byte{1});
	bool said = false;
	REQUIRE(Until(driver, {&player}, [&] {
		if (!said && player.Port == driver.ListeningOn().Port && player.Link->Admitted())
			said = player.Link->SendUser(game::EncodeShardFollow(ready), core::Clock::Seconds());
		return whole() && counted() > 60;
	}));
	CHECK(said);
	CHECK_FALSE(Name::Exists("a shard nobody has~1"));
	CHECK(player.Port != driver.ListeningOn().Port);
	CHECK(player.Lost == 0);
	// The script has a world and no shard, and so has the client.
	CHECK(player.Attribute("clock", "World").String == "Town");
	CHECK(player.Attribute("clock", "Place").String == "Town");
	player.Replica->SetResource(world::Replica{.Active = true, .Of = Name(player.World), .View = {}});
	CHECK(script::ServerInstanceOf(*player.Replica) == "Town");
	const auto stands = [&](Entity who) {
		const Entity body = scene::CharacterOf(*player.Replica, who);
		const auto *rig = player.Replica->Get<scene::Character>(body);
		return player.Replica->Get<scene::Transform>(rig->Root)->Frame.Position.X;
	};
	CHECK(stands(player.Self) > 25.0f);
	// The half the player came through lists them, and has nobody.
	REQUIRE(Until(driver, {&player}, [&] {
		size_t listed = 0, left = 1;
		driver.Enter([&](Store &store) {
			listed = scene::PlayerCount(store);
			left = 0;
			store.EachChild(scene::PlayersOf(store), [&](Entity who) {
				left += scene::IsHere(store, who) ? 1 : 0;
			});
		});
		return listed == 1 && left == 0;
	}));
	const auto census = [&](const char *name) {
		ecs::AttributeValue value;
		driver.Enter([&](Store &store) {
			store.EachChild(store.FindFirstRoot("ServerScriptService"), [&](Entity child) {
				(void)ecs::GetAttribute(store, child, Name(name), value);
			});
		});
		return value.Double;
	};
	// One player came, whichever shards they passed.
	CHECK(census("Joined") == 1);
	CHECK(census("Left") == 0);

	Join(second, driver, "second", game, true);
	REQUIRE(Until(driver, {&player}, [&] {
		return driver.Hosts()->Hosts().StatusOf(Name("second")).Linked;
	}));
	const double before = counted();
	first.Kill();
	REQUIRE(Until(driver, {&player}, [&] { return player.Lost > 0; }, 60));
	REQUIRE(Until(driver, {&player}, [&] { return whole() && counted() > before + 60; }));
	CHECK(driver.Hosts()->Shards()[1].Host == Name("second"));
	// From the copy, and with nobody in it who is not there.
	CHECK(player.Attribute("clock", "Starts").Double == 2);
	CHECK(scene::PlayerCount(*player.Replica) == 1);
	CHECK(census("Joined") == 2);
	CHECK(census("Left") == 1);

	// The driver begins no tick. The host lets the player go after two seconds,
	// long before the connection would have timed out. It stands near the border, so
	// it either asks the other shard for its player or dials the driver at once.
	const auto quiet = std::chrono::steady_clock::now();
	const int lost = player.Lost;
	const auto dropped = [&] { return player.Lost > lost || !player.Link->Live(); };
	while (!dropped() && std::chrono::steady_clock::now() - quiet < std::chrono::seconds(10)) {
		player.Poll();
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	const auto waited = std::chrono::steady_clock::now() - quiet;
	CHECK(dropped());
	CHECK(waited > std::chrono::milliseconds(1500));
	CHECK(waited < std::chrono::seconds(5));
	// And serves again when the driver is back.
	REQUIRE(Until(driver, {&player}, whole));
	CHECK(driver.Hosts()->Shards()[1].Host == Name("second"));

	driver.Shutdown();
	for (auto *host : {&first, &second}) {
		host->Kill();
		host->Wait();
	}
	std::error_code ignored;
	std::filesystem::remove(game, ignored);
}
