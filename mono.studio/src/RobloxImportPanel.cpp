#include "RobloxImportText.hpp"

#include <engine/bake/RobloxModel.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Prompts.hpp>

#include <algorithm>
#include <filesystem>
#include <imgui.h>
#include <string>
#include <string_view>
#include <studio/Editor.hpp>
#include <studio/RobloxImport.hpp>
#include <utility>
#include <vector>

namespace studio {
	void Editor::DrawRobloxImport() {
		if (!ShowRobloxImport) {
			return;
		}
		if (!BeginPanel("Roblox Import", &ShowRobloxImport)) {
			ImGui::End();
			return;
		}

		if (!RobloxMappingsLoaded) {
			std::string error;
			if (!LoadRobloxAssetMappings(RobloxMappings, error)) {
				RobloxImportStatus = std::move(error);
			}
			if (!LoadRobloxClassMappings(RobloxClassMap, error)) {
				RobloxImportStatus = std::move(error);
			}
			RobloxMappingsLoaded = true;
		}

		if (ImGui::Button("Open Roblox file...")) {
			ImGui::OpenPopup("Analyze Roblox File");
		}
		ImGui::SameLine();
		if (RobloxImportPath.empty()) {
			ImGui::TextDisabled(".rbxl, .rbxm, .rbxlx, or .rbxmx");
		} else {
			ImGui::TextUnformatted(RobloxImportPath.c_str());
		}

		const std::vector<std::string> extensions{".rbxl", ".rbxm", ".rbxlx", ".rbxmx"};
		if (engine::ui::FilePrompt("Analyze Roblox File", RobloxImportPath, "Analyze", extensions, true)) {
			std::vector<std::byte> bytes;
			std::string error;
			if (!ReadBytes(RobloxImportPath, bytes, error)) {
				RobloxImportStatus = std::move(error);
			} else {
				engine::bake::RobloxModel model;
				if (!engine::bake::ReadRobloxFile(bytes, model, error)) {
					RobloxImportStatus = std::move(error);
				} else {
					RobloxAnalysis = AnalyzeRobloxImport(model, RobloxClassMap);
					RobloxChoices = RobloxAssetChoices(model, RobloxMappings);
					RobloxRojoScripts = RobloxRojoSubjects(model);
					RobloxImportModel = std::move(model);
					RobloxImportApplied = false;
					RobloxSelectedScript = -1;
					RobloxRojoBrowsePath = std::filesystem::path(RobloxImportPath).parent_path().string();
					RobloxImportStatus = "analysis complete";
				}
			}
		}

		if (!RobloxImportStatus.empty()) {
			ImGui::SameLine();
			ImGui::TextUnformatted(RobloxImportStatus.c_str());
		}

		if (!RobloxImportModel) {
			ImGui::Separator();
			ImGui::TextWrapped(
				"analysis happens before any world changes. missing classes, property conflicts, scripts, "
				"and "
				"asset ids stay visible here."
			);
			ImGui::End();
			return;
		}

		const engine::bake::RobloxModel &model = *RobloxImportModel;
		ImGui::Separator();
		ImGui::Text(
			"%zu instances   %zu classes   %zu scripts   %zu asset ids   %zu lost value groups",
			RobloxAnalysis.Instances,
			RobloxAnalysis.Classes,
			model.Scripts.size(),
			RobloxChoices.size(),
			model.LostProperties.size()
		);
		// **A new world, never the open one.** A place is a whole scene with
		// its own services, and writing it into the current world would mix
		// two scenes and change service properties no undo puts back. A world
		// of its own is saved as its own `.aworld`, and removing it takes the
		// whole import back. Allowed during a run: Stop restores only the
		// running world and a world added since is in no snapshot.
		const bool mayImport = Universe != nullptr && !RobloxImportApplied;
		ImGui::Checkbox("Import Roblox scripts disabled", &RobloxImportDisableScripts);
		ImGui::SameLine();
		ImGui::Checkbox("Terrain as parts", &RobloxImportConvertTerrain);
		ImGui::InputTextWithHint(
			"##roblox-assets",
			"Roblox assets folder (rbxl download-assets), optional",
			RobloxAssetsFolder,
			sizeof(RobloxAssetsFolder)
		);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Mesh parts and unions whose meshes are in this folder import drawing them");
		ImGui::SameLine();
		ImGui::BeginDisabled(!mayImport);
		if (ImGui::Button("Import as new world")) {
			// Named after the place file, numbered when the name is taken.
			const std::string stem = std::filesystem::path(RobloxImportPath).stem().string();
			const std::string base = stem.empty() ? std::string("Roblox Place") : stem;
			std::string name = base;
			for (size_t number = 2;; number++) {
				const auto worlds = Universe->Worlds();
				if (std::none_of(worlds.begin(), worlds.end(), [&](WorldId id) {
						return Universe->NameOf(id).Text() == name;
					})) {
					break;
				}
				name = base + " " + std::to_string(number);
			}

			RobloxImportResult report;
			std::string error;
			const WorldId world = AddWorld(engine::core::Name(name));
			engine::world::WorldStatus status = engine::world::WorldStatus::Ok;
			if (world.IsValid()) {
				status = Universe->Enter(world, [&](engine::ecs::Store &store) {
					RobloxImportOptions options;
					options.DisableScripts = RobloxImportDisableScripts;
					options.ConvertTerrain = RobloxImportConvertTerrain;
					options.RobloxAssets = std::filesystem::path(RobloxAssetsFolder);
					ImportRobloxPlace(store, model, RobloxMappings, RobloxClassMap, report, error, options);
				});
			}
			if (!world.IsValid()) {
				RobloxImportStatus = "could not create a world for the place";
			} else if (status != engine::world::WorldStatus::Ok || !error.empty()) {
				// A half-built world is not left behind.
				RobloxImportStatus = error.empty() ? std::string("the new world became unavailable") : error;
				RemoveWorld(world);
			} else {
				RobloxImportApplied = true;
				MarkModified();
				Touch(world);
				PendingActivate = world;
				RobloxImportStatus =
					"imported into new world '" + name + "': " + std::to_string(report.Instances) +
					" instances, " + std::to_string(report.Scripts) + " scripts staged, " +
					std::to_string(report.DisabledScripts) + " scripts disabled, " +
					std::to_string(report.Properties) + " properties applied, " +
					std::to_string(report.FolderFallbackClasses.size()) + " fallback class groups, " +
					std::to_string(report.Substitutions.size()) + " approximated class groups, " +
					std::to_string(report.SkippedProperties.size()) + " skipped property groups, " +
					std::to_string(report.TerrainTriangles + report.TerrainWaterTriangles) +
					" terrain triangles";
				for (const std::string &note : report.Notes) {
					RobloxImportStatus += "; " + note;
				}
			}
		}
		ImGui::EndDisabled();

		if (ImGui::BeginTabBar("##roblox-import-tabs")) {
			if (ImGui::BeginTabItem("Compatibility")) {
				ImGui::Text(
					"%zu missing classes   %zu missing properties   %zu type conflicts",
					RobloxAnalysis.MissingClasses.size(),
					RobloxAnalysis.MissingProperties.size(),
					RobloxAnalysis.ConflictingProperties.size()
				);

				std::string changedSource;
				std::string changedTarget;
				if (ImGui::BeginTable(
						"##roblox-class-gaps",
						3,
						ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY,
						ImVec2(0.0f, engine::ui::Scaled(180.0f))
					)) {
					ImGui::TableSetupColumn("Missing class");
					ImGui::TableSetupColumn(
						"Instances", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(90.0f)
					);
					ImGui::TableSetupColumn("Engine class");
					ImGui::TableHeadersRow();
					for (const RobloxClassGap &gap : RobloxAnalysis.MissingClasses) {
						ImGui::PushID(gap.ClassName.c_str());
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(gap.ClassName.c_str());
						ImGui::TableNextColumn();
						ImGui::Text("%zu", gap.Instances);
						ImGui::TableNextColumn();
						const auto mapped = RobloxClassMap.find(gap.ClassName);
						const char *label =
							mapped == RobloxClassMap.end() ? "Folder (fallback)" : mapped->second.c_str();
						if (ImGui::Button(label)) {
							ImGui::OpenPopup("Choose Engine Class");
						}
						if (ImGui::BeginPopup("Choose Engine Class")) {
							if (const engine::ecs::ClassId chosen = DrawClassPicker("roblox-import-class");
								chosen.IsValid()) {
								changedSource = gap.ClassName;
								changedTarget =
									std::string(engine::ecs::Classes::Describe(chosen).Name.Text());
								ImGui::CloseCurrentPopup();
							}
							if (mapped != RobloxClassMap.end() && ImGui::Button("Use Folder fallback")) {
								changedSource = gap.ClassName;
								changedTarget.clear();
								ImGui::CloseCurrentPopup();
							}
							ImGui::EndPopup();
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				if (!changedSource.empty()) {
					if (changedTarget.empty()) {
						RobloxClassMap.erase(changedSource);
					} else {
						RobloxClassMap[changedSource] = changedTarget;
					}
					std::string error;
					if (!SaveRobloxClassMappings(RobloxClassMap, error)) {
						RobloxImportStatus = std::move(error);
					} else {
						RobloxImportStatus = "class mapping saved";
					}
					RobloxAnalysis = AnalyzeRobloxImport(model, RobloxClassMap);
				}

				const auto drawPropertyGaps = [&](const char *id,
												  const std::vector<RobloxPropertyGap> &gaps) {
					if (!ImGui::BeginTable(
							id,
							5,
							ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY,
							ImVec2(0.0f, engine::ui::Scaled(180.0f))
						)) {
						return;
					}
					ImGui::TableSetupColumn("Class");
					ImGui::TableSetupColumn("Property");
					ImGui::TableSetupColumn("Roblox type");
					ImGui::TableSetupColumn("Engine type");
					ImGui::TableSetupColumn(
						"Uses", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(65.0f)
					);
					ImGui::TableHeadersRow();
					for (const RobloxPropertyGap &gap : gaps) {
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(gap.ClassName.c_str());
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(gap.PropertyName.c_str());
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(gap.SourceType.c_str());
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(
							gap.ExpectedType.empty() ? "missing" : gap.ExpectedType.c_str()
						);
						ImGui::TableNextColumn();
						ImGui::Text("%zu", gap.Occurrences);
					}
					ImGui::EndTable();
				};
				ImGui::TextUnformatted("Missing properties");
				drawPropertyGaps("##roblox-missing-properties", RobloxAnalysis.MissingProperties);
				ImGui::TextUnformatted("Type conflicts");
				drawPropertyGaps("##roblox-conflicting-properties", RobloxAnalysis.ConflictingProperties);
				if (!RobloxAnalysis.Substitutions.empty()) {
					ImGui::TextUnformatted("Approximations");
					if (ImGui::BeginTable(
							"##roblox-substitutions", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV
						)) {
						ImGui::TableSetupColumn("Roblox class");
						ImGui::TableSetupColumn("Engine class");
						ImGui::TableSetupColumn(
							"Uses", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(65.0f)
						);
						ImGui::TableSetupColumn("Approximation");
						ImGui::TableHeadersRow();
						for (const RobloxClassSubstitution &substitution : RobloxAnalysis.Substitutions) {
							ImGui::TableNextRow();
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(substitution.SourceClass.c_str());
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(substitution.TargetClass.c_str());
							ImGui::TableNextColumn();
							ImGui::Text("%zu", substitution.Instances);
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(substitution.Note.c_str());
						}
						ImGui::EndTable();
					}
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem("Assets")) {
				ImGui::SetNextItemWidth(engine::ui::Scaled(300.0f));
				ImGui::InputTextWithHint(
					"##roblox-asset-filter",
					"filter id, uri, kind, or mapping",
					RobloxImportFilter,
					sizeof(RobloxImportFilter)
				);
				if (ImGui::BeginTable(
						"##roblox-assets",
						6,
						ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
							ImGuiTableFlags_Resizable,
						ImVec2(0.0f, 0.0f)
					)) {
					ImGui::TableSetupColumn("Asset id");
					ImGui::TableSetupColumn("Kind");
					ImGui::TableSetupColumn(
						"Uses", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(55.0f)
					);
					ImGui::TableSetupColumn("Source URI");
					ImGui::TableSetupColumn("Local asset");
					ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(105.0f));
					ImGui::TableHeadersRow();
					for (RobloxAssetChoice &choice : RobloxChoices) {
						const std::string kind = Describe(choice.Kind);
						const std::string_view filter(RobloxImportFilter);
						if (!ContainsFolded(choice.Identifier, filter) &&
							!ContainsFolded(choice.SourceUri, filter) && !ContainsFolded(kind, filter) &&
							!ContainsFolded(choice.LocalAsset, filter)) {
							continue;
						}
						ImGui::PushID(choice.Identifier.c_str());
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(choice.Identifier.c_str());
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(kind.c_str());
						ImGui::TableNextColumn();
						ImGui::Text("%zu", choice.Uses);
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(choice.SourceUri.c_str());
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(
							choice.LocalAsset.empty() ? "unmapped" : choice.LocalAsset.c_str()
						);
						ImGui::TableNextColumn();
						if (ImGui::SmallButton("Choose...")) {
							RobloxMappingIdentifier = choice.Identifier;
							RobloxMappingBrowsePath = choice.LocalAsset;
							ImGui::OpenPopup("Choose Local Roblox Asset");
						}
						if (!choice.LocalAsset.empty()) {
							ImGui::SameLine();
							if (ImGui::SmallButton("Clear")) {
								choice.LocalAsset.clear();
								RobloxMappings.erase(choice.Identifier);
								std::string error;
								if (!SaveRobloxAssetMappings(RobloxMappings, error)) {
									RobloxImportStatus = std::move(error);
								}
							}
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem("Scripts")) {
				const size_t readyScripts = static_cast<size_t>(std::count_if(
					RobloxRojoScripts.begin(), RobloxRojoScripts.end(), [](const RobloxRojoSubject &subject) {
						return subject.Valid;
					}
				));
				ImGui::BeginDisabled(readyScripts == 0);
				if (ImGui::Button("Set up Rojo project...")) {
					if (RobloxRojoBrowsePath.empty()) {
						RobloxRojoBrowsePath = std::filesystem::path(RobloxImportPath).parent_path().string();
					}
					ImGui::OpenPopup("Set Up Roblox Rojo Project");
				}
				ImGui::EndDisabled();
				ImGui::SameLine();
				ImGui::Text("%zu ready   %zu invalid", readyScripts, RobloxRojoScripts.size() - readyScripts);

				const float listHeight = engine::ui::Scaled(220.0f);
				if (ImGui::BeginTable(
						"##roblox-scripts",
						3,
						ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY,
						ImVec2(0.0f, listHeight)
					)) {
					ImGui::TableSetupColumn("Path");
					ImGui::TableSetupColumn(
						"Class", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(110.0f)
					);
					ImGui::TableSetupColumn("Rojo subject");
					ImGui::TableHeadersRow();
					ImGuiListClipper clipper;
					clipper.Begin(static_cast<int>(model.Scripts.size()));
					while (clipper.Step()) {
						for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; index++) {
							const engine::bake::RobloxScript &script =
								model.Scripts[static_cast<size_t>(index)];
							ImGui::TableNextRow();
							ImGui::TableNextColumn();
							if (ImGui::Selectable(
									script.InstancePath.c_str(),
									RobloxSelectedScript == index,
									ImGuiSelectableFlags_SpanAllColumns
								)) {
								RobloxSelectedScript = index;
							}
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(script.ClassName.c_str());
							ImGui::TableNextColumn();
							if (static_cast<size_t>(index) >= RobloxRojoScripts.size()) {
								ImGui::TextUnformatted("invalid: no hierarchy analysis");
							} else {
								const RobloxRojoSubject &subject =
									RobloxRojoScripts[static_cast<size_t>(index)];
								if (subject.Valid) {
									ImGui::TextUnformatted(subject.SourcePath.generic_string().c_str());
								} else {
									ImGui::Text("invalid: %s", subject.Reason.c_str());
								}
							}
						}
					}
					ImGui::EndTable();
				}
				if (RobloxSelectedScript >= 0 &&
					static_cast<size_t>(RobloxSelectedScript) < model.Scripts.size()) {
					const engine::bake::RobloxScript &script = model.Scripts[RobloxSelectedScript];
					ImGui::TextUnformatted(script.InstancePath.c_str());
					ImGui::BeginChild("##roblox-script-source", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
					ImGui::TextUnformatted(
						script.Source.c_str(), script.Source.c_str() + script.Source.size()
					);
					ImGui::EndChild();
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem("Lost properties")) {
				if (ImGui::BeginTable(
						"##roblox-lost-properties",
						5,
						ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
							ImGuiTableFlags_Resizable,
						ImVec2(0.0f, 0.0f)
					)) {
					ImGui::TableSetupColumn("First path");
					ImGui::TableSetupColumn("Class");
					ImGui::TableSetupColumn("Property");
					ImGui::TableSetupColumn("Roblox type");
					ImGui::TableSetupColumn(
						"Uses", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(65.0f)
					);
					ImGui::TableHeadersRow();
					ImGuiListClipper clipper;
					clipper.Begin(static_cast<int>(model.LostProperties.size()));
					while (clipper.Step()) {
						for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; index++) {
							const engine::bake::RobloxLostProperty &lost =
								model.LostProperties[static_cast<size_t>(index)];
							ImGui::TableNextRow();
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(lost.InstancePath.c_str());
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(lost.ClassName.c_str());
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(lost.PropertyName.c_str());
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(
								lost.RobloxType.data(), lost.RobloxType.data() + lost.RobloxType.size()
							);
							ImGui::TableNextColumn();
							ImGui::Text("%zu", lost.Count);
						}
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}

			const std::string lintLabel = "Script lint (" +
										  std::to_string(RobloxAnalysis.ScriptFindings.size()) +
										  ")###roblox-script-lint";
			if (ImGui::BeginTabItem(lintLabel.c_str())) {
				if (ImGui::BeginTable(
						"##roblox-script-findings",
						4,
						ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
							ImGuiTableFlags_Resizable,
						ImVec2(0.0f, 0.0f)
					)) {
					ImGui::TableSetupColumn("Script");
					ImGui::TableSetupColumn(
						"Line", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(50.0f)
					);
					ImGui::TableSetupColumn("Name");
					ImGui::TableSetupColumn("Problem");
					ImGui::TableHeadersRow();
					ImGuiListClipper clipper;
					clipper.Begin(static_cast<int>(RobloxAnalysis.ScriptFindings.size()));
					while (clipper.Step()) {
						for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; index++) {
							const RobloxScriptFinding &finding =
								RobloxAnalysis.ScriptFindings[static_cast<size_t>(index)];
							ImGui::TableNextRow();
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(finding.InstancePath.c_str());
							ImGui::TableNextColumn();
							ImGui::Text("%zu", finding.Line);
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(finding.Name.c_str());
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(finding.Message.c_str());
						}
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}

		if (engine::ui::FilePrompt(
				"Choose Local Roblox Asset", RobloxMappingBrowsePath, "Use file", {}, true
			)) {
			for (RobloxAssetChoice &choice : RobloxChoices) {
				if (choice.Identifier == RobloxMappingIdentifier) {
					choice.LocalAsset = RobloxMappingBrowsePath;
					RobloxMappings[choice.Identifier] = choice.LocalAsset;
					break;
				}
			}
			std::string error;
			if (!SaveRobloxAssetMappings(RobloxMappings, error)) {
				RobloxImportStatus = std::move(error);
			} else {
				RobloxImportStatus = "asset mapping saved";
			}
		}

		if (engine::ui::FolderPrompt("Set Up Roblox Rojo Project", RobloxRojoBrowsePath, "Create project")) {
			std::string projectName = std::filesystem::path(RobloxImportPath).stem().string();
			if (projectName.empty()) {
				projectName = "RobloxPlace";
			}
			const std::string folderName = IsPortableRojoName(projectName) ? projectName : "RobloxPlace";
			const std::filesystem::path destination =
				std::filesystem::path(RobloxRojoBrowsePath) / (folderName + "-rojo");
			RobloxRojoSetupResult report;
			std::string error;
			if (!SetupRobloxRojoProject(model, destination, projectName, report, error)) {
				RobloxImportStatus = std::move(error);
			} else {
				RobloxImportStatus = std::to_string(report.ScriptsWritten) + " scripts written to " +
									 report.ProjectFile.string();
			}
		}

		ImGui::End();
	}
}
