#include "RenderPipelineLayers.hpp"

#include "EditorState.hpp"

#include <engine/graph/SubgraphAssets.hpp>
#include <engine/ui/Metrics.hpp>

#include <algorithm>
#include <array>
#include <imgui.h>
#include <optional>
#include <studio/Editor.hpp>

namespace studio {

	namespace {
		using engine::core::Name;
		using namespace engine::graph;
		namespace angview = engine::angview;

		std::string Text(Name name) {
			return std::string(name.Text());
		}

		// A combo over names. True when another one was picked.
		bool NameCombo(const char *label, const std::vector<Name> &names, Name &chosen) {
			bool changed = false;
			if (!ImGui::BeginCombo(label, Text(chosen).c_str())) return false;
			for (const Name name : names)
				if (ImGui::Selectable(Text(name).c_str(), name == chosen) && name != chosen) {
					chosen = name;
					changed = true;
				}
			ImGui::EndCombo();
			return changed;
		}
	}

	std::string RenderEffectPlaceLabel(const EffectPlace &place) {
		std::string label = Describe(place.Point);
		if (place.Anchor.IsValid() && !place.Anchor.Text().empty()) label += ' ' + Text(place.Anchor);
		return label;
	}

	RenderLayerCaptions RenderLayersOf(const PipelineDocument &document, const RenderPipelineNames &names) {
		RenderLayerCaptions captions;
		const std::vector<FrameLayer> layers = LayersOf(document);
		if (layers.empty()) return captions;
		std::unordered_map<uint32_t, std::string> byName;
		for (const FrameLayer &layer : layers) {
			const std::string caption = Text(layer.Name) + (layer.Hidden ? "  hidden" : "");
			for (const Name node : layer.Nodes)
				byName[node.Id()] = caption;
			for (const EffectPlace &effect : layer.Effects)
				byName[effect.Node.Id()] = caption + "  " + RenderEffectPlaceLabel(effect);
		}
		for (const auto &[id, name] : names.Nodes)
			if (const auto held = byName.find(name.Id()); held != byName.end())
				captions.emplace(id, held->second);
		return captions;
	}

	void PaintRenderLayers(
		angview::DrawList &list,
		const angview::Layout &layout,
		const angview::View &view,
		const RenderLayerCaptions &captions
	) {
		if (captions.empty()) return;
		const angview::Theme &theme = view.CurrentTheme();
		for (const angview::NodeLayout &node : layout.Nodes()) {
			const auto held = captions.find(node.Id);
			if (held == captions.end()) continue;
			angview::DrawCommand text;
			text.Kind = angview::DrawKind::Text;
			text.TextSize = std::max(8.0f, theme.FontSize * 0.85f * view.Zoom());
			text.A = view.ToView({node.Bounds.Min.X + 4.0f, node.Bounds.Max.Y + 3.0f});
			text.B = {(node.Bounds.Max.X - node.Bounds.Min.X - 8.0f) * view.Zoom(), 0.0f};
			text.Fill = theme.TextDim;
			text.Text = held->second;
			list.push_back(std::move(text));
		}
	}

