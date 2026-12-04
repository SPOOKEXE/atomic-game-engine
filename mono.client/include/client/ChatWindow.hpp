#pragma once

// arch-waiver public-header: forward client API. The chat window's drawing
// and log reading are a presentation contract for client-tier consumers.

// The shipped client's default chat window: turning `TextChatService`'s log
// into `gui::ChatWindow` lines, and drawing the window into the host overlay.
// @tier L13 · client

#include <engine/gui/ChatWindow.hpp>
#include <engine/script/TextChatService.hpp>

#include <optional>

namespace engine::render {
	class OverlayImage;
}

namespace client {

	// The line a log entry shows as, or nothing for a local `Sending` entry:
	// "DisplayName: text" for a delivered message, a notice for a refusal.
	std::optional<engine::gui::ChatLine> ChatLineOf(const engine::script::TextChatMessage &message);

	// Draws the visible lines in the lower left and, when the entry is open and
	// `entryShown`, the draft under them. Draws nothing for an empty window.
	void DrawChatWindow(
		engine::render::OverlayImage &image, const engine::gui::ChatWindow &window, bool entryShown
	);
}
