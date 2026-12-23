#include "PipelineInternal.hpp"

#include <engine/graph/FrameLayers.hpp>
#include <engine/graph/PipelineCatalogue.hpp>

#include <algorithm>
#include <array>
#include <span>
#include <utility>

namespace engine::graph {

	namespace {
		constexpr size_t NONE = static_cast<size_t>(-1);
		constexpr std::array<const char *, 4> POINTS{"start", "end", "before", "after"};

		// A document's lines by layer. Lines that name a node from elsewhere, and those
		// only a canvas reads, are kept apart: they stand after everything they name.
		struct Sections {
			std::vector<Edit> Above;
			struct Section {
				Edit Line;
				std::vector<Edit> Body;
			};
			std::vector<Section> Layers;
			std::vector<Edit> Below;

			explicit Sections(const PipelineDocument &document) {
				std::vector<Edit> *into = &Above;
				core::Name open;
				for (const Edit &edit : document.Edits()) {
					switch (edit.Kind) {
					case EditKind::Layer:
						Layers.push_back({edit, {}});
						into = &Layers.back().Body;
						break;
					case EditKind::AddNode:
						open = edit.Name;
						into->push_back(edit);
						break;
					case EditKind::AddResource:
					case EditKind::Reads:
					case EditKind::Writes:
					case EditKind::At:
					case EditKind::Input:
					case EditKind::Output:
					case EditKind::Version:
						into->push_back(edit);
						break;
					case EditKind::Set:
						(edit.Name.IsValid() && edit.Name != open ? Below : *into).push_back(edit);
						break;
					default:
						Below.push_back(edit);
						break;
					}
				}
			}

			size_t Find(core::Name name) const {
				for (size_t index = 0; index < Layers.size(); ++index)
					if (Layers[index].Line.Name == name) return index;
				return NONE;
			}

			PipelineDocument Join() const {
				PipelineDocument document;
				const auto add = [&](const std::vector<Edit> &edits) {
					for (const Edit &edit : edits)
						document.Record(edit);
				};
				add(Above);
				for (const Section &section : Layers) {
					document.Record(section.Line);
					add(section.Body);
				}
				add(Below);
				return document;
			}
		};

		bool Refused(std::string &error, std::string reason) {
			error = std::move(reason);
			return false;
		}

		bool NoLayer(std::string &error, core::Name name) {
			return Refused(error, "this frame has no layer " + Quoted(name));
		}

		// Changes a layer's own line where it stands.
		template <typename Change>
		bool
		ChangeLine(PipelineDocument &document, core::Name name, std::string &error, const Change &change) {
			PipelineDocument changed;
			bool found = false;
			for (Edit edit : document.Edits()) {
				if (edit.Kind == EditKind::Layer && edit.Name == name) {
					change(edit);
					found = true;
				}
				changed.Record(std::move(edit));
			}
			if (!found) return NoLayer(error, name);
			document = std::move(changed);
			return true;
		}

		Edit PlaceLine(const EffectPlace &place) {
			const bool anchored = place.Point == LayerPoint::Before || place.Point == LayerPoint::After;
			return {
				.Kind = EditKind::At,
				.Target = place.Layer,
				.Key = core::Name(Describe(place.Point)),
				.Value = anchored ? std::string(place.Anchor.Text()) : std::string()
			};
		}

		// Which layer of the default frame a built-in part belongs to.
		struct DefaultLayer {
			const char *Name;
			const char *Takes;
			const char *Makes;
			std::vector<const char *> Parts;
		};
		const std::array<DefaultLayer, 7> &DefaultLayers() {
			static const std::array<DefaultLayer, 7> layers{{
				{"prepare",
				 "",
				 "",
				 {"engine.scene",
				  "engine.shadows",
				  "engine.wetness",
				  "engine.environment",
				  "engine.weather",
				  "engine.visibility",
				  "local-shadows",
				  "engine.reflections"}},
				{"world-opaque", "", "lit", {"engine.geometry", "engine.lighting", "engine.water"}},
				{"background", "lit", "volume-lit", {"engine.atmosphere"}},
				{"world-transparent", "volume-lit", "wormholed", {"engine.translucency"}},
				{"post", "wormholed", "tonemapped", {"engine.post", "engine.image"}},
				{"world-overlay", "tonemapped", "tonemapped", {"adornments"}},
				{"interface", "tonemapped", "composed-image", {"engine.output"}},
			}};
			return layers;
		}
	}

	const char *Describe(LayerPoint point) {
		return POINTS[static_cast<size_t>(point)];
	}

	bool ParseLayerPoint(std::string_view text, LayerPoint &out) {
		for (size_t index = 0; index < POINTS.size(); ++index) {
			if (text != POINTS[index]) continue;
			out = static_cast<LayerPoint>(index);
			return true;
		}
		return false;
	}

