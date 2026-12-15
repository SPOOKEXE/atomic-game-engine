// The World Streaming panel and its viewport overlay.
//
// The table is read from the active world each frame the panel is open. Every
// edit goes through `StreamingCells.hpp`, inside one recording, so undo and
// team edit see declarations and properties and never residency.

#include "EditorState.hpp"
#include "StreamingCells.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/ui/Fields.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/world/CellDemand.hpp>
#include <engine/world/CellState.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <imgui.h>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <studio/Viewports.hpp>
#include <vector>

namespace studio {
	namespace {
		using engine::core::Vector3;
		using engine::ecs::Entity;
		using engine::ecs::Store;

		// Cells drawn in one viewport, nearest the eye first.
		constexpr size_t OVERLAY_CELLS = 512;

		// The reasons a cell is wanted, as the letters of `world::InterestKind`.
		std::string ReasonText(uint32_t bits) {
			std::string text;
			for (uint32_t kind = 0; kind < 32; kind++)
				if ((bits & (1u << kind)) != 0) {
					if (!text.empty()) text += ' ';
					text += engine::world::Describe(static_cast<engine::world::InterestKind>(kind));
				}
			return text;
		}

		std::string ByteText(uint64_t bytes) {
			char text[32];
			if (bytes >= 1024 * 1024)
				std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
			else
				std::snprintf(text, sizeof(text), "%.1f KB", static_cast<double>(bytes) / 1024.0);
			return text;
		}

		bool CellMatches(const StreamingCellRow &row, const std::string &filter) {
			return filter.empty() || row.Name.find(filter) != std::string::npos;
		}

		// The colour a cell is drawn in: what it does, brighter when picked.
		ImU32 CellColour(const StreamingCellRow &row, bool picked) {
			const int alpha = picked ? 255 : 150;
			if (row.Declaration.Policy == engine::world::CellPolicy::AlwaysLoaded)
				return IM_COL32(120, 160, 255, alpha);
			if (row.Ring == "Stored") return IM_COL32(110, 110, 110, alpha);
			if (row.Ring == "Resting") return IM_COL32(230, 180, 60, alpha);
			if (row.Live && row.Residency.Life.State == engine::world::CellState::Failed)
				return IM_COL32(255, 80, 80, alpha);
			if (row.Live && row.Residency.Life.State != engine::world::CellState::Active)
				return IM_COL32(200, 200, 200, alpha / 2);
			return IM_COL32(90, 220, 120, alpha);
		}
	}

