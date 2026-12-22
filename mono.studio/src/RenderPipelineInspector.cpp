#include "EditorState.hpp"
#include "GraphParams.hpp"
#include "RenderPipelinePrecision.hpp"

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineProfile.hpp>
#include <engine/graph/Precision.hpp>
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
				engine::ang::Value value = RenderPipelineParam(*node, param.Name);
				ImGui::PushID(param.Name.c_str());
				ImGui::SetNextItemWidth(
					std::max(80.0f, ImGui::GetContentRegionAvail().x - engine::ui::Scaled(110.0f))
				);
				if (DrawGraphParam(param, value, param.Name == "source"))
					commit(param.Name, std::move(value));
				finished();
				ImGui::PopID();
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
