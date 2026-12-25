// The Material Graph panel: a `MaterialGraph`'s document as a node canvas, with
// the live preview, the materials that use it and the mistakes in it beside.
//
// The panel holds no copy of the truth. Each frame it reads the graph's text;
// when that is not what the canvas stands for, the canvas is read again, so undo,
// a script and another editor all work without telling it. An edit goes the other
// way: canvas to text to the graph's `Source` property.

#include "AssetPublication.hpp"
#include "EditorState.hpp"
#include "GraphParams.hpp"
#include "PartMaterials.hpp"

#include <engine/assets/LocalStore.hpp>
#include <engine/assets/Shader.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Chars.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/resources/ShaderBake.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/ui/Fields.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/NodeGraphPainter.hpp>
#include <engine/ui/Theme.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <array>
#include <assetc/ImageGraph.hpp>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <imgui.h>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <studio/Widgets.hpp>

namespace studio {
	namespace {
		namespace ang = engine::ang;
		using engine::core::Name;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::Store;

		std::string ParamText(const ang::NodeInstance &node, const ang::ParamDef &param) {
			const auto held = node.Params.find(param.Name);
			const ang::Value &value = held == node.Params.end() ? param.Default : held->second;
			const std::string *text = value.Get<std::string>();
			return text == nullptr ? std::string{} : *text;
		}

		void SetText(
			engine::angview::View &view, const std::string &node, std::string_view key, std::string text
		) {
			(void)view.Apply(
				ang::edit::SetParam{
					node, std::string(key), text.empty() ? ang::Value{} : ang::Value(std::move(text))
				}
			);
		}

		// The numbers of `1, 0.5`, or none when any of it is something else.
		std::vector<float> Numbers(std::string_view text) {
			std::vector<float> out;
			while (!text.empty()) {
				const size_t end = std::min(text.find(','), text.size());
				std::string_view word = text.substr(0, end);
				while (word.starts_with(' '))
					word.remove_prefix(1);
				while (word.ends_with(' '))
					word.remove_suffix(1);
				float value = 0.0f;
				const auto parsed = engine::core::FromChars(word.data(), word.data() + word.size(), value);
				if (parsed.ec != std::errc{} || parsed.ptr != word.data() + word.size()) return {};
				out.push_back(value);
				text.remove_prefix(std::min(end + 1, text.size()));
			}
			return out;
		}

		std::string NumberText(std::span<const float> values) {
			std::string out;
			for (const float value : values) {
				char text[32];
				std::snprintf(text, sizeof(text), "%.4g", static_cast<double>(value));
				out += (out.empty() ? "" : ", ") + std::string(text);
			}
			return out;
		}

		// A text box that answers once, when typing in it ends.
		std::optional<std::string> Typed(
			MaterialGraphPanel &panel, const std::string &field, const char *label, const std::string &text
		) {
			const bool editing = panel.DraftField == field;
			std::string shown = editing ? panel.Draft : text;
			ImGui::PushID(field.c_str());
			(void)engine::ui::TextField(label, shown);
			const bool finished = ImGui::IsItemDeactivatedAfterEdit();
			if (ImGui::IsItemActive()) {
				panel.DraftField = field;
				panel.Draft = shown;
			} else if (editing) {
				panel.DraftField.clear();
			}
			ImGui::PopID();
			return finished && shown != text ? std::optional(std::move(shown)) : std::nullopt;
		}

		// A value as its numbers. True while it is being dragged.
		bool DragNumbers(
			engine::angview::View &view,
			const std::string &node,
			const std::string &key,
			const char *label,
			std::vector<float> values
		) {
			bool changed = false;
			const int count = static_cast<int>(values.size());
			const ImGuiColorEditFlags flags = ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR;
			if (count == 3)
				changed = ImGui::ColorEdit3(label, values.data(), flags);
			else if (count == 4)
				changed = ImGui::ColorEdit4(label, values.data(), flags);
			else
				changed = ImGui::DragScalarN(
					label, ImGuiDataType_Float, values.data(), count, 0.01f, nullptr, nullptr, "%.4g"
				);
			if (changed) SetText(view, node, key, NumberText(values));
			return ImGui::IsItemActive();
		}

