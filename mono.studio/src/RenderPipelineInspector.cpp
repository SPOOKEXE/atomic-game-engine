#include "EditorState.hpp"
#include "GraphParams.hpp"
#include "RenderPipelinePrecision.hpp"
#include "RenderPipelineRecursion.hpp"

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineProfile.hpp>
#include <engine/graph/Precision.hpp>
#include <engine/render/upscale/Upscaler.hpp>
#include <engine/ui/Metrics.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <imgui.h>
#include <studio/Editor.hpp>
#include <studio/RenderPipelineGraph.hpp>

namespace studio {

	namespace {
		bool IsImage(engine::graph::ResourceKind kind) {
			using engine::graph::ResourceKind;
			return kind == ResourceKind::Colour || kind == ResourceKind::Depth ||
				   kind == ResourceKind::Texture || kind == ResourceKind::Storage;
		}

		// Text input over a fixed buffer; true when the text changed this frame.
		bool EditText(const char *label, std::string &text, bool multiline) {
			std::array<char, 8192> buffer{};
			std::snprintf(buffer.data(), buffer.size(), "%s", text.c_str());
			const bool changed = multiline ? ImGui::InputTextMultiline(
												 label,
												 buffer.data(),
												 buffer.size(),
												 ImVec2(-1.0f, ImGui::GetTextLineHeight() * 8.0f)
											 )
										   : ImGui::InputText(label, buffer.data(), buffer.size());
			if (changed) text = buffer.data();
			return changed;
		}
	}

