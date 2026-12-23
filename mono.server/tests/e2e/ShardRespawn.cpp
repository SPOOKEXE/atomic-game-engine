// A player whose next body belongs in the other half of a split town goes there as the
// same player, with everything they have, and their client keeps its world.
//
// Each half is where one team spawns, over a hundred metres from the border. A script in
// a cell of each one sends whoever stands there back to the other team, dead.

#include "../fixtures/ShardTown.hpp"

#include <engine/core/types/Color3.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/testing/Suite.hpp>

TEST_SUITE_ID("server.e2e.shardrespawn")
TEST_TIER("e2e")
TEST_DEPENDS("server.e2e.shardplayers")
TEST_DEPENDS("engine.game.shardscripts")

namespace {
	using namespace engine;
	using namespace shard_town;

	constexpr const char *GATE = R"(
local Players = game:GetService("Players")
local Teams = game:GetService("Teams")
local pad = script.Parent
local other = if pad.Name == "west" then "east" else "west"
local since = {}
local births = 0
local function watch(player)
	player.CharacterAdded:Connect(function()
		births += 1
		pad:SetAttribute("Births", births)
	end)
end
for _, player in Players:GetPlayers() do watch(player) end
Players.PlayerAdded:Connect(watch)
game:GetService("RunService").Heartbeat:Connect(function(delta)
	for _, player in Players:GetPlayers() do
		local body = player.Character
		local root = body and body:FindFirstChild("HumanoidRootPart")
		local human = body and body:FindFirstChild("Humanoid")
		if root and human and human.Health > 0 and (root.Position - pad.Position).Magnitude < 10 then
			local life = player:GetAttribute("Life")
			if human.MaxHealth ~= 100 + life or body:GetAttribute("Life") ~= life
				or #player.Backpack:GetChildren() ~= 1 or not player.Backpack:FindFirstChild("Sword " .. life) then
				player:SetAttribute("Fault", life)
			end
			since[player] = (since[player] or 0) + delta
			if since[player] > 0.2 then
				since[player] = nil
				player.leaderstats.Lives.Value += 1
				player:SetAttribute("Lives", player.leaderstats.Lives.Value)
				player.Team = Teams[other]
				human.Health = 0
			end
		end
	end
end)
)";
	// On the home shard.
	constexpr const char *CENSUS = R"(
local Players = game:GetService("Players")
local joined, left = 0, 0
Players.RespawnTime = 0.4
Players.PlayerAdded:Connect(function(player)
	joined += 1
	script:SetAttribute("Joined", joined)
	local stats = Instance.new("Folder")
	stats.Name = "leaderstats"
	local lives = Instance.new("IntValue")
	lives.Name = "Lives"
	lives.Parent = stats
	stats.Parent = player
	player.CharacterAdded:Connect(function(character)
		local life = (player:GetAttribute("Life") or 0) + 1
		player:SetAttribute("Life", life)
		character:SetAttribute("Life", life)
		character.Humanoid.MaxHealth = 100 + life
		character.Humanoid.Health = 100 + life
		local sword = Instance.new("Tool")
		sword.Name = "Sword " .. life
		sword.Parent = player.Backpack
	end)
end)
Players.PlayerRemoving:Connect(function()
	left += 1
	script:SetAttribute("Left", left)
end)
)";
}

