#include <engine/core/Paths.hpp>
#include <engine/gui/ChatWindow.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <iterator>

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

TEST_CASE("the chat window draws mixed-case text as shaped interface glyphs", "[gui][chat]") {
	const std::filesystem::path previous = engine::core::Paths::Assets();
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base());
	std::ifstream file(engine::core::Paths::Fonts() / "Inter.ttf", std::ios::binary);
	engine::core::Paths::SetAssetsOverride(previous);
	REQUIRE(file);
	const std::string raw{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	const auto *data = reinterpret_cast<const std::byte *>(raw.data());
	engine::gui::FontPackage fonts;
	REQUIRE(fonts.Add(engine::core::Name("fonts/Inter.ttf"), engine::gui::FontFace::Regular, {data, raw.size()}));

	ChatWindow window;
	engine::gui::DrawList list;
	engine::gui::AppendChatWindow(list, window, {800.0f, 600.0f}, true, &fonts);
	CHECK(list.Commands.empty());

	window.Push("Alice: Aa caf\xC3\xA9");
	window.Key(ChatKey::Slash, false);
	window.Type("Hi");
	list.CollectorRanges.push_back({});
	engine::gui::AppendChatWindow(list, window, {800.0f, 600.0f}, true, &fonts);

	std::vector<const engine::gui::DrawCommand *> texts;
	for (const auto &command : list.Commands)
		if (command.Kind == engine::gui::DrawKind::Text) texts.push_back(&command);
	REQUIRE(texts.size() == 2);
	CHECK(texts[0]->Text == "Alice: Aa caf\xC3\xA9");
	CHECK(texts[1]->Text == "> Hi_");
	REQUIRE(list.CollectorRanges.size() == 2);
	CHECK(list.CollectorRanges.back().Count == list.Commands.size());

	// "A" and "a" reach the glyphs as two different glyphs.
	const auto glyphAt = [&](uint32_t source) {
		for (const auto &glyph : texts[0]->Shaping.Glyphs)
			if (glyph.SourceByte == source) return glyph.Index;
		return UINT32_MAX;
	};
	REQUIRE(texts[0]->Shaping.Status == engine::gui::TextShapeStatus::Ok);
	const uint32_t upper = glyphAt(7);
	const uint32_t lower = glyphAt(8);
	CHECK(upper != UINT32_MAX);
	CHECK(lower != UINT32_MAX);
	CHECK(upper != lower);

	// A closed entry leaves only the lines.
	window.Close();
	engine::gui::DrawList lines;
	engine::gui::AppendChatWindow(lines, window, {800.0f, 600.0f}, true, &fonts);
	CHECK(lines.Commands.size() == 2);
}
