// What a shard reads of another one's text chat, damaged in every byte.

#include "../src/ShardCalls.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.script.shardchat")
TEST_DEPENDS("engine.script.textchat")

using namespace engine::script;
using engine::ecs::Entity;

TEST_CASE("text chat of another shard is read whole or not at all", "[script][shards][textchat]") {
	const auto send = EncodeShardChatSend("General", " hi ");
	REQUIRE(DecodeShardChatSend(send));
	CHECK(DecodeShardChatSend(send)->Text == " hi ");
	CHECK_FALSE(DecodeShardChatSend(EncodeShardChatSend(std::string(65, 'c'), "hi")));
	CHECK_FALSE(DecodeShardChatSend(EncodeShardChatSend("General", std::string(1601, 'x'))));

	TextChatMessage message;
	message.Id = 7;
	message.Channel = "General";
	message.SenderUserId = -4;
	message.SenderName = "ann";
	message.Text = "hello";
	message.Timestamp = 2.5;
	const std::vector<Entity> players{Entity{11}, Entity{12}};
	const auto good = EncodeShardChatDelivery(message, players, true);
	const auto read = DecodeShardChatDelivery(good);
	REQUIRE(read);
	CHECK(read->Logged);
	CHECK(read->Recipients == players);
	CHECK(read->Message.Id == 7);
	CHECK(read->Message.SenderUserId == -4);
	CHECK(read->Message.SenderName == "ann");
	CHECK(read->Message.Text == "hello");
	CHECK(read->Message.Timestamp == 2.5);

	for (const auto &bytes : {send, good}) {
		for (size_t size = 0; size < bytes.size(); size++) {
			const std::vector<std::byte> half(
				bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(size)
			);
			CHECK_FALSE(DecodeShardChatSend(half));
			CHECK_FALSE(DecodeShardChatDelivery(half));
		}
		// It may read as something else, within its limits.
		for (size_t at = 0; at < bytes.size(); at++) {
			std::vector<std::byte> bad = bytes;
			bad[at] ^= std::byte{0xFF};
			if (const auto said = DecodeShardChatSend(bad)) CHECK(said->Text.size() <= 1600);
			if (const auto heard = DecodeShardChatDelivery(bad)) CHECK(heard->Recipients.size() <= 2);
		}
		std::vector<std::byte> longer = bytes;
		longer.push_back(std::byte{0});
		CHECK_FALSE(DecodeShardChatSend(longer));
		CHECK_FALSE(DecodeShardChatDelivery(longer));
	}

	const auto refused = [&](const auto &change, bool logged = false) {
		TextChatMessage other = message;
		change(other);
		return !DecodeShardChatDelivery(EncodeShardChatDelivery(other, players, logged));
	};
	CHECK(refused([](TextChatMessage &other) { other.Text = " hello"; }));
	CHECK(refused([](TextChatMessage &other) { other.Text = std::string("bell") + char(7); }));
	CHECK(refused([](TextChatMessage &other) { other.Text = std::string(201, 'x'); }));
	CHECK(refused([](TextChatMessage &other) { other.SenderName = std::string(129, 'x'); }));
	CHECK(refused([](TextChatMessage &other) { other.Channel = std::string(65, 'x'); }));
	CHECK(refused([](TextChatMessage &other) { other.Id = 0; }));
	CHECK(refused([](TextChatMessage &other) { other.Status = TextChatStatus::Sending; }));
	CHECK(refused([](TextChatMessage &other) { other.Status = TextChatStatus::Muted; }));
	CHECK(refused([](TextChatMessage &other) {
		other.Timestamp = std::numeric_limits<double>::quiet_NaN();
	}));
	const auto muted = [](TextChatMessage &other) {
		other.Status = TextChatStatus::Muted;
		other.Id = 0;
	};
	CHECK_FALSE(refused(muted));
	CHECK(refused(muted, true));
	CHECK_FALSE(
		DecodeShardChatDelivery(EncodeShardChatDelivery(message, std::vector<Entity>{Entity{}}, true))
	);
	CHECK_FALSE(DecodeShardChatDelivery(
		EncodeShardChatDelivery(message, std::vector<Entity>(SHARD_CHAT_RECIPIENTS + 1, Entity{11}), true)
	));
}
