#include "UpdatesPanel.hpp"

#include "EditorState.hpp"

#include <engine/assets/LocalStore.hpp>
#include <engine/core/FrameWindow.hpp>
#include <engine/core/Log.hpp>
#include <engine/ui/Fields.hpp>
#include <engine/ui/FlameBars.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Theme.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <imgui.h>
#include <imgui_internal.h>
#include <string>
#include <studio/Editor.hpp>

namespace studio {
	namespace {
		using engine::core::DeltaCount;
		using engine::core::DeltaNode;
		using engine::core::DeltaProfile;
		using engine::core::DeltaVerdict;
		using engine::core::FrameStatistic;

		constexpr double UPDATES_NOTE_SECONDS = 6.0;

		// One tint for each top-level name, all light enough for the black text on a bar
		// and none like the warning colour, which marks the suspects.
		constexpr std::array<ImU32, 8> GROUP_TINTS{
			IM_COL32(116, 156, 200, 255),
			IM_COL32(120, 176, 148, 255),
			IM_COL32(164, 146, 200, 255),
			IM_COL32(110, 174, 184, 255),
			IM_COL32(190, 144, 172, 255),
			IM_COL32(156, 172, 118, 255),
			IM_COL32(146, 158, 178, 255),
			IM_COL32(176, 160, 146, 255),
		};

		// By the name and not by its place in the tree, so it keeps its tint when others
		// come and go. These bits of the hash keep `render`, `ecs`, `system`, `scene`,
		// `script`, `physics` and `studio` apart.
		ImU32 GroupTint(std::string_view group) {
			uint32_t hash = 2166136261u;
			for (const char character : group)
				hash = (hash ^ static_cast<unsigned char>(character)) * 16777619u;
			return GROUP_TINTS[(hash >> 3) % GROUP_TINTS.size()];
		}

		unsigned long long Printed(uint64_t value) {
			return static_cast<unsigned long long>(value);
		}

		void SayInUpdates(UpdatesPanel &panel, std::string note) {
			panel.Note = std::move(note);
			panel.NoteUntil = ImGui::GetTime() + UPDATES_NOTE_SECONDS;
		}

		void SaveUpdatesReport(UpdatesPanel &panel) {
			const std::filesystem::path path = engine::core::NextFrameReportPath(
				engine::assets::ProfileDirectory(), "studio-updates", std::chrono::system_clock::now()
			);
			std::string failure;
			if (engine::core::WriteDeltaReport(path, panel.Model.Sample(), "studio", "frame", failure)) {
				ENGINE_INFO("update report written to {}", path.string());
				SayInUpdates(panel, "saved " + path.string());
			} else {
				ENGINE_ERROR("update report not written: {}", failure);
				SayInUpdates(panel, failure);
			}
		}

