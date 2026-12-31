#include <engine/ui/FlameBars.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Theme.hpp>

#include <algorithm>
#include <array>
#include <imgui.h>
#include <iterator>

namespace engine::ui {
	namespace {
		unsigned int SystemColour(core::ProfileCategory category, unsigned int packedAccent) {
			const ImVec4 accent = ImGui::ColorConvertU32ToFloat4(packedAccent);

			float hue = 0.0f;
			float saturation = 0.0f;
			float value = 0.0f;
			ImGui::ColorConvertRGBtoHSV(accent.x, accent.y, accent.z, hue, saturation, value);

			// Keep idle subdued so a long display wait does not dominate the graph.
			if (category == core::ProfileCategory::Idle) {
				return IM_COL32(70, 74, 86, 190);
			}

			// Spread neighbouring categories around the accent hue. The enum-sized
			// check requires an explicit colour choice when a category is added.
			constexpr float TURN[] = {
				0.00f, // engine
				0.52f, // render

				// Device work must be easy to distinguish from CPU recording.
				0.22f, // GPU

				0.14f, // ECS
				0.86f, // physics
				0.72f, // simulation
				0.30f, // script
				0.42f, // network
				0.62f, // assets
				0.95f, // gui
				0.06f, // particles
				0.79f, // animation
				0.18f, // bones
				0.47f, // cloth
				0.35f, // audio
				0.57f, // weather
				0.10f, // terrain
				0.91f, // images
				0.67f, // portals
				0.00f, // idle - returned above, and here so the array lines up
			};
			static_assert(
				std::size(TURN) == static_cast<size_t>(core::ProfileCategory::Count),
				"A ProfileCategory was added without a hue turn in TURN."
			);

			const auto index = static_cast<size_t>(category);
			hue += TURN[index < std::size(TURN) ? index : 0];
			hue -= static_cast<float>(static_cast<int>(hue));

			float red = 0.0f;
			float green = 0.0f;
			float blue = 0.0f;
			ImGui::ColorConvertHSVtoRGB(
				hue, std::max(saturation, 0.45f), std::max(value, 0.70f), red, green, blue
			);

			return IM_COL32(
				static_cast<int>(red * 255.0f),
				static_cast<int>(green * 255.0f),
				static_cast<int>(blue * 255.0f),
				235
			);
		}
	}

	const FlameBar *DrawFlameBars(
		std::span<const FlameBar> bars,
		const std::function<std::string_view(uint32_t node)> &label,
		const std::function<unsigned int(uint32_t node)> &colour
	) {
		const float rowHeight = std::max(Scaled(16.0f), 1.0f);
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
				draw->AddRect(upper, lower, BrightColour());
			}
			if (lower.x - upper.x > Scaled(42.0f)) {
				const std::string_view text = label(bar.Node);
				draw->PushClipRect(upper, lower, true);
				draw->AddText(
					ImVec2(upper.x + Scaled(3.0f), upper.y + Scaled(1.0f)),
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

	std::span<const unsigned int> SystemPalette(unsigned int accent) {
		struct Palette {
			std::array<unsigned int, static_cast<size_t>(core::ProfileCategory::Count)> Colours{};
			unsigned int Accent = 0;
			bool Ready = false;
		};
		static thread_local Palette palette;
		if (!palette.Ready || palette.Accent != accent) {
			for (size_t index = 0; index < palette.Colours.size(); index++)
				palette.Colours[index] = SystemColour(static_cast<core::ProfileCategory>(index), accent);
			palette.Accent = accent;
			palette.Ready = true;
		}
		return palette.Colours;
	}
}
