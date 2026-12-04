#include <engine/gui/ChatWindow.hpp>

#include <algorithm>
#include <utility>

namespace engine::gui {

	std::string ChatWindow::FormatMessage(std::string_view sender, std::string_view text) {
		std::string line;
		line.reserve(sender.size() + 2 + text.size());
		line.append(sender);
		line.append(": ");
		line.append(text);
		return line;
	}

	void ChatWindow::Push(std::string text, bool notice) {
		Entries.push_back({std::move(text), notice});
		if (Entries.size() > MAXIMUM_LINES) {
			Entries.erase(Entries.begin(), Entries.end() - MAXIMUM_LINES);
		}
		Changes++;
	}

	ChatKeyResult ChatWindow::Key(ChatKey key, bool blocked) {
		if (blocked) {
			if (Open) Close();
			return {};
		}
		if (!Open) {
			if (key != ChatKey::Slash) return {};
			Open = true;
			Changes++;
			return {true, {}};
		}

		switch (key) {
		case ChatKey::Slash:
			// The character itself arrives as typed text.
			return {true, {}};
		case ChatKey::Escape:
			Close();
			return {true, {}};
		case ChatKey::Backspace:
			if (!DraftText.empty()) {
				size_t end = DraftText.size() - 1;
				while (end > 0 && (static_cast<unsigned char>(DraftText[end]) & 0xC0) == 0x80)
					end--;
				DraftText.resize(end);
				Changes++;
			}
			return {true, {}};
		case ChatKey::Enter: {
			ChatKeyResult result{true, std::move(DraftText)};
			Close();
			const bool blank = std::ranges::all_of(result.Send, [](char c) { return c == ' '; });
			if (blank) result.Send.clear();
			return result;
		}
		}
		return {};
	}

	void ChatWindow::Type(std::string_view text) {
		if (!Open || text.empty()) return;
		const size_t room = MAXIMUM_DRAFT_BYTES - std::min(DraftText.size(), MAXIMUM_DRAFT_BYTES);
		if (text.size() > room) return;
		DraftText.append(text);
		Changes++;
	}

	void ChatWindow::Close() {
		if (!Open && DraftText.empty()) return;
		Open = false;
		DraftText.clear();
		Changes++;
	}

	std::span<const ChatLine> ChatWindow::Visible() const {
		const size_t count = std::min(Entries.size(), VISIBLE_LINES);
		return std::span(Entries).last(count);
	}
}
