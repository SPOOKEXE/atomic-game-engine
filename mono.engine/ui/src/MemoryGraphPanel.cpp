#include <engine/ui/Fields.hpp>
#include <engine/ui/MemoryGraphPanel.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Theme.hpp>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdio>
#include <imgui.h>
#include <iterator>
#include <utility>

namespace engine::ui {
	namespace {
		using core::MemoryNode;
		using core::MemoryRow;

		// Bars narrower than this are left out, with all under them.
		constexpr float MINIMUM_WIDTH = 0.0005f;

		bool HoldsText(std::string_view text, std::string_view part) {
			const auto same = [](char left, char right) {
				return std::tolower(static_cast<unsigned char>(left)) ==
					   std::tolower(static_cast<unsigned char>(right));
			};
			return std::search(text.begin(), text.end(), part.begin(), part.end(), same) != text.end();
		}

		double ShareOf(uint64_t part, uint64_t whole) {
			return whole == 0 ? 0.0 : static_cast<double>(part) / static_cast<double>(whole);
		}
	}

	void MemoryGraphModel::Take(core::MemoryReading reading) {
		Shown = std::move(reading);
		Focus = 0;
		// Down from the whole by name, as far as it still goes. A bar's place in the tree is
		// another in every reading.
		for (const std::string &name : FocusPath) {
			uint32_t next = 0;
			for (uint32_t node = Focus + 1; node < Shown.Nodes.size() && next == 0; node++)
				if (Shown.Nodes[node].Parent == Focus && Shown.Nodes[node].Name == name) next = node;
			if (next == 0) break;
			Focus = next;
		}
		if (!Shown.Nodes.empty()) {
			Peak = std::max(Peak, Shown.TotalBytes());
			if (History.size() == HISTORY) History.erase(History.begin());
			History.push_back(
				static_cast<float>(static_cast<double>(Shown.TotalBytes()) / (1024.0 * 1024.0))
			);
		}
		Arrange();
	}

	void MemoryGraphModel::SetPrecise(bool precise) {
		if (Precise == precise) return;
		Precise = precise;
		// What is inside a system is no longer on show.
		while (Focus < Shown.Nodes.size() && !IsShown(Focus))
			Focus = Shown.Nodes[Focus].Parent;
		ZoomTo(Focus);
	}

	void MemoryGraphModel::SetFilter(std::string filter) {
		Filter = std::move(filter);
		Arrange();
	}

	void MemoryGraphModel::SetOrder(MemoryOrder order, bool descending) {
		if (Order == order && Descending == descending) return;
		Order = order;
		Descending = descending;
		Arrange();
	}

	void MemoryGraphModel::ZoomTo(uint32_t node) {
		Focus = node < Shown.Nodes.size() ? node : 0;
		FocusPath.clear();
		for (uint32_t at = Focus; at != 0; at = Shown.Nodes[at].Parent)
			FocusPath.insert(FocusPath.begin(), Shown.Nodes[at].Name);
		Arrange();
	}

	void MemoryGraphModel::ZoomOut() {
		if (Focus != 0) ZoomTo(Shown.Nodes[Focus].Parent);
	}

	std::string MemoryGraphModel::PathOf(uint32_t node) const {
		std::string path = Shown.Nodes[node].Name;
		if (node == 0) return path;
		for (uint32_t at = Shown.Nodes[node].Parent; at != 0; at = Shown.Nodes[at].Parent)
			path.insert(0, Shown.Nodes[at].Name + " / ");
		return path;
	}

	bool MemoryGraphModel::IsShown(uint32_t node) const {
		return Precise || Shown.Nodes[node].Depth <= 1;
	}

	void MemoryGraphModel::Arrange() {
		Layout.clear();
		Table.clear();
		const std::vector<MemoryNode> &nodes = Shown.Nodes;
		if (nodes.empty() || nodes[Focus].Bytes == 0) return;

		// Children follow their parent, so a node's left edge is known when it comes up.
		constexpr float OUT = -1.0f;
		std::vector<float> next(nodes.size(), OUT);
		std::vector<uint8_t> under(nodes.size(), 0);
		for (uint32_t at = nodes[Focus].Parent; at != MemoryRow::NO_PARENT; at = nodes[at].Parent)
			Layout.insert(
				Layout.begin(), {.Node = at, .Depth = nodes[at].Depth, .Left = 0.0f, .Width = 1.0f}
			);
		const auto whole = static_cast<double>(nodes[Focus].Bytes);
		for (uint32_t index = Focus; index < nodes.size(); index++) {
			const MemoryNode &node = nodes[index];
			const bool inside = index == Focus || (node.Parent != MemoryRow::NO_PARENT && under[node.Parent]);
			if (!inside || !IsShown(index)) continue;
			under[index] = 1;
			if (Filter.empty() || HoldsText(node.Name, Filter)) Table.push_back(index);

			float left = 0.0f;
			const auto width = static_cast<float>(static_cast<double>(node.Bytes) / whole);
			if (index != Focus) {
				left = next[node.Parent];
				if (left == OUT) continue;
				next[node.Parent] += width;
			}
			if (width < MINIMUM_WIDTH) continue;
			next[index] = left;
			Layout.push_back({.Node = index, .Depth = node.Depth, .Left = left, .Width = width});
		}

		if (Order == MemoryOrder::Place) return;
		std::stable_sort(Table.begin(), Table.end(), [&](uint32_t left, uint32_t right) {
			const MemoryNode &a = nodes[Descending ? right : left];
			const MemoryNode &b = nodes[Descending ? left : right];
			switch (Order) {
			case MemoryOrder::Name:
				return a.Name < b.Name;
			case MemoryOrder::SelfBytes:
				return a.SelfBytes < b.SelfBytes;
			case MemoryOrder::Count:
				return a.Count < b.Count;
			default:
				return a.Bytes < b.Bytes;
			}
		});
	}