	std::vector<FrameLayer> LayersOf(const PipelineDocument &document) {
		std::vector<FrameLayer> layers;
		std::vector<EffectPlace> effects;
		size_t layer = NONE;
		core::Name open;
		for (const Edit &edit : document.Edits()) {
			if (edit.Kind == EditKind::Layer) {
				layer = layers.size();
				layers.push_back({edit.Name, edit.Key, edit.Target, !edit.Enabled, edit.Optional, {}, {}});
				open = {};
			} else if (edit.Kind == EditKind::AddNode) {
				open = edit.Name;
				if (layer != NONE) layers[layer].Nodes.push_back(open);
			} else if (edit.Kind == EditKind::At && open.IsValid()) {
				EffectPlace place{open, edit.Target, {}, core::Name(edit.Value)};
				ParseLayerPoint(edit.Key.Text(), place.Point);
				effects.push_back(place);
				if (layer != NONE) std::erase(layers[layer].Nodes, open);
			}
		}
		for (const EffectPlace &effect : effects)
			for (FrameLayer &held : layers)
				if (held.Name == effect.Layer) held.Effects.push_back(effect);
		return layers;
	}

	core::Name LayerOf(const PipelineDocument &document, core::Name node) {
		for (const FrameLayer &layer : LayersOf(document)) {
			if (std::find(layer.Nodes.begin(), layer.Nodes.end(), node) != layer.Nodes.end())
				return layer.Name;
			for (const EffectPlace &effect : layer.Effects)
				if (effect.Node == node) return layer.Name;
		}
		return {};
	}

	bool AddLayer(PipelineDocument &document, core::Name name, size_t index, std::string &error) {
		Sections sections(document);
		if (!name.IsValid()) return Refused(error, "a layer needs a name");
		if (sections.Find(name) != NONE) return Refused(error, "layer " + Quoted(name) + " is there already");
		index = std::min(index, sections.Layers.size());
		sections.Layers.insert(
			sections.Layers.begin() + static_cast<ptrdiff_t>(index),
			{{.Kind = EditKind::Layer, .Name = name}, {}}
		);
		document = sections.Join();
		return true;
	}

	bool MoveLayer(PipelineDocument &document, core::Name name, size_t index, std::string &error) {
		Sections sections(document);
		const size_t from = sections.Find(name);
		if (from == NONE) return NoLayer(error, name);
		index = std::min(index, sections.Layers.size() - 1);
		if (index == from) return true;
		const auto first = sections.Layers.begin();
		const auto at = [&](size_t place) { return first + static_cast<ptrdiff_t>(place); };
		if (index < from)
			std::rotate(at(index), at(from), at(from + 1));
		else
			std::rotate(at(from), at(from + 1), at(index + 1));
		document = sections.Join();
		return true;
	}

	bool RemoveLayer(PipelineDocument &document, core::Name name, std::string &error) {
		for (const FrameLayer &layer : LayersOf(document)) {
			if (layer.Name != name) continue;
			if (!layer.Nodes.empty() || !layer.Effects.empty())
				return Refused(
					error,
					"layer " + Quoted(name) + " still holds " +
						Quoted(layer.Nodes.empty() ? layer.Effects.front().Node : layer.Nodes.front())
				);
			Sections sections(document);
			// Lines with no node of the layer, a resource for one, stay in the document.
			const size_t from = sections.Find(name);
			std::vector<Edit> left = std::move(sections.Layers[from].Body);
			std::vector<Edit> &into = from == 0 ? sections.Above : sections.Layers[from - 1].Body;
			into.insert(into.end(), left.begin(), left.end());
			sections.Layers.erase(sections.Layers.begin() + static_cast<ptrdiff_t>(from));
			document = sections.Join();
			return true;
		}
		return NoLayer(error, name);
	}

	bool HideLayer(PipelineDocument &document, core::Name name, bool hidden, std::string &error) {
		return ChangeLine(document, name, error, [&](Edit &edit) { edit.Enabled = !hidden; });
	}

	bool CloseLayer(PipelineDocument &document, core::Name name, bool closed, std::string &error) {
		return ChangeLine(document, name, error, [&](Edit &edit) { edit.Optional = closed; });
	}

