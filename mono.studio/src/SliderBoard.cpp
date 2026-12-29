#include "SliderBoard.hpp"

#include <engine/ui/Metrics.hpp>
#include <engine/ui/Theme.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <imgui.h>
#include <imgui_internal.h>
#include <string>
#include <vector>

namespace studio {
	namespace {
		using engine::scene::StyleField;

		constexpr float NARROWEST_COLUMN = 190.0f;

		float BarHeight() {
			return ImGui::GetFontSize() + engine::ui::Scaled(5.0f);
		}

		void BarText(ImVec2 from, std::string_view text, ImU32 colour) {
			ImGui::GetWindowDrawList()->AddText(from, colour, text.data(), text.data() + text.size());
		}

		void BarHelp(std::string_view help) {
			if (!help.empty()) ImGui::SetItemTooltip("%.*s", int(help.size()), help.data());
		}

		// The name of a row whose value stands in its right half, and the cursor put there.
		void BarName(std::string_view label) {
			const ImVec2 from = ImGui::GetCursorScreenPos();
			const float wide = ImGui::CalcItemWidth(), pad = engine::ui::Scaled(5.0f);
			BarText(
				{from.x + pad, from.y + (BarHeight() - ImGui::GetFontSize()) * 0.5f},
				label,
				engine::ui::MutedColour()
			);
			ImGui::SetCursorScreenPos({from.x + std::floor(wide * 0.45f), from.y});
		}
	}