	bool MemoryGraphPanel::Due(double now) {
		const bool shown = std::exchange(Drawn, false);
		if (!shown || Paused || now < Next) return false;
		Next = now + INTERVAL_SECONDS;
		return true;
	}

	void MemoryGraphPanel::Draw() {
		Drawn = true;
		const core::MemoryReading &reading = Model.Reading();

		bool precise = Model.IsPrecise();
		if (ImGui::Checkbox("precise breakdown", &precise)) {
			Model.SetPrecise(precise);
			Next = 0.0;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("On, what is inside every system. Off, one bar for each system.");
		ImGui::SameLine();
		if (ImGui::Checkbox("pause", &Paused)) Next = 0.0;
		ImGui::SameLine();
		ImGui::SetNextItemWidth(Scaled(150.0f));
		if (TextField("##memory filter", FilterText, "filter names")) Model.SetFilter(FilterText);

		if (reading.Nodes.empty()) {
			ImGui::TextDisabled("waiting for the first reading");
			return;
		}
		ImGui::Text(
			"%s   counted %s   peak shown %s",
			core::FormatMemory(reading.TotalBytes()).c_str(),
			core::FormatMemory(reading.CountedBytes()).c_str(),
			core::FormatMemory(Model.PeakBytes()).c_str()
		);
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Text.Meaning);
		if (Paused) {
			ImGui::SameLine();
			ImGui::PushStyleColor(ImGuiCol_Text, WarningColour());
			// A coarse reading has nothing inside its systems to show.
			ImGui::TextUnformatted(
				precise && !reading.Precise ? "- paused on a coarse reading, go on to break it down"
											: "- paused"
			);
			ImGui::PopStyleColor();
		}

		const std::vector<float> &totals = Model.Totals();
		// From just under the lowest, so that growth of a percent can be seen.
		const auto [lowest, highest] = std::minmax_element(totals.begin(), totals.end());
		const float margin = std::max((*highest - *lowest) * 0.1f, *highest * 0.005f);
		char range[64];
		std::snprintf(range, sizeof(range), "%.1f to %.1f MiB", *lowest, *highest);
		ImGui::PlotLines(
			"##memory over time",
			totals.data(),
			static_cast<int>(totals.size()),
			0,
			range,
			*lowest - margin,
			*highest + margin,
			ImVec2(-1.0f, Scaled(36.0f))
		);
		DrawBars();
		DrawTable();
	}