		// The selected node's settings. True while a value is being dragged.
		bool DrawNode(MaterialGraphPanel &panel, const ang::NodeInstance &selected) {
			// Copied: an edit below may move the graph's nodes.
			const ang::NodeInstance node = selected;
			engine::angview::View &view = *panel.View;
			const MaterialGraphScope &scope = *panel.Canvas.Scopes()[panel.Scope];
			const auto def = scope.Types.FindNode(node.Def);
			if (def == nullptr) {
				ImGui::TextDisabled("%s is not a node this graph knows", node.Def.c_str());
				return false;
			}
			ImGui::TextUnformatted(def->Label.c_str());
			bool held = false;
			for (const ang::ParamDef &param : def->Params) {
				const std::string text = ParamText(node, param), field = node.Id + "\n" + param.Name;
				const char *label = param.Label.empty() ? param.Name.c_str() : param.Label.c_str();
				const auto wire = std::ranges::find_if(scope.Nodes.Links(), [&](const ang::Link &link) {
					return link.ToNode == node.Id && link.ToPort == param.Name;
				});
				if (def->FindInput(param.Name) != nullptr && wire != scope.Nodes.Links().end()) {
					// A wired operand has only its swizzle to say.
					const std::string pick = param.Name + ".pick";
					const auto kept = node.Params.find(pick);
					const std::string *swizzle =
						kept == node.Params.end() ? nullptr : kept->second.Get<std::string>();
					if (const auto typed = Typed(
							panel,
							node.Id + "\n" + pick,
							(std::string(label) + " parts (xyzw)").c_str(),
							swizzle == nullptr ? std::string{} : *swizzle
						))
						SetText(view, node.Id, pick, *typed);
				} else if (param.Widget == "select") {
					ang::Value value(text);
					if (DrawGraphParam(param, value))
						SetText(view, node.Id, param.Name, *value.Get<std::string>());
				} else if (node.Def == MaterialGraphCanvas::OUTPUT && param.Name == "keyword") {
					if (ImGui::BeginCombo(label, text.empty() ? "always" : text.c_str())) {
						if (ImGui::Selectable("always", text.empty())) SetText(view, node.Id, param.Name, {});
						for (const ang::NodeInstance &other : scope.Nodes.Nodes()) {
							if (other.Def != MaterialGraphCanvas::KEYWORD) continue;
							const std::string keyword = MaterialGraphCanvas::Title(other);
							if (!keyword.empty() && ImGui::Selectable(keyword.c_str(), text == keyword)) {
								SetText(view, node.Id, param.Name, keyword);
								break;
							}
						}
						ImGui::EndCombo();
					}
				} else if (node.Def == MaterialGraphCanvas::PARAMETER && param.Name == "default") {
					// As many numbers as its type holds.
					const auto type = node.Params.find("type");
					const std::string *held_type =
						type == node.Params.end() ? nullptr : type->second.Get<std::string>();
					const size_t width = held_type == nullptr || *held_type == "float"
											 ? 1
											 : static_cast<size_t>(held_type->back() - '0');
					std::vector<float> values = Numbers(text);
					if (values.size() == 1) values.resize(width, values.front());
					values.resize(width, 0.0f);
					held = DragNumbers(view, node.Id, param.Name, label, values) || held;
				} else if (const std::vector<float> values = Numbers(text); values.size() == 1) {
					held = DragNumbers(view, node.Id, param.Name, label, values) || held;
				} else if (const auto typed = Typed(panel, field, label, text)) {
					SetText(
						view,
						node.Id,
						param.Name,
						param.Name == MaterialGraphCanvas::NAME ? MaterialGraphIdentifier(*typed) : *typed
					);
				}
			}
			if (const auto comment = node.Params.find(MaterialGraphCanvas::COMMENT);
				comment != node.Params.end())
				if (const std::string *text = comment->second.Get<std::string>())
					ImGui::TextDisabled("%s", text->c_str());
			return held;
		}