	bool BarSlider(
		const char *id,
		std::string_view label,
		float &value,
		float least,
		float most,
		float usual,
		const char *format,
		std::string_view help
	) {
		// Numbers with a wide range are set by their share and not by their distance.
		const bool wide = least > 0.0f && most / least > 30.0f;
		const float pad = engine::ui::Scaled(5.0f);
		const ImGuiID item = ImGui::GetID(id);
		const bool typed = ImGui::TempInputIsActive(item);
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {pad, (BarHeight() - ImGui::GetFontSize()) * 0.5f});
		ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, 1.0f);
		ImGui::PushStyleColor(ImGuiCol_SliderGrab, 0);
		ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, 0);
		if (!typed) ImGui::PushStyleColor(ImGuiCol_Text, 0);
		bool moved = ImGui::SliderFloat(
			id,
			&value,
			least,
			most,
			format,
			ImGuiSliderFlags_AlwaysClamp | (wide ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None)
		);
		if (!typed) ImGui::PopStyleColor();
		ImGui::PopStyleColor(2);
		ImGui::PopStyleVar(2);
		BarHelp(help);
		if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && value != usual) {
			value = usual;
			moved = true;
		}
		if (typed) return moved;

		const auto share = [&](float number) {
			const float at = wide ? std::log(number / least) / std::log(most / least)
								  : (number - least) / std::max(most - least, 1e-6f);
			return std::clamp(at, 0.0f, 1.0f);
		};
		const ImVec2 low = ImGui::GetItemRectMin(), high = ImGui::GetItemRectMax();
		const auto place = [&](float at) { return std::floor(low.x + (high.x - low.x) * at); };
		ImDrawList &draw = *ImGui::GetWindowDrawList();
		// Filled from nothing, which lies in the middle of a range with two sides.
		const float zero = place(least < 0.0f && most > 0.0f ? share(0.0f) : 0.0f),
					here = place(share(value));
		draw.AddRectFilled(
			{std::min(zero, here), low.y},
			{std::max(zero, here), high.y},
			(engine::ui::AccentColour() & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 90)
		);
		const float mark = std::clamp(here, low.x, high.x - 2.0f);
		draw.AddRectFilled({mark, low.y}, {mark + 2.0f, high.y}, engine::ui::AccentColour());
		char number[32];
		std::snprintf(number, sizeof(number), format, double(value));
		const float line = low.y + (high.y - low.y - ImGui::GetFontSize()) * 0.5f;
		const ImU32 ink = value != usual ? engine::ui::BrightColour() : engine::ui::MutedColour();
		draw.PushClipRect(low, high, true);
		BarText({low.x + pad, line}, label, ink);
		BarText({high.x - pad - ImGui::CalcTextSize(number).x, line}, number, ink);
		draw.PopClipRect();
		return moved;
	}

	bool BarChoice(
		const char *id, std::string_view label, float &value, std::string_view options, std::string_view help
	) {
		StyleField words;
		words.Options = options;
		ImGui::BeginGroup();
		const float wide = ImGui::CalcItemWidth();
		BarName(label);
		ImGui::SetNextItemWidth(wide - std::floor(wide * 0.45f));
		ImGui::PushStyleVar(
			ImGuiStyleVar_FramePadding,
			{engine::ui::Scaled(5.0f), (BarHeight() - ImGui::GetFontSize()) * 0.5f}
		);
		const std::string shown(engine::scene::StyleOption(words, uint32_t(std::max(value, 0.0f))));
		bool changed = false;
		if (ImGui::BeginCombo(id, shown.c_str())) {
			for (uint32_t at = 0; !engine::scene::StyleOption(words, at).empty(); ++at) {
				const std::string word(engine::scene::StyleOption(words, at));
				if (!ImGui::Selectable(word.c_str(), float(at) == value)) continue;
				changed = value != float(at);
				value = float(at);
			}
			ImGui::EndCombo();
		}
		ImGui::PopStyleVar();
		BarHelp(help);
		ImGui::EndGroup();
		return changed;
	}

	bool BarColour(const char *id, std::string_view label, float *value, float most, std::string_view help) {
		ImGui::BeginGroup();
		const float wide = ImGui::CalcItemWidth();
		BarName(label);
		ImGui::PushID(id);
		const ImGuiColorEditFlags flags = ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR;
		if (ImGui::ColorButton(
				"##swatch",
				{value[0], value[1], value[2], 1.0f},
				flags | ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoBorder,
				{wide - std::floor(wide * 0.45f), BarHeight()}
			))
			ImGui::OpenPopup("##picker");
		BarHelp(help);
		bool changed = false;
		if (ImGui::BeginPopup("##picker")) {
			changed = ImGui::ColorPicker3("##colour", value, flags);
			for (int channel = 0; channel < 3; ++channel)
				value[channel] = std::clamp(value[channel], 0.0f, most);
			ImGui::EndPopup();
		}
		ImGui::PopID();
		ImGui::EndGroup();
		return changed;
	}

	bool BarChip(const char *label, bool on, std::string_view help) {
		if (on)
			ImGui::PushStyleColor(
				ImGuiCol_Button, (engine::ui::AccentColour() & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 120)
			);
		ImGui::PushStyleVar(
			ImGuiStyleVar_FramePadding,
			{engine::ui::Scaled(6.0f), (BarHeight() - ImGui::GetFontSize()) * 0.5f}
		);
		const bool pressed = ImGui::Button(label);
		ImGui::PopStyleVar();
		if (on) ImGui::PopStyleColor();
		BarHelp(help);
		return pressed;
	}

	bool DrawSliderBoard(const SliderBoard &board) {
		const float gap = engine::ui::Scaled(8.0f), room = ImGui::GetContentRegionAvail().x;
		const int columns =
			std::clamp(int((room + gap) / (engine::ui::Scaled(NARROWEST_COLUMN) + gap)), 1, 4);
		const float wide = std::floor((room - gap * float(columns - 1)) / float(columns));
		const ImVec2 start = ImGui::GetCursorScreenPos();
		std::array<float, 4> foot;
		foot.fill(start.y);
		bool changed = false;
		ImGui::PushStyleVar(
			ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, engine::ui::Scaled(2.0f)}
		);
		for (size_t at = 0; at < board.Fields.size();) {
			std::vector<const StyleField *> group;
			const std::string_view name = board.Fields[at].Group;
			for (; at < board.Fields.size() && board.Fields[at].Group == name; ++at)
				if (!board.Shows || board.Shows(board.Fields[at])) group.push_back(&board.Fields[at]);
			if (group.empty()) continue;
			// Each group goes under the shortest column.
			const auto column = std::min_element(foot.begin(), foot.begin() + columns) - foot.begin();
			ImGui::SetCursorScreenPos({start.x + float(column) * (wide + gap), foot[size_t(column)]});
			ImGui::PushID(name.data(), name.data() + name.size());
			ImGui::BeginGroup();
			ImGui::PushItemWidth(wide);

			const auto same = [&](const StyleField *field) {
				return std::equal(
					board.Values + field->Index,
					board.Values + field->Index + field->Count,
					board.Usual + field->Index
				);
			};
			const ImVec2 head = ImGui::GetCursorScreenPos();
			ImGui::TextUnformatted(name.data(), name.data() + name.size());
			ImGui::SetCursorScreenPos({head.x + wide - ImGui::CalcTextSize("Reset").x, head.y});
			ImGui::BeginDisabled(std::ranges::all_of(group, same));
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
			if (ImGui::InvisibleButton("##reset", ImGui::CalcTextSize("Reset"))) {
				for (const StyleField *const field : group)
					std::copy_n(board.Usual + field->Index, field->Count, board.Values + field->Index);
				changed = true;
			}
			BarText(
				ImGui::GetItemRectMin(),
				"Reset",
				ImGui::IsItemHovered() ? engine::ui::BrightColour() : ImGui::GetColorU32(ImGuiCol_Text)
			);
			ImGui::PopStyleColor();
			ImGui::EndDisabled();

			for (const StyleField *const field : group) {
				float *const value = board.Values + field->Index;
				const std::string id = "##" + std::string(field->Key);
				if (field->Count == 3)
					changed = BarColour(id.c_str(), field->Label, value, field->Most, field->Help) || changed;
				else if (!field->Options.empty())
					changed =
						BarChoice(id.c_str(), field->Label, *value, field->Options, field->Help) || changed;
				else
					changed = BarSlider(
								  id.c_str(),
								  field->Label,
								  *value,
								  field->Least,
								  field->Most,
								  board.Usual[field->Index],
								  field->Whole ? "%.0f" : "%.2f",
								  field->Help
							  ) ||
							  changed;
				if (field->Whole) *value = std::round(*value);
			}
			if (board.More) board.More(name);
			ImGui::PopItemWidth();
			ImGui::EndGroup();
			ImGui::PopID();
			foot[size_t(column)] = ImGui::GetItemRectMax().y + engine::ui::Scaled(8.0f);
		}
		ImGui::PopStyleVar();
		ImGui::SetCursorScreenPos({start.x, *std::ranges::max_element(foot)});
		ImGui::Dummy({0.0f, 0.0f});
		return changed;
	}
}
