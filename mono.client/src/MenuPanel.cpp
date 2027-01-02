#include "MenuPanel.hpp"

#include <engine/render/interface/DebugText.hpp>
#include <engine/render/interface/Overlay.hpp>

#include <algorithm>
#include <vector>

namespace client {
	namespace {
		// Notes broken between words into lines of so many letters.
		std::vector<std::string> BrokenLines(std::span<const std::string> notes, size_t letters) {
			std::vector<std::string> lines;
			for (std::string_view note : notes) {
				while (note.size() > letters) {
					const size_t space = note.rfind(' ', letters);
					const size_t cut = space == std::string_view::npos || space == 0 ? letters : space;
					lines.emplace_back(note.substr(0, cut));
					note.remove_prefix(cut == space ? cut + 1 : cut);
				}
				lines.emplace_back(note);
			}
			return lines;
		}
	}

	void DrawMenuPanel(
		engine::render::OverlayImage &image,
		std::string_view title,
		std::span<const std::string> rows,
		size_t selected,
		std::string_view footer,
		int width,
		std::span<const std::string> notes
	) {
		if (image.IsEmpty()) return;
		const int scale = image.GetWidth() >= 2400 ? 3 : 2;
		const int line = engine::render::DebugText::LineHeight(scale);
		const int panelWidth = std::min(image.GetWidth() - 24 * scale, width * scale);
		// The title, the footer and a margin take four lines.
		const auto room = static_cast<size_t>(std::max(image.GetHeight() / line - 6, 1));
		const size_t shown = std::min(rows.size(), room);
		const int letter = engine::render::DebugText::Measure("M", scale) + scale;
		std::vector<std::string> said =
			BrokenLines(notes, static_cast<size_t>(std::max((panelWidth - 24 * scale) / letter, 1)));
		// An empty line stands between them and the rows.
		if (!said.empty()) said.insert(said.begin(), std::string());
		said.resize(std::min(said.size(), room - shown));
		const size_t first = selected < shown / 2 ? 0 : std::min(selected - shown / 2, rows.size() - shown);
		const int panelHeight = static_cast<int>(shown + said.size() + 4) * line;
		const int left = (image.GetWidth() - panelWidth) / 2;
		const int top = (image.GetHeight() - panelHeight) / 2;

		image.Fill(0, 0, image.GetWidth(), image.GetHeight(), 0, 0, 0, 150);
		image.Blend(left, top, panelWidth, panelHeight, 18, 24, 34, 245);
		image.Blend(left, top, panelWidth, 2 * scale, 80, 170, 255, 255);

		const int textLeft = left + 12 * scale;
		int y = top + line;
		engine::render::DebugText::Draw(image, textLeft, y, title, 130, 205, 255, scale);
		y += line * 2;
		for (size_t index = first; index < first + shown; index++) {
			const bool active = index == selected;
			if (active)
				image.Blend(left + 6 * scale, y - scale, panelWidth - 12 * scale, line, 50, 90, 130, 220);
			engine::render::DebugText::Draw(
				image,
				textLeft,
				y,
				(active ? "> " : "  ") + rows[index],
				active ? 255 : 205,
				active ? 255 : 215,
				active ? 255 : 225,
				scale
			);
			y += line;
		}
		for (const std::string &note : said) {
			engine::render::DebugText::Draw(image, textLeft, y, note, 165, 175, 190, scale);
			y += line;
		}
		engine::render::DebugText::Draw(
			image, textLeft, top + panelHeight - line, footer, 130, 145, 165, scale
		);
	}
}