		// Q and E step the statistic and F1 saves, as in the frame graphs.
		void UpdatesKeys(UpdatesPanel &panel) {
			// Elsewhere Q and E fly the camera or are typed.
			if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) || ImGui::GetIO().WantTextInput)
				return;
			const int step = (ImGui::IsKeyPressed(ImGuiKey_E, false) ? 1 : 0) -
							 (ImGui::IsKeyPressed(ImGuiKey_Q, false) ? 1 : 0);
			if (step != 0)
				panel.Model.SetStatistic(
					engine::core::StepFrameStatistic(panel.Model.Choices.Statistic, step)
				);
			if (ImGui::IsKeyPressed(ImGuiKey_F1, false)) SaveUpdatesReport(panel);
		}

		void DrawUpdatesControls(UpdatesPanel &panel) {
			UpdatesModel &model = panel.Model;
			bool paused = model.IsPaused();
			if (ImGui::Checkbox("pause", &paused)) {
				if (paused)
					model.Pause();
				else
					model.GoLive();
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Hold what is shown and the frames kept. Counting carries on.");
			ImGui::SameLine();
			if (ImGui::Button("reset")) model.Reset();
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Forget every count. Verdicts need 30 frames after it.");

			ImGui::SameLine();
			ImGui::SetNextItemWidth(engine::ui::Scaled(64.0f));
			const std::string statistic(engine::core::GetFrameStatisticName(model.Choices.Statistic));
			if (ImGui::BeginCombo("##updates statistic", statistic.c_str())) {
				for (size_t index = 0; index < static_cast<size_t>(FrameStatistic::Count); index++) {
					const auto offered = static_cast<FrameStatistic>(index);
					const std::string name(engine::core::GetFrameStatisticName(offered));
					if (ImGui::Selectable(name.c_str(), offered == model.Choices.Statistic))
						model.SetStatistic(offered);
				}
				ImGui::EndCombo();
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip(
					"raw is one frame. q50, q90 and max pick each figure on its own from the\n"
					"last ten frames. Q and E step through them."
				);

			ImGui::SameLine();
			ImGui::SetNextItemWidth(engine::ui::Scaled(108.0f));
			if (ImGui::BeginCombo("##updates measure", GetUpdatesMeasureName(model.Choices.Measure))) {
				for (size_t index = 0; index < static_cast<size_t>(UpdatesMeasure::Count); index++) {
					const auto offered = static_cast<UpdatesMeasure>(index);
					if (ImGui::Selectable(GetUpdatesMeasureName(offered), offered == model.Choices.Measure))
						model.Choices.Measure = offered;
				}
				ImGui::EndCombo();
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("What the bars stand for. Wasted rows were looked at and were not new.");

			ImGui::SameLine();
			ImGui::SetNextItemWidth(engine::ui::Scaled(150.0f));
			engine::ui::TextField("##updates filter", model.Choices.Filter, "filter places");
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Part of a path. The figures above a place are then of what is kept.");
			ImGui::SameLine();
			ImGui::Checkbox("suspects only", &model.Choices.SuspectsOnly);

			ImGui::SameLine();
			if (ImGui::Button("copy report")) {
				ImGui::SetClipboardText(engine::core::FormatDeltaReport(model.Sample()).c_str());
				SayInUpdates(panel, "copied");
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip(
					"The suspects and the whole tree since the reset, as Markdown.\nF1 saves it."
				);
			if (ImGui::GetTime() < panel.NoteUntil) {
				ImGui::SameLine();
				ImGui::TextUnformatted(panel.Note.c_str());
			}
		}

		void DrawUpdatesSummary(UpdatesModel &model) {
			const DeltaCount &total = model.ShownTotal();
			ImGui::Text(
				"calls %llu   rows %llu   new %llu   suspects %zu   frames since the reset %llu",
				Printed(total.Hits),
				Printed(total.Visited),
				Printed(total.Changed),
				model.Suspects(),
				Printed(model.Sample().ClosedFrames)
			);
			if (!model.IsPaused()) return;
			const size_t frames = model.Sample().Frames.size();
			ImGui::SameLine();
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
			if (model.HeldFrame() < frames)
				ImGui::Text("- paused, %zu frames back", frames - 1 - model.HeldFrame());
			else
				ImGui::TextUnformatted("- paused");
			ImGui::PopStyleColor();
			ImGui::SameLine();
			if (ImGui::SmallButton("live")) model.GoLive();
		}

		// One bar for each kept frame, the newest at the right.
		void DrawUpdatesStrip(UpdatesModel &model) {
			const std::vector<DeltaCount> &frames = model.Sample().Frames;
			const UpdatesMeasure measure = model.Choices.Measure;
			const float width = std::max(ImGui::GetContentRegionAvail().x, 1.0f);
			const float height = engine::ui::Scaled(36.0f);
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			ImGui::InvisibleButton("##updates strip", ImVec2(width, height));
			const bool hovered = ImGui::IsItemHovered();
			const bool pressed = ImGui::IsItemActive();

			const float barWidth = width / static_cast<float>(DeltaProfile::HISTORY);
			uint64_t peak = 1;
			for (const DeltaCount &frame : frames)
				peak = std::max(peak, MeasureUpdates(frame, measure));

			ImDrawList *draw = ImGui::GetWindowDrawList();
			const float bottom = origin.y + height;
			const float right = origin.x + width;
			const float mouse = ImGui::GetIO().MousePos.x;
			draw->AddLine(ImVec2(origin.x, bottom), ImVec2(right, bottom), engine::ui::MutedColour());
			const auto tall = [&](uint64_t value) {
				const float share =
					static_cast<float>(static_cast<double>(value) / static_cast<double>(peak));
				return value == 0 ? 0.0f : std::max(share * (height - 1.0f), 1.0f);
			};
			size_t under = SIZE_MAX;
			for (size_t index = 0; index < frames.size(); index++) {
				const DeltaCount &frame = frames[index];
				const float left = right - static_cast<float>(frames.size() - index) * barWidth;
				// A pixel between two bars, where there is room for it.
				const float until = left + (barWidth >= 3.0f ? barWidth - 1.0f : barWidth);
				const uint64_t value = MeasureUpdates(frame, measure);
				draw->AddRectFilled(
					ImVec2(left, bottom - tall(value)), ImVec2(until, bottom), engine::ui::MutedColour()
				);
				// Only rows have a part that was new.
				if (measure == UpdatesMeasure::Rows)
					draw->AddRectFilled(
						ImVec2(left, bottom - tall(std::min(frame.Changed, value))),
						ImVec2(until, bottom),
						engine::ui::AccentColour()
					);
				const bool pointed = (hovered || pressed) && mouse >= left && mouse < left + barWidth;
				if (pointed) under = index;
				if (pointed || index == model.HeldFrame())
					draw->AddRect(
						ImVec2(left, origin.y),
						ImVec2(left + std::max(barWidth, 2.0f), bottom),
						index == model.HeldFrame() ? engine::ui::BrightColour() : engine::ui::MutedColour()
					);
			}
			if (under == SIZE_MAX) return;
			const DeltaCount &frame = frames[under];
			ImGui::SetTooltip(
				"%zu frames back\ncalls %llu\nrows %llu, new %llu\nClick to hold this frame.",
				frames.size() - 1 - under,
				Printed(frame.Hits),
				Printed(frame.Visited),
				Printed(frame.Changed)
			);
			if (pressed && under != model.HeldFrame()) model.Hold(under);
		}

		void DrawUpdatesHint(const UpdatesModel &model, uint32_t node) {
			const DeltaNode &shown = model.Nodes()[node];
			const UpdatesFigures figures = model.FiguresOf(node, false);
			ImGui::BeginTooltip();
			ImGui::TextUnformatted(shown.Path.c_str());
			ImGui::Text("calls %llu", Printed(figures.Count.Hits));
			if (figures.HasRows) {
				ImGui::Text(
					"rows %llu, new %llu", Printed(figures.Count.Visited), Printed(figures.Count.Changed)
				);
			} else {
				ImGui::TextUnformatted("does not count its rows");
			}
			ImGui::Text(
				"ran in %.0f%% of the frames, the last %u in a row",
				100.0 * static_cast<double>(figures.RanIn),
				figures.Streak
			);
			if (figures.Verdict != DeltaVerdict::None) {
				const std::string name(engine::core::GetDeltaVerdictName(figures.Verdict));
				const std::string sentence(engine::core::DescribeDeltaVerdict(figures.Verdict));
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
				ImGui::PushTextWrapPos(engine::ui::Scaled(420.0f));
				ImGui::Text("%s: %s", name.c_str(), sentence.c_str());
				ImGui::PopTextWrapPos();
				ImGui::PopStyleColor();
			} else if (shown.Suspects > 0) {
				ImGui::Text("suspects below: %u", shown.Suspects);
			}
			ImGui::EndTooltip();
		}

		void DrawUpdatesChart(UpdatesPanel &panel) {
			UpdatesModel &model = panel.Model;
			const float rowHeight = std::max(engine::ui::Scaled(16.0f), 1.0f);
			const float height = static_cast<float>(model.ChartRows()) * rowHeight;
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
			const bool open = ImGui::BeginChild(
				"##updates chart",
				ImVec2(0.0f, height),
				ImGuiChildFlags_None,
				ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse
			);
			ImGui::PopStyleVar();
			if (open && model.Bars().empty()) {
				ImGui::TextDisabled("no %s here in this frame", GetUpdatesMeasureName(model.Choices.Measure));
			} else if (open) {
				const ImVec2 origin = ImGui::GetCursorScreenPos();
				const float width = std::max(ImGui::GetContentRegionAvail().x, 1.0f);
				const FlameBar *under = engine::ui::DrawFlameBars(
					model.Bars(),
					[&model](uint32_t node) -> std::string_view {
						return node == UpdatesModel::WHOLE_FRAME
								   ? std::string_view("frame")
								   : std::string_view(model.Nodes()[node].Label);
					},
					[&model](uint32_t node) -> unsigned int {
						return node == UpdatesModel::WHOLE_FRAME ? engine::ui::MutedColour()
																 : GroupTint(model.GroupOf(node));
					}
				);
				ImDrawList *draw = ImGui::GetWindowDrawList();
				for (const FlameBar &bar : model.Bars()) {
					if (bar.Node == UpdatesModel::WHOLE_FRAME) continue;
					const DeltaNode &node = model.Nodes()[bar.Node];
					const bool marked = node.Path == model.Selected();
					if (!marked && node.Verdict == DeltaVerdict::None) continue;
					const ImVec2 upper(
						origin.x + bar.Left * width, origin.y + static_cast<float>(bar.Depth) * rowHeight
					);
					draw->AddRect(
						upper,
						ImVec2(upper.x + bar.Width * width, upper.y + rowHeight - 1.0f),
						marked ? engine::ui::BrightColour() : engine::ui::WarningColour(),
						0.0f,
						ImDrawFlags_None,
						engine::ui::Scaled(marked ? 2.0f : 1.5f)
					);
				}
				if (under != nullptr && under->Node != UpdatesModel::WHOLE_FRAME)
					DrawUpdatesHint(model, under->Node);
				if (under != nullptr && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
					if (under->Node == UpdatesModel::WHOLE_FRAME) {
						model.Choices.Zoom.clear();
					} else {
						const std::string path = model.Nodes()[under->Node].Path;
						model.Choices.Zoom = path;
						model.Select(path);
						model.Reveal(path);
						panel.Follow = true;
					}
				}
				if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
					model.ZoomOut();
			}
			ImGui::EndChild();
		}

		// A place's line. The figures of a folded or open node are of everything below it.
		void DrawUpdatesLine(UpdatesPanel &panel, uint32_t index) {
			UpdatesModel &model = panel.Model;
			const DeltaNode &node = model.Nodes()[index];
			const bool tree = model.IsTree();
			const UpdatesFigures figures = model.FiguresOf(index, !tree);

			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::PushID(node.Path.c_str());
			const bool folds = model.CanFold() && model.HasChildren(index);
			ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_OpenOnArrow |
									   ImGuiTreeNodeFlags_NoTreePushOnOpen;
			if (!folds) flags |= ImGuiTreeNodeFlags_Leaf;
			if (node.Path == model.Selected()) flags |= ImGuiTreeNodeFlags_Selected;
			const float indent = tree ? static_cast<float>(node.Depth) * engine::ui::Scaled(12.0f) : 0.0f;
			if (indent > 0.0f) ImGui::Indent(indent);
			if (folds) ImGui::SetNextItemOpen(!model.IsFolded(index));
			const bool suspect = node.Verdict != DeltaVerdict::None;
			const bool idle = figures.Count.Hits == 0;
			if (suspect || idle)
				ImGui::PushStyleColor(
					ImGuiCol_Text, suspect ? engine::ui::WarningColour() : engine::ui::MutedColour()
				);
			const std::string &name = tree ? node.Label : node.Path;
			const bool openNow = ImGui::TreeNodeEx("##place", flags, "%s", name.c_str());
			if (suspect || idle) ImGui::PopStyleColor();
			if (indent > 0.0f) ImGui::Unindent(indent);
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) DrawUpdatesHint(model, index);
			if (folds && ImGui::IsItemToggledOpen()) {
				model.SetFolded(index, !openNow);
			} else if (ImGui::IsItemClicked()) {
				model.Select(node.Path);
				// Its bar has to be on show.
				const std::string &zoom = model.Choices.Zoom;
				if (!UpdatesModel::HoldsPath(zoom, node.Path) && !UpdatesModel::HoldsPath(node.Path, zoom))
					model.Choices.Zoom.clear();
				if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) model.Choices.Zoom = node.Path;
			}

			ImGui::TableNextColumn();
			ImGui::Text("%llu", Printed(figures.Count.Hits));
			ImGui::TableNextColumn();
			if (figures.HasRows) ImGui::Text("%llu", Printed(figures.Count.Visited));
			ImGui::TableNextColumn();
			if (figures.HasRows) ImGui::Text("%llu", Printed(figures.Count.Changed));
			ImGui::TableNextColumn();
			if (const float share = figures.NewShare(); share >= 0.0f)
				ImGui::Text("%.1f%%", 100.0 * static_cast<double>(share));
			ImGui::TableNextColumn();
			ImGui::Text("%.0f%%", 100.0 * static_cast<double>(figures.RanIn));
			ImGui::TableNextColumn();
			ImGui::Text("%u", figures.Streak);
			ImGui::TableNextColumn();
			if (suspect) {
				const std::string verdict(engine::core::GetDeltaVerdictName(node.Verdict));
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
				ImGui::TextUnformatted(verdict.c_str());
				ImGui::PopStyleColor();
			} else if (tree && node.Suspects > 0) {
				ImGui::TextDisabled("%u below", node.Suspects);
			}
			ImGui::PopID();
		}

		void DrawUpdatesTable(UpdatesPanel &panel) {
			UpdatesModel &model = panel.Model;
			constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
											  ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Sortable |
											  ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
			// In a low dock the panel scrolls rather than leaving no room for a line.
			const float height =
				std::max(ImGui::GetContentRegionAvail().y, ImGui::GetTextLineHeightWithSpacing() * 7.0f);
			if (!ImGui::BeginTable("updates places", 8, flags, ImVec2(0.0f, height))) return;
			ImGui::TableSetupScrollFreeze(1, 1);
			const auto column = [](const char *name, float weight, UpdatesOrder order) {
				const ImGuiTableColumnFlags sort =
					order == UpdatesOrder::Place
						? ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_NoSortDescending
						: ImGuiTableColumnFlags_PreferSortDescending;
				ImGui::TableSetupColumn(name, sort, weight, static_cast<ImGuiID>(order));
			};
			column("place", 4.0f, UpdatesOrder::Place);
			column("calls", 0.8f, UpdatesOrder::Calls);
			column("rows", 0.9f, UpdatesOrder::Rows);
			column("new", 0.9f, UpdatesOrder::New);
			column("new %", 0.7f, UpdatesOrder::NewShare);
			column("ran in %", 0.7f, UpdatesOrder::RanIn);
			column("streak", 0.7f, UpdatesOrder::Streak);
			column("verdict", 0.9f, UpdatesOrder::Verdict);
			ImGui::TableHeadersRow();
			if (const ImGuiTableSortSpecs *specs = ImGui::TableGetSortSpecs();
				specs != nullptr && specs->SpecsCount > 0) {
				model.Choices.Order = static_cast<UpdatesOrder>(specs->Specs[0].ColumnUserID);
				model.Choices.Ascending = specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
			}
			// The order, the filter and a click on a bar take effect in this frame.
			model.Rebuild();

			int followed = -1;
			if (panel.Follow) {
				const uint32_t wanted = model.Find(model.Selected());
				const auto line = std::find(model.Lines().begin(), model.Lines().end(), wanted);
				if (line != model.Lines().end()) followed = static_cast<int>(line - model.Lines().begin());
				panel.Follow = false;
			}
			// A fold changes the lines with the next frame, not under the clipper.
			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(model.Lines().size()));
			if (followed >= 0) clipper.IncludeItemByIndex(followed);
			while (clipper.Step()) {
				for (int line = clipper.DisplayStart; line < clipper.DisplayEnd; line++) {
					DrawUpdatesLine(panel, model.Lines()[static_cast<size_t>(line)]);
					if (line == followed) ImGui::SetScrollHereY(0.5f);
				}
			}
			ImGui::EndTable();
		}
	}

	void DrawUpdatesPanel(UpdatesPanel &panel) {
		UpdatesKeys(panel);
		DrawUpdatesControls(panel);
		UpdatesModel &model = panel.Model;
		model.Refresh();
		if (model.Sample().Frames.empty()) {
			ImGui::TextDisabled("counting - no frame has closed yet");
			return;
		}
		DrawUpdatesSummary(model);
		DrawUpdatesStrip(model);
		model.Rebuild();
		DrawUpdatesChart(panel);
		DrawUpdatesTable(panel);
	}

	namespace {
		void SwitchUpdateCounting(UpdatesPanel &panel) {
			const bool wanted = panel.Visible || panel.WantedByGraph || panel.WantedByControl;
			if (wanted && !DeltaProfile::IsEnabled()) {
				DeltaProfile::SetEnabled(true);
				panel.Counting = true;
			} else if (!wanted && panel.Counting) {
				DeltaProfile::SetEnabled(false);
				panel.Counting = false;
			}
		}
	}

	void KeepCountingUpdates(UpdatesPanel &panel) {
		panel.WantedByControl = true;
		SwitchUpdateCounting(panel);
	}

	void CountUpdates(UpdatesPanel &panel) {
		SwitchUpdateCounting(panel);
		DeltaProfile::EndFrame();
	}

	void Editor::DrawUpdates() {
		UpdatesPanel &panel = State->Updates;
		panel.Visible = false;
		if (!panel.Show) return;
		// A layout saved before this panel existed opens it beside the GPU Traffic panel,
		// so nobody has to lose their layout for it.
		if (const ImGuiWindowSettings *beside = ImGui::FindWindowSettingsByID(ImHashStr("GPU Traffic"));
			beside != nullptr && beside->DockId != 0)
			ImGui::SetNextWindowDockID(beside->DockId, ImGuiCond_FirstUseEver);
		if (BeginPanel("Updates", &panel.Show)) {
			panel.Visible = true;
			DrawUpdatesPanel(panel);
		}
		ImGui::End();
	}
}