	void Editor::DrawWorldStreaming() {
		if (!ShowWorldStreaming || Universe == nullptr) return;
		if (!BeginPanel("World Streaming", &ShowWorldStreaming)) {
			ImGui::End();
			return;
		}
		StreamingPanel &panel = State->Streaming;
		const bool editable = Active.IsValid() && !IsReplicaWorld(Active) && Commands != nullptr;

		// --- read ---------------------------------------------------------------
		std::vector<StreamingCellRow> rows;
		StreamingCounters counters;
		engine::scene::StreamingSettings settings;
		bool streamed = false;
		if (Active.IsValid())
			Universe->Enter(Active, [&](Store &store) {
				streamed = engine::scene::WorldStreamingServiceOf(store) != engine::ecs::NULL_ENTITY;
				settings = engine::scene::StreamingSettingsOf(store);
				ReadStreamingCells(store, rows, counters);
				if (panel.Recording && panel.Path.size() < StreamingPanel::PATH_POINTS &&
					(panel.Path.empty() || (panel.Path.back() - CameraFrame.Position).Magnitude() >= 1.0f))
					panel.Path.push_back(CameraFrame.Position);
			});
		if (!streamed) {
			ImGui::TextUnformatted("This world has no WorldStreamingService.");
			ImGui::End();
			return;
		}

		ImGui::Text(
			"%s  cell %.0f x %.0f x %.0f m  range %.0f/%.0f m  sim %.0f m",
			settings.Enabled ? "streamed" : "not streamed: one always-loaded cell",
			settings.CellSize.X,
			settings.CellSize.Y,
			settings.CellSize.Z,
			settings.StreamingRange,
			settings.LeaveRange,
			settings.SimulationRange
		);
		ImGui::Text(
			"%u cells  %u baked  %u always  %u members  %u unplaced  |  req %u  prep %u  active %u  cool %u  "
			"failed %u  pinned %u  |  run %u  rest %u  stored %u  |  %s",
			counters.Declared,
			counters.Baked,
			counters.AlwaysLoaded,
			counters.Members,
			counters.Unplaced,
			counters.Requested,
			counters.Preparing,
			counters.Active,
			counters.Cooling,
			counters.Failed,
			counters.Pinned,
			counters.Running,
			counters.Resting,
			counters.Stored,
			ByteText(counters.Bytes).c_str()
		);

		// --- commands -----------------------------------------------------------
		bool declare = false;
		bool alwaysLoaded = false;
		bool validate = false;
		ImGui::BeginDisabled(!editable);
		declare = ImGui::Button("Declare cells");
		ImGui::SameLine();
		alwaysLoaded = ImGui::Button("Selection always loaded");
		ImGui::EndDisabled();
		ImGui::SameLine();
		validate = ImGui::Button("Validate");
		ImGui::SameLine();
		ImGui::Checkbox("Overlay", &ShowStreamingCells);
		ImGui::SameLine();
		if (ImGui::Button(panel.Recording ? "Stop path" : "Record path")) {
			if (!panel.Recording) panel.Path.clear();
			panel.Recording = !panel.Recording;
			panel.Budget.reset();
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(panel.Path.empty());
		const bool simulate = ImGui::Button("Budget");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::SetNextItemWidth(engine::ui::Scaled(160.0f));
		(void)engine::ui::TextField("##filter", panel.Filter, "filter");
		if (!panel.Status.empty()) {
			ImGui::SameLine();
			ImGui::TextUnformatted(panel.Status.c_str());
		}
		if (panel.Budget) {
			const StreamingBudget &budget = *panel.Budget;
			ImGui::Text(
				"path %zu points  peak %u cells, %u instances  %u cells touched  at most %u arriving at once "
				" %u "
				"points past MaximumActiveCells",
				budget.Points,
				budget.PeakCells,
				budget.PeakInstances,
				budget.Touched,
				budget.PeakArrivals,
				budget.OverCells
			);
		} else if (panel.Recording) {
			ImGui::Text("recording the eye: %zu points", panel.Path.size());
		}
		if (panel.Validated) {
			if (panel.Issues.empty()) ImGui::TextUnformatted("no problems found");
			for (const std::string &issue : panel.Issues)
				ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "%s", issue.c_str());
		}

		// --- table --------------------------------------------------------------
		std::optional<engine::world::CellCoordinate> focus;
		if (ImGui::BeginTable(
				"##cells",
				10,
				ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX |
					ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg
			)) {
			ImGui::TableSetupScrollFreeze(1, 1);
			ImGui::TableSetupColumn("Cell");
			ImGui::TableSetupColumn("Policy");
			ImGui::TableSetupColumn("Simulation");
			ImGui::TableSetupColumn("Bundle");
			ImGui::TableSetupColumn("State");
			ImGui::TableSetupColumn("Ring");
			ImGui::TableSetupColumn("Wanted by");
			ImGui::TableSetupColumn("Members");
			ImGui::TableSetupColumn("Instances");
			ImGui::TableSetupColumn("Bytes");
			ImGui::TableHeadersRow();
			for (const StreamingCellRow &row : rows) {
				if (!CellMatches(row, panel.Filter)) continue;
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				const bool picked = panel.Picked == row.Declaration.Coordinate;
				ImGui::PushID(static_cast<int>(row.Row.Id));
				if (ImGui::Selectable(row.Name.c_str(), picked, ImGuiSelectableFlags_SpanAllColumns)) {
					panel.Picked = row.Declaration.Coordinate;
					focus = row.Declaration.Coordinate;
				}
				ImGui::PopID();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(engine::world::Describe(row.Declaration.Policy));
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(engine::world::Describe(row.Declaration.Simulation));
				ImGui::TableNextColumn();
				if (row.Declaration.IsBaked())
					ImGui::Text(
						"%s %02x%02x%02x%02x",
						row.Declaration.Bundle.Text().data(),
						row.Declaration.Root[0],
						row.Declaration.Root[1],
						row.Declaration.Root[2],
						row.Declaration.Root[3]
					);
				else
					ImGui::TextUnformatted("-");
				ImGui::TableNextColumn();
				if (row.Live)
					ImGui::Text(
						"%s r%" PRIu64 "%s",
						engine::world::Describe(row.Residency.Life.State),
						row.Residency.Life.Revision,
						row.Residency.Pinned ? " pinned" : ""
					);
				else
					ImGui::TextUnformatted("-");
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.Ring.empty() ? "-" : row.Ring.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.Live ? ReasonText(row.Residency.Reasons).c_str() : "-");
				ImGui::TableNextColumn();
				ImGui::Text("%u", row.Members);
				ImGui::TableNextColumn();
				ImGui::Text("%u", row.Instances);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.Live ? ByteText(row.Residency.Bytes).c_str() : "-");
			}
			ImGui::EndTable();
		}

		// --- act ----------------------------------------------------------------
		if (focus && Active.IsValid()) {
			std::vector<Entity> members;
			Universe->Enter(Active, [&](Store &store) { members = CellMembersOf(store, *focus); });
			ReplaceSelection(Active, std::move(members));
		}
		if (validate && Active.IsValid()) {
			Universe->Enter(Active, [&](Store &store) { panel.Issues = ValidateStreaming(store); });
			panel.Validated = true;
		}
		if (simulate && Active.IsValid())
			Universe->Enter(Active, [&](Store &store) {
				panel.Budget = SimulateStreamingBudget(store, panel.Path);
			});
		if ((declare || alwaysLoaded) && editable) {
			const std::vector<Entity> selected = Selection;
			const auto recording =
				Commands->TryBeginRecording(declare ? "Declare cells" : "Move to always loaded");
			size_t changed = 0;
			if (recording) {
				Universe->Enter(Active, [&](Store &store) {
					if (declare) {
						const DeclaredCells made = DeclareStreamingCells(store, Active, *Commands);
						changed = made.Declared + made.Removed;
						panel.Status = std::to_string(made.Declared) + " declared, " +
									   std::to_string(made.Removed) + " removed";
					} else {
						changed = MoveToAlwaysLoaded(store, Active, selected, *Commands);
						panel.Status = std::to_string(changed) + " always loaded";
					}
				});
				FinishRecording(*recording, changed != 0 ? FinishOperation::Commit : FinishOperation::Cancel);
			} else {
				panel.Status = "finish the active edit first";
			}
			if (changed != 0) MarkModified();
		}
		ImGui::End();
	}

	void Editor::DrawStreamingCells(size_t viewport, const PanelProjection &projection) {
		if (!ShowStreamingCells || Universe == nullptr) return;
		OverlaySlot &slot = Overlays[viewport];
		ImDrawList *list = slot.List;
		if (list == nullptr) return;
		std::vector<StreamingCellRow> rows;
		StreamingCounters counters;
		Universe->Enter(ViewportWorld(viewport), [&](Store &store) {
			ReadStreamingCells(store, rows, counters);
		});
		const Vector3 eye = CameraFrame.Position;
		std::sort(rows.begin(), rows.end(), [&](const StreamingCellRow &a, const StreamingCellRow &b) {
			return engine::world::DistanceSquaredTo(a.Bounds, eye) <
				   engine::world::DistanceSquaredTo(b.Bounds, eye);
		});
		if (rows.size() > OVERLAY_CELLS) rows.resize(OVERLAY_CELLS);
		const auto &picked = State->Streaming.Picked;
		for (const StreamingCellRow &row : rows) {
			const ImU32 colour = CellColour(row, picked == row.Declaration.Coordinate);
			const Vector3 low = row.Bounds.Minimum;
			const Vector3 high = row.Bounds.Maximum;
			const auto corner = [&](int bits) {
				return Vector3{
					(bits & 1) != 0 ? high.X : low.X,
					(bits & 2) != 0 ? high.Y : low.Y,
					(bits & 4) != 0 ? high.Z : low.Z
				};
			};
			for (int from = 0; from < 8; from++)
				for (int axis = 1; axis < 8; axis <<= 1) {
					if ((from & axis) != 0) continue;
					glm::vec2 a{};
					glm::vec2 b{};
					if (projection.ProjectSegment(corner(from), corner(from | axis), a, b))
						list->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), colour, 1.0f);
				}
		}
	}
}