	bool AddEffect(
		PipelineDocument &document,
		const PipelineSet *library,
		const EffectPlace &place,
		core::Name subgraph,
		std::string &error
	) {
		Sections sections(document);
		if (sections.Find(place.Layer) == NONE) return NoLayer(error, place.Layer);
		if (!place.Node.IsValid()) return Refused(error, "an effect needs a name");
		for (const Edit &edit : document.Edits())
			if (edit.Kind == EditKind::AddNode && edit.Name == place.Node)
				return Refused(error, "node " + Quoted(place.Node) + " is there already");
		const PipelineDocument *held = library == nullptr ? nullptr : library->Find(subgraph);
		if (held == nullptr) held = BuiltinSubgraph(subgraph);
		if (held == nullptr || !IsSubgraph(*held))
			return Refused(error, "no subgraph is called " + Quoted(subgraph));

		// A composite runs at the scope of what is in it.
		PipelineExpansion expansion;
		PipelineDocumentError refused;
		if (ExpandDocument(*held, library, expansion, refused) != PipelineDocumentStatus::Ok)
			return Refused(error, refused.Reason);
		NodeScope scope = NodeScope::View;
		for (const Edit &edit : expansion.Flat.Edits())
			if (edit.Kind == EditKind::AddNode) {
				scope = edit.Scope;
				break;
			}

		std::vector<Edit> &into = sections.Layers.back().Body;
		into.push_back(
			{.Kind = EditKind::AddNode,
			 .Name = place.Node,
			 .NodeKind = core::Name(COMPOSITE_KIND),
			 .Scope = scope}
		);
		into.push_back(
			{.Kind = EditKind::Set,
			 .Key = core::Name(COMPOSITE_GRAPH_SETTING),
			 .Value = std::string(subgraph.Text())}
		);
		// The picture goes through its first image input. Anything else it takes is bound
		// by its own name, and what the frame does not have is refused by expansion.
		bool pictured = false;
		for (const Edit &port : held->Edits()) {
			if (port.Kind != EditKind::Input) continue;
			const bool image =
				std::none_of(held->Edits().begin(), held->Edits().end(), [&](const Edit &edit) {
					return edit.Kind == EditKind::AddResource && edit.Name == port.Name &&
						   edit.Resource != ResourceKind::Colour;
				});
			if (image && !std::exchange(pictured, true)) continue;
			if (std::any_of(document.Edits().begin(), document.Edits().end(), [&](const Edit &edit) {
					return (edit.Kind == EditKind::Writes && edit.Target == port.Name) ||
						   (edit.Kind == EditKind::AddResource && edit.Name == port.Name);
				}))
				into.push_back({.Kind = EditKind::Reads, .Target = port.Name});
		}
		into.push_back(PlaceLine(place));
		document = sections.Join();
		return true;
	}

	bool MoveEffect(PipelineDocument &document, const EffectPlace &place, std::string &error) {
		if (Sections(document).Find(place.Layer) == NONE) return NoLayer(error, place.Layer);
		PipelineDocument changed;
		core::Name open;
		bool found = false;
		for (Edit edit : document.Edits()) {
			if (edit.Kind == EditKind::AddNode) open = edit.Name;
			if (edit.Kind == EditKind::At && open == place.Node) {
				edit = PlaceLine(place);
				found = true;
			}
			changed.Record(std::move(edit));
		}
		if (!found) return Refused(error, "node " + Quoted(place.Node) + " was not put into a layer");
		document = std::move(changed);
		return true;
	}

	bool StateDefaultLayers(PipelineDocument &document) {
		if (!LayersOf(document).empty() || IsSubgraph(document)) return false;
		// The part each node is: the subgraph of a composite, or the kind of a pass.
		std::vector<std::pair<size_t, core::Name>> parts;
		const std::span<const Edit> edits = document.Edits();
		for (size_t index = 0; index < edits.size(); ++index) {
			if (edits[index].Kind == EditKind::AddNode) parts.emplace_back(index, edits[index].NodeKind);
			if (edits[index].Kind == EditKind::Set && !edits[index].Name.IsValid() && !parts.empty() &&
				edits[index].Key == core::Name(COMPOSITE_GRAPH_SETTING))
				parts.back().second = core::Name(edits[index].Value);
		}
		const auto &layers = DefaultLayers();
		std::vector<size_t> opens(layers.size(), NONE);
		size_t layer = 0;
		for (size_t index = 0; index < parts.size(); ++index) {
			size_t found = NONE;
			for (size_t candidate = 0; candidate < layers.size(); ++candidate)
				for (const char *part : layers[candidate].Parts)
					if (parts[index].second.Text() == part) found = candidate;
			// A node the author put in stays with what is above it.
			if (found == NONE) continue;
			if (found < layer) return false;
			if (opens[found] == NONE) opens[found] = parts[index].first;
			layer = found;
		}
		const auto writes = [&](const char *image) {
			return std::any_of(edits.begin(), edits.end(), [&](const Edit &edit) {
				return edit.Kind == EditKind::Writes && edit.Target == core::Name(image);
			});
		};
		// A frame without one of the images has another chain, which only its author knows.
		for (size_t index = 1; index < layers.size(); ++index)
			if (layers[index].Name != std::string_view("world-overlay") &&
				(opens[index] == NONE || !writes(layers[index].Makes)))
				return false;
		PipelineDocument stated;
		for (size_t index = 0; index < edits.size(); ++index) {
			for (size_t open = 0; open < layers.size(); ++open)
				if (opens[open] == index)
					stated.Record(
						{.Kind = EditKind::Layer,
						 .Name = core::Name(layers[open].Name),
						 .Target = core::Name(layers[open].Makes),
						 .Key = core::Name(layers[open].Takes)}
					);
			stated.Record(edits[index]);
		}
		document = std::move(stated);
		return true;
	}
}
