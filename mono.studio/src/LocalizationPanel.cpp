// The Localization panel: one table as a grid of messages by locales.
//
// The grid is drawn from a decoded copy and every change is returned from the
// drawing as one `TableEdit`, applied once the world is entered to write.

#include "EditorState.hpp"
#include "LocalizationTables.hpp"

#include <engine/core/Locale.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/WorldLocalization.hpp>
#include <engine/ui/Fields.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Prompts.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <imgui.h>
#include <optional>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <studio/InstancePath.hpp>
#include <studio/Widgets.hpp>
#include <utility>
#include <vector>

namespace studio {
	namespace {
		using engine::core::Name;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::Store;
		using engine::gui::LocalizationDocument;
		using engine::gui::LocalizationRow;

		// The first columns, before the locales.
		constexpr int KEY_COLUMN = 0;
		constexpr int SOURCE_COLUMN = 1;
		constexpr int CONTEXT_COLUMN = 2;
		constexpr int FIXED_COLUMNS = 3;

		struct TableEdit {
			std::string Description;
			std::function<bool(LocalizationDocument &)> Apply;
		};

		bool Matches(const LocalizationRow &row, const std::string &filter) {
			if (filter.empty()) return true;
			const auto holds = [&](const std::string &text) {
				return text.find(filter) != std::string::npos;
			};
			return holds(row.Key) || holds(row.Source) || holds(row.Context) ||
				   std::ranges::any_of(row.Values, holds);
		}

		bool Incomplete(const LocalizationRow &row) {
			return std::ranges::any_of(row.Values, [](const std::string &text) { return text.empty(); });
		}

		// One cell. Answers the text when somebody finished changing it.
		std::optional<std::string>
		Cell(LocalizationPanel &panel, const std::string &row, int column, const std::string &text) {
			const bool editing = panel.DraftColumn == column && panel.DraftRow == row;
			std::string shown = editing ? panel.Draft : text;
			ImGui::PushID(column);
			ImGui::SetNextItemWidth(-1.0f);
			(void)engine::ui::TextField("##cell", shown);
			const bool active = ImGui::IsItemActive();
			const bool finished = ImGui::IsItemDeactivatedAfterEdit();
			ImGui::PopID();
			if (active) {
				panel.DraftRow = row;
				panel.DraftColumn = column;
				panel.Draft = shown;
			} else if (editing) {
				panel.DraftRow.clear();
				panel.DraftColumn = -1;
			}
			return finished ? std::optional(std::move(shown)) : std::nullopt;
		}

