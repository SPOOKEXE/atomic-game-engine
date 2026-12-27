#include "EditorState.hpp"

#include <engine/graph/ExecutionPlan.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineProfile.hpp>
#include <engine/graph/Schedule.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/RaytraceOptions.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/NodeGraphPainter.hpp>
#include <engine/ui/Theme.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <functional>
#include <imgui.h>
#include <string_view>
#include <studio/Editor.hpp>
#include <studio/RenderPipelineGraph.hpp>

namespace studio {

	namespace {
		bool ContainsInsensitive(std::string text, std::string wanted) {
			for (char &letter : text) {
				letter = static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
			}
			for (char &letter : wanted) {
				letter = static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
			}
			return text.find(wanted) != std::string::npos;
		}

		std::string RequirementsText(const engine::graph::NodeRequirements &needs) {
			std::string text;
			const auto append = [&text](std::string_view name) {
				if (!text.empty()) {
					text += ", ";
				}
				text += name;
			};
			if (needs.Compute) {
				append("compute");
			}
			if (needs.StorageTextures) {
				append("storage image");
			}
			if (needs.IndirectDraws) {
				append("indirect draw");
			}
			for (const engine::graph::ResourceFormat format : needs.Formats) {
				append(engine::graph::Describe(format));
			}
			if (needs.TimestampsUseful) {
				append("timestamps optional");
			}
			return text.empty() ? "none" : text;
		}

	}

	void Editor::DrawRenderPipeline() {
		if (!ShowRenderPipeline) return;
		// A hidden dock tab makes Begin return false. Keep every preview evaluation,
		// graph build, texture lookup, and GPU refresh below this gate.
		if (!BeginPanel("Render Pipeline", &ShowRenderPipeline, ImGuiWindowFlags_MenuBar)) {
			ImGui::End();
			return;
		}

		PrepareRenderPipelineCanvas();
		State->RenderPipelineFrames.Read(RenderPipelineInstalledName);
		if (RenderPipelineNeedsLoad(RenderPipelineTriedWorld, Active.Index)) {
			LoadRenderPipeline(Active, {});
		}
		FollowRenderPipeline();
		RenderPipelineWorkspace &pipelines = State->RenderPipelines;

		DrawRenderPipelineMenus();
		DrawRenderPipelineNaming();

		const float side = engine::ui::Scaled(280.0f);
		const ImVec2 room = ImGui::GetContentRegionAvail();
		if (ImGui::BeginChild("##render-pipeline-canvas", ImVec2(std::max(room.x - side, side), room.y))) {
			DrawRenderPipelinePreviews();
			const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
			RenderPipelineCanvas->SetViewport({canvasSize.x, canvasSize.y});
			// A loaded graph opens readable; the Fit menu item fits it whole.
			if (RenderPipelineFrameWanted) {
				RenderPipelineCanvas->Frame(engine::angview::READABLE_ZOOM);
				RenderPipelineFrameWanted = false;
			}
			engine::ui::NodeGraphCanvas(
				"##render-pipeline-graph", *RenderPipelineCanvas, {0.0f, 0.0f}, [this](uint64_t handle) {
					const auto found = RenderPipelinePreviewTextures.find(handle);
					return found == RenderPipelinePreviewTextures.end()
							   ? ImTextureID{}
							   : reinterpret_cast<ImTextureID>(found->second);
				}
			);
			std::vector<engine::ang::EditRecord> records = RenderPipelineCanvas->TakeEdits();
			if (!records.empty()) {
				pipelines.Record(std::move(records));
				RenderPipelineEditing.clear();
			}
			const engine::angview::Hit &hovered = RenderPipelineCanvas->Hovered();
			if (hovered.Kind == engine::angview::HitKind::Node && ImGui::IsItemHovered() &&
				ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
				const engine::ang::NodeInstance *node = pipelines.Canvas().FindNode(hovered.Node);
				if (node != nullptr && RenderCompositeGraph(node->Def).IsValid())
					pipelines.Enter(std::string(hovered.Node));
			}
		}
		ImGui::EndChild();

		ImGui::SameLine();
		if (ImGui::BeginChild("##render-pipeline-side", ImVec2(0.0f, room.y), ImGuiChildFlags_Borders)) {
			// The tabs scroll and the status line under them does not, so a refusal is
			// always in view.
			const float line = ImGui::GetStyle().ItemSpacing.y;
			const float status =
				ImGui::CalcTextSize(
					pipelines.Status.c_str(), nullptr, false, ImGui::GetContentRegionAvail().x
				)
					.y +
				line * 3.0f;
			ImGui::BeginChild("##render-pipeline-tab", ImVec2(0.0f, -status));
			if (ImGui::BeginTabBar("##render-pipeline-tabs")) {
				if (ImGui::BeginTabItem("Add")) {
					DrawRenderPipelineLibrary();
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Node")) {
					DrawRenderPipelineInspector();
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Layers")) {
					DrawRenderPipelineLayers();
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Schedule")) {
					DrawRenderPipelineSchedule();
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Lighting")) {
					DrawRenderPipelineLighting();
					ImGui::EndTabItem();
				}
				ImGui::EndTabBar();
			}
			ImGui::EndChild();
			ImGui::Separator();
			ImGui::PushStyleColor(
				ImGuiCol_Text, pipelines.Refused() ? engine::ui::WarningColour() : engine::ui::MutedColour()
			);
			ImGui::TextWrapped("%s", pipelines.Status.c_str());
			ImGui::PopStyleColor();
		}
		ImGui::EndChild();

		// A valid gesture goes into the profile set immediately. Invalid and
		// half-wired states remain editable on the canvas and keep the last valid
		// documents installed.
		if (pipelines.Changed()) {
			SaveRenderPipeline();
		}
		ImGui::End();
	}