TEST_CASE("a player who spawns in the other shard stays the same player", "[server][hosts][shards]") {
	if (!std::filesystem::exists(ServerProgram())) SKIP("the server program was not built into this preset");
	const auto game = SaveTown("server-e2e-shard-respawn.agame", [](Store &store, Entity workspace) {
		const Entity teams = store.FindFirstRoot("Teams");
		for (const bool east : {false, true}) {
			const char *side = east ? "east" : "west";
			const float x = east ? 130.0f : -130.0f;
			const core::Color3 colour{east ? 0.0f : 1.0f, 0.0f, east ? 1.0f : 0.0f};
			Put(store, Make(store, "Team", side, teams), "TeamColor", colour);
			(void)Block(
				store, std::string(side) + " floor", workspace, {x, 1.0f, 10.0f}, {18.0f, 1.0f, 18.0f}
			);
			const Entity pad = Make(store, "SpawnLocation", side, workspace);
			Put(store, pad, "Size", Vector3{4.0f, 1.0f, 4.0f});
			Put(store, pad, "Position", Vector3{x, 2.0f, 10.0f});
			Put(store, pad, "Anchored", true);
			// Whoever has no team yet starts in the west.
			Put(store, pad, "Neutral", !east);
			Put(store, pad, "TeamColor", colour);
			Script(store, pad, east ? "east.luau" : "west.luau", GATE);
		}
		Script(store, store.FindFirstRoot("ServerScriptService"), "census.luau", CENSUS);
	});

	server::Options options = TownOptions(game);
	options.Listening = true;
	options.RemoteWorlds = {"Town~1"};
	server::Server driver;
	REQUIRE(driver.Initialise(options));
	parallel::Process host;
	Join(host, driver, "one", game, true);
	REQUIRE(Until(driver, {}, [&] { return driver.Hosts()->Hosts().StatusOf(Name("one")).Linked; }));

	Player player(driver.ListeningOn().Port);
	REQUIRE(Until(driver, {&player}, [&] { return player.Stands(); }));
	const Entity self = player.Self;
	const Store *replica = player.Replica.get();
	const auto lives = [&] {
		ecs::AttributeValue value;
		(void)ecs::GetAttribute(*player.Replica, player.Self, Name("Lives"), value);
		return value.Double;
	};
	CHECK(Until(
		driver, {&player}, [&] { return player.Lost > 0 || (lives() >= 20 && player.Crossings >= 20); }, 110
	));
	CHECK(player.Lost == 0);
	CHECK(player.Unclaimed == 0);
	CHECK(player.Crossings >= 20);
	CHECK(player.Self == self);
	CHECK(player.Replica.get() == replica);
	const Entity stats = player.Replica->FindFirstChild(player.Self, "leaderstats");
	const Entity coins = player.Replica->FindFirstChild(stats, "Lives");
	int64_t value = 0;
	REQUIRE(player.Replica->GetProperty(coins, Name("Value"), &value, sizeof(value)));
	CHECK(value == static_cast<int64_t>(lives()));

	// The client sees what the home shard's script did to the character it has now.
	const auto dressed = [&] {
		ecs::AttributeValue life, on;
		const Entity body = scene::CharacterOf(*player.Replica, player.Self);
		const auto *rig = player.Replica->Get<scene::Character>(body);
		const auto *human = rig == nullptr ? nullptr : player.Replica->Get<scene::Humanoid>(rig->Humanoid);
		if (human == nullptr || !ecs::GetAttribute(*player.Replica, player.Self, Name("Life"), life) ||
			!ecs::GetAttribute(*player.Replica, body, Name("Life"), on))
			return false;
		const std::string sword = "Sword " + std::to_string(static_cast<int>(life.Double));
		return on.Double == life.Double && human->MaxHealth == static_cast<float>(100.0 + life.Double) &&
			   player.Replica->FindFirstChild(
				   player.Replica->FindFirstChild(player.Self, "Backpack"), sword
			   ) != ecs::NULL_ENTITY;
	};
	CHECK(Until(driver, {&player}, dressed));
	ecs::AttributeValue fault;
	CHECK_FALSE(ecs::GetAttribute(*player.Replica, player.Self, Name("Fault"), fault));

	driver.Enter([&](Store &store) {
		store.EachChild(store.FindFirstRoot("ServerScriptService"), [&](Entity child) {
			ecs::AttributeValue joined, left;
			(void)ecs::GetAttribute(store, child, Name("Joined"), joined);
			CHECK(joined.Double == 1);
			CHECK_FALSE(ecs::GetAttribute(store, child, Name("Left"), left));
		});
	});

	driver.Shutdown();
	host.Kill();
	host.Wait();
	std::error_code ignored;
	std::filesystem::remove(game, ignored);
}
