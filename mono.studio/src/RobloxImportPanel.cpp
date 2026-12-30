#include "EditorState.hpp"
#include "RobloxImportJob.hpp"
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
	bool Editor::BeginRobloxAnalysis(const std::filesystem::path &path) {
		std::string error;
		if (!LoadRobloxMappings(error)) RobloxImportStatus = std::move(error);
		if (!State->RobloxImport->Analyse(path, RobloxClassMap, RobloxMappings)) {
			RobloxImportStatus = "another Roblox import is still running";
			return false;
		}
		RobloxImportPath = path.string();
		RobloxImportStatus.clear();
		return true;
	}

	bool Editor::BeginRobloxImport() {
		if (Universe == nullptr || RobloxImportModel == nullptr) return false;
		RobloxImportOptions options;
		options.DisableScripts = RobloxImportDisableScripts;
		options.ConvertTerrain = RobloxImportConvertTerrain;
		options.RobloxAssets = std::filesystem::path(RobloxAssetsFolder);
		engine::world::WorldSettings settings;
		const std::string stem = std::filesystem::path(RobloxImportPath).stem().string();
		settings.Name = engine::core::Name(stem.empty() ? "Roblox Place" : stem);
		settings.TickRate = Settings.TickRate;
		if (!State->RobloxImport->Build(
				RobloxImportModel, RobloxMappings, RobloxClassMap, std::move(options), settings
			)) {
			return false;
		}
		RobloxImportStatus.clear();
		return true;
	}

	bool Editor::RobloxImportInProgress() const {
		return State->RobloxImport->Running();
	}

	void Editor::CancelRobloxImport() {
		State->RobloxImport->Cancel();
	}

	bool Editor::LoadRobloxMappings(std::string &error) {
		if (RobloxMappingsLoaded) return true;
		RobloxMappingsLoaded = true;
		const bool assets = LoadRobloxAssetMappings(RobloxMappings, error);
		return LoadRobloxClassMappings(RobloxClassMap, error) && assets;
	}

	void Editor::PumpRobloxImport() {
		// A finished world waits for a moment when the universe may take it.
		if (WorldLifecycleBlocked()) return;
		RobloxImportJob &job = *State->RobloxImport;
		if (!job.Poll()) return;
		if (job.Stopped()) {
			RobloxImportStatus = "stopped, nothing was imported";
			return;
		}
		if (!job.Failure().empty()) {
			RobloxImportStatus = job.Failure();
			Say("Roblox import failed: " + RobloxImportStatus, engine::core::LogLevel::Error);
			return;
		}
		if (const auto place = job.TakeAnalysis()) {
			if (place->Model != RobloxImportModel) {
				job.Release(std::exchange(RobloxImportModel, place->Model));
				RobloxImportApplied = false;
				RobloxSelectedScript = -1;
				RobloxRojoBrowsePath = std::filesystem::path(RobloxImportPath).parent_path().string();
			}
			RobloxAnalysis = std::move(place->Analysis);
			RobloxChoices = std::move(place->Choices);
			RobloxRojoScripts = std::move(place->Scripts);
			RobloxImportStatus = "analysis complete";
		} else if (const auto built = job.TakeBuilt()) {
			InstallRobloxPlace(*built);
		}
	}

	void Editor::InstallRobloxPlace(RobloxBuiltPlace &built) {
		// Named after the place file, numbered when the name is taken.
		const std::string base(built.World->Name().Text());
		std::string name = base;
		for (size_t number = 2; Universe->Find(engine::core::Name(name)).IsValid(); number++)
			name = base + " " + std::to_string(number);

		const WorldId world = Universe->Install(std::move(built.World), engine::core::Name(name));
		if (!world.IsValid()) {
			RobloxImportStatus = "could not add a world for the place";
			Say(RobloxImportStatus, engine::core::LogLevel::Error);
			return;
		}
		PrepareWorldIn(world);
		InstanceCounts.clear();
		RobloxImportApplied = true;
		MarkModified();
		Touch(world);
		PendingActivate = world;

		// The view the place was saved with, or one that shows what is in it.
		if (built.Camera) {
			const engine::core::Vector3 angles = built.Camera->ToAngles();
			ViewportCameraPose current{CameraFrame, CameraYaw, CameraPitch};
			CameraMemory.Use(world, current);
			CameraMemory.Place(world, {*built.Camera, angles.Y, angles.X});
			CameraFrame = *built.Camera;
			CameraYaw = angles.Y;
			CameraPitch = angles.X;
		} else {
			PendingFrame.push_back(world);
		}

		const RobloxImportResult &report = built.Report;
		RobloxImportStatus =
			"imported into new world '" + name + "': " + std::to_string(report.Instances) + " instances, " +
			std::to_string(report.Scripts) + " scripts staged, " + std::to_string(report.DisabledScripts) +
			" scripts disabled, " + std::to_string(report.Properties) + " properties applied, " +
			std::to_string(report.FolderFallbackClasses.size()) + " fallback class groups, " +
			std::to_string(report.Substitutions.size()) + " approximated class groups, " +
			std::to_string(report.SkippedProperties.size()) + " skipped property groups, " +
			std::to_string(report.TerrainTriangles + report.TerrainWaterTriangles) + " terrain triangles";
		for (const std::string &note : report.Notes) {
			RobloxImportStatus += "; " + note;
		}
		Say("imported '" + name + "' from " + RobloxImportPath);
	}

	void Editor::DrawRobloxImport() {
		if (!ShowRobloxImport) {
			return;
		}
		if (!BeginPanel("Roblox Import", &ShowRobloxImport)) {
			ImGui::End();
			return;
		}

		if (std::string error; !LoadRobloxMappings(error)) RobloxImportStatus = std::move(error);

		RobloxImportJob &job = *State->RobloxImport;
		ImGui::BeginDisabled(job.Running());
		if (ImGui::Button("Open Roblox file...")) {
			ImGui::OpenPopup("Analyze Roblox File");
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		if (RobloxImportPath.empty()) {
			ImGui::TextDisabled(".rbxl, .rbxm, .rbxlx, or .rbxmx");
		} else {
			ImGui::TextUnformatted(RobloxImportPath.c_str());
		}

		static const std::vector<std::string> extensions{".rbxl", ".rbxm", ".rbxlx", ".rbxmx"};
		if (engine::ui::FilePrompt("Analyze Roblox File", RobloxImportPath, "Analyze", extensions, true)) {
			(void)BeginRobloxAnalysis(RobloxImportPath);
		}

		if (job.Running()) {
			ImGui::ProgressBar(job.Fraction(), ImVec2(engine::ui::Scaled(260.0f), 0.0f));
			ImGui::SameLine();
			if (ImGui::Button("Cancel")) job.Cancel();
			ImGui::SameLine();
			ImGui::TextUnformatted(job.Stopped() ? "stopping" : Describe(job.Stage()));
		} else if (!RobloxImportStatus.empty()) {
			ImGui::TextWrapped("%s", RobloxImportStatus.c_str());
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
		const bool mayImport = Universe != nullptr && !RobloxImportApplied && !job.Running();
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
			(void)BeginRobloxImport();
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
					// The row whose list is open is made wherever it is, or its list would close.
					const ImGuiID choosingId = ImGui::GetID("##choosing");
					const int choosing = ImGui::GetStateStorage()->GetInt(choosingId, -1);
					ImGuiListClipper clipper;
					const auto rowCount = static_cast<int>(RobloxAnalysis.MissingClasses.size());
					clipper.Begin(rowCount);
					if (choosing >= 0 && choosing < rowCount) clipper.IncludeItemByIndex(choosing);
					while (clipper.Step()) {
						for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; index++) {
							const RobloxClassGap &gap =
								RobloxAnalysis.MissingClasses[static_cast<size_t>(index)];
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
								ImGui::GetStateStorage()->SetInt(choosingId, index);
							}
							if (ImGui::BeginPopup("Choose Engine Class")) {
								if (const engine::ecs::ClassId chosen =
										DrawClassPicker("roblox-import-class");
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
					}
					ImGui::EndTable();
				}
				if (!changedSource.empty() && !job.Running()) {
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
					(void)job.Analyse(RobloxImportModel, RobloxClassMap, RobloxMappings);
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
					ImGuiListClipper clipper;
					clipper.Begin(static_cast<int>(gaps.size()));
					while (clipper.Step()) {
						for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; index++) {
							const RobloxPropertyGap &gap = gaps[static_cast<size_t>(index)];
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
						ImGuiListClipper clipper;
						clipper.Begin(static_cast<int>(RobloxAnalysis.Substitutions.size()));
						while (clipper.Step()) {
							for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; index++) {
								const RobloxClassSubstitution &substitution =
									RobloxAnalysis.Substitutions[static_cast<size_t>(index)];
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
					// Only the rows in sight are made, so which rows the filter keeps comes first.
					const std::string_view filter(RobloxImportFilter);
					std::vector<size_t> kept;
					for (size_t index = 0; !filter.empty() && index < RobloxChoices.size(); index++) {
						const RobloxAssetChoice &choice = RobloxChoices[index];
						if (ContainsFolded(choice.Identifier, filter) ||
							ContainsFolded(choice.SourceUri, filter) ||
							ContainsFolded(Describe(choice.Kind), filter) ||
							ContainsFolded(choice.LocalAsset, filter))
							kept.push_back(index);
					}
					ImGuiListClipper clipper;
					clipper.Begin(static_cast<int>(filter.empty() ? RobloxChoices.size() : kept.size()));
					while (clipper.Step()) {
						for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++) {
							const auto at = static_cast<size_t>(row);
							RobloxAssetChoice &choice = RobloxChoices[filter.empty() ? at : kept[at]];
							ImGui::PushID(choice.Identifier.c_str());
							ImGui::TableNextRow();
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(choice.Identifier.c_str());
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(Describe(choice.Kind));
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
