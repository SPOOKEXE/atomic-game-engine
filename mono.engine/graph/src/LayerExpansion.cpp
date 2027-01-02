#include "LayerExpansion.hpp"

#include <engine/graph/PipelineCatalogue.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace engine::graph {

	namespace {
		using Status = PipelineDocumentStatus;
		constexpr size_t NO_LAYER = static_cast<size_t>(-1);

		// Whether a port of a pass carries the picture. The catalogue calls it one of
		// these; a depth, a normal or a mask is an image as well, and drawing an effect
		// into one of those is never what was asked for.
		bool IsPicture(const PortSpec &port) {
			constexpr std::array<std::string_view, 4> NAMES{"colour", "source", "image", "scene"};
			return (port.Kind == ResourceKind::Colour || port.Kind == ResourceKind::Texture ||
					port.Kind == ResourceKind::Storage) &&
				   std::find(NAMES.begin(), NAMES.end(), port.Name.Text()) != NAMES.end();
		}

		// The picture port of a pass that no line of its own binds.
		core::Name PicturePort(std::span<const PortSpec> ports, EditKind side, std::span<const Edit> body) {
			for (const PortSpec &port : ports) {
				if (!IsPicture(port)) continue;
				const bool bound = std::any_of(body.begin(), body.end(), [&](const Edit &edit) {
					return edit.Kind == side && edit.Key == port.Name;
				});
				if (!bound) return port.Name;
			}
			return {};
		}

		// The same for a subgraph. A boundary name with no `resource` line gets its
		// kind from the node that writes it, which for a picture is an image.
		core::Name PicturePort(const PipelineDocument &subgraph, EditKind side, std::span<const Edit> body) {
			const EditKind row = side == EditKind::Reads ? EditKind::Input : EditKind::Output;
			for (const Edit &port : subgraph.Edits()) {
				if (port.Kind != row) continue;
				const bool image =
					std::none_of(subgraph.Edits().begin(), subgraph.Edits().end(), [&](const Edit &edit) {
						return edit.Kind == EditKind::AddResource && edit.Name == port.Name &&
							   edit.Resource != ResourceKind::Colour;
					});
				const bool bound = std::any_of(body.begin(), body.end(), [&](const Edit &edit) {
					return edit.Kind == side && (edit.Key.IsValid() ? edit.Key : edit.Target) == port.Name;
				});
				if (image && !bound) return port.Name;
			}
			return {};
		}

		// A run of edits that moves as one: a resource line, a node with its body, or
		// anything else.
		struct Block {
			enum class Kind : uint8_t { Resource, Node, Loose };
			Kind What = Kind::Loose;
			std::vector<Edit> Edits;
			bool Enabled = true;
			size_t Layer = NO_LAYER;

			core::Name Name() const {
				return Edits.front().Name;
			}
		};

		// Splits a flat document into blocks and folds the lines that name a node
		// into that node's block, so a block can move past them.
		std::vector<Block> BlocksOf(const PipelineDocument &flat, std::vector<Edit> &rest) {
			std::vector<Block> blocks;
			std::unordered_map<uint32_t, size_t> nodes;
			bool open = false;
			for (const Edit &edit : flat.Edits()) {
				switch (edit.Kind) {
				case EditKind::AddResource:
				case EditKind::AddNode: {
					open = edit.Kind == EditKind::AddNode;
					if (open) nodes[edit.Name.Id()] = blocks.size();
					blocks.push_back({open ? Block::Kind::Node : Block::Kind::Resource, {edit}});
					break;
				}
				case EditKind::Enable:
					open = false;
					if (const auto found = nodes.find(edit.Name.Id()); found != nodes.end())
						blocks[found->second].Enabled = edit.Enabled;
					break;
				case EditKind::Reads:
				case EditKind::Writes:
				case EditKind::Set:
					if (edit.Kind == EditKind::Set && edit.Name.IsValid()) {
						if (const auto found = nodes.find(edit.Name.Id()); found != nodes.end()) {
							Edit own = edit;
							own.Name = {};
							blocks[found->second].Edits.push_back(std::move(own));
						}
					} else if (open) {
						blocks.back().Edits.push_back(edit);
					}
					break;
				default:
					rest.push_back(edit);
					break;
				}
			}
			return blocks;
		}

		// The picture a node takes or makes: its row on the first such port that has one.
		core::Name PictureOf(const Block &node, EditKind side) {
			const NodeKindSpec *kind = FindNodeKind(node.Edits.front().NodeKind);
			if (kind == nullptr) return {};
			const auto &ports = side == EditKind::Reads ? kind->Inputs : kind->Outputs;
			for (size_t index = 0; index < ports.size(); ++index) {
				if (!IsPicture(ports[index])) continue;
				size_t position = 0;
				for (const Edit &edit : node.Edits) {
					if (edit.Kind != side) continue;
					const size_t slot = position++;
					if (edit.Target.IsValid() &&
						(edit.Key.IsValid() ? edit.Key == ports[index].Name : slot == index))
						return edit.Target;
				}
			}
			return {};
		}

		bool Has(const Block &node, EditKind side, core::Name resource) {
			return std::any_of(node.Edits.begin(), node.Edits.end(), [&](const Edit &edit) {
				return edit.Kind == side && edit.Target == resource;
			});
		}

		// The line of the document a flat node or resource came from. `known` says
		// whether a name is one: a composite may have a `/` in its own.
		template <typename Known>
		core::Name
		RootOf(const PipelineExpansion &expansion, core::Name flat, bool node, const Known &known) {
			const auto &sources = node ? expansion.NodeSources : expansion.ResourceSources;
			const auto found = sources.find(flat.Id());
			if (found == sources.end()) return node ? flat : core::Name{};
			std::string_view path = found->second.Composite.Text();
			while (true) {
				const core::Name root(path);
				const size_t cut = path.rfind('/');
				if (known(root) || cut == std::string_view::npos) return root;
				path = path.substr(0, cut);
			}
		}

		void Rename(Block &node, EditKind side, core::Name was, core::Name now) {
			for (Edit &edit : node.Edits)
				if (edit.Kind == side && edit.Target == was) edit.Target = now;
		}
	}

	std::vector<core::Name> LayerAnchors(
		const PipelineDocument &document, const PipelineSet *library, core::Name layer, LayerPoint point
	) {
		// Without the effects, so that one which cannot stand where it was put does not
		// hide where it could.
		std::unordered_set<uint32_t> effects;
		std::vector<core::Name> nodes;
		for (const FrameLayer &held : LayersOf(document)) {
			for (const EffectPlace &effect : held.Effects)
				effects.insert(effect.Node.Id());
			if (held.Name == layer) nodes = held.Nodes;
		}
		PipelineDocument plain;
		core::Name open;
		for (const Edit &edit : document.Edits()) {
			if (edit.Kind == EditKind::AddNode) open = edit.Name;
			const bool row = edit.Kind == EditKind::Reads || edit.Kind == EditKind::Writes ||
							 edit.Kind == EditKind::At ||
							 (edit.Kind == EditKind::Set && !edit.Name.IsValid());
			const core::Name about = row ? open
									 : edit.Kind == EditKind::Group || edit.Kind == EditKind::Parameter
										 ? edit.Target
										 : edit.Name;
			if (edit.Kind == EditKind::AddResource || !effects.contains(about.Id())) plain.Record(edit);
		}
		std::vector<core::Name> anchors;
		PipelineExpansion expansion;
		PipelineDocumentError ignored;
		if (ExpandDocument(plain, library, expansion, ignored) != Status::Ok) return anchors;
		const auto here = [&](core::Name node) {
			return std::find(nodes.begin(), nodes.end(), node) != nodes.end();
		};
		std::vector<Edit> rest;
		const EditKind side = point == LayerPoint::After ? EditKind::Writes : EditKind::Reads;
		for (const Block &block : BlocksOf(expansion.Flat, rest))
			if (block.What == Block::Kind::Node && here(RootOf(expansion, block.Name(), true, here)) &&
				PictureOf(block, side).IsValid())
				anchors.push_back(block.Name());
		return anchors;
	}

	bool HasLayers(const PipelineDocument &document) {
		return std::any_of(document.Edits().begin(), document.Edits().end(), [](const Edit &edit) {
			return edit.Kind == EditKind::Layer || edit.Kind == EditKind::At;
		});
	}

	Status PlanLayers(
		const PipelineDocument &document,
		const PipelineSet *library,
		LayerPlan &plan,
		PipelineDocumentError &error
	) {
		const auto deny = [&](Status status, core::Name offender, std::string reason) {
			return Refuse(error, status, offender, std::move(reason));
		};
		if (IsSubgraph(document))
			return deny(Status::BadLayer, {}, "a subgraph has no layers; the frame that places it does");

		const std::vector<FrameLayer> layers = LayersOf(document);
		const std::span<const Edit> edits = document.Edits();
		std::unordered_map<uint32_t, size_t> layerNamed;
		for (const FrameLayer &layer : layers) {
			if (!layerNamed.emplace(layer.Name.Id(), plan.Layers.size()).second)
				return deny(Status::BadLayer, layer.Name, "layer " + Quoted(layer.Name) + " is there twice");
			plan.Layers.push_back({layer.Name, {}, {}, layer.Hidden});
			for (const core::Name node : layer.Nodes)
				plan.LayerOf.emplace(node.Id(), plan.Layers.size() - 1);
		}

		// Which image reaches each layer. An image a hidden layer would have made is
		// the one that reached it, and so is one that nothing in its layer makes any more.
		std::unordered_map<uint32_t, core::Name> instead;
		std::vector<char> writes(layers.size(), 0);
		size_t drawing = NO_LAYER;
		for (const Edit &edit : edits) {
			if (edit.Kind == EditKind::Layer) drawing = drawing == NO_LAYER ? 0 : drawing + 1;
			if (edit.Kind == EditKind::Writes && drawing != NO_LAYER && edit.Target == layers[drawing].Makes)
				writes[drawing] = 1;
		}
		size_t drew = NO_LAYER;
		std::vector<core::Name> taken(layers.size());
		core::Name current;
		for (size_t index = 0; index < layers.size(); ++index) {
			const FrameLayer &layer = layers[index];
			const std::string who = "layer " + Quoted(layer.Name);
			if (layer.Takes.IsValid() && !layer.Makes.IsValid())
				return deny(
					Status::BadLayer, layer.Name, who + " takes an image and does not say which it makes"
				);
			taken[index] = layer.Takes.IsValid() && current.IsValid() ? current : layer.Takes;
			plan.Layers[index].In = layer.Takes.IsValid() || !layer.Makes.IsValid() ? current : core::Name{};
			if (layer.Makes.IsValid()) {
				if (layer.Hidden || writes[index] == 0) {
					if (current.IsValid()) instead[layer.Makes.Id()] = current;
				} else if (!layer.Takes.IsValid() && current.IsValid()) {
					return deny(
						Status::BadLayer,
						layer.Name,
						who + " starts the picture, so it cannot come after layer " +
							Quoted(layers[drew].Name) + ": nothing would show what that one drew"
					);
				} else {
					current = layer.Makes == layer.Takes ? taken[index] : layer.Makes;
					drew = index;
				}
			}
			plan.Layers[index].Out = current;
		}

		// The layer that makes each resource, to name both sides of a refusal.
		std::unordered_map<uint32_t, size_t> maker;
		std::unordered_set<uint32_t> made;
		size_t layer = NO_LAYER;
		for (const Edit &edit : edits) {
			if (edit.Kind == EditKind::Layer) layer = layer == NO_LAYER ? 0 : layer + 1;
			if (edit.Kind == EditKind::Writes && edit.Target.IsValid())
				maker.emplace(edit.Target.Id(), layer);
			if (edit.Kind == EditKind::AddResource && layer == NO_LAYER) made.insert(edit.Name.Id());
		}

		// Whether a node of the document can run without one of its inputs.
		const auto optional = [&](const Edit &node, core::Name graph, const Edit &read) {
			if (node.NodeKind == core::Name(COMPOSITE_KIND)) {
				const PipelineDocument *subgraph = library == nullptr ? nullptr : library->Find(graph);
				if (subgraph == nullptr) subgraph = BuiltinSubgraph(graph);
				const core::Name port = read.Key.IsValid() ? read.Key : read.Target;
				return subgraph != nullptr &&
					   std::any_of(subgraph->Edits().begin(), subgraph->Edits().end(), [&](const Edit &edit) {
						   return edit.Kind == EditKind::Input && edit.Name == port && edit.Optional;
					   });
			}
			const NodeKindSpec *kind = FindNodeKind(node.NodeKind);
			return kind != nullptr && read.Key.IsValid() &&
				   std::any_of(kind->Inputs.begin(), kind->Inputs.end(), [&](const PortSpec &port) {
					   return port.Name == read.Key && !port.Required;
				   });
		};

		std::vector<Edit> late;
		std::vector<Edit> body;
		layer = NO_LAYER;
		for (size_t index = 0; index < edits.size();) {
			const Edit &edit = edits[index];
			if (edit.Kind == EditKind::Layer) {
				layer = layer == NO_LAYER ? 0 : layer + 1;
				++index;
				continue;
			}
			if (edit.Kind == EditKind::At)
				return deny(
					Status::BadLayer,
					edit.Target,
					"an `at` line for layer " + Quoted(edit.Target) + " has no node above it"
				);
			if (edit.Kind != EditKind::AddNode) {
				// Hidden is stronger than a line that switches one of its nodes on.
				const auto held = plan.LayerOf.find(edit.Name.Id());
				const bool lit = edit.Kind == EditKind::Enable && edit.Enabled &&
								 held != plan.LayerOf.end() && plan.Layers[held->second].Hidden;
				if (!lit) plan.Document.Record(edit);
				++index;
				continue;
			}

			// One node with its body.
			body.clear();
			std::optional<EffectPlace> place;
			core::Name graph;
			size_t end = index + 1;
			for (; end < edits.size(); ++end) {
				const Edit &row = edits[end];
				if (row.Kind == EditKind::At) {
					if (place)
						return deny(
							Status::BadLayer, edit.Name, "node " + Quoted(edit.Name) + " has two `at` lines"
						);
					place = EffectPlace{edit.Name, row.Target, {}, core::Name(row.Value)};
					ParseLayerPoint(row.Key.Text(), place->Point);
					continue;
				}
				// A setting for a node by its name, such as one inside a composite, may stand
				// between the rows.
				if (row.Kind != EditKind::Reads && row.Kind != EditKind::Writes && row.Kind != EditKind::Set)
					break;
				if (row.Kind == EditKind::Set && (!row.Name.IsValid() || row.Name == edit.Name) &&
					row.Key == core::Name(COMPOSITE_GRAPH_SETTING))
					graph = core::Name(row.Value);
				body.push_back(row);
			}
			const auto who = [&] { return "node " + Quoted(edit.Name); };

			if (place) {
				const auto found = layerNamed.find(place->Layer.Id());
				if (found == layerNamed.end())
					return deny(
						Status::BadLayer,
						place->Layer,
						who() + " goes in layer " + Quoted(place->Layer) + ", which this frame does not have"
					);
				LayerPlan::Effect effect;
				effect.Place = *place;
				effect.Layer = found->second;
				effect.Off = plan.Layers[found->second].Hidden;
				const std::string name(edit.Name.Text());
				effect.In = core::Name(name + ":in");
				effect.Out = core::Name(name + ":image");

				core::Name in, out;
				if (edit.NodeKind == core::Name(COMPOSITE_KIND)) {
					const PipelineDocument *subgraph = library == nullptr ? nullptr : library->Find(graph);
					if (subgraph == nullptr) subgraph = BuiltinSubgraph(graph);
					// One that is missing is refused by expansion, by name.
					if (subgraph != nullptr) {
						in = PicturePort(*subgraph, EditKind::Reads, body);
						out = PicturePort(*subgraph, EditKind::Writes, body);
					}
				} else if (const NodeKindSpec *kind = FindNodeKind(edit.NodeKind)) {
					in = PicturePort(kind->Inputs, EditKind::Reads, body);
					out = PicturePort(kind->Outputs, EditKind::Writes, body);
				}
				if (!in.IsValid() || !out.IsValid())
					return deny(
						Status::BadLayer,
						edit.Name,
						who() + " cannot stand in a layer: it has no free image " +
							(in.IsValid() ? "output" : "input") + " for the picture to pass through"
					);
				for (const core::Name image : {effect.In, effect.Out})
					plan.Document.Record(
						{.Kind = EditKind::AddResource, .Name = image, .Format = ResourceFormat::RGBA16F}
					);
				plan.Document.Record(edit);
				plan.Document.Record({.Kind = EditKind::Reads, .Target = effect.In, .Key = in});
				for (Edit &row : body)
					plan.Document.Record(std::move(row));
				plan.Document.Record({.Kind = EditKind::Writes, .Target = effect.Out, .Key = out});
				plan.Effects.push_back(std::move(effect));
				index = end;
				continue;
			}

			const bool hidden = layer != NO_LAYER && layers[layer].Hidden;
			plan.Document.Record(edit);
			for (Edit &row : body) {
				if (row.Kind == EditKind::Set || !row.Target.IsValid()) {
					plan.Document.Record(std::move(row));
					continue;
				}
				const FrameLayer *in = layer == NO_LAYER ? nullptr : &layers[layer];
				const core::Name port = row.Key.IsValid() ? row.Key : row.Target;
				core::Name now = row.Target;
				if (in != nullptr && now == in->Takes &&
					(row.Kind == EditKind::Reads || in->Takes == in->Makes)) {
					now = taken[layer];
				} else if (row.Kind == EditKind::Reads && !made.contains(now.Id())) {
					if (const auto other = instead.find(now.Id()); other != instead.end())
						now = other->second;
				}
				if (now != row.Target) {
					// A composite's port is its resource's name unless the line says so.
					if (edit.NodeKind == core::Name(COMPOSITE_KIND)) row.Key = port;
					row.Target = now;
				}
				if (row.Kind == EditKind::Writes) {
					if (!hidden) made.insert(now.Id());
				} else if (const auto by = maker.find(now.Id()); !hidden && by != maker.end() &&
																 by->second != layer && layer != NO_LAYER &&
																 !made.contains(now.Id())) {
					const bool gone = by->second != NO_LAYER && layers[by->second].Hidden;
					if (gone && optional(edit, graph, row)) continue;
					const std::string other = by->second == NO_LAYER
												  ? "a node above the layers"
												  : "layer " + Quoted(layers[by->second].Name);
					return deny(
						Status::BadLayer,
						layers[gone ? by->second : layer].Name,
						gone ? other + " cannot be hidden: " + who() + " of layer " +
								   Quoted(layers[layer].Name) + " reads " + Quoted(now) +
								   ", which only it makes"
							 : "layer " + Quoted(layers[layer].Name) + " cannot come before " + other +
								   ": its " + who() + " reads " + Quoted(now) + ", which " + other + " makes"
					);
				}
				plan.Document.Record(std::move(row));
			}
			if (hidden) late.push_back({.Kind = EditKind::Enable, .Name = edit.Name, .Enabled = false});
			index = end;
		}
		for (Edit &edit : late)
			plan.Document.Record(std::move(edit));
		return Status::Ok;
	}

	Status PlaceEffects(const LayerPlan &plan, PipelineExpansion &expansion, PipelineDocumentError &error) {
		if (plan.Effects.empty()) return Status::Ok;
		const auto deny = [&](core::Name offender, std::string reason) {
			return Refuse(error, Status::BadLayer, offender, std::move(reason));
		};
		std::vector<Edit> rest;
		std::vector<Block> blocks = BlocksOf(expansion.Flat, rest);

		std::unordered_set<uint32_t> effects;
		for (const LayerPlan::Effect &effect : plan.Effects)
			effects.insert(effect.Place.Node.Id());
		const auto known = [&](core::Name name) {
			return plan.LayerOf.contains(name.Id()) || effects.contains(name.Id());
		};

		// Take the effects out. What is left keeps its order.
		std::unordered_map<uint32_t, std::vector<Block>> lifted;
		std::unordered_map<uint32_t, Edit> images;
		std::vector<Block> kept;
		for (Block &block : blocks) {
			const bool node = block.What == Block::Kind::Node;
			const core::Name root = RootOf(expansion, block.Name(), node, known);
			const bool standIn =
				std::any_of(plan.Effects.begin(), plan.Effects.end(), [&](const auto &effect) {
					return block.Name() == effect.In || block.Name() == effect.Out;
				});
			if (!node && standIn) continue;
			if (root.IsValid() && effects.contains(root.Id())) {
				lifted[root.Id()].push_back(std::move(block));
				continue;
			}
			if (const auto found = plan.LayerOf.find(root.Id()); node && found != plan.LayerOf.end())
				block.Layer = found->second;
			kept.push_back(std::move(block));
		}
		blocks = std::move(kept);

		const auto at = [&](core::Name node) {
			for (size_t index = 0; index < blocks.size(); ++index)
				if (blocks[index].What == Block::Kind::Node && blocks[index].Name() == node) return index;
			return NO_LAYER;
		};
		// The images at the ends of each layer, as the effects above changed them.
		std::vector<LayerPlan::Layer> ends = plan.Layers;
		// The last node put at a point, so effects at one point run in document order.
		std::unordered_map<std::string, std::pair<core::Name, core::Name>> behind;

		for (const LayerPlan::Effect &effect : plan.Effects) {
			const EffectPlace &place = effect.Place;
			const std::string who = "node " + Quoted(place.Node);
			std::vector<Block> &own = lifted[place.Node.Id()];
			const LayerPlan::Layer &layer = ends[effect.Layer];

			// Where it goes: the block it is put in front of, and the image there.
			size_t position = blocks.size();
			core::Name image;
			core::Name anchor;
			if (place.Point == LayerPoint::Before || place.Point == LayerPoint::After) {
				const size_t found = at(place.Anchor);
				if (found == NO_LAYER || blocks[found].Layer != effect.Layer) {
					std::string names;
					for (const Block &block : blocks)
						if (block.What == Block::Kind::Node && block.Layer == effect.Layer)
							names += (names.empty() ? "" : ", ") + Quoted(block.Name());
					return deny(
						place.Anchor,
						who + " goes " + Describe(place.Point) + ' ' + Quoted(place.Anchor) + ", and layer " +
							Quoted(place.Layer) + (names.empty() ? " has no nodes" : " has " + names)
					);
				}
				const bool before = place.Point == LayerPoint::Before;
				position = before ? found : found + 1;
				image = PictureOf(blocks[found], before ? EditKind::Reads : EditKind::Writes);
				if (!image.IsValid())
					return deny(
						place.Anchor,
						who + " goes " + Describe(place.Point) + ' ' + Quoted(place.Anchor) + ", which " +
							(before ? "reads" : "writes") + " no picture"
					);
			} else {
				const bool start = place.Point == LayerPoint::Start;
				image = start ? layer.In : layer.Out;
				size_t first = NO_LAYER, last = NO_LAYER, above = NO_LAYER;
				for (size_t index = 0; index < blocks.size(); ++index) {
					if (blocks[index].What != Block::Kind::Node || blocks[index].Layer == NO_LAYER) continue;
					if (blocks[index].Layer < effect.Layer) above = index;
					if (blocks[index].Layer != effect.Layer) continue;
					if (first == NO_LAYER) first = index;
					last = index;
				}
				if (first == NO_LAYER)
					position = above == NO_LAYER ? 0 : above + 1;
				else
					position = start ? first : last + 1;
				if (!image.IsValid())
					return deny(
						place.Layer,
						who + " goes at the " + Describe(place.Point) + " of layer " + Quoted(place.Layer) +
							", and no image reaches that point"
					);
			}
			const std::string point = std::to_string(effect.Layer) + ' ' + Describe(place.Point) + ' ' +
									  std::string(place.Anchor.Text());
			if (const auto earlier = behind.find(point); earlier != behind.end()) {
				position = at(earlier->second.first) + 1;
				if (earlier->second.second.IsValid()) image = earlier->second.second;
			}

			const bool on = !effect.Off && std::any_of(own.begin(), own.end(), [&](const Block &block) {
				return block.What == Block::Kind::Node && block.Enabled &&
					   Has(block, EditKind::Writes, effect.Out);
			});

			// Its image is like the one it takes the place of.
			Edit made{.Kind = EditKind::AddResource, .Name = effect.Out};
			for (const Block &block : blocks) {
				if (block.What == Block::Kind::Resource && block.Name() == image) {
					made = block.Edits.front();
					break;
				}
				size_t slot = 0;
				bool found = false;
				for (const Edit &edit : block.Edits) {
					if (block.What != Block::Kind::Node || edit.Kind != EditKind::Writes) continue;
					if (edit.Target == image)
						if (const auto port = DeclaredByPort(block.Edits.front().NodeKind, edit, slot)) {
							made = *port;
							found = true;
						}
					++slot;
				}
				if (found) break;
			}
			made.Name = effect.Out;
			made.External = false;
			made.Lifetime = ResourceLifetime::Transient;
			made.Owner = {};

			for (Block &block : own) {
				if (block.What != Block::Kind::Node) continue;
				block.Layer = effect.Layer;
				Rename(block, EditKind::Reads, effect.In, image);
				Rename(block, EditKind::Writes, effect.In, image);
				if (effect.Off) block.Enabled = false;
				anchor = block.Name();
			}
			if (on) {
				// Everything after it that wanted the old image takes the new one, until a
				// node draws that image afresh. A node that draws over it in place goes on
				// drawing in place.
				bool flowing = true;
				for (size_t index = position; index < blocks.size() && flowing; ++index) {
					Block &block = blocks[index];
					if (block.What != Block::Kind::Node) continue;
					const bool reads = Has(block, EditKind::Reads, image);
					const bool writes = Has(block, EditKind::Writes, image);
					if (reads) Rename(block, EditKind::Reads, image, effect.Out);
					if (reads && writes) Rename(block, EditKind::Writes, image, effect.Out);
					if (writes && !reads && block.Enabled) flowing = false;
				}
				for (size_t index = effect.Layer; index < ends.size(); ++index) {
					if (index != effect.Layer && ends[index].In == image) ends[index].In = effect.Out;
					if (ends[index].Out == image) ends[index].Out = effect.Out;
				}
				for (Edit &edit : rest)
					if (edit.Kind == EditKind::Preview && edit.Target == effect.In) edit.Target = image;
			}
			behind[point] = {anchor, on ? effect.Out : image};
			own.insert(own.begin(), Block{Block::Kind::Resource, {std::move(made)}});
			blocks.insert(
				blocks.begin() + static_cast<ptrdiff_t>(position),
				std::make_move_iterator(own.begin()),
				std::make_move_iterator(own.end())
			);
		}

		PipelineDocument placed;
		for (Block &block : blocks) {
			const core::Name name = block.Name();
			for (Edit &edit : block.Edits)
				placed.Record(std::move(edit));
			if (!block.Enabled) placed.Record({.Kind = EditKind::Enable, .Name = name, .Enabled = false});
		}
		for (Edit &edit : rest)
			placed.Record(std::move(edit));
		expansion.Flat = std::move(placed);
		return Status::Ok;
	}
}