	void Editor::DrawRenderPipelineMenus() {
		if (!ImGui::BeginMenuBar()) return;
		RenderPipelineWorkspace &pipelines = State->RenderPipelines;
		const engine::core::Name root =
			pipelines.Path().empty() ? engine::core::Name{} : pipelines.Path().front().Document;
		if (ImGui::BeginMenu("Profile")) {
			for (const engine::core::Name name : engine::graph::FrameNames(RenderingProfiles)) {
				if (ImGui::MenuItem(std::string(name.Text()).c_str(), nullptr, name == root)) {
					LoadRenderPipeline(Active, name);
				}
			}
			for (const engine::core::Name name : engine::graph::BuiltinFrames()) {
				if (RenderingProfiles.Find(name) == nullptr &&
					ImGui::MenuItem(std::string(name.Text()).c_str(), "built-in", name == root)) {
					LoadRenderPipeline(Active, name);
				}
			}
			ImGui::Separator();
			if (ImGui::BeginMenu("Subsystems")) {
				engine::core::Name opened;
				for (const RenderPipelineSubgraph &graph : pipelines.Catalogue().Subgraphs()) {
					if (ImGui::MenuItem(
							std::string(graph.Graph.Text()).c_str(),
							graph.BuiltIn ? "built-in" : nullptr,
							graph.Graph == root
						)) {
						opened = graph.Graph;
					}
				}
				if (opened.IsValid()) LoadRenderPipeline(Active, opened);
				ImGui::EndMenu();
			}
			ImGui::Separator();
			if (ImGui::MenuItem("New Profile...")) {
				State->RenderPipelineNamed = RenderPipelineNaming::NewProfile;
			}
			// A refused canvas has no document the copy could be made from.
			if (ImGui::MenuItem(
					"Save As...", nullptr, false, pipelines.Shown().IsValid() && !pipelines.Refused()
				)) {
				State->RenderPipelineNamed = RenderPipelineNaming::SaveAs;
			}
			ImGui::EndMenu();
		}

		ImGui::BeginDisabled(!pipelines.Refused());
		if (ImGui::MenuItem("Save")) {
			SaveRenderPipeline();
		}
		ImGui::EndDisabled();
		if (ImGui::BeginMenu("Edit")) {
			const std::vector<std::string> &selection = RenderPipelineCanvas->Selection();
			const engine::ang::NodeInstance *single =
				selection.size() == 1 ? pipelines.Canvas().FindNode(selection.front()) : nullptr;
			if (ImGui::MenuItem("Undo", nullptr, false, pipelines.CanUndo())) {
				UndoRenderPipeline();
			}
			if (ImGui::MenuItem("Redo", nullptr, false, pipelines.CanRedo())) {
				RedoRenderPipeline();
			}
			ImGui::Separator();
			if (ImGui::MenuItem("Group Selection", nullptr, false, !selection.empty())) {
				RenderPipelineCanvas->GroupSelection("group");
			}
			if (ImGui::MenuItem("Make Subsystem...", nullptr, false, !selection.empty())) {
				State->RenderPipelineNamed = RenderPipelineNaming::MakeSubsystem;
			}
			if (ImGui::MenuItem(
					"Expand", nullptr, false, single != nullptr && RenderCompositeGraph(single->Def).IsValid()
				)) {
				pipelines.Expand(std::string(single->Id));
			}
			if (ImGui::MenuItem("Revert to Built-in", nullptr, false, pipelines.ShowsCopy())) {
				RevertRenderPipeline(pipelines.Shown());
			}
			ImGui::EndMenu();
		}
		if (ImGui::MenuItem("Fit")) {
			RenderPipelineCanvas->Frame();
		}
		ImGui::Separator();
		ImGui::TextUnformatted("Preview");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(engine::ui::Scaled(90.0f));
		if (ImGui::SliderFloat(
				"##render-pipeline-preview-fps", &RenderPipelinePreviewFps, 1.0f, 60.0f, "%.0f fps"
			)) {
			RenderPipelinePreviewNext = 0.0;
		}
		ImGui::Separator();

		// Where the canvas is: the document that was opened, then each composite on
		// the way down.
		const size_t depth = pipelines.Path().size();
		if (ImGui::MenuItem("Back", nullptr, false, depth > 1)) {
			pipelines.Leave(depth - 2);
		}
		std::optional<size_t> wanted;
		for (size_t level = 0; level < pipelines.Path().size(); level++) {
			const RenderPipelineWorkspace::Level &at = pipelines.Path()[level];
			if (level > 0) ImGui::TextDisabled("/");
			const std::string label((level == 0 ? at.Document : at.Composite).Text());
			ImGui::PushID(static_cast<int>(level));
			if (ImGui::MenuItem(label.c_str(), nullptr, false, level + 1 < pipelines.Path().size()))
				wanted = level;
			if (level > 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("%s", std::string(at.Document.Text()).c_str());
			ImGui::PopID();
		}
		if (wanted.has_value()) pipelines.Leave(*wanted);
		if (pipelines.ShowsBuiltin()) ImGui::TextDisabled("built-in");
		if (pipelines.ShowsCopy()) ImGui::TextDisabled("copy of built-in");
		if (pipelines.Refused()) ImGui::TextDisabled("modified");
		ImGui::EndMenuBar();
	}

	void Editor::DrawRenderPipelineNaming() {
		RenderPipelineNaming &naming = State->RenderPipelineNamed;
		if (naming == RenderPipelineNaming::None) return;
		constexpr const char *DIALOG = "Name##render-pipeline-name";
		if (!ImGui::IsPopupOpen(DIALOG)) {
			RenderPipelineNewName[0] = '\0';
			State->RenderPipelineNameRefused = false;
			ImGui::OpenPopup(DIALOG);
		}
		if (!ImGui::BeginPopupModal(DIALOG, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;

		RenderPipelineWorkspace &pipelines = State->RenderPipelines;
		ImGui::TextUnformatted(
			naming == RenderPipelineNaming::NewProfile ? "New profile"
			: naming == RenderPipelineNaming::SaveAs   ? "Save a copy as"
													   : "New subsystem from the selected passes"
		);
		ImGui::SetNextItemWidth(engine::ui::Scaled(280.0f));
		if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
		const bool entered = ImGui::InputText(
			"Name", RenderPipelineNewName, sizeof(RenderPipelineNewName), ImGuiInputTextFlags_EnterReturnsTrue
		);
		const bool empty = RenderPipelineNewName[0] == '\0';
		const engine::core::Name name =
			empty ? engine::core::Name{} : engine::core::Name(RenderPipelineNewName);
		const bool taken = !empty && (pipelines.Documents().Find(name) != nullptr ||
									  engine::graph::BuiltinDocument(name) != nullptr);
		if (taken) ImGui::TextDisabled("There is already a pipeline with this name.");
		ImGui::BeginDisabled(empty || taken);
		if (ImGui::Button("Create") || (entered && !empty && !taken)) {
			bool made = false;
			if (naming == RenderPipelineNaming::MakeSubsystem) {
				const std::vector<std::string> selection = RenderPipelineCanvas->Selection();
				made = pipelines.MakeSubsystem(selection, name);
			} else {
				const engine::graph::PipelineDocument document = naming == RenderPipelineNaming::NewProfile
																	 ? engine::graph::DefaultPbrDocument()
																	 : pipelines.Document();
				made = EditRenderingProfile(
					name, &document, "Create pipeline " + std::string(name.Text()), pipelines.Status
				);
				if (made) LoadRenderPipeline(Active, name);
			}
			State->RenderPipelineNameRefused = !made;
			if (made) {
				naming = RenderPipelineNaming::None;
				ImGui::CloseCurrentPopup();
			}
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		if (ImGui::Button("Cancel")) {
			naming = RenderPipelineNaming::None;
			ImGui::CloseCurrentPopup();
		}
		// The status line is behind the dialog.
		if (State->RenderPipelineNameRefused) {
			ImGui::PushTextWrapPos(engine::ui::Scaled(360.0f));
			ImGui::TextDisabled("%s", pipelines.Status.c_str());
			ImGui::PopTextWrapPos();
		}
		ImGui::EndPopup();
	}

	void Editor::DrawRenderPipelinePreviews() {
		RenderPipelineWorkspace &pipelines = State->RenderPipelines;
		const double previewNow = Clock.Now();
		const bool refreshPreviews = previewNow >= RenderPipelinePreviewNext;
		if (refreshPreviews) {
			RenderPipelinePreviewNext = previewNow + 1.0 / std::max(RenderPipelinePreviewFps, 1.0f);
		}
		const auto renderedSlot = RenderPipelineRenderedSlots.find(RenderPipelineWorld.Index);
		const auto installedPipeline = PipelineSelected.find(RenderPipelineWorld.Index);
		const bool previewSourceReady = renderedSlot != RenderPipelineRenderedSlots.end() &&
										installedPipeline != PipelineSelected.end() &&
										installedPipeline->second == RenderPipelineInstalledName;
		// The rendered panel even while the installed name catches up, so a
		// lookup never jumps to another panel's previews for a frame.
		const size_t previewSlot =
			renderedSlot != RenderPipelineRenderedSlots.end() ? renderedSlot->second : 0;

		std::unordered_map<uint64_t, void *> textures;
		std::unordered_map<uint64_t, float> aspects;
		std::unordered_map<std::string, uint64_t> handles;
		const RenderPipelineTrace *trace = pipelines.Trace();
		uint64_t handle = 0;
		for (const engine::ang::NodeInstance &canvasNode : pipelines.Canvas().Nodes()) {
			// Handles are stable per node so the painter can resolve them every frame.
			handle++;
			if (trace == nullptr) break;
			const RenderPipelineNodeType type = pipelines.Catalogue().TypeOf(canvasNode);
			if (type.Pass == nullptr && type.Subgraph == nullptr) continue;
			// A composite has no settings, so it always shows what it makes.
			if (type.Pass != nullptr) {
				const engine::ang::Value enabled = RenderPipelineParam(canvasNode, "preview.enabled");
				if (enabled.Get<bool>() == nullptr || !*enabled.Get<bool>()) continue;
			}
			const engine::graph::ResourceDesc *resource =
				trace->Output(canvasNode.Id, RenderPipelinePreviewPort(type.Outputs));
			if (resource == nullptr) continue;
			if (refreshPreviews && previewSourceReady) {
				const engine::ang::Value reverse =
					RenderPipelineParam(canvasNode, "preview.reverse-spectrum");
				engine::render::RefreshResourcePreview(
					Renderer,
					RenderPipelineInstalledName,
					resource->Name,
					previewSlot,
					reverse.Get<bool>() != nullptr && *reverse.Get<bool>()
				);
			}
			void *texture =
				Renderer.ResourcePreviewTexture(RenderPipelineInstalledName, resource->Name, previewSlot);
			if (texture == nullptr) continue;
			handles[canvasNode.Id] = handle;
			textures[handle] = texture;
			aspects[handle] = engine::render::ResourcePreviewAspect(
				Renderer, RenderPipelineInstalledName, resource->Name, previewSlot
			);
		}
		if (refreshPreviews && trace != nullptr) {
			const uint32_t width = WorldTarget.IsValid() ? WorldTarget.Width : 1920;
			const uint32_t height = WorldTarget.IsValid() ? WorldTarget.Height : 1080;
			engine::graph::PipelineProfile profile =
				engine::graph::ProfilePipeline(trace->Graph, trace->Compiled, width, height);
			State->RenderPipelineFrames.Time(profile);
			engine::ang::Plan plan;
			engine::ang::RunReport report;
			engine::ang::RunTimeline timeline;
			RenderPipelineFeedback(
				pipelines.Canvas(),
				*trace,
				profile,
				State->RenderPipelineFrames.Nodes(),
				plan,
				report,
				timeline
			);
			RenderPipelineCanvas->SetRunReport(plan, report);
			RenderPipelineCanvas->SetTimeline(timeline);
		}
		// A picture appearing, leaving or changing shape changes node sizes.
		if (handles != RenderPipelinePreviewHandles || aspects != RenderPipelinePreviewAspects) {
			RenderPipelinePreviewHandles = std::move(handles);
			RenderPipelinePreviewAspects = std::move(aspects);
			RenderPipelineCanvas->VisualsChanged();
		}
		RenderPipelinePreviewTextures = std::move(textures);
	}

	void Editor::DrawRenderPipelineLibrary() {
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputTextWithHint(
			"##render-pipeline-filter", "filter passes", RenderPipelineFilter, sizeof(RenderPipelineFilter)
		);
		const std::string wanted = RenderPipelineFilter;

		if (!ImGui::BeginTable(
				"##render-pipeline-kinds", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp
			)) {
			return;
		}
		ImGui::TableSetupColumn("Pass", ImGuiTableColumnFlags_WidthStretch, 0.45f);
		ImGui::TableSetupColumn("Requirements", ImGuiTableColumnFlags_WidthStretch, 0.55f);
		ImGui::TableHeadersRow();

		const auto place = [this](const std::string &def) {
			const std::string made = State->RenderPipelines.Canvas().NewNodeId(def);
			const engine::core::Vector2 centre =
				RenderPipelineCanvas->ToGraph(RenderPipelineCanvas->Viewport() * 0.5f);
			if (ApplyRenderPipelineEdit(
					engine::ang::edit::AddNode{{.Id = made, .Def = def, .Position = centre}}
				)) {
				RenderPipelineCanvas->Select({made});
			}
		};
		for (const engine::graph::NodeKindSpec &spec : engine::graph::NodeCatalogue::All()) {
			const std::string title = spec.Label.empty() ? std::string(spec.Kind.Text()) : spec.Label;
			if (!wanted.empty() &&
				!ContainsInsensitive(
					title + " " + std::string(spec.Kind.Text()) + " " + spec.Summary, wanted
				)) {
				continue;
			}
			const engine::render::CapabilityCheck capability =
				engine::render::CheckCapabilities(Renderer.Capabilities(), spec.Needs);
			const std::string requirements = RequirementsText(spec.Needs);
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::PushID(static_cast<int>(spec.Kind.Id()));
			if (ImGui::Selectable(
					title.c_str(), false, capability.Accepted() ? 0 : ImGuiSelectableFlags_Disabled
				)) {
				place(std::string(RENDER_PASS_PREFIX) + std::string(spec.Kind.Text()));
			}
			if (ImGui::IsItemHovered()) {
				if (capability.Accepted()) {
					ImGui::SetTooltip("%s", spec.Summary.c_str());
				} else if (capability.Status == engine::render::CapabilityStatus::MissingFormat) {
					ImGui::SetTooltip(
						"%s: %s",
						engine::render::Describe(capability.Status),
						engine::graph::Describe(capability.Format)
					);
				} else {
					ImGui::SetTooltip("%s", engine::render::Describe(capability.Status));
				}
			}
			ImGui::TableSetColumnIndex(1);
			ImGui::TextDisabled("%s", requirements.c_str());
			ImGui::PopID();
		}
		for (const RenderPipelineSubgraph &graph : State->RenderPipelines.Catalogue().Subgraphs()) {
			const std::string title(graph.Graph.Text());
			if (!wanted.empty() && !ContainsInsensitive(title + " " + RENDER_SUBSYSTEM_CATEGORY, wanted))
				continue;
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::PushID(title.c_str());
			if (ImGui::Selectable(
					title.c_str(), false, graph.Error.empty() ? 0 : ImGuiSelectableFlags_Disabled
				)) {
				place(RenderCompositeType(graph.Graph));
			}
			if (!graph.Error.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("%s", graph.Error.c_str());
			ImGui::TableSetColumnIndex(1);
			ImGui::TextDisabled("%s", RENDER_SUBSYSTEM_CATEGORY);
			ImGui::PopID();
		}
		ImGui::EndTable();
	}

	void Editor::DrawRenderPipelineLighting() {
		if (Universe == nullptr || !Active.IsValid()) {
			ImGui::TextDisabled("no active world");
			return;
		}

		const engine::world::WorldSettings settings = Universe->SettingsOf(Active);
		ImGui::Text("World: %s", settings.Name.IsValid() ? settings.Name.Text().data() : "(unnamed)");
		ImGui::Separator();

		engine::core::Name selected;
		const char *current = settings.RenderingProfile.IsValid() ? settings.RenderingProfile.Text().data()
																  : "(renderer default)";
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::BeginCombo("Rendering Profile", current)) {
			for (const engine::core::Name name : engine::graph::FrameNames(RenderingProfiles)) {
				if (ImGui::Selectable(name.Text().data(), name == settings.RenderingProfile)) {
					selected = name;
				}
			}
			// Selecting one of the engine's needs no copy of it in the project.
			for (const engine::core::Name name : engine::graph::BuiltinFrames()) {
				if (RenderingProfiles.Find(name) != nullptr) continue;
				if (ImGui::Selectable(name.Text().data(), name == settings.RenderingProfile)) {
					selected = name;
				}
				ImGui::SameLine();
				ImGui::TextDisabled("built-in");
			}
			ImGui::EndCombo();
		}

		if (selected.IsValid() && selected != settings.RenderingProfile &&
			Universe->SetRenderingProfile(Active, selected) == engine::world::WorldStatus::Ok) {
			PipelineSelected.erase(Active.Index);
			MarkModified();
		}

		if (engine::graph::FindFrame(RenderingProfiles, settings.RenderingProfile) == nullptr) {
			ImGui::TextColored(
				ImVec4{0.95f, 0.75f, 0.35f, 1.0f},
				"The selected profile is missing. The renderer will use its fallback."
			);
		}

		engine::core::Name authored;
		bool traced = false;
		Universe->Enter(Active, [&](engine::ecs::Store &store) {
			authored = engine::scene::RenderingProfileOf(store);
			traced = engine::scene::RaytraceOptionsOf(store).has_value();
		});
		if (traced)
			ImGui::TextDisabled("RaytraceOptions under Lighting draws this world instead.");
		else if (authored.IsValid())
			ImGui::TextDisabled(
				"Lighting.RenderingProfile draws this world with %s instead.",
				std::string(authored.Text()).c_str()
			);

		if (ImGui::Button("Edit Rendering Profiles")) {
			LoadRenderPipeline(Active, settings.RenderingProfile);
		}
		ImGui::TextDisabled("Lighting values remain properties of this world's Lighting service.");
	}

}
