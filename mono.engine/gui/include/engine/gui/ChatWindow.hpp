#pragma once

// The default in-game chat window's state: the recent lines it shows and the
// entry draft being typed.
//
// Host presentation state, like the ESC settings menu, and not a row in any
// world: the host reads `TextChatService`'s log into `Push`, feeds keys and
// typed text in, sends what `Key` hands back, and draws `Visible()` and
// `Draft()`. Nothing here knows the network, a player or a store, so a server
// with no graphics stack could build one and mean it.
//
// @tier L7 · shared

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::gui {

	// One drawn line.
	struct ChatLine {
		// "DisplayName: text", or a notice such as a refused send.
		std::string Text;
		// Drawn as a notice rather than as somebody's message.
		bool Notice = false;
	};

	// The keys the window reacts to.
	enum class ChatKey {
		// Opens the entry when it is closed.
		Slash,
		// Sends the draft and closes the entry.
		Enter,
		// Closes the entry and drops the draft.
		Escape,
		// Removes the draft's last scalar.
		Backspace,
	};

	// What one key did.
	struct ChatKeyResult {
		// The window took the key, so nothing behind it should see it.
		bool Consumed = false;
		// Non-empty when Enter sent a draft: the text to hand to the service.
		std::string Send;
	};

	class ChatWindow {
	  public:
		// Lines kept for drawing. Older lines fall off the front.
		static constexpr size_t MAXIMUM_LINES = 100;
		// Lines drawn above the entry.
		static constexpr size_t VISIBLE_LINES = 8;
		// Draft bytes kept; typing past it is dropped. Matches the service's cap.
		static constexpr size_t MAXIMUM_DRAFT_BYTES = 800;

		// "DisplayName: text", the one place the window's line shape is decided.
		static std::string FormatMessage(std::string_view sender, std::string_view text);

		// Appends a line.
		void Push(std::string text, bool notice = false);

		// Handles one key. `blocked` is true while the ESC menu is open: the
		// window then takes no key and an open entry closes.
		ChatKeyResult Key(ChatKey key, bool blocked);

		// Appends typed UTF-8 to the draft while the entry is open.
		void Type(std::string_view text);

		// Closes the entry and drops the draft.
		void Close();

		bool IsOpen() const {
			return Open;
		}

		std::string_view Draft() const {
			return DraftText;
		}

		// Every kept line, oldest first.
		std::span<const ChatLine> Lines() const {
			return Entries;
		}

		// The newest `VISIBLE_LINES` lines, oldest first.
		std::span<const ChatLine> Visible() const;

		// Bumped on every change, so a host redraws only when it moved.
		size_t Revision() const {
			return Changes;
		}

	  private:
		std::vector<ChatLine> Entries;
		std::string DraftText;
		bool Open = false;
		size_t Changes = 0;
	};
}
