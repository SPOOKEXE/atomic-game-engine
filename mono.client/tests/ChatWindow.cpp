#include <engine/render/interface/Overlay.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <client/ChatWindow.hpp>

TEST_SUITE_ID("client.chatwindow")

using engine::script::TextChatMessage;
using engine::script::TextChatStatus;

TEST_CASE("log entries become chat lines named by the sender's display name", "[client][chat]") {
	TextChatMessage message;
	message.SenderName = "Alice";
	message.Text = "hello";
	const auto delivered = client::ChatLineOf(message);
	REQUIRE(delivered.has_value());
	CHECK(delivered->Text == "Alice: hello");
	CHECK_FALSE(delivered->Notice);

	message.Status = TextChatStatus::Sending;
	CHECK_FALSE(client::ChatLineOf(message).has_value());

	message.Status = TextChatStatus::Throttled;
	const auto refused = client::ChatLineOf(message);
	REQUIRE(refused.has_value());
	CHECK(refused->Text == "Not sent (Throttled): hello");
	CHECK(refused->Notice);
}

TEST_CASE("the chat window draws its lines and its entry into the host overlay", "[client][chat]") {
	engine::gui::ChatWindow window;
	engine::render::OverlayImage image;
	image.Resize(640, 480);

	client::DrawChatWindow(image, window, true);
	CHECK_FALSE(image.HasContent());

	window.Key(engine::gui::ChatKey::Slash, false);
	window.Type("hi");
	client::DrawChatWindow(image, window, false);
	CHECK_FALSE(image.HasContent());
	client::DrawChatWindow(image, window, true);
	CHECK(image.HasContent());

	engine::render::OverlayImage lines;
	lines.Resize(640, 480);
	window.Close();
	window.Push("Alice: hello");
	client::DrawChatWindow(lines, window, true);
	CHECK(lines.HasContent());
}
