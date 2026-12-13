// A client using its held tool reaches the server's `Tool.Activated`, and a
// client naming a tool it does not hold does not.
//
// One real server and two clients over UDP. The scene's script puts each
// player's Sword in their hand and counts what it hears in attributes on that
// tool, which every replica then reads.
//
// Skipped when the server binary is not beside the test binary.

#include "../fixtures/ReplicationRemote.hpp"

#include <engine/game/ToolActivation.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("server.e2e.tool-use")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scene.tool_activation")
TEST_DEPENDS("engine.game.tool_activation")

using namespace server_replication_test;

namespace {
	std::filesystem::path WriteScene() {
		const std::filesystem::path scene =
			std::filesystem::temp_directory_path() / "server_e2e_tool_use.luau";
		std::ofstream file(scene, std::ios::trunc);
		REQUIRE(file);
		file << R"(
local floor = Instance.new("Part")
floor.Size = Vector3.new(400, 4, 400)
floor.Position = Vector3.new(0, -2, 0)
floor.Anchored = true
floor.Parent = workspace
local sword = Instance.new("Tool")
sword.Name = "Sword"
sword.Parent = game:GetService("StarterPack")

local function count(tool, name)
	tool:SetAttribute(name, (tool:GetAttribute(name) or 0) + 1)
end
game:GetService("RunService").Heartbeat:Connect(function()
	for _, player in game:GetService("Players"):GetPlayers() do
		local backpack = player:FindFirstChild("Backpack")
		local tool = backpack and backpack:FindFirstChild("Sword")
		if tool and player.Character then
			tool.Parent = player.Character
			tool.Activated:Connect(function() count(tool, "Down") end)
			tool.Deactivated:Connect(function() count(tool, "Up") end)
		end
	end
end)
)";
		return scene;
	}

	Entity SwordOf(Remote &viewer, Entity player) {
		if (player == engine::ecs::NULL_ENTITY || !viewer.World.Alive(player))
			return engine::ecs::NULL_ENTITY;
		const Entity character = engine::scene::CharacterOf(viewer.World, player);
		return character == engine::ecs::NULL_ENTITY ? engine::ecs::NULL_ENTITY
													 : engine::scene::EquippedTool(viewer.World, character);
	}

	double Heard(Remote &viewer, Entity tool, const char *name) {
		engine::ecs::AttributeValue value;
		return engine::ecs::GetAttribute(viewer.World, tool, Name(name), value) ? value.Double : 0.0;
	}

	void Use(Remote &client, Entity tool, bool active) {
		REQUIRE(client.Link->SendUser(
			engine::game::EncodeToolActivation({tool, active}), engine::core::Clock::Seconds()
		));
	}
}

TEST_CASE("the server hears a client's own tool and refuses a forged one", "[server][tools]") {
	if (!ServerAvailable()) {
		SKIP("the server program is not built into this preset");
	}

	Remote first;
	REQUIRE(first.Start(0, WriteScene().string()));
	REQUIRE(first.Join(400));
	Remote second;
	REQUIRE(second.Connect(first.Port));
	REQUIRE(second.Join(400));
	const auto both = [&](auto &&done) {
		return first.Wait(
			[&] {
				second.Tick();
				return done();
			},
			2000
		);
	};
	REQUIRE(both([&] {
		return SwordOf(first, first.Mine) != engine::ecs::NULL_ENTITY &&
			   SwordOf(first, second.Mine) != engine::ecs::NULL_ENTITY;
	}));
	const Entity mine = SwordOf(first, first.Mine);
	const Entity theirs = SwordOf(first, second.Mine);
	REQUIRE(mine != theirs);

	// The second player's sword first, then this player's own. The lane is
	// ordered, so once the honest use is heard the forged one was judged.
	Use(first, theirs, true);
	Use(first, theirs, false);
	Use(first, mine, true);
	Use(first, mine, false);
	REQUIRE(both([&] { return Heard(first, mine, "Up") >= 1.0; }));
	CHECK(Heard(first, mine, "Down") == 1.0);
	CHECK(Heard(first, theirs, "Down") == 0.0);
	CHECK(Heard(first, theirs, "Up") == 0.0);

	// A flood is cut to the rate: the burst, and what the seconds it took earn.
	for (int press = 0; press < 300; press++)
		Use(first, mine, true);
	Use(second, theirs, true);
	REQUIRE(both([&] { return Heard(first, theirs, "Down") >= 1.0; }));
	Settle(first);
	CHECK(Heard(first, mine, "Down") > 1.0);
	CHECK(Heard(first, mine, "Down") < 150.0);
}
