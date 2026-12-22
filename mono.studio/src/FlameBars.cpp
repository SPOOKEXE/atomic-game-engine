#include "FlameBars.hpp"

#include <engine/ui/Metrics.hpp>
#include <engine/ui/Theme.hpp>

#include <algorithm>
#include <imgui.h>

namespace studio {

	const FlameBar *DrawFlameBars(
		std::span<const FlameBar> bars,
		const std::function<std::string_view(uint32_t node)> &label,
		const std::function<unsigned int(uint32_t node)> &colour
	) {
		const float rowHeight = std::max(engine::ui::Scaled(16.0f), 1.0f);
		const float graphWidth = std::max(ImGui::GetContentRegionAvail().x, 1.0f);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImDrawList *draw = ImGui::GetWindowDrawList();
		const FlameBar *hovered = nullptr;
		uint32_t rows = 1;
		const bool hoverable = ImGui::IsWindowHovered();

		for (const FlameBar &bar : bars) {
			rows = std::max(rows, bar.Depth + 1);
			const ImVec2 upper(
				origin.x + bar.Left * graphWidth, origin.y + static_cast<float>(bar.Depth) * rowHeight
			);
			// One pixel under each row tells a caller from what it called.
			const ImVec2 lower(upper.x + bar.Width * graphWidth, upper.y + rowHeight - 1.0f);
			if (!ImGui::IsRectVisible(upper, lower)) continue;
			draw->AddRectFilled(upper, lower, colour(bar.Node));
			// One dark pixel tells two neighbours apart.
			draw->AddLine(ImVec2(upper.x, upper.y), ImVec2(upper.x, lower.y), IM_COL32(0, 0, 0, 160));
			if (hoverable && ImGui::IsMouseHoveringRect(upper, lower)) {
				hovered = &bar;
				draw->AddRect(upper, lower, engine::ui::BrightColour());
			}
			if (lower.x - upper.x > engine::ui::Scaled(42.0f)) {
				const std::string_view text = label(bar.Node);
				draw->PushClipRect(upper, lower, true);
				draw->AddText(
					ImVec2(upper.x + engine::ui::Scaled(3.0f), upper.y + engine::ui::Scaled(1.0f)),
					IM_COL32(0, 0, 0, 255),
					text.data(),
					text.data() + text.size()
				);
				draw->PopClipRect();
			}
		}
		ImGui::Dummy(ImVec2(graphWidth, static_cast<float>(rows) * rowHeight));
		return hovered;
	}
}