	void Editor::DrawRenderPipelineLayers() {
		RenderPipelineWorkspace &pipelines = State->RenderPipelines;
		RenderPipelineLayerForm &form = State->RenderPipelineLayerEdit;
		const PipelineDocument &document = pipelines.Document();
		if (IsSubgraph(document)) {
			ImGui::TextWrapped("A subgraph has no layers. The frame that places it does.");
			return;
		}
		const std::vector<FrameLayer> layers = LayersOf(document);
		using Change = RenderPipelineWorkspace::LayerChange;
		// One at a time, after everything that reads `layers` is drawn.
		std::optional<std::pair<Change, std::string>> wanted;

		if (layers.empty()) {
			ImGui::TextWrapped(
				"This frame has no layers. A frame made of the built-in subsystems can be given the usual "
				"ones."
			);
			if (ImGui::Button("Add Layers"))
				wanted.emplace(
					[](PipelineDocument &changed, const PipelineSet &, std::string &error) {
						if (StateDefaultLayers(changed)) return true;
						error = "this frame is not made of the built-in subsystems in their usual order; add "
								"`layer` lines to its document where they belong";
						return false;
					},
					"added the usual layers"
				);
		}

		const auto select = [&](const std::vector<Name> &nodes) {
			std::vector<std::string> ids;
			for (const Name node : nodes)
				if (const std::string id = pipelines.CanvasNode(node); !id.empty()) ids.push_back(id);
			RenderPipelineCanvas->Select(std::move(ids));
		};

		if (!layers.empty() &&
			ImGui::BeginTable(
				"##render-pipeline-layers", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit
			)) {
			ImGui::TableSetupColumn("On", ImGuiTableColumnFlags_WidthFixed);
			ImGui::TableSetupColumn("Layer", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("Order", ImGuiTableColumnFlags_WidthFixed);
			ImGui::TableHeadersRow();
			for (size_t index = 0; index < layers.size(); ++index) {
				const FrameLayer &layer = layers[index];
				const Name name = layer.Name;
				const std::string title = Text(name);
				ImGui::PushID(static_cast<int>(name.Id()));
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				bool shown = !layer.Hidden;
				if (ImGui::Checkbox("##shown", &shown))
					wanted.emplace(
						[name, shown](PipelineDocument &changed, const PipelineSet &, std::string &error) {
							return HideLayer(changed, name, !shown, error);
						},
						(shown ? "shows layer \"" : "hid layer \"") + title + '"'
					);
				ImGui::TableNextColumn();
				if (ImGui::ArrowButton("##closed", layer.Closed ? ImGuiDir_Right : ImGuiDir_Down))
					wanted.emplace(
						[name, closed = !layer.Closed](
							PipelineDocument &changed, const PipelineSet &, std::string &error
						) { return CloseLayer(changed, name, closed, error); },
						(layer.Closed ? "opened layer \"" : "closed layer \"") + title + '"'
					);
				ImGui::SameLine();
				if (ImGui::Selectable(title.c_str(), form.Layer == name)) {
					form.Layer = name;
					form.Effect = {};
					std::vector<Name> nodes = layer.Nodes;
					for (const EffectPlace &effect : layer.Effects)
						nodes.push_back(effect.Node);
					select(nodes);
				}
				if (ImGui::IsItemHovered() && layer.Makes.IsValid())
					ImGui::SetTooltip(
						layer.Takes.IsValid() ? "%s to %s" : "%s%s",
						layer.Takes.IsValid() ? Text(layer.Takes).c_str() : "makes ",
						Text(layer.Makes).c_str()
					);
				ImGui::TableNextColumn();
				const auto move = [&](size_t to) {
					wanted.emplace(
						[name, to](PipelineDocument &changed, const PipelineSet &, std::string &error) {
							return MoveLayer(changed, name, to, error);
						},
						"moved layer \"" + title + '"'
					);
				};
				ImGui::BeginDisabled(index == 0);
				if (ImGui::ArrowButton("##up", ImGuiDir_Up)) move(index - 1);
				ImGui::EndDisabled();
				ImGui::SameLine();
				ImGui::BeginDisabled(index + 1 == layers.size());
				if (ImGui::ArrowButton("##down", ImGuiDir_Down)) move(index + 1);
				ImGui::EndDisabled();
				if (!layer.Closed)
					for (const EffectPlace &effect : layer.Effects) {
						ImGui::TableNextRow();
						ImGui::TableSetColumnIndex(1);
						ImGui::PushID(static_cast<int>(effect.Node.Id()));
						ImGui::Indent();
						if (ImGui::Selectable(Text(effect.Node).c_str(), form.Effect == effect.Node)) {
							form = {
								.Layer = name,
								.Effect = effect.Node,
								.Point = effect.Point,
								.Anchor = effect.Anchor,
								.Graph = form.Graph
							};
							select({effect.Node});
						}
						ImGui::SameLine();
						ImGui::TextDisabled("%s", RenderEffectPlaceLabel(effect).c_str());
						ImGui::Unindent();
						ImGui::PopID();
					}
				ImGui::PopID();
			}
			ImGui::EndTable();
		}

		const auto held = std::find_if(layers.begin(), layers.end(), [&](const FrameLayer &layer) {
			return layer.Name == form.Layer;
		});
		if (held != layers.end()) {
			// A selected effect is moved; without one, the same form adds one.
			const bool moves =
				std::any_of(held->Effects.begin(), held->Effects.end(), [&](const auto &effect) {
					return effect.Node == form.Effect;
				});
			ImGui::SeparatorText(moves ? Text(form.Effect).c_str() : "New effect");
			ImGui::PushItemWidth(-engine::ui::Scaled(80.0f));
			if (!moves) {
				std::vector<Name> graphs;
				for (const RenderPipelineSubgraph &graph : pipelines.Catalogue().Subgraphs())
					if (graph.Error.empty()) graphs.push_back(graph.Graph);
				NameCombo("Subsystem", graphs, form.Graph);
			}
			bool placed = false;
			if (ImGui::BeginCombo("Point", Describe(form.Point))) {
				for (const LayerPoint point :
					 {LayerPoint::Start, LayerPoint::End, LayerPoint::Before, LayerPoint::After})
					if (ImGui::Selectable(Describe(point), point == form.Point) && point != form.Point) {
						form.Point = point;
						placed = true;
					}
				ImGui::EndCombo();
			}
			const bool anchored = form.Point == LayerPoint::Before || form.Point == LayerPoint::After;
			if (anchored)
				placed = NameCombo(
							 "Node",
							 LayerAnchors(document, &pipelines.Documents(), form.Layer, form.Point),
							 form.Anchor
						 ) ||
						 placed;
			Name layer = form.Layer;
			if (moves) {
				std::vector<Name> names;
				for (const FrameLayer &other : layers)
					names.push_back(other.Name);
				if (NameCombo("Layer", names, layer)) {
					// A node of the old layer is no place in the new one.
					if (anchored) form.Point = LayerPoint::End;
					form.Layer = layer;
					placed = true;
				}
			}
			ImGui::PopItemWidth();
			const bool ready = form.Point == LayerPoint::Start || form.Point == LayerPoint::End ||
							   (form.Anchor.IsValid() && !form.Anchor.Text().empty());
			if (moves && placed && ready) {
				const EffectPlace place{form.Effect, form.Layer, form.Point, form.Anchor};
				wanted.emplace(
					[place](PipelineDocument &changed, const PipelineSet &, std::string &error) {
						return MoveEffect(changed, place, error);
					},
					"put \"" + Text(place.Node) + "\" in layer \"" + Text(place.Layer) + "\", " +
						RenderEffectPlaceLabel(place)
				);
			}
			if (!moves) {
				ImGui::BeginDisabled(!ready || !form.Graph.IsValid());
				if (ImGui::Button("Add Effect")) {
					const std::string graph = Text(form.Graph);
					const EffectPlace place{
						pipelines.FreeNodeName(graph.substr(graph.find_last_of("./") + 1)),
						form.Layer,
						form.Point,
						form.Anchor
					};
					wanted.emplace(
						[place, subgraph = form.Graph](
							PipelineDocument &changed, const PipelineSet &library, std::string &error
						) { return AddEffect(changed, &library, place, subgraph, error); },
						"put \"" + Text(place.Node) + "\" in layer \"" + Text(place.Layer) + "\", " +
							RenderEffectPlaceLabel(place)
					);
				}
				ImGui::EndDisabled();
				if (held->Nodes.empty() && held->Effects.empty()) {
					ImGui::SameLine();
					if (ImGui::Button("Remove Layer"))
						wanted.emplace(
							[name = held->Name](
								PipelineDocument &changed, const PipelineSet &, std::string &error
							) { return RemoveLayer(changed, name, error); },
							"removed layer \"" + Text(held->Name) + '"'
						);
				}
			}
		}

		if (!layers.empty()) {
			ImGui::SeparatorText("New layer");
			ImGui::SetNextItemWidth(-engine::ui::Scaled(80.0f));
			const bool entered = ImGui::InputTextWithHint(
				"##render-pipeline-layer-name",
				"name",
				form.NewLayer.data(),
				form.NewLayer.size(),
				ImGuiInputTextFlags_EnterReturnsTrue
			);
			ImGui::SameLine();
			ImGui::BeginDisabled(form.NewLayer[0] == '\0');
			// Above the selected layer, or before the window is written.
			if (ImGui::Button("Add Layer") || (entered && form.NewLayer[0] != '\0')) {
				const Name name(form.NewLayer.data());
				const size_t at =
					held != layers.end() ? static_cast<size_t>(held - layers.begin()) + 1 : layers.size() - 1;
				wanted.emplace(
					[name, at](PipelineDocument &changed, const PipelineSet &, std::string &error) {
						return AddLayer(changed, name, at, error);
					},
					"added layer \"" + Text(name) + '"'
				);
				form.NewLayer[0] = '\0';
				form.Layer = name;
				form.Effect = {};
			}
			ImGui::EndDisabled();
		}
		if (wanted) pipelines.EditLayers(wanted->first, std::move(wanted->second));
	}
}
