// A client says which language its player reads, and the server's scripts speak
// it: to that player alone, through a change, and past a message that is not a
// locale.
//
// One real server and two clients over UDP. Skipped when the server binary is
// not beside the test binary.

#include "../fixtures/ReplicationRemote.hpp"

#include <engine/game/ViewerLocale.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("server.e2e.player-locale")
TEST_TIER("e2e")
TEST_DEPENDS("engine.game.viewer_locale")
TEST_DEPENDS("engine.scripthost.localization_service")

using namespace server_replication_test;

namespace {
	std::filesystem::path WriteLocaleScene() {
		const std::filesystem::path scene =
			std::filesystem::temp_directory_path() / "server_e2e_player_locale.luau";
		std::ofstream file(scene, std::ios::trunc);
		REQUIRE(file);
		file << R"(
local service = game:GetService("LocalizationService")
local words = Instance.new("LocalizationTable")
words:SetEntries({
	{ Key = "coins", Source = "{n, plural, one {# coin} other {# coins}}", Values = {
		fr = "{n, plural, one {# piece} other {# pieces}}",
	} },
})
words.Parent = service
game:GetService("RunService").Heartbeat:Connect(function()
	for _, player in game:GetService("Players"):GetPlayers() do
		local translator = service:GetTranslatorForPlayerAsync(player)
		player:SetAttribute("Said", player.LocaleId .. "|" .. translator:FormatByKey("coins", { n = 2 }))
	end
end)
)";
		return scene;
	}

	std::string SaidTo(Remote &viewer, Entity player) {
		engine::ecs::AttributeValue value;
		return viewer.World.Alive(player) &&
					   engine::ecs::GetAttribute(viewer.World, player, Name("Said"), value)
				   ? value.String
				   : std::string();
	}

	std::string HeldLocale(Remote &viewer, Entity player) {
		const auto *held = viewer.World.Get<engine::scene::PlayerLocale>(player);
		return held != nullptr ? held->LocaleId : std::string();
	}

	void Tell(Remote &client, const std::vector<std::byte> &message) {
		REQUIRE(client.Link->SendUser(message, engine::core::Clock::Seconds()));
	}
}

TEST_CASE("the server speaks each player's language and tells nobody else", "[server][localization]") {
	if (!ServerAvailable()) {
		SKIP("the server program is not built into this preset");
	}

	Remote first;
	REQUIRE(first.Start(0, WriteLocaleScene().string()));
	REQUIRE(first.Join(400));
	Remote second;
	REQUIRE(second.Connect(first.Port));
	REQUIRE(second.Join(400));
	const auto heard = [&](Entity player, std::string_view expected) {
		return first.Wait(
			[&] {
				second.Tick();
				return SaidTo(first, player) == expected && SaidTo(second, player) == expected;
			},
			2000
		);
	};

	// Before anybody says, the server speaks the default.
	REQUIRE(heard(first.Mine, "|2 coins"));

	Tell(first, engine::game::EncodeViewerLocale("fr-CA"));
	REQUIRE(heard(first.Mine, "fr-CA|2 pieces"));
	CHECK(heard(second.Mine, "|2 coins"));
	// The server sends the row to nobody: a client writes its own player's.
	CHECK(HeldLocale(first, first.Mine).empty());
	CHECK(HeldLocale(second, first.Mine).empty());

	// Text that is no locale changes nothing: the lane is ordered, so the next
	// good one proves the bad one was judged.
	std::vector<std::byte> forged = engine::game::EncodeViewerLocale("de");
	forged.back() = std::byte{'/'};
	Tell(first, forged);
	Tell(second, engine::game::EncodeViewerLocale("de"));
	REQUIRE(heard(second.Mine, "de|2 coins"));
	CHECK(SaidTo(first, first.Mine) == "fr-CA|2 pieces");

	Tell(first, engine::game::EncodeViewerLocale("en"));
	REQUIRE(heard(first.Mine, "en|2 coins"));
}