		// A function's name, result and arguments. True when it changed.
		bool DrawFunction(MaterialGraphPanel &panel) {
			MaterialGraphFunction function = panel.Canvas.Scopes()[panel.Scope]->Function;
			const std::array<const char *, 4> types{"float", "vec2", "vec3", "vec4"};
			bool changed = false;
			const auto type = [&](const char *label, std::string &held) {
				ImGui::SetNextItemWidth(engine::ui::Scaled(70.0f));
				if (!ImGui::BeginCombo(label, held.c_str())) return;
				for (const char *choice : types)
					if (ImGui::Selectable(choice, held == choice) && held != choice) {
						held = choice;
						changed = true;
					}
				ImGui::EndCombo();
			};
			ImGui::TextUnformatted("Function");
			if (const auto typed = Typed(panel, "function", "Name", function.Name)) {
				function.Name = MaterialGraphIdentifier(*typed);
				changed = true;
			}
			type("Returns", function.Type);
			for (size_t index = 0; index < function.Arguments.size(); ++index) {
				ImGui::PushID(static_cast<int>(index));
				type("##type", function.Arguments[index].first);
				ImGui::SameLine();
				ImGui::SetNextItemWidth(engine::ui::Scaled(110.0f));
				if (const auto typed = Typed(
						panel, "argument" + std::to_string(index), "##name", function.Arguments[index].second
					)) {
					function.Arguments[index].second = MaterialGraphIdentifier(*typed);
					changed = true;
				}
				ImGui::PopID();
			}
			ImGui::BeginDisabled(function.Arguments.size() >= engine::scene::MAX_GRAPH_ARGUMENTS);
			if (ImGui::Button("Add argument")) {
				function.Arguments.emplace_back("float", "a" + std::to_string(function.Arguments.size() + 1));
				changed = true;
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			ImGui::BeginDisabled(function.Arguments.empty());
			if (ImGui::Button("Remove last")) {
				function.Arguments.pop_back();
				changed = true;
			}
			ImGui::EndDisabled();
			if (changed && !panel.Canvas.SetFunction(panel.Scope, std::move(function))) {
				panel.Status = "names must differ, and hold letters, digits and _";
				return false;
			}
			return changed;
		}

		void ShowScope(MaterialGraphPanel &panel, size_t scope) {
			panel.Scope = scope < panel.Canvas.Scopes().size() ? scope : 0;
			MaterialGraphScope &shown = *panel.Canvas.Scopes()[panel.Scope];
			panel.View =
				std::make_unique<engine::angview::View>(shown.Nodes, shown.Types, MaterialGraphTheme());
			panel.View->NodeTitle = &MaterialGraphCanvas::Title;
			panel.FaultLog = "\n";
		}

		// Reads the document again, looking where the panel looked before.
		void Reload(MaterialGraphPanel &panel, Entity graph, uint64_t store, std::string text) {
			const bool same = panel.View != nullptr && panel.Graph == graph && panel.Store == store;
			const std::string function =
				same ? panel.Canvas.Scopes()[panel.Scope]->Function.Name : std::string{};
			const auto pan = same ? panel.View->Pan() : engine::core::Vector2{};
			const float zoom = same ? panel.View->Zoom() : 0.0f;
			const std::vector<std::string> selection =
				same ? panel.View->Selection() : std::vector<std::string>{};
			panel.View.reset();
			panel.Canvas.Load(text, panel.Library);
			panel.Graph = graph;
			panel.Store = store;
			panel.Text = std::move(text);
			panel.Before.reset();
			panel.DraftField.clear();
			size_t scope = 0;
			for (size_t index = 1; index < panel.Canvas.Scopes().size(); ++index)
				if (panel.Canvas.Scopes()[index]->Function.Name == function) scope = index;
			ShowScope(panel, scope);
			if (!same) return;
			panel.View->SetPanZoom(pan, zoom);
			panel.View->Select(selection);
		}

		// What the world's modules and other graphs offer this one.
		std::vector<MaterialGraphFunction> LibraryOf(Store &store, Entity graph) {
			std::vector<MaterialGraphFunction> out;
			std::vector<Entity> modules;
			store.Each<const engine::scene::ShaderSource>([&](Entity entity,
															  const engine::scene::ShaderSource &) {
				if (entity != graph) modules.push_back(entity);
			});
			std::ranges::sort(modules, {}, &Entity::Id);
			for (const Entity module : modules) {
				const auto *compiled = engine::scene::CompiledGraphOf(store, module);
				if (compiled == nullptr && !store.IsA(module, engine::scene::ShaderModuleClass())) continue;
				const auto offered = MaterialGraphModuleFunctions(
					store.InstanceNameOf(module).Text(),
					compiled != nullptr ? compiled->Functions
										: store.Get<engine::scene::ShaderSource>(module)->Code
				);
				out.insert(out.end(), offered.begin(), offered.end());
			}
			return out;
		}

		// Marks the nodes that are wrong, when what is wrong moved.
		void MarkFaults(MaterialGraphPanel &panel, const std::string &log, std::string_view name) {
			if (panel.FaultLog == log) return;
			panel.FaultLog = log;
			panel.Faults.clear();
			for (const engine::scene::GraphProblem &problem :
				 engine::scene::CompileMaterialGraph(panel.Text, name).Problems)
				panel.Faults.push_back({problem.Line, problem.Message});
			if (panel.Faults.empty()) panel.Faults = MaterialGraphFaultsOf(log, name);
			panel.View->ClearRunFeedback();
			for (const MaterialGraphFault &fault : panel.Faults)
				if (const auto *owner = panel.Canvas.OwnerOf(fault.Line);
					owner != nullptr && owner->Scope == panel.Scope && !owner->Node.empty())
					panel.View->SetStatus(
						owner->Node, {.Status = ang::NodeStatus::Failed, .Note = fault.Message}
					);
		}
	}

