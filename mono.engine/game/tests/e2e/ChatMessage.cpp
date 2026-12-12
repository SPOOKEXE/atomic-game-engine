// A chat message travels from one player's client to every player's client.
//
// Three worlds: a server and two clients. A client queues a send, the host
// encodes it onto the wire, the server checks and logs it, the host fans it
// out per player, and each client decodes and accepts it into the records a
// chat window reads. A refusal takes the same road back to its sender only.

#include <engine/ecs/Store.hpp>
#include <engine/game/TextChat.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.e2e.chatmessage")
TEST_TIER("e2e")
TEST_DEPENDS("engine.game.textchat")
TEST_DEPENDS("engine.script.textchat")

using namespace engine;
using ecs::Entity;

namespace game_chat_message_test {
	// One player's client and the read cursor its chat window keeps.
	struct Client {
		ecs::Store World;
		uint64_t Cursor = 1;

		explicit Client(const char *name) : World(name) {}

		std::vector<script::TextChatMessage> Read() {
			return script::TakeTextChatRecords(World, Cursor);
		}
	};

	// What the host does with one client's outbox: every queued send crosses
	// the wire as bytes and is submitted on the server as that player.
	std::vector<script::TextChatStatus> Upload(Client &client, ecs::Store &server, Entity player) {
		std::vector<script::TextChatStatus> statuses;
		for (const script::TextChatSendRequest &send : script::TakeTextChatOutbox(client.World)) {
			const std::vector<std::byte> bytes = game::EncodeTextChatSend(send);
			REQUIRE_FALSE(bytes.empty());
			script::TextChatSendRequest received;
			REQUIRE(game::DecodeTextChatSend(bytes, received));
			statuses.push_back(script::SubmitTextChat(server, player, received.Channel, received.Text));
		}
		return statuses;
	}

	// What the host does for one player's link: each delivery crosses the wire
	// as bytes and is accepted into that player's client.
	size_t Download(ecs::Store &server, Entity player, Client &client) {
		size_t delivered = 0;
		script::DeliverTextChat(server, player, [&](const script::TextChatMessage &message) {
			const std::vector<std::byte> bytes = game::EncodeTextChatMessage(message);
			REQUIRE_FALSE(bytes.empty());
			script::TextChatMessage received;
			REQUIRE(game::DecodeTextChatMessage(bytes, received));
			script::AcceptTextChatMessage(client.World, received);
			++delivered;
			return true;
		});
		return delivered;
	}
}

TEST_CASE("a chat message travels from one client to every player", "[game][e2e][textchat]") {
	using namespace game_chat_message_test;
	scene::EnsureClassTree();
	scene::RegisterSceneComponents();
	script::RegisterScriptComponents();

	ecs::Store server("chat-server");
	scene::InstallServices(server);
	const Entity alice = scene::AddPlayer(server, "alice", false, 101);
	const Entity bob = scene::AddPlayer(server, "bob", false, 202);
	REQUIRE(alice != Entity{});
	REQUIRE(bob != Entity{});
	server.GetMutable<scene::PlayerIdentity>(alice)->DisplayName = core::Name("Alice A");
	script::ReachTextChat(server).Fanout = true;

	Client aliceClient("chat-alice");
	Client bobClient("chat-bob");

	// Alice types with stray whitespace; her client shows it as sending at once.
	CHECK(
		script::QueueTextChat(aliceClient.World, script::TEXT_CHAT_GENERAL, "  hello\tthere ") ==
		script::TextChatStatus::Sending
	);
	const auto sending = aliceClient.Read();
	REQUIRE(sending.size() == 1);
	CHECK(sending[0].Status == script::TextChatStatus::Sending);
	CHECK(sending[0].Text == "hello there");

	// The server accepts and logs it under her display name.
	CHECK(Upload(aliceClient, server, alice) == std::vector{script::TextChatStatus::Success});
	const auto log = script::TextChatLogOf(server);
	REQUIRE(log.size() == 1);
	CHECK(log[0].Text == "hello there");
	CHECK(log[0].Channel == "General");
	CHECK(log[0].SenderUserId == 101);
	CHECK(log[0].SenderName == "Alice A");
	CHECK(log[0].Id != 0);

	// Both players receive the same message, byte for byte through the codec.
	CHECK(Download(server, alice, aliceClient) == 1);
	CHECK(Download(server, bob, bobClient) == 1);
	CHECK(script::ReachTextChat(server).Outgoing.empty());
	for (Client *client : {&aliceClient, &bobClient}) {
		const auto records = client->Read();
		REQUIRE_FALSE(records.empty());
		const script::TextChatMessage &message = records.back();
		CHECK(message.Status == script::TextChatStatus::Success);
		CHECK(message.Text == "hello there");
		CHECK(message.SenderName == "Alice A");
		CHECK(message.SenderUserId == 101);
		CHECK(message.Id == log[0].Id);
		CHECK(script::TextChatLogOf(client->World).back().Id == log[0].Id);
	}

	// Bob tries the System channel, which players may not send on. The
	// refusal goes back to him alone and is not logged anywhere.
	CHECK(
		script::QueueTextChat(bobClient.World, script::TEXT_CHAT_SYSTEM, "spoof") ==
		script::TextChatStatus::Sending
	);
	(void)bobClient.Read();
	CHECK(Upload(bobClient, server, bob) == std::vector{script::TextChatStatus::NotMember});
	CHECK(Download(server, alice, aliceClient) == 0);
	CHECK(Download(server, bob, bobClient) == 1);
	const auto refused = bobClient.Read();
	REQUIRE(refused.size() == 1);
	CHECK(refused[0].Status == script::TextChatStatus::NotMember);
	CHECK(aliceClient.Read().empty());
	CHECK(script::TextChatLogOf(server).size() == 1);

	// A server announcement reaches both clients as the System sender.
	REQUIRE(
		script::PostSystemMessage(server, script::TEXT_CHAT_SYSTEM, "server restarting") ==
		script::TextChatStatus::Success
	);
	CHECK(Download(server, alice, aliceClient) == 1);
	CHECK(Download(server, bob, bobClient) == 1);
	for (Client *client : {&aliceClient, &bobClient}) {
		const auto records = client->Read();
		REQUIRE(records.size() == 1);
		CHECK(records[0].SenderName == "System");
		CHECK(records[0].SenderUserId == 0);
		CHECK(records[0].Text == "server restarting");
	}
}