	void Editor::DrawRenderPipelineBoundary() {
		using engine::graph::ResourceFormat;
		using engine::graph::ResourceKind;
		RenderPipelineWorkspace &pipelines = State->RenderPipelines;
		ImGui::TextUnformatted(std::string(pipelines.Shown().Text()).c_str());
		for (const bool input : {true, false}) {
			ImGui::PushID(input ? "in" : "out");
			ImGui::SeparatorText(input ? "Inputs" : "Outputs");
			const std::vector<RenderPipelineBoundaryPort> ports = pipelines.Ports(input);
			const auto held = [&](engine::core::Name name) {
				return std::any_of(ports.begin(), ports.end(), [&](const RenderPipelineBoundaryPort &port) {
					return port.Name == name;
				});
			};
			for (size_t index = 0; index < ports.size(); index++) {
				RenderPipelineBoundaryPort port = ports[index];
				bool changed = false;
				ImGui::PushID(static_cast<int>(index));

				std::string text(port.Name.Text());
				ImGui::SetNextItemWidth(
					std::max(80.0f, ImGui::GetContentRegionAvail().x - engine::ui::Scaled(70.0f))
				);
				EditText("##name", text, false);
				if (ImGui::IsItemDeactivatedAfterEdit() && !text.empty() && text != port.Name.Text()) {
					port.Name = engine::core::Name(text);
					changed = true;
				}
				ImGui::SameLine();
				const bool removed = ImGui::SmallButton("Remove");

				const float half = ImGui::GetContentRegionAvail().x * 0.5f - engine::ui::Scaled(4.0f);
				ImGui::SetNextItemWidth(half);
				if (ImGui::BeginCombo("##kind", engine::graph::Describe(port.Kind))) {
					for (uint8_t value = 0; value <= static_cast<uint8_t>(ResourceKind::Entities); value++) {
						const ResourceKind kind = static_cast<ResourceKind>(value);
						if (ImGui::Selectable(engine::graph::Describe(kind), kind == port.Kind)) {
							port.Kind = kind;
							changed = true;
						}
					}
					ImGui::EndCombo();
				}
				// An output has the format of what is wired into it.
				if (input) {
					if (IsImage(port.Kind)) {
						ImGui::SameLine();
						ImGui::SetNextItemWidth(half);
						if (ImGui::BeginCombo("##format", engine::graph::Describe(port.Format))) {
							for (uint8_t value = 0;
								 value <= static_cast<uint8_t>(engine::graph::LAST_RESOURCE_FORMAT);
								 value++) {
								const ResourceFormat format = static_cast<ResourceFormat>(value);
								if (ImGui::Selectable(
										engine::graph::Describe(format), format == port.Format
									)) {
									port.Format = format;
									changed = true;
								}
							}
							ImGui::EndCombo();
						}
					}
					changed |= ImGui::Checkbox("Optional", &port.Optional);
				}
				ImGui::PopID();

				if (!removed && !changed) continue;
				if (removed)
					pipelines.RemovePort(input, ports[index].Name);
				else
					pipelines.ChangePort(input, ports[index].Name, port);
				RenderPipelineCanvas->GraphChanged();
				break;
			}
			if (ImGui::SmallButton(input ? "Add Input" : "Add Output")) {
				const std::string stem = input ? "input" : "output";
				std::string name = stem;
				for (int number = 2; held(engine::core::Name(name)); number++)
					name = stem + "-" + std::to_string(number);
				pipelines.AddPort(input, engine::core::Name(name));
				RenderPipelineCanvas->GraphChanged();
			}
			ImGui::PopID();
		}
		ImGui::SeparatorText("Parameters");
		const std::vector<RenderPipelineWorkspace::Exposed> parameters = pipelines.Parameters();
		if (parameters.empty()) ImGui::TextDisabled("Expose a setting from a pass to add one.");
		for (size_t index = 0; index < parameters.size(); index++) {
			const RenderPipelineWorkspace::Exposed &parameter = parameters[index];
			ImGui::PushID(static_cast<int>(index));
			std::string text(parameter.Name.Text());
			ImGui::SetNextItemWidth(
				std::max(80.0f, ImGui::GetContentRegionAvail().x - engine::ui::Scaled(70.0f))
			);
			EditText("##name", text, false);
			const bool renamed = ImGui::IsItemDeactivatedAfterEdit() && text != parameter.Name.Text();
			ImGui::SameLine();
			const bool removed = ImGui::SmallButton("Remove");
			ImGui::TextDisabled(
				"%s  %s",
				std::string(parameter.Node.Text()).c_str(),
				std::string(parameter.Setting.Text()).c_str()
			);
			ImGui::PopID();
			if (removed)
				pipelines.RemoveParameter(parameter.Name);
			else if (renamed)
				pipelines.RenameParameter(parameter.Name, engine::core::Name(text));
			if (removed || renamed) break;
		}

		ImGui::SeparatorText("Asset");
		const engine::core::Name shown = pipelines.Shown();
		for (const RenderPipelineSubgraph &graph : pipelines.Catalogue().Subgraphs())
			if (graph.Graph == shown)
				ImGui::Text(
					"version %u  %s", graph.Version, engine::graph::RevisionText(graph.Revision).c_str()
				);
		const bool published = engine::graph::IsPublishedName(shown);
		ImGui::BeginDisabled(published);
		if (ImGui::Button("Next Version")) pipelines.RaiseVersion();
		ImGui::SameLine();
		// What is published is what the set holds, not what a refusal held back.
		ImGui::BeginDisabled(pipelines.Refused() || pipelines.Changed());
		if (ImGui::Button("Publish")) {
			engine::core::Name made;
			if (PublishRenderPipeline(shown, made, pipelines.Status))
				pipelines.Status = "published " + std::string(made.Text());
		}
		ImGui::EndDisabled();
		ImGui::EndDisabled();
		if (published) ImGui::TextDisabled("Published. It never changes.");

		ImGui::SeparatorText("Used By");
		if (pipelines.Users().empty()) ImGui::TextDisabled("no frame");
		for (const engine::graph::SubgraphInstance &instance : pipelines.Users())
			ImGui::BulletText(
				"%s  %s",
				std::string(instance.Document.Text()).c_str(),
				std::string(instance.Path.Text()).c_str()
			);
		if (pipelines.ShowsCopy()) {
			ImGui::Spacing();
			if (ImGui::Button("Revert to Built-in")) RevertRenderPipeline(pipelines.Shown());
		}
	}