	std::vector<MaterialGraphFault> MaterialGraphFaultsOf(std::string_view log, std::string_view graph) {
		std::vector<MaterialGraphFault> out;
		const std::string mark = std::string(graph) + ":";
		for (size_t at = 0; at < log.size();) {
			const size_t end = std::min(log.find('\n', at), log.size());
			std::string_view line = log.substr(at, end - at);
			at = end + 1;
			if (!line.starts_with(mark)) continue;
			line.remove_prefix(mark.size());
			size_t number = 0;
			const auto parsed = std::from_chars(line.data(), line.data() + line.size(), number);
			if (parsed.ec != std::errc{} || parsed.ptr == line.data() + line.size() || *parsed.ptr != ':')
				continue;
			line.remove_prefix(static_cast<size_t>(parsed.ptr - line.data()) + 1);
			while (line.starts_with(' '))
				line.remove_prefix(1);
			out.push_back({number, std::string(line)});
		}
		return out;
	}

	void Editor::WriteMaterialGraph(std::string text, bool finished) {
		MaterialGraphPanel &panel = State->MaterialGraph;
		if (text == panel.Text && !(finished && panel.Before)) return;
		if (Commands == nullptr || AuthorityOf(MaterialPreviewWorld) != EditAuthority::Authoritative) {
			panel.Status = "this world cannot be edited here";
			panel.Graph = {};
			return;
		}
		engine::game::PropertyValue after;
		after.Type = engine::ecs::PropertyType::String;
		after.String = text;
		bool wrote = false;
		Universe->Enter(MaterialPreviewWorld, [&](Store &store) {
			if (store.Identity() != panel.Store || !store.Alive(panel.Graph)) return;
			const auto properties = store.PropertiesOf(panel.Graph);
			const auto source =
				std::ranges::find(properties, Name("Source"), &engine::ecs::PropertyDescriptor::Name);
			engine::game::PropertyValue before;
			if (source == properties.end() ||
				!engine::game::ReadProperty(store, panel.Graph, *source, before) ||
				!engine::game::WriteAuthoredProperty(store, panel.Graph, *source, after))
				return;
			if (!panel.Before) panel.Before = std::move(before);
			wrote = true;
		});
		if (!wrote) {
			panel.Status = "the graph refused the document";
			panel.Graph = {};
			return;
		}
		panel.Status.clear();
		panel.Text = std::move(text);
		panel.FaultLog = "\n";
		if (!finished) return;
		if (!engine::game::ValuesEqual(*panel.Before, after)) {
			const auto group = Commands->TryBeginRecording("Edit material graph");
			Commands->RecordProperty(
				MaterialPreviewWorld, panel.Graph, Name("Source"), *panel.Before, after, "Edit material graph"
			);
			if (group) Commands->FinishRecording(*group, FinishOperation::Commit);
			MarkModified();
		}
		panel.Before.reset();
	}

