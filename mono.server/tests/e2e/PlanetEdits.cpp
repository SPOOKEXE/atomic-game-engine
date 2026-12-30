// A game digs on two sides of a planet and keeps the edits in its data store. The next server
// takes them out of it, and a client is sent those where it stands and no others.
//
// Two real servers, one after the other, and a client of the second over UDP. Skipped when the server binary
// is not beside the test binary.

#include "../fixtures/ReplicationRemote.hpp"

#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <utility>

TEST_SUITE_ID("server.e2e.planet-edits")
TEST_TIER("e2e")
TEST_DEPENDS("engine.replication.planetedits")
TEST_DEPENDS("engine.scripthost.terrain")

using namespace server_replication_test;

namespace {
	// Digs only when nothing was saved. Each player says how many regions there are on the near
	// side and on the far one, and goes to the far one with their first step.
	constexpr const char *GAME = R"(
local stores = game:GetService("DataStoreService")
local ground = workspace.Terrain
ground.Smooth = true
local planet = Instance.new("TerrainPlanet")
planet.Position = Vector3.new(0, -3000, 0)
planet.Radius = 3000
planet.Relief = 60
planet.Parent = ground

local top = assert(ground:FindGround(Vector3.new(0, 200, 0), Vector3.new(0, -400, 0)))
local under = assert(ground:FindGround(Vector3.new(0, -6200, 0), Vector3.new(0, 400, 0)))
local pad = Instance.new("SpawnLocation")
pad.Size = Vector3.new(12, 1, 12)
pad.Position = top + Vector3.new(20, 8, 0)
pad.Anchored = true
pad.Parent = workspace

local state = "loaded"
local keys = stores:GetAsync("keys")
if keys then
	for _, key in keys do
		ground:WriteRegion(key, stores:GetAsync("ground:" .. key))
	end
else
	local changed = {}
	ground.RegionChanged:Connect(function(key)
		changed[key] = true
	end)
	assert(ground:DigBall(top, 8, 1))
	assert(ground:DigBall(under, 8, 1))
	task.wait()
	keys = {}
	for key in changed do
		stores:SetAsync("ground:" .. key, ground:ReadRegion(key))
		table.insert(keys, key)
	end
	table.sort(keys)
	assert(table.concat(keys, ";") == table.concat((function()
		local all = ground:GetEditedRegions()
		table.sort(all)
		return all
	end)(), ";"), "RegionChanged told of other regions")
	stores:SetAsync("keys", keys)
	state = "saved"
end

local near, far = 0, 0
for _, key in ground:GetEditedRegions() do
	if tonumber(string.split(key, ",")[2]) > -50 then
		near += 1
	else
		far += 1
	end
end
local depth = math.round(ground:GetDistance(top) + ground:GetDistance(under))
game:GetService("RunService").Heartbeat:Connect(function()
	for _, player in game:GetService("Players"):GetPlayers() do
		player:SetAttribute("Ground", `{state} {near} {far} {depth}`)
		local body = player.Character
		local human = body and body:FindFirstChildOfClass("Humanoid")
		if human and human.MoveDirection.Magnitude > 0.5 and not player:GetAttribute("Went") then
			player:SetAttribute("Went", true)
			body:PivotTo(CFrame.new(under - Vector3.new(0, 30, 0)))
		end
	end
end)
)";

	std::string Said(Remote &client) {
		engine::ecs::AttributeValue value;
		return client.World.Alive(client.Mine) &&
					   engine::ecs::GetAttribute(client.World, client.Mine, Name("Ground"), value)
				   ? value.String
				   : std::string();
	}

	// The regions a client has, on the side of the planet it joined at and on the other.
	std::pair<int, int> Held(Remote &client) {
		std::pair<int, int> held;
		client.World.Each<const engine::scene::TerrainRegion>(
			[&](Entity, const engine::scene::TerrainRegion &region) {
				++(region.Y > -50 ? held.first : held.second);
			}
		);
		return held;
	}
}

TEST_CASE(
	"a planet's edits outlive their server in a data store and reach who is near", "[server][terrain]"
) {
	if (!ServerAvailable()) {
		SKIP("the server program is not built into this preset");
	}
	const std::filesystem::path root =
		std::filesystem::temp_directory_path() / ("server_e2e_planet_edits-" + std::to_string(FreePort()));
	std::filesystem::create_directories(root);
	const std::filesystem::path scene = root / "scene.luau";
	{
		std::ofstream file(scene, std::ios::trunc);
		file << GAME;
		REQUIRE(file);
	}

	const std::vector<std::string> stores{"--datastore-root", (root / "stores").string()};
	{
		// The first server digs, saves and closes as one does that is told to.
		std::vector<std::string> arguments{"--game", scene.string(), "--tick-rate", "60", "--seconds", "6"};
		arguments.insert(arguments.end(), stores.begin(), stores.end());
		Process digger;
		REQUIRE(digger.Start(ServerProgram(), arguments));
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(40);
		while (digger.Poll().Alive() && std::chrono::steady_clock::now() < deadline)
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		REQUIRE_FALSE(digger.Poll().Alive());
	}

	Remote client;
	REQUIRE(client.Start(0, scene.string(), stores));
	REQUIRE(client.Join());
	REQUIRE(client.Wait([&] { return !Said(client).empty(); }, 4000));
	const std::string said = Said(client);
	INFO(said);
	int near = 0, far = 0, depth = 0;
	REQUIRE(std::sscanf(said.c_str(), "loaded %d %d %d", &near, &far, &depth) == 3);
	REQUIRE(near > 0);
	REQUIRE(far > 0);
	// Some metres of nothing round where the ground was on both sides.
	CHECK(depth >= 8);
	CHECK(client.Wait([&] { return Held(client).first == near; }, 2000));
	CHECK(Held(client).second == 0);
	// The first step takes the player to the other side, and the rest is sent.
	CHECK(client.Wait(
		[&] {
			client.Walk({1.0f, 0.0f, 0.0f});
			return Held(client).second == far;
		},
		4000
	));
	std::error_code gone;
	std::filesystem::remove_all(root, gone);
}
