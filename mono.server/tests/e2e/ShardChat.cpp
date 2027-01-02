// Two people who play in two halves of one town read the same conversation, each message
// once and in one order, over real connections and with a host process between them.

#include "../fixtures/ShardTown.hpp"

#include <engine/game/TextChat.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>

TEST_SUITE_ID("server.e2e.shardchat")
TEST_TIER("e2e")
TEST_DEPENDS("server.e2e.shardplayers")
TEST_DEPENDS("engine.game.shardscripts")

namespace {
	using namespace engine;
	using namespace shard_town;

	// The second one who comes plays on the other side.
	constexpr const char *SIDES = R"(
local Players = game:GetService("Players")
local joined = 0
Players.PlayerAdded:Connect(function(player)
	joined += 1
	script:SetAttribute("Joined", joined)
	if joined == 2 then
		player.Team = game:GetService("Teams").east
		player:LoadCharacter()
	end
end)
)";

	struct Talker {
		explicit Talker(uint16_t port, uint8_t seed) : Player_(port, seed) {
			Player_.OnMessage = [this](std::span<const std::byte> bytes) {
				script::TextChatMessage message;
				if (game::DecodeTextChatMessage(bytes, message) &&
					message.Status == script::TextChatStatus::Success)
					Heard.push_back(message.SenderName + ": " + message.Text);
			};
		}
		bool Say(const std::string &text) {
			return Player_.Link->SendUser(
				game::EncodeTextChatSend({"General", text}), core::Clock::Seconds()
			);
		}
		Player Player_;
		std::vector<std::string> Heard;
	};
}

TEST_CASE("people in two shards talk to each other", "[server][hosts][shards]") {
	if (!std::filesystem::exists(ServerProgram())) SKIP("the server program was not built into this preset");
	const auto game = SaveTown("server-e2e-shard-chat.agame", [](Store &store, Entity workspace) {
		for (const bool east : {false, true}) {
			const float x = east ? 70.0f : -70.0f;
			const core::Color3 colour{east ? 0.0f : 1.0f, 0.0f, east ? 1.0f : 0.0f};
			const Entity team = Make(store, "Team", east ? "east" : "west", store.FindFirstRoot("Teams"));
			Put(store, team, "TeamColor", colour);
			(void)Block(store, "floor", workspace, {x, 1.0f, 10.0f}, {18.0f, 1.0f, 18.0f});
			const Entity pad = Make(store, "SpawnLocation", "pad", workspace);
			Put(store, pad, "Position", Vector3{x, 2.0f, 10.0f});
			Put(store, pad, "Anchored", true);
			Put(store, pad, "Neutral", !east);
			Put(store, pad, "TeamColor", colour);
		}
		Script(store, store.FindFirstRoot("ServerScriptService"), "sides.luau", SIDES);
	});
	server::Options options = TownOptions(game);
	options.Listening = true;
	options.RemoteWorlds = {"Town~1"};
	server::Server driver;
	REQUIRE(driver.Initialise(options));
	parallel::Process host;
	Join(host, driver, "one", game, true);
	REQUIRE(Until(driver, {}, [&] { return driver.Hosts()->Hosts().StatusOf(Name("one")).Linked; }));

	Talker west(driver.ListeningOn().Port, 53);
	REQUIRE(Until(driver, {&west.Player_}, [&] { return west.Player_.Stands(); }));
	Talker east(driver.ListeningOn().Port, 54);
	const std::vector<Player *> players{&west.Player_, &east.Player_};
	// A script gives the second one a body in the other half, and that one goes there.
	REQUIRE(Until(driver, players, [&] { return east.Player_.World == "Town~1" && east.Player_.Stands(); }));
	CHECK(east.Player_.Lost == 0);
	CHECK(east.Player_.Crossings == 1);
	CHECK(west.Player_.World == "Town");

	// Not more in ten seconds than one person may say.
	constexpr size_t LINES = 5;
	for (size_t line = 0; line < LINES; line++) {
		REQUIRE(west.Say("w" + std::to_string(line)));
		REQUIRE(east.Say("e" + std::to_string(line)));
		REQUIRE(Until(driver, players, [&] {
			return west.Heard.size() >= 2 * (line + 1) && east.Heard.size() >= 2 * (line + 1);
		}));
	}
	for (int more = 0; more < 60; more++)
		(void)Until(driver, players, [] { return true; });
	REQUIRE(west.Heard.size() == 2 * LINES);
	CHECK(west.Heard == east.Heard);
	for (size_t line = 0; line < LINES; line++)
		for (const char side : {'w', 'e'})
			CHECK(std::ranges::count_if(west.Heard, [&](const std::string &heard) {
					  return heard.ends_with(": " + std::string(1, side) + std::to_string(line));
				  }) == 1);

	driver.Shutdown();
	host.Kill();
	host.Wait();
	std::error_code ignored;
	std::filesystem::remove(game, ignored);
}
