#include <engine/game/TextChat.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.game.textchat")

using namespace engine;

TEST_CASE("chat sends and messages round-trip and refuse what they cannot carry", "[game][textchat]") {
	script::TextChatSendRequest send{"General", "hello"};
	const auto sendBytes = game::EncodeTextChatSend(send);
	script::TextChatSendRequest decodedSend;
	REQUIRE(game::DecodeTextChatSend(sendBytes, decodedSend));
	CHECK(decodedSend.Channel == "General");
	CHECK(decodedSend.Text == "hello");

	script::TextChatMessage message;
	message.Id = 9;
	message.Channel = "General";
	message.SenderUserId = -4;
	message.SenderName = "Alice";
	message.Text = "hi";
	message.Timestamp = 12.5;
	message.Status = script::TextChatStatus::Throttled;
	const auto messageBytes = game::EncodeTextChatMessage(message);
	script::TextChatMessage decoded;
	REQUIRE(game::DecodeTextChatMessage(messageBytes, decoded));
	CHECK(decoded.Id == 9);
	CHECK(decoded.SenderUserId == -4);
	CHECK(decoded.SenderName == "Alice");
	CHECK(decoded.Text == "hi");
	CHECK(decoded.Timestamp == 12.5);
	CHECK(decoded.Status == script::TextChatStatus::Throttled);

	// Neither decoder accepts the other's message, a truncation or a trailing byte.
	CHECK_FALSE(game::DecodeTextChatMessage(sendBytes, decoded));
	CHECK_FALSE(game::DecodeTextChatSend(messageBytes, decodedSend));
	CHECK_FALSE(game::DecodeTextChatMessage(std::span(messageBytes).first(messageBytes.size() - 1), decoded));
	auto trailing = messageBytes;
	trailing.push_back(std::byte{0});
	CHECK_FALSE(game::DecodeTextChatMessage(trailing, decoded));
	auto badStatus = messageBytes;
	badStatus.back() = std::byte{200};
	CHECK_FALSE(game::DecodeTextChatMessage(badStatus, decoded));

	CHECK(
		game::EncodeTextChatSend({std::string(script::MAXIMUM_TEXT_CHAT_CHANNEL_BYTES + 1, 'c'), "x"}).empty()
	);
	message.Text = std::string(script::MAXIMUM_TEXT_CHAT_BYTES + 1, 'x');
	CHECK(game::EncodeTextChatMessage(message).empty());
}