	bool Editor::BakeMaterialGraphAsset(std::string &status, bool toStore) {
		if (Commands == nullptr || AuthorityOf(MaterialPreviewWorld) != EditAuthority::Authoritative) {
			status = "this world cannot be edited here";
			return false;
		}
		std::string asset = MaterialGraphIdentifier(MaterialPreviewName.Text());
		if (asset.empty()) asset = "graph";
		asset += ".ashader";

		engine::render::ShaderBake baked;
		Universe->Enter(MaterialPreviewWorld, [&](Store &store) {
			engine::render::ShaderCompiler compiler;
			compiler.SetOptimise(true);
			baked = engine::render::BakeMaterialGraph(store, MaterialPreviewGraph, compiler);
		});
		if (!baked.Error.empty()) {
			status = "not baked: " + baked.Error;
			return false;
		}
		engine::core::ByteWriter bytes;
		if (!engine::assets::Shader::Write(bytes, baked.Data)) {
			status = "not baked: the shaders are too large for one asset";
			return false;
		}
		// The rename keeps the last good bake when this one cannot be written.
		const std::filesystem::path path = engine::assets::DefaultLocalPaths().Baked / asset;
		const bool written = toStore || !Content.MemoryOnly;
		if (written && !assetc::PublishImageGraphTexture(path, bytes.Bytes(), status)) return false;
		RegisterBakedAsset(bytes.Bytes(), asset);

		engine::game::PropertyValue before, after;
		after.Type = engine::ecs::PropertyType::Name;
		after.Name = Name(asset);
		Universe->Enter(MaterialPreviewWorld, [&](Store &store) {
			const auto properties = store.PropertiesOf(MaterialPreviewGraph);
			const auto property =
				std::ranges::find(properties, Name("BakedShader"), &engine::ecs::PropertyDescriptor::Name);
			if (property == properties.end() ||
				!engine::game::ReadProperty(store, MaterialPreviewGraph, *property, before) ||
				engine::game::ValuesEqual(before, after) ||
				!engine::game::WriteAuthoredProperty(store, MaterialPreviewGraph, *property, after))
				return;
			Commands->RecordProperty(
				MaterialPreviewWorld,
				MaterialPreviewGraph,
				Name("BakedShader"),
				before,
				after,
				"Bake material graph"
			);
			MarkModified();
		});
		status = "baked " + std::to_string(baked.Surfaces) + " of " + std::to_string(baked.Declared) +
				 " shaders into " + asset + (written ? "" : ", in memory only");
		ENGINE_INFO("material graph {}: {}", MaterialPreviewName.Text(), status);
		return true;
	}

	bool Editor::PublishMaterialGraph(const std::string &hexSeed, std::string &status) {
		if (hexSeed.empty()) {
			ShowAssets = true;
			status = "enter a signing key in Assets before publishing";
			return false;
		}
		// Checked first, so a wrong key leaves the store and the world as they were.
		if (!ReadAssetPublishingKey(hexSeed, Content, status)) return false;
		if (!BakeMaterialGraphAsset(status, true)) return false;
		const bool published = PublishAssets(hexSeed);
		status = AssetStatus;
		return published;
	}