		std::optional<TableEdit> DrawGrid(LocalizationPanel &panel) {
			const LocalizationDocument &document = panel.Document;
			std::optional<TableEdit> edit;
			std::vector<size_t> shown;
			std::vector<size_t> translated(document.Locales.size());
			for (size_t index = 0; index < document.Rows.size(); index++) {
				const LocalizationRow &row = document.Rows[index];
				for (size_t column = 0; column < row.Values.size(); column++)
					translated[column] += row.Values[column].empty() ? 0 : 1;
				if (Matches(row, panel.Filter) && (!panel.OnlyMissing || Incomplete(row)))
					shown.push_back(index);
			}

			const int columns = FIXED_COLUMNS + static_cast<int>(document.Locales.size());
			if (!ImGui::BeginTable(
					"##localization",
					columns,
					ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX |
						ImGuiTableFlags_ScrollY
				))
				return edit;
			const float width = engine::ui::Scaled(180.0f);
			ImGui::TableSetupScrollFreeze(1, 1);
			ImGui::TableSetupColumn("Key", ImGuiTableColumnFlags_WidthFixed, width);
			ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthFixed, width);
			ImGui::TableSetupColumn("Context", ImGuiTableColumnFlags_WidthFixed, width);
			for (size_t column = 0; column < document.Locales.size(); column++) {
				const std::string title =
					document.Locales[column] + " " + std::to_string(translated[column]) + "/" +
					std::to_string(document.Rows.size()) + "###" + document.Locales[column];
				ImGui::TableSetupColumn(title.c_str(), ImGuiTableColumnFlags_WidthFixed, width);
			}
			ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
			for (int column = 0; column < columns; column++) {
				if (!ImGui::TableSetColumnIndex(column)) continue;
				ImGui::TableHeader(ImGui::TableGetColumnName(column));
				if (column < FIXED_COLUMNS) continue;
				const std::string &locale = document.Locales[static_cast<size_t>(column - FIXED_COLUMNS)];
				if (ImGui::BeginPopupContextItem(locale.c_str())) {
					if (ImGui::Selectable("Remove locale"))
						edit = {"Remove a table locale", [locale](LocalizationDocument &table) {
									return table.RemoveLocale(locale);
								}};
					ImGui::EndPopup();
				}
			}

			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(shown.size()));
			while (clipper.Step()) {
				for (int line = clipper.DisplayStart; line < clipper.DisplayEnd; line++) {
					const LocalizationRow &row = document.Rows[shown[static_cast<size_t>(line)]];
					const std::string id(row.Id());
					ImGui::PushID(id.c_str());
					ImGui::TableNextRow();
					for (int column = 0; column < columns; column++) {
						if (!ImGui::TableSetColumnIndex(column)) continue;
						const size_t locale = static_cast<size_t>(std::max(0, column - FIXED_COLUMNS));
						const std::string &text = column == KEY_COLUMN		 ? row.Key
												  : column == SOURCE_COLUMN	 ? row.Source
												  : column == CONTEXT_COLUMN ? row.Context
																			 : row.Values[locale];
						if (column >= FIXED_COLUMNS && text.empty())
							ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, IM_COL32(90, 20, 20, 255));
						const auto changed = Cell(panel, id, column, text);
						if (column == KEY_COLUMN && ImGui::BeginPopupContextItem("##row")) {
							if (ImGui::Selectable("Remove message"))
								edit = {"Remove a message", [id](LocalizationDocument &table) {
											return table.RemoveRow(id);
										}};
							ImGui::EndPopup();
						}
						if (!changed || *changed == text) continue;
						if (column >= FIXED_COLUMNS) {
							edit = {
								"Edit a translation",
								[id, tag = document.Locales[locale], value = *changed](
									LocalizationDocument &table
								) { return table.SetValue(id, tag, value); }
							};
						} else if (column == KEY_COLUMN) {
							edit = {"Rename a message", [id, value = *changed](LocalizationDocument &table) {
										return table.RenameRow(id, value);
									}};
						} else {
							edit = {
								"Edit a message",
								[id, column, value = *changed](LocalizationDocument &table) {
									LocalizationRow *held = table.Find(id);
									if (held == nullptr) return false;
									// A row with no key is named by its source, so changing
									// that one may not land on another row.
									if (column == SOURCE_COLUMN && held->Key.empty() &&
										(value.empty() || table.Find(value) != nullptr))
										return false;
									if (value.size() > LocalizationDocument::MAXIMUM_TEXT_BYTES) return false;
									(column == SOURCE_COLUMN ? held->Source : held->Context) = value;
									return true;
								}
							};
						}
					}
					ImGui::PopID();
				}
			}
			ImGui::EndTable();
			return edit;
		}
	}

	bool Editor::DrawLocalePicker(const char *label, const std::vector<std::string> &locales) {
		GuiPreviewSettings &preview = PanelPreview(FocusedViewport);
		bool changed = false;
		if (!ImGui::BeginCombo(label, preview.Locale.c_str())) return false;
		for (const std::string &locale : locales) {
			if (!ImGui::Selectable(locale.c_str(), preview.Locale == locale)) continue;
			preview.Locale = locale;
			changed = true;
		}
		// Any other locale, to see what it falls back to.
		ImGui::SetNextItemWidth(engine::ui::Scaled(120.0f));
		if (engine::ui::TextField("##other-locale", State->Localization.NewLocale, "other locale")) {
			if (std::string other = engine::core::NormalizeLocale(State->Localization.NewLocale);
				!other.empty()) {
				preview.Locale = std::move(other);
				changed = true;
			}
		}
		ImGui::EndCombo();
		return changed;
	}

	std::vector<std::string> Editor::PreviewLocales(WorldId world) {
		std::vector<std::string> locales;
		Universe->Enter(world, [&](Store &store) {
			const auto held = engine::gui::WorldLocalization(store).Locales();
			locales.assign(held.begin(), held.end());
		});
		if (locales.empty()) locales.emplace_back("en");
		return locales;
	}

	void Editor::DrawLocalizationTables() {
		if (!ShowLocalization || Universe == nullptr) return;
		if (!BeginPanel("Localization", &ShowLocalization)) {
			ImGui::End();
			return;
		}
		LocalizationPanel &panel = State->Localization;
		const bool editable = Active.IsValid() && !IsReplicaWorld(Active) && Commands != nullptr;

		// --- read ---------------------------------------------------------------
		std::vector<std::pair<Entity, std::string>> tables;
		if (Active.IsValid())
			Universe->Enter(Active, [&](Store &store) {
				for (const Entity table : LocalizationTablesOf(store))
					tables.emplace_back(table, Describe(PathOf(store, table)));
				const auto held =
					std::ranges::find(tables, panel.Table, &std::pair<Entity, std::string>::first);
				if (held == tables.end()) panel.Table = tables.empty() ? NULL_ENTITY : tables.front().first;
				const auto text = engine::ecs::Components::Find(Name("scene.TextContent"));
				if (!text.IsValid()) return;
				store.Observe(text);
				const uint64_t version = store.ComponentChangeVersion(text);
				if (panel.Store == store.Identity() && panel.Decoded == panel.Table &&
					panel.Version == version)
					return;
				panel.Store = store.Identity();
				panel.Decoded = panel.Table;
				panel.Version = version;
				std::string source;
				if (panel.Table == NULL_ENTITY || !engine::gui::ReadLocalizationTable(
													  store, panel.Table, panel.Document, source, panel.Report
												  ))
					panel.Document = {};
			});

		// --- controls -----------------------------------------------------------
		bool create = false;
		bool openImport = false;
		bool openExport = false;
		std::optional<TableEdit> edit;
		const auto selected = std::ranges::find(tables, panel.Table, &std::pair<Entity, std::string>::first);
		const bool ready = editable && selected != tables.end() && panel.Report.Issues.empty();

		ImGui::SetNextItemWidth(engine::ui::Scaled(240.0f));
		if (ImGui::BeginCombo("##table", selected != tables.end() ? selected->second.c_str() : "no table")) {
			for (const auto &[table, path] : tables) {
				ImGui::PushID(static_cast<int>(table.Id));
				if (ImGui::Selectable(path.c_str(), table == panel.Table)) panel.Table = table;
				ImGui::PopID();
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(!editable);
		create = ImGui::Button("New table");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!ready);
		const bool capture = ImGui::Button("Capture label text");
		ImGui::SameLine();
		openImport = ImGui::Button("Import CSV");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(selected == tables.end() || !panel.Report.Issues.empty());
		openExport = ImGui::Button("Export CSV");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::SetNextItemWidth(engine::ui::Scaled(110.0f));
		const WorldId viewed = ViewportWorld(FocusedViewport);
		(void)DrawLocalePicker("Preview", PreviewLocales(viewed.IsValid() ? viewed : Active));
		ImGui::SameLine();
		ImGui::Checkbox("Mark missing", &PanelPreview(FocusedViewport).MarkMissing);

		ImGui::SetNextItemWidth(engine::ui::Scaled(180.0f));
		(void)engine::ui::TextField("##filter", panel.Filter, "filter");
		ImGui::SameLine();
		ImGui::Checkbox("Only missing", &panel.OnlyMissing);
		ImGui::BeginDisabled(!ready);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(engine::ui::Scaled(180.0f));
		(void)engine::ui::TextField("##new-message", panel.NewText, "new key");
		ImGui::SameLine();
		if (ImGui::Button("Add message") && !panel.NewText.empty())
			edit = {"Add a message", [key = std::exchange(panel.NewText, {})](LocalizationDocument &table) {
						return table.Find(key) == nullptr && table.SetRow(key, {});
					}};
		ImGui::SameLine();
		ImGui::SetNextItemWidth(engine::ui::Scaled(90.0f));
		(void)engine::ui::TextField("##new-locale", panel.NewLocale, "fr, pt-BR");
		ImGui::SameLine();
		if (ImGui::Button("Add locale") && !panel.NewLocale.empty())
			edit = {
				"Add a table locale",
				[locale = std::exchange(panel.NewLocale, {})](LocalizationDocument &table) {
					return table.AddLocale(locale);
				}
			};
		ImGui::EndDisabled();
		if (!panel.Status.empty()) {
			ImGui::SameLine();
			ImGui::TextUnformatted(panel.Status.c_str());
		}
		if (selected != tables.end() && !panel.Report.Issues.empty()) {
			const auto &issue = panel.Report.Issues.front();
			ImGui::TextColored(
				ImVec4(1.0f, 0.35f, 0.35f, 1.0f),
				"line %u: %s",
				unsigned(issue.SourceLine),
				issue.Message.c_str()
			);
		} else if (selected != tables.end()) {
			ImGui::BeginDisabled(!editable);
			if (auto changed = DrawGrid(panel)) edit = std::move(changed);
			ImGui::EndDisabled();
		}

		// --- files --------------------------------------------------------------
		if (openImport) ImGui::OpenPopup("Import CSV");
		if (openExport) ImGui::OpenPopup("Export CSV");
		engine::gui::DocumentReport report;
		const auto refused = [&](const char *otherwise) {
			panel.Status = report.Issues.empty() ? otherwise : report.Issues.front().Message;
		};
		if (engine::ui::FilePrompt("Import CSV", panel.ImportPath, "Import", {".csv"}, true)) {
			LocalizationDocument read;
			if (ReadLocalizationFile(panel.ImportPath, read, report))
				edit = {"Import a localization CSV", [read](LocalizationDocument &table) {
							table = read;
							return true;
						}};
			else
				refused("could not read the CSV");
		}
		if (engine::ui::FilePrompt("Export CSV", panel.ExportPath, "Export", {".csv"}, false)) {
			if (WriteLocalizationFile(panel.ExportPath, panel.Document, report))
				panel.Status = std::to_string(panel.Document.Rows.size()) + " messages exported";
			else
				refused("could not write the CSV");
		}

		// --- write --------------------------------------------------------------
		size_t captured = 0;
		if (capture) edit = {"Capture label text", {}};
		if ((create || edit) && editable) {
			const std::string description = create ? "Create localization table" : edit->Description;
			const auto recording = Commands->TryBeginRecording(description);
			bool changed = false;
			if (recording) {
				Universe->Enter(Active, [&](Store &store) {
					if (create) {
						const Entity table = CreateLocalizationTable(store, Active, *Commands);
						changed = table != NULL_ENTITY;
						if (changed) panel.Table = table;
						return;
					}
					if (capture)
						edit->Apply = [&](LocalizationDocument &table) {
							captured = CaptureLabelText(store, table);
							return captured > 0;
						};
					changed = EditLocalizationTable(
						store, Active, panel.Table, *Commands, description, edit->Apply, report
					);
				});
				FinishRecording(*recording, changed ? FinishOperation::Commit : FinishOperation::Cancel);
			}
			if (changed) MarkModified();
			if (capture && report.Issues.empty())
				panel.Status = std::to_string(captured) + " messages added";
			else if (changed)
				panel.Status.clear();
			else
				refused(recording ? "nothing changed" : "finish the active edit first");
		}
		ImGui::End();
	}
}
