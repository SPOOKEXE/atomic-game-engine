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

	namespace {
		constexpr float CHAT_TEXT_SIZE = 18.0f;
		constexpr float CHAT_LINE_HEIGHT = 22.0f;
		constexpr float CHAT_PADDING = 6.0f;
		constexpr float CHAT_MARGIN = 12.0f;
		constexpr float CHAT_BOTTOM = 72.0f;
		constexpr float CHAT_WIDTH = 520.0f;

		DrawCommand ChatRectangle(const core::Rect &bounds, const core::Rect &clip, float shade, float fade) {
			DrawCommand command;
			command.Kind = DrawKind::Rectangle;
			command.Bounds = bounds;
			command.Clip = clip;
			command.Tint = core::Color3{shade, shade, shade};
			command.Transparency = fade;
			return command;
		}

		DrawCommand ChatText(
			std::string text, const core::Rect &bounds, const core::Rect &clip, float shade, const FontPackage *fonts
		) {
			DrawCommand command;
			command.Kind = DrawKind::Text;
			command.Bounds = bounds;
			command.Clip = clip;
			command.Tint = core::Color3{shade, shade, shade};
			command.Text = std::move(text);
			command.TextSize = static_cast<int32_t>(CHAT_TEXT_SIZE);
			command.XAlignment = TextXAlignment::Left;
			command.YAlignment = TextYAlignment::Center;
			command.Truncate = TextTruncate::AtEnd;
			command.StrokeTint = core::Color3{0.0f, 0.0f, 0.0f};
			command.StrokeTransparency = 0.5f;
			if (fonts != nullptr && !fonts->Faces().empty()) {
				const TextShapeRequest shape{
					.Text = command.Text,
					.Role = FontFace::Regular,
					.Direction = TextDirection::Automatic,
					.PixelSize = CHAT_TEXT_SIZE,
				};
				command.Shaping =
					LayoutText(*fonts, shape, bounds.Width(), false, TextTruncate::AtEnd, command.LineHeight);
				ApplyTextStyles(
					command.Shaping, {}, command.Tint, command.Transparency, FontFace::Regular, CHAT_TEXT_SIZE
				);
			}
			return command;
		}
	}

	void AppendChatWindow(
		DrawList &list, const ChatWindow &window, core::Vector2 canvas, bool entryShown, const FontPackage *fonts
	) {
		const bool entry = entryShown && window.IsOpen();
		const std::span<const ChatLine> lines = window.Visible();
		if (lines.empty() && !entry) return;

		const float width = std::min(canvas.X - 2.0f * CHAT_MARGIN, CHAT_WIDTH);
		const size_t rows = lines.size() + (entry ? 1 : 0);
		const float height = static_cast<float>(rows) * CHAT_LINE_HEIGHT + 2.0f * CHAT_PADDING;
		const float top = canvas.Y - CHAT_BOTTOM - height;
		if (width <= 2.0f * CHAT_PADDING || top < 0.0f) return;

		const size_t first = list.Commands.size();
		const core::Rect panel{CHAT_MARGIN, top, CHAT_MARGIN + width, top + height};
		list.Commands.push_back(ChatRectangle(panel, panel, 0.0f, 0.6f));
		const float left = CHAT_MARGIN + CHAT_PADDING;
		const float right = CHAT_MARGIN + width - CHAT_PADDING;
		float y = top + CHAT_PADDING;
		for (const ChatLine &line : lines) {
			const core::Rect bounds{left, y, right, y + CHAT_LINE_HEIGHT};
			list.Commands.push_back(ChatText(line.Text, bounds, panel, line.Notice ? 0.67f : 1.0f, fonts));
			y += CHAT_LINE_HEIGHT;
		}
		if (entry) {
			const core::Rect row{CHAT_MARGIN, y, CHAT_MARGIN + width, y + CHAT_LINE_HEIGHT};
			list.Commands.push_back(ChatRectangle(row, panel, 0.16f, 0.1f));
			std::string draft = "> ";
			draft.append(window.Draft());
			draft.push_back('_');
			const core::Rect bounds{left, y, right, y + CHAT_LINE_HEIGHT};
			list.Commands.push_back(ChatText(std::move(draft), bounds, panel, 1.0f, fonts));
		}
		// A list split into collector ranges draws only its ranges, so the
		// window is a host-owned range of its own, painted last.
		if (!list.CollectorRanges.empty())
			list.CollectorRanges.push_back(CollectorRange{{}, first, list.Commands.size() - first, false});
	}
}
