// Player text chat over a real server process: the send travels up the user
// lane, the server checks it and fans it out to every connected player.

#include "fixtures/ReplicationRemote.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("server.textchat")
TEST_DEPENDS("engine.scene.registration")

using namespace server_replication_test;

namespace {
	void Say(Remote &client, std::string_view text) {
		const auto bytes = engine::game::EncodeTextChatSend({"General", std::string(text)});
		REQUIRE_FALSE(bytes.empty());
		REQUIRE(client.Link->SendUser(bytes, engine::core::Clock::Seconds()));
	}

	size_t Count(const Remote &client, engine::script::TextChatStatus status) {
		size_t count = 0;
		for (const auto &message : client.Chat)
			count += message.Status == status ? 1 : 0;
		return count;
	}
}

TEST_CASE("a chat message reaches every player with the sender's display name", "[server][textchat]") {
	if (!ServerAvailable()) SKIP("the server program is not built into this preset");
	Remote first;
	REQUIRE(first.Start(0));
	REQUIRE(first.Join(400));
	Remote second;
	REQUIRE(second.Connect(first.Port));
	REQUIRE(second.Join(400));
	Settle(first);
	Settle(second);

	Say(first, "  hello everyone  ");
	REQUIRE(first.Wait(
		[&] {
			second.Tick();
			return !first.Chat.empty() && !second.Chat.empty();
		},
		400
	));
	for (const Remote *client : {&first, &second}) {
		const engine::script::TextChatMessage &message = client->Chat.front();
		CHECK(message.Status == engine::script::TextChatStatus::Success);
		CHECK(message.Text == "hello everyone");
		CHECK(message.Channel == "General");
		CHECK(message.SenderName == std::string(first.World.InstanceNameOf(first.Mine).Text()));
		CHECK(message.Id != 0);
	}

	// An empty send and a burst past the rate limit are refused to the sender only.
	Say(second, "   ");
	for (int index = 0; index < 6; index++)
		Say(second, "spam");
	REQUIRE(second.Wait(
		[&] {
			first.Tick();
			return Count(second, engine::script::TextChatStatus::Throttled) >= 1 &&
				   Count(second, engine::script::TextChatStatus::Empty) >= 1;
		},
		400
	));
	for (int tick = 0; tick < 20; tick++) {
		first.Tick();
		second.Tick();
	}
	CHECK(Count(second, engine::script::TextChatStatus::Success) == 6);
	CHECK(Count(first, engine::script::TextChatStatus::Success) == 6);
	CHECK(Count(first, engine::script::TextChatStatus::Throttled) == 0);
	CHECK(Count(first, engine::script::TextChatStatus::Empty) == 0);
}
