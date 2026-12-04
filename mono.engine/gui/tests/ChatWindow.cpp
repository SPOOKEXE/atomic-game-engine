#include <engine/gui/ChatWindow.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.gui.chatwindow")

using engine::gui::ChatKey;
using engine::gui::ChatWindow;

TEST_CASE("slash opens the entry, enter sends the draft and escape drops it", "[gui][chat]") {
	ChatWindow window;
	CHECK_FALSE(window.Key(ChatKey::Enter, false).Consumed);
	window.Type("ignored");
	CHECK(window.Draft().empty());

	REQUIRE(window.Key(ChatKey::Slash, false).Consumed);
	REQUIRE(window.IsOpen());
	window.Type("hi caf\xC3\xA9");
	REQUIRE(window.Key(ChatKey::Backspace, false).Consumed);
	CHECK(window.Draft() == "hi caf");
	const auto sent = window.Key(ChatKey::Enter, false);
	CHECK(sent.Consumed);
	CHECK(sent.Send == "hi caf");
	CHECK_FALSE(window.IsOpen());

	window.Key(ChatKey::Slash, false);
	window.Type("never mind");
	CHECK(window.Key(ChatKey::Escape, false).Consumed);
	CHECK_FALSE(window.IsOpen());
	CHECK(window.Draft().empty());

	window.Key(ChatKey::Slash, false);
	window.Type("   ");
	CHECK(window.Key(ChatKey::Enter, false).Send.empty());
}

TEST_CASE("an open ESC menu takes the keys away and closes the entry", "[gui][chat]") {
	ChatWindow window;
	CHECK_FALSE(window.Key(ChatKey::Slash, true).Consumed);
	CHECK_FALSE(window.IsOpen());

	window.Key(ChatKey::Slash, false);
	window.Type("draft");
	CHECK_FALSE(window.Key(ChatKey::Enter, true).Consumed);
	CHECK_FALSE(window.IsOpen());
	CHECK(window.Draft().empty());
}

TEST_CASE("the window keeps recent lines and shows the newest", "[gui][chat]") {
	ChatWindow window;
	CHECK(ChatWindow::FormatMessage("Alice", "hello") == "Alice: hello");
	const size_t before = window.Revision();
	for (size_t index = 0; index < ChatWindow::MAXIMUM_LINES + 3; index++) {
		window.Push(std::to_string(index));
	}
	CHECK(window.Revision() > before);
	REQUIRE(window.Lines().size() == ChatWindow::MAXIMUM_LINES);
	CHECK(window.Lines().front().Text == "3");
	REQUIRE(window.Visible().size() == ChatWindow::VISIBLE_LINES);
	CHECK(window.Visible().back().Text == std::to_string(ChatWindow::MAXIMUM_LINES + 2));
}