	void Editor::DrawRenderPipelineOutputs(const std::string &id) {
		const RenderPipelineWorkspace &pipelines = State->RenderPipelines;
		const engine::ang::NodeInstance *node = pipelines.Canvas().FindNode(id);
		if (node == nullptr) return;
		const RenderPipelineNodeType type = pipelines.Catalogue().TypeOf(*node);
		const RenderPipelineTrace *trace = pipelines.Trace();
		const RenderFormatCheck device = [this](engine::graph::ResourceFormat format) {
			engine::graph::NodeRequirements needs;
			needs.Formats = {format};
			const engine::render::CapabilityCheck check =
				engine::render::CheckCapabilities(Renderer.Capabilities(), needs);
			return check.Accepted() ? std::string()
									: std::string(engine::render::Describe(check.Status)) + ": " +
										  engine::graph::Describe(format);
		};
		std::optional<engine::ang::edit::SetParam> picked;
		const auto choose = [&](const std::string &setting,
								const std::vector<RenderPrecisionChoice> &choices) {
			const engine::ang::Value held = RenderPipelineParam(*node, setting);
			const std::string *word = held.Get<std::string>();
			const bool automatic = word == nullptr || word->empty() || *word == engine::graph::PRECISION_AUTO;
			ImGui::SetNextItemWidth(-1.0f);
			if (!ImGui::BeginCombo("##precision", automatic ? "default" : word->c_str())) return;
			if (ImGui::Selectable("default", automatic))
				picked = {id, setting, engine::ang::Value(std::string(engine::graph::PRECISION_AUTO))};
			for (const RenderPrecisionChoice &choice : choices) {
				const std::string label = choice.Word + "  " + engine::graph::Describe(choice.Format);
				ImGui::BeginDisabled(!choice.Refusal.empty());
				if (ImGui::Selectable(
						choice.Refusal.empty() ? label.c_str() : choice.Word.c_str(),
						!automatic && choice.Word == *word
					))
					picked = {id, setting, engine::ang::Value(choice.Word)};
				ImGui::EndDisabled();
				if (!choice.Refusal.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					ImGui::SetTooltip("%s", choice.Refusal.c_str());
			}
			ImGui::EndCombo();
		};

		// Every upscaler an author may know, with why some cannot be picked.
		if (type.Pass != nullptr && type.Pass->Kind == engine::core::Name("upscale")) {
			ImGui::SeparatorText("Upscalers");
			for (const engine::render::UpscaleMethod method : engine::render::UpscaleMethods()) {
				const engine::render::UpscalerCapability can =
					engine::render::UpscalerCapabilityOf(Renderer, method);
				ImGui::BeginDisabled(!can.Available);
				ImGui::BulletText(
					"%s  %s", engine::render::Describe(method), can.Available ? "" : "unavailable"
				);
				ImGui::EndDisabled();
				if (!can.Available && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					ImGui::SetTooltip("%s", can.Reason.c_str());
			}
		}

		ImGui::SeparatorText("Outputs");
		size_t adjustable = 0;
		for (const engine::graph::PortSpec &port : type.Outputs) {
			const std::string name(port.Name.Text());
			size_t consumers = 0;
			for (const engine::ang::Link &link : pipelines.Canvas().Links())
				consumers += link.FromNode == id && link.FromPort == name ? 1 : 0;
			const engine::graph::ResourceDesc *resource =
				trace == nullptr ? nullptr : trace->Output(id, name);
			const char *format = "";
			if (resource != nullptr && IsImage(resource->Kind))
				format = engine::graph::Describe(resource->Format);
			ImGui::BulletText(
				"%s  %s  %zu consumer%s", name.c_str(), format, consumers, consumers == 1 ? "" : "s"
			);
			const std::string setting =
				type.Pass == nullptr ? std::string() : RenderPrecisionSetting(*type.Pass, port);
			if (setting.empty()) continue;
			adjustable++;
			ImGui::PushID(name.c_str());
			choose(setting, RenderPrecisionChoices(port, device));
			ImGui::PopID();
		}
		if (adjustable > 1) {
			ImGui::TextUnformatted("All outputs");
			choose(std::string(engine::graph::PRECISION_SETTING), RenderPrecisionChoices(*type.Pass, device));
		}
		if (picked.has_value()) ApplyRenderPipelineEdit(*picked);
	}

	void Editor::DrawRenderPipelineRecursion(const std::string &id) {
		using engine::graph::RecursionSettingName;
		using engine::graph::RecursionSource;
		const RenderPipelineWorkspace &pipelines = State->RenderPipelines;
		const engine::ang::NodeInstance *node = pipelines.Canvas().FindNode(id);
		if (node == nullptr) return;
		const RenderPipelineNodeType type = pipelines.Catalogue().TypeOf(*node);
		const std::vector<RenderRecursionEdge> inside = pipelines.Trace() == nullptr
															? std::vector<RenderRecursionEdge>{}
															: RenderRecursionEdges(*pipelines.Trace(), id);
		const auto sources = type.Pass == nullptr ? std::span<const RecursionSource>{}
												  : engine::graph::RecursionSourcesOf(type.Pass->Kind);
		if (sources.empty() && inside.empty()) return;
		ImGui::SeparatorText("Inner Views");

		const auto commit = [&](const std::string &field, engine::ang::Value value) {
			const std::string editing = id + "\n" + field;
			const bool amend = RenderPipelineEditing == editing;
			if (ApplyRenderPipelineEdit(engine::ang::edit::SetParam{id, field, std::move(value)}, amend))
				RenderPipelineEditing = editing;
		};
		const auto finished = [&] {
			if (ImGui::IsItemDeactivated()) RenderPipelineEditing.clear();
		};
		const float width = std::max(80.0f, ImGui::GetContentRegionAvail().x - engine::ui::Scaled(110.0f));
		for (const RecursionSource source : sources) {
			const uint32_t deepest = engine::graph::MAX_RECURSION_DEPTH[static_cast<size_t>(source)];
			const auto held = [&](const char *part) {
				return RenderPipelineParam(*node, RecursionSettingName(source, part));
			};
			ImGui::PushID(static_cast<int>(source));
			ImGui::TextUnformatted(engine::graph::Describe(source));
			if (deepest != 0) {
				int depth = static_cast<int>(held("depth").AsNumber());
				const char *unset = source == RecursionSource::Mirror ? "the world's" : "no limit";
				ImGui::SetNextItemWidth(width);
				if (ImGui::SliderInt(
						"Depth", &depth, 0, static_cast<int>(deepest), depth == 0 ? unset : "%d"
					))
					commit(RecursionSettingName(source, "depth"), engine::ang::Value(double(depth)));
				finished();
			}
			float scale = static_cast<float>(held("scale").AsNumber());
			ImGui::SetNextItemWidth(width);
			if (ImGui::SliderFloat(
					"Scale per level", &scale, engine::graph::LEAST_RECURSION_SCALE, 1.0f, "%.3g"
				))
				commit(RecursionSettingName(source, "scale"), engine::ang::Value(double(scale)));
			finished();
			float budget = static_cast<float>(held("budget").AsNumber());
			ImGui::SetNextItemWidth(width);
			if (ImGui::DragFloat(
					"Budget, MP", &budget, 0.05f, 0.0f, 1000.0f, budget > 0.0f ? "%.2f" : "no limit"
				))
				commit(
					RecursionSettingName(source, "budget"),
					engine::ang::Value(double(std::clamp(budget, 0.0f, 1000.0f)))
				);
			finished();
			if (engine::graph::TakesRecursionGraph(source)) {
				const engine::ang::Value value = held("graph");
				const std::string *inner = value.Get<std::string>();
				const bool own = inner == nullptr || inner->empty();
				ImGui::SetNextItemWidth(width);
				if (ImGui::BeginCombo("Frame", own ? "the usual" : inner->c_str())) {
					std::optional<std::string> picked;
					if (ImGui::Selectable("the usual", own)) picked.emplace();
					for (const engine::core::Name frame : engine::graph::FrameNames(pipelines.Documents())) {
						const std::string name(frame.Text());
						if (ImGui::Selectable(name.c_str(), !own && name == *inner)) picked = name;
					}
					ImGui::EndCombo();
					if (picked.has_value())
						ApplyRenderPipelineEdit(
							engine::ang::edit::SetParam{
								id, RecursionSettingName(source, "graph"), engine::ang::Value(*picked)
							}
						);
				}
			}
			ImGui::PopID();
			node = pipelines.Canvas().FindNode(id);
			if (node == nullptr) return;
		}
		if (type.Pass == nullptr)
			for (const RenderRecursionEdge &edge : inside)
				ImGui::BulletText("%s", RenderRecursionLabel(edge).c_str());

		const auto capture = std::find_if(inside.begin(), inside.end(), [](const RenderRecursionEdge &edge) {
			return edge.Source == RecursionSource::Mirror;
		});
		if (capture == inside.end()) return;
		const RenderPipelineFrames::CaptureDepths depths =
			State->RenderPipelineFrames.Captures(capture->Node);
		if (depths.front().Views == 0) {
			ImGui::TextDisabled("no mirror drawn in the last frame");
			return;
		}
		if (!ImGui::BeginTable("##depths", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame))
			return;
		for (const char *heading : {"Depth", "Views", "Pixels", "GPU ms"})
			ImGui::TableSetupColumn(heading);
		ImGui::TableHeadersRow();
		for (size_t level = 0; level < depths.size() && depths[level].Views != 0; level++) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::Text("%zu", level + 1);
			ImGui::TableNextColumn();
			ImGui::Text("%llu", static_cast<unsigned long long>(depths[level].Views));
			ImGui::TableNextColumn();
			ImGui::Text("%llu", static_cast<unsigned long long>(depths[level].Pixels));
			ImGui::TableNextColumn();
			if (depths[level].Gpu > 0.0)
				ImGui::Text("%.3f", depths[level].Gpu);
			else
				ImGui::TextDisabled("unmeasured");
		}
		ImGui::EndTable();
	}

	void Editor::DrawRenderPipelineInspector() {
		RenderPipelineWorkspace &pipelines = State->RenderPipelines;
		const engine::ang::Graph &canvas = pipelines.Canvas();
		const std::vector<std::string> &selection = RenderPipelineCanvas->Selection();
		const engine::ang::NodeInstance *node =
			selection.size() == 1 ? canvas.FindNode(selection.front()) : nullptr;
		const bool boundary = node == nullptr ? selection.empty() && canvas.FindNode(RENDER_INPUTS) != nullptr
											  : IsRenderBoundary(node->Def);
		if (boundary) {
			DrawRenderPipelineBoundary();
			return;
		}
		if (node == nullptr) {
			ImGui::TextDisabled(selection.empty() ? "select a pass" : "multiple passes selected");
			return;
		}
		const std::string id = node->Id;
		const auto type = pipelines.Catalogue().Types().FindNode(node->Def);
		const RenderPipelineNodeType kind = pipelines.Catalogue().TypeOf(*node);
		const engine::core::Name composite = RenderCompositeGraph(node->Def);

		// One drag or typing run in a field is one undo step.
		const auto commit = [&](const std::string &field, engine::ang::Value value) {
			const std::string editing = id + "\n" + field;
			const bool amend = RenderPipelineEditing == editing;
			if (ApplyRenderPipelineEdit(engine::ang::edit::SetParam{id, field, std::move(value)}, amend)) {
				RenderPipelineEditing = editing;
			}
		};
		const auto finished = [&] {
			if (ImGui::IsItemDeactivated()) RenderPipelineEditing.clear();
		};

		std::string label = RenderPipelineLabel(*node);
		ImGui::SetNextItemWidth(-1.0f);
		if (EditText("##pass-name", label, false)) commit(RENDER_PIPELINE_LABEL, engine::ang::Value(label));
		finished();
		if (kind.Pass != nullptr) {
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextDisabled("%s", kind.Pass->Summary.c_str());
			ImGui::PopTextWrapPos();
		}
		if (composite.IsValid()) {
			ImGui::TextDisabled("%s", std::string(composite.Text()).c_str());
			if (ImGui::Button("Open")) {
				pipelines.Enter(id);
				return;
			}
			ImGui::SameLine();
			if (ImGui::Button("Expand")) {
				pipelines.Expand(id);
				return;
			}
			if (RenderingProfiles.Find(composite) != nullptr &&
				engine::graph::BuiltinSubgraph(composite) != nullptr) {
				ImGui::SameLine();
				if (ImGui::Button("Revert to Built-in")) {
					RevertRenderPipeline(composite);
					return;
				}
			}
			if (const std::vector<engine::core::Name> revisions = pipelines.RevisionsOf(composite);
				revisions.size() > 1) {
				ImGui::SetNextItemWidth(
					std::max(80.0f, ImGui::GetContentRegionAvail().x - engine::ui::Scaled(110.0f))
				);
				engine::core::Name picked;
				if (ImGui::BeginCombo("Revision", std::string(composite.Text()).c_str())) {
					for (const engine::core::Name revision : revisions)
						if (ImGui::Selectable(std::string(revision.Text()).c_str(), revision == composite))
							picked = revision;
					ImGui::EndCombo();
				}
				if (picked.IsValid() && picked != composite) {
					pipelines.UseRevision(id, picked);
					return;
				}
			}
			if (kind.Subgraph != nullptr)
				ImGui::TextDisabled(
					"version %u  %s",
					kind.Subgraph->Version,
					engine::graph::RevisionText(kind.Subgraph->Revision).c_str()
				);
			if (kind.Subgraph != nullptr && !kind.Subgraph->Error.empty())
				ImGui::TextWrapped("%s", kind.Subgraph->Error.c_str());
		}

		if (const engine::ang::Group *group = node->Group.empty() ? nullptr : canvas.FindGroup(node->Group)) {
			std::string title = group->Label;
			ImGui::SetNextItemWidth(engine::ui::Scaled(160.0f));
			if (EditText("Group", title, false)) {
				const std::string editing = id + "\ngroup";
				if (ApplyRenderPipelineEdit(
						engine::ang::edit::SetGroupLabel{group->Id, title}, RenderPipelineEditing == editing
					))
					RenderPipelineEditing = editing;
			}
			finished();
			ImGui::SameLine();
			if (ImGui::SmallButton("Ungroup")) {
				ApplyRenderPipelineEdit(engine::ang::edit::RemoveGroup{group->Id});
			}
			node = canvas.FindNode(id);
		}

		if (type != nullptr) {
			ImGui::SeparatorText("Settings");
			for (const engine::ang::ParamDef &param : type->Params) {
				// Shown beside the output each one is for.
				if (param.Name == engine::graph::PRECISION_SETTING ||
					param.Name.starts_with(engine::graph::PRECISION_PORT_SETTING))
					continue;
				// A pass has a section of its own for these; a composite shows what it exposes.
				if (kind.Pass != nullptr && param.Name.starts_with(engine::graph::RECURSION_SETTING))
					continue;
				const auto held = node->Params.find(param.Name);
				engine::ang::Value value = held == node->Params.end() ? param.Default : held->second;
				ImGui::PushID(param.Name.c_str());
				ImGui::SetNextItemWidth(
					std::max(80.0f, ImGui::GetContentRegionAvail().x - engine::ui::Scaled(110.0f))
				);
				if (DrawGraphParam(param, value, param.Name == "source"))
					commit(param.Name, std::move(value));
				finished();
				ImGui::PopID();
			}

			// Inside a subgraph a setting can be handed to whoever places it.
			if (canvas.FindNode(RENDER_INPUTS) != nullptr) {
				const std::string own = RenderPipelineLabel(*node);
				std::string exposed;
				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::BeginCombo("##expose", "Expose as parameter")) {
					for (const engine::ang::ParamDef &param : type->Params) {
						// These are the node's own and no line of a subgraph sets them.
						if (param.Name == "enabled" || param.Name == "scope" ||
							param.Name.starts_with("resource."))
							continue;
						const std::vector<RenderPipelineWorkspace::Exposed> parameters =
							pipelines.Parameters();
						const bool taken = std::any_of(
							parameters.begin(),
							parameters.end(),
							[&](const RenderPipelineWorkspace::Exposed &parameter) {
								return parameter.Node.Text() == own && parameter.Setting.Text() == param.Name;
							}
						);
						ImGui::BeginDisabled(taken);
						if (ImGui::Selectable(param.Name.c_str())) exposed = param.Name;
						ImGui::EndDisabled();
					}
					ImGui::EndCombo();
				}
				if (!exposed.empty()) {
					// A second node with the same setting gets a name of its own.
					const std::vector<RenderPipelineWorkspace::Exposed> parameters = pipelines.Parameters();
					const bool taken = std::any_of(
						parameters.begin(),
						parameters.end(),
						[&](const RenderPipelineWorkspace::Exposed &parameter) {
							return parameter.Name.Text() == exposed;
						}
					);
					pipelines.Expose(
						id,
						engine::core::Name(exposed),
						engine::core::Name(taken ? own + "." + exposed : exposed)
					);
					return;
				}
			}

			ImGui::SeparatorText("Inputs");
			for (const engine::ang::PortDef &port : type->Inputs) {
				const bool linked = std::any_of(
					canvas.Links().begin(), canvas.Links().end(), [&](const engine::ang::Link &link) {
						return link.ToNode == id && link.ToPort == port.Name;
					}
				);
				ImGui::BulletText("%s  %s", port.Name.c_str(), linked ? "connected" : "unwired");
			}
		}
		DrawRenderPipelineRecursion(id);
		DrawRenderPipelineOutputs(id);

		const RenderPipelineTrace *trace = pipelines.Trace();
		std::vector<engine::graph::NodeId> passes;
		if (trace != nullptr)
			if (const auto found = trace->Nodes.find(id); found != trace->Nodes.end()) passes = found->second;
		if (!passes.empty()) {
			ImGui::SeparatorText("Profile");
			double gpu = 0.0;
			double wall = 0.0;
			for (const engine::graph::NodeId value : passes) {
				const engine::graph::Node *renderNode = trace->Graph.Find(value);
				engine::graph::ProfilePass pass{value, renderNode->Name, renderNode->Kind};
				State->RenderPipelineFrames.Time(pass);
				gpu += pass.Elapsed;
				wall += pass.Wall;
			}
			if (passes.size() > 1) ImGui::Text("%zu passes", passes.size());
			if (gpu > 0.0)
				ImGui::Text("GPU %.3f ms, wall %.3f ms", gpu / 1000.0, wall / 1000.0);
			else
				ImGui::TextDisabled(
					Renderer.Timed() ? "GPU pending, wall %.3f ms" : "GPU unavailable, wall %.3f ms",
					wall / 1000.0
				);
			const uint32_t width = WorldTarget.IsValid() ? WorldTarget.Width : 1920;
			const uint32_t height = WorldTarget.IsValid() ? WorldTarget.Height : 1080;
			const engine::graph::PipelineProfile profile =
				engine::graph::ProfilePipeline(trace->Graph, trace->Compiled, width, height);
			for (const engine::graph::PortSpec &port : kind.Outputs) {
				const engine::graph::ResourceDesc *written = trace->Output(id, port.Name.Text());
				if (written == nullptr || !IsImage(written->Kind)) continue;
				for (const auto &resource : profile.Resources)
					if (resource.Name == written->Name)
						DrawProfileImage(resource.Name, resource.Width, resource.Height, 240.0f);
			}
		}
		ImGui::Spacing();
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextDisabled("Wires determine data order; box position does not.");
		ImGui::PopTextWrapPos();
	}
}