	void MemoryGraphPanel::DrawBars() {
		const core::MemoryReading &reading = Model.Reading();
		uint32_t rows = 1;
		for (const FlameBar &bar : Model.Bars())
			rows = std::max(rows, bar.Depth + 1);
		// A deep tree scrolls and leaves the table its half.
		const float rowHeight = std::max(Scaled(16.0f), 1.0f);
		const float room = std::max(ImGui::GetContentRegionAvail().y * 0.5f, rowHeight * 3.0f);
		const float height = std::min(static_cast<float>(rows) * rowHeight, room);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		const bool open = ImGui::BeginChild("##memory bars", ImVec2(0.0f, height));
		ImGui::PopStyleVar();
		if (open) {
			const auto palette = SystemPalette(AccentColour());
			std::string label;
			const FlameBar *under = DrawFlameBars(
				Model.Bars(),
				[&](uint32_t node) -> std::string_view {
					label = reading.Nodes[node].Name + "  " + core::FormatMemory(reading.Nodes[node].Bytes);
					return label;
				},
				[&](uint32_t node) -> unsigned int {
					const MemoryNode &bar = reading.Nodes[node];
					return node == 0 || !bar.Counted ? MutedColour()
													 : palette[static_cast<size_t>(bar.System)];
				}
			);
			if (under != nullptr) {
				DrawHint(under->Node);
				if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) Model.ZoomTo(under->Node);
			}
			if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) Model.ZoomOut();
		}
		ImGui::EndChild();
	}

	void MemoryGraphPanel::DrawHint(uint32_t index) const {
		const core::MemoryReading &reading = Model.Reading();
		const MemoryNode &node = reading.Nodes[index];
		if (!ImGui::BeginTooltip()) return;
		ImGui::TextUnformatted(Model.PathOf(index).c_str());
		ImGui::Text(
			"%s, %.1f%% of the whole",
			core::FormatMemory(node.Bytes).c_str(),
			100.0 * ShareOf(node.Bytes, reading.TotalBytes())
		);
		if (!node.Counted) {
			ImGui::TextUnformatted(Text.Uncounted);
		} else if (index != 0) {
			if (node.SelfBytes != node.Bytes)
				ImGui::Text("%s of it not in anything below", core::FormatMemory(node.SelfBytes).c_str());
			ImGui::Text("%llu pieces", static_cast<unsigned long long>(node.Count));
			ImGui::TextDisabled("click to zoom in, right click to go back up");
		}
		ImGui::EndTooltip();
	}

	void MemoryGraphPanel::DrawTable() {
		constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
										  ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Sortable |
										  ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
		// In a low dock the panel scrolls rather than leaving no room for a line.
		const float height =
			std::max(ImGui::GetContentRegionAvail().y, ImGui::GetTextLineHeightWithSpacing() * 7.0f);
		if (!ImGui::BeginTable("memory table", 6, flags, ImVec2(0.0f, height))) return;
		ImGui::TableSetupScrollFreeze(1, 1);
		const auto column = [](
								const char *name, float weight, MemoryOrder order, ImGuiTableColumnFlags sort
							) { ImGui::TableSetupColumn(name, sort, weight, static_cast<ImGuiID>(order)); };
		column(
			"system",
			1.0f,
			MemoryOrder::Place,
			ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_NoSortDescending
		);
		column("name", 3.0f, MemoryOrder::Name, ImGuiTableColumnFlags_None);
		column("bytes", 1.0f, MemoryOrder::Bytes, ImGuiTableColumnFlags_PreferSortDescending);
		column("share", 0.7f, MemoryOrder::Bytes, ImGuiTableColumnFlags_NoSort);
		column("own", 1.0f, MemoryOrder::SelfBytes, ImGuiTableColumnFlags_PreferSortDescending);
		column("pieces", 0.8f, MemoryOrder::Count, ImGuiTableColumnFlags_PreferSortDescending);
		ImGui::TableHeadersRow();
		if (ImGuiTableSortSpecs *sort = ImGui::TableGetSortSpecs(); sort != nullptr && sort->SpecsCount > 0)
			Model.SetOrder(
				static_cast<MemoryOrder>(sort->Specs[0].ColumnUserID),
				sort->Specs[0].SortDirection == ImGuiSortDirection_Descending
			);

		const core::MemoryReading &reading = Model.Reading();
		const auto palette = SystemPalette(AccentColour());
		uint32_t chosen = MemoryRow::NO_PARENT;
		ImGuiListClipper clipper;
		clipper.Begin(static_cast<int>(Model.Lines().size()));
		while (clipper.Step()) {
			for (int line = clipper.DisplayStart; line < clipper.DisplayEnd; line++) {
				const uint32_t index = Model.Lines()[static_cast<size_t>(line)];
				const MemoryNode &node = reading.Nodes[index];
				ImGui::TableNextRow();
				ImGui::PushID(static_cast<int>(index));
				ImGui::TableNextColumn();
				const bool named = index != 0 && node.Counted;
				ImGui::PushStyleColor(
					ImGuiCol_Text, named ? palette[static_cast<size_t>(node.System)] : MutedColour()
				);
				const std::string system(named ? core::GetCategoryName(node.System) : std::string_view("-"));
				ImGui::TextUnformatted(system.c_str());
				ImGui::PopStyleColor();
				ImGui::TableNextColumn();
				const float indent = Model.IsTree() ? static_cast<float>(node.Depth) * Scaled(10.0f) : 0.0f;
				if (indent > 0.0f) ImGui::Indent(indent);
				if (ImGui::Selectable(
						node.Name.c_str(), index == Model.Zoomed(), ImGuiSelectableFlags_SpanAllColumns
					))
					chosen = index;
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) DrawHint(index);
				if (indent > 0.0f) ImGui::Unindent(indent);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(core::FormatMemory(node.Bytes).c_str());
				ImGui::TableNextColumn();
				ImGui::Text("%.1f%%", 100.0 * ShareOf(node.Bytes, reading.TotalBytes()));
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(core::FormatMemory(node.SelfBytes).c_str());
				ImGui::TableNextColumn();
				if (node.Counted) ImGui::Text("%llu", static_cast<unsigned long long>(node.Count));
				ImGui::PopID();
			}
		}
		ImGui::EndTable();
		// After the lines are drawn, as it makes them others.
		if (chosen != MemoryRow::NO_PARENT) Model.ZoomTo(chosen == Model.Zoomed() ? 0 : chosen);
	}
}