	void Editor::DrawMaterialGraph() {
		if (!ShowMaterialGraph) return;
		if (!BeginPanel("Material Graph", &ShowMaterialGraph)) {
			ImGui::End();
			return;
		}
		ENGINE_PROFILE_CAT("material graph panel", engine::core::ProfileCategory::Interface);
		MaterialGraphPanel &panel = State->MaterialGraph;
		if (!UpdateMaterialPreview()) {
			ImGui::TextDisabled("Select a MaterialGraph, or a Material that uses one.");
			ImGui::End();
			return;
		}

		// --- read ---------------------------------------------------------------
		Universe->Enter(MaterialPreviewWorld, [&](Store &store) {
			const auto *source = store.Get<engine::scene::ShaderSource>(MaterialPreviewGraph);
			if (source == nullptr) return;
			bool stale = panel.View == nullptr || panel.Graph != MaterialPreviewGraph ||
						 panel.Store != store.Identity() || panel.Text != source->Code;
			if (const uint64_t stamp = engine::scene::ShaderModuleStamp(store);
				stale || stamp != panel.Modules) {
				panel.Modules = stamp;
				std::vector<MaterialGraphFunction> library = LibraryOf(store, MaterialPreviewGraph);
				stale = stale || library != panel.Library;
				panel.Library = std::move(library);
			}
			if (stale) Reload(panel, MaterialPreviewGraph, store.Identity(), source->Code);
		});
		if (panel.View == nullptr) {
			ImGui::End();
			return;
		}

		// --- what is shown, and functions -----------------------------------------
		bool changed = false;
		const std::string name(MaterialPreviewName.Text());
		ImGui::TextUnformatted(name.c_str());
		ImGui::SameLine();
		ImGui::SetNextItemWidth(engine::ui::Scaled(140.0f));
		const auto &scopes = panel.Canvas.Scopes();
		const auto title = [&](size_t index) {
			return index == 0 ? std::string("Surface") : scopes[index]->Function.Name;
		};
		if (ImGui::BeginCombo("##scope", title(panel.Scope).c_str())) {
			for (size_t index = 0; index < scopes.size(); ++index)
				if (ImGui::Selectable(title(index).c_str(), index == panel.Scope) && index != panel.Scope) {
					ShowScope(panel, index);
					break;
				}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		if (ImGui::Button("Add node")) {
			const auto area = panel.View->GraphArea();
			panel.View->OpenPalette(area.Centre());
		}
		ImGui::SameLine();
		ImGui::SetNextItemWidth(engine::ui::Scaled(110.0f));
		(void)TextField("##function", panel.NewFunction, "new function");
		ImGui::SameLine();
		if (ImGui::Button("Add function")) {
			if (panel.Canvas.AddFunction(MaterialGraphIdentifier(panel.NewFunction)) != nullptr) {
				panel.NewFunction.clear();
				ShowScope(panel, scopes.size() - 1);
				changed = true;
			} else {
				panel.Status = "a function needs a name of its own";
			}
		}
		if (panel.Scope != 0) {
			ImGui::SameLine();
			if (ImGui::Button("Remove function")) {
				const size_t gone = panel.Scope;
				// The view reads the scope that goes.
				panel.View.reset();
				panel.Canvas.RemoveFunction(gone);
				ShowScope(panel, 0);
				changed = true;
			}
		}
		if (!panel.Status.empty()) {
			ImGui::SameLine();
			ImGui::TextUnformatted(panel.Status.c_str());
		}

		// --- canvas -------------------------------------------------------------
		bool held = false;
		const float side = engine::ui::Scaled(280.0f);
		const ImVec2 room = ImGui::GetContentRegionAvail();
		if (ImGui::BeginChild("##canvas", ImVec2(std::max(room.x - side - 8.0f, room.x * 0.4f), 0.0f))) {
			const ImVec2 size = ImGui::GetContentRegionAvail();
			if (panel.View->Zoom() == 1.0f && panel.View->Pan() == engine::core::Vector2{}) {
				panel.View->SetViewport({size.x, size.y});
				panel.View->Frame(engine::angview::READABLE_ZOOM);
			}
			engine::ui::NodeGraphCanvas("##material-graph", *panel.View);
		}
		ImGui::EndChild();
		ImGui::SameLine();

		// --- preview, instances, node -------------------------------------------
		if (ImGui::BeginChild("##side", ImVec2(0.0f, 0.0f))) {
			MarkFaults(panel, MaterialPreviewError, name);
			if (!MaterialPreviewError.empty()) {
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
				if (panel.Faults.empty()) ImGui::TextWrapped("%s", MaterialPreviewError.c_str());
				for (size_t index = 0; index < panel.Faults.size(); ++index) {
					const MaterialGraphFault &fault = panel.Faults[index];
					const std::string row =
						std::to_string(fault.Line) + ": " + fault.Message + "##" + std::to_string(index);
					if (!ImGui::Selectable(row.c_str())) continue;
					// Copied: showing another scope reads the faults again.
					const auto *owner = panel.Canvas.OwnerOf(fault.Line);
					if (owner == nullptr) continue;
					const MaterialGraphCanvas::Owner at = *owner;
					if (at.Scope != panel.Scope) ShowScope(panel, at.Scope);
					if (!at.Node.empty()) panel.View->Select({at.Node});
					panel.View->SetViewport({room.x - side, room.y});
					panel.View->Frame(engine::angview::READABLE_ZOOM);
					break;
				}
				ImGui::PopStyleColor();
			}
			DrawMaterialPreviewPicture(engine::ui::Scaled(200.0f));

			ImGui::Text(
				"%zu of %zu shaders built", panel.Permutations.Used.size(), panel.Permutations.Declared
			);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip(
					"One for each set of keywords a Material turns on. The rest are not built."
				);
			ImGui::BeginDisabled(!MaterialPreviewError.empty());
			if (ImGui::Button("Bake")) (void)BakeMaterialGraphAsset(panel.Status);
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("Compiles the shaders in use, so a player's machine does not have to.");
			ImGui::SameLine();
			if (ImGui::Button("Bake and publish")) (void)PublishMaterialGraph(AssetSigningKey, panel.Status);
			ImGui::EndDisabled();
			ImGui::SameLine();
			const bool create = ImGui::Button("New instance");
			Entity chosen = NULL_ENTITY;
			for (size_t index = 0; index < panel.Instances.size(); ++index) {
				const auto &[instance, keywords] = panel.Instances[index];
				const std::string row = instance + (keywords.empty() ? "" : "  " + keywords) + "##instance" +
										std::to_string(index);
				if (ImGui::Selectable(row.c_str(), panel.Permutations.Materials[index] == panel.Material))
					chosen = panel.Permutations.Materials[index];
			}
			if (create && Commands != nullptr &&
				AuthorityOf(MaterialPreviewWorld) == EditAuthority::Authoritative) {
				const auto group = Commands->TryBeginRecording("New material instance");
				Universe->Enter(MaterialPreviewWorld, [&](Store &store) {
					const PartMaterialsFolder folder = EnsurePartMaterialsFolder(store);
					std::string label = name + " Material";
					for (size_t suffix = 2; store.FindFirstChild(folder.Folder, label) != NULL_ENTITY;
						 ++suffix)
						label = name + " Material " + std::to_string(suffix);
					chosen = store.CreateInstance(engine::scene::MaterialClass(), label);
					if (chosen == NULL_ENTITY) return;
					store.GetMutable<engine::scene::MaterialRef>(chosen)->Shader = MaterialPreviewName;
					(void)store.SetParent(chosen, folder.Folder);
					// A new folder's record already holds the Material.
					(void)Commands->Track(MaterialPreviewWorld, chosen);
					Commands->RecordCreate(
						store,
						MaterialPreviewWorld,
						folder.Created ? folder.Folder : chosen,
						"New material instance"
					);
				});
				if (group) Commands->FinishRecording(*group, FinishOperation::Commit);
				MarkModified();
			}
			// Its values are edited in Properties, by the names the graph gives them.
			if (chosen != NULL_ENTITY) Select(MaterialPreviewWorld, chosen, false);

			ImGui::Separator();
			ImGui::PushItemWidth(engine::ui::Scaled(150.0f));
			const std::vector<std::string> selection = panel.View->Selection();
			const ang::NodeInstance *node =
				selection.size() == 1 ? scopes[panel.Scope]->Nodes.FindNode(selection.front()) : nullptr;
			if (node != nullptr)
				held = DrawNode(panel, *node);
			else if (panel.Scope != 0 && DrawFunction(panel)) {
				panel.View->GraphChanged();
				changed = true;
			}
			ImGui::PopItemWidth();
		}
		ImGui::EndChild();
		ImGui::End();

		// --- write --------------------------------------------------------------
		changed = !panel.View->TakeEdits().empty() || changed;
		if (changed)
			WriteMaterialGraph(panel.Canvas.Save(), !held);
		else if (!held && panel.Before)
			WriteMaterialGraph(panel.Text, true);
	}
}
