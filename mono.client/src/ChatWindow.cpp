#include <engine/render/interface/DebugText.hpp>

#include <algorithm>
#include <client/ChatWindow.hpp>
#include <string>

namespace client {

	std::optional<engine::gui::ChatLine> ChatLineOf(const engine::script::TextChatMessage &message) {
		using engine::script::TextChatStatus;
		if (message.Status == TextChatStatus::Sending) return std::nullopt;
		if (message.Status == TextChatStatus::Success) {
			return engine::gui::ChatLine{
				engine::gui::ChatWindow::FormatMessage(message.SenderName, message.Text), false
			};
		}
		std::string notice = "Not sent (";
		notice.append(engine::script::TextChatStatusName(message.Status));
		notice.append("): ");
		notice.append(message.Text);
		return engine::gui::ChatLine{std::move(notice), true};
	}

	void DrawChatWindow(
		engine::render::OverlayImage &image, const engine::gui::ChatWindow &window, bool entryShown
	) {
		const bool entry = entryShown && window.IsOpen();
		const auto lines = window.Visible();
		if (image.IsEmpty() || (lines.empty() && !entry)) return;

		const int scale = image.GetWidth() >= 2400 ? 3 : 2;
		const int line = engine::render::DebugText::LineHeight(scale);
		const int width = std::min(image.GetWidth() - 24 * scale, 320 * scale);
		const int rows = static_cast<int>(lines.size()) + (entry ? 1 : 0);
		const int height = (rows + 1) * line;
		const int left = 8 * scale;
		const int top = image.GetHeight() - height - 48 * scale;
		if (top < 0) return;

		image.Blend(left, top, width, height, 0, 0, 0, 160);
		const int textLeft = left + 4 * scale;
		int y = top + line / 2;
		for (const engine::gui::ChatLine &entryLine : lines) {
			const uint8_t shade = entryLine.Notice ? 170 : 255;
			engine::render::DebugText::Draw(image, textLeft, y, entryLine.Text, 255, shade, shade, scale);
			y += line;
		}
		if (entry) {
			image.Blend(left, y - scale, width, line, 40, 40, 40, 230);
			engine::render::DebugText::Draw(
				image, textLeft, y, "> " + std::string(window.Draft()) + "_", 255, 255, 255, scale
			);
		}
	}
}
