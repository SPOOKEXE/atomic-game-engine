#include "RenderPipelineStructure.hpp"

#include "RenderPipelineCanvas.hpp"

#include <engine/graph/FrameLayers.hpp>
#include <engine/graph/SubgraphAssets.hpp>

#include <algorithm>
#include <map>
#include <set>
#include <studio/RenderPipelineGraph.hpp>
#include <unordered_set>
#include <utility>

namespace studio::render_pipeline {

	namespace {
		using engine::core::Name;
		using namespace engine::graph;
		namespace ang = engine::ang;

		std::string Tick(std::string_view text) {
			return '"' + std::string(text) + '"';
		}

		bool Replays(const PipelineDocument &document, const PipelineSet &set, std::string &error) {
			RenderGraph graph;
			PipelineDocumentError refused;
			if (ReplayDocument(document, &set, graph, refused) == PipelineDocumentStatus::Ok) return true;
			error = std::move(refused.Reason);
			return false;
		}

		// A document line for line, with the rows and settings of each composite of
		// `graph` handed to `change`. Returns whether any line changed.
		template <typename Change>
		bool EachBinding(const PipelineDocument &source, Name graph, PipelineDocument &out, Change change) {
			std::unordered_set<uint32_t> uses;
			for (const SubgraphInstance &instance : CompositesOf(source))
				if (instance.Graph == graph) uses.insert(instance.Path.Id());
			bool changed = false;
			Name open;
			for (Edit edit : source.Edits()) {
				if (edit.Kind == EditKind::AddNode)
					open = edit.Name;
				else if (edit.Kind == EditKind::AddResource || edit.Kind == EditKind::Enable)
					open = {};
				const bool row = edit.Kind == EditKind::Reads || edit.Kind == EditKind::Writes;
				const bool setting = edit.Kind == EditKind::Set &&
									 edit.Key != Name(COMPOSITE_GRAPH_SETTING) &&
									 edit.Key != Name(COMPOSITE_VERSION_SETTING);
				// A parameter of the caller may drive one of the composite's.
				const bool drives = edit.Kind == EditKind::Parameter;
				const Name owner = drives ? edit.Target : setting && edit.Name.IsValid() ? edit.Name : open;
				if ((!row && !setting && !drives) || !uses.contains(owner.Id())) {
					out.Record(std::move(edit));
					continue;
				}
				const Name was = edit.Key.IsValid() ? edit.Key : edit.Target;
				const Name now = change(edit.Kind, was);
				changed = changed || now != was;
				if (!now.IsValid()) continue;
				if (now != was) edit.Key = row && now == edit.Target ? Name{} : now;
				out.Record(std::move(edit));
			}
			return changed;
		}

		struct FlatRow {
			EditKind Kind;
			Name Target;
		};

		struct FlatBlock {
			Name Node;
			std::vector<FlatRow> Rows;
		};

		// The nodes of an expansion whose composite path starts with `composite`, or
		// all of them when it is invalid.
		std::vector<FlatBlock> BlocksOf(const PipelineExpansion &expansion, Name composite) {
			std::vector<FlatBlock> blocks;
			bool taken = false;
			const std::string prefix = std::string(composite.Text()) + '/';
			for (const Edit &edit : expansion.Flat.Edits()) {
				if (edit.Kind == EditKind::AddNode) {
					const Name path = expansion.CompositeOf(edit.Name);
					taken = !composite.IsValid() ||
							(path.IsValid() && (path == composite || path.Text().starts_with(prefix)));
					if (taken) blocks.push_back({.Node = edit.Name, .Rows = {}});
				} else if (taken && (edit.Kind == EditKind::Reads || edit.Kind == EditKind::Writes)) {
					blocks.back().Rows.push_back({edit.Kind, edit.Target});
				}
			}
			return blocks;
		}
	}

	void RebindCallers(
		PipelineSet &set, const PipelineSet &before, Name graph, const RenderPipelineBoundaryRenames &renames
	) {
		const auto now = [&](EditKind kind, Name name) {
			const auto &side = kind == EditKind::Reads	  ? renames.Inputs
							   : kind == EditKind::Writes ? renames.Outputs
														  : renames.Parameters;
			const auto found = side.find(name.Id());
			return found == side.end() ? name : found->second;
		};
		std::vector<Name> names(set.Names().begin(), set.Names().end());
		for (const Name name : BuiltinSubgraphs())
			if (set.Find(name) == nullptr) names.push_back(name);
		for (const Name name : names) {
			if (name == graph || IsPublishedName(name)) continue;
			const PipelineDocument *held = set.Find(name);
			PipelineDocument caller = held != nullptr ? *held : *BuiltinSubgraph(name);
			// The renames start from the names of the version that was edited.
			for (const SubgraphInstance &instance : CompositesOf(caller)) {
				std::string stays;
				if (instance.Graph == graph && instance.WiredFor != 0)
					MigrateComposite(caller, &before, instance.Path, stays);
			}
			PipelineDocument changed;
			if (EachBinding(caller, graph, changed, now)) set.Set(name, std::move(changed));
		}
	}

	bool MakeSubsystem(
		const ang::Graph &canvas,
		const PipelineDocument &basis,
		std::span<const std::string> selection,
		Name name,
		PipelineSet &set,
		PipelineDocument &document,
		std::string &error
	) {
		if (!name.IsValid() || name.Text().empty()) {
			error = "a subsystem needs a name";
			return false;
		}
		if (set.Find(name) != nullptr || BuiltinDocument(name) != nullptr) {
			error = "a pipeline called " + Tick(name.Text()) + " already exists";
			return false;
		}
		const RenderPipelineCatalogue catalogue(set);
		PipelineDocument current;
		RenderPipelineNames names;
		if (!SaveRenderPipelineGraph(canvas, basis, current, error, catalogue, &names)) return false;

		std::set<std::string> chosen;
		for (const std::string &id : selection)
			if (names.Nodes.contains(id)) chosen.insert(id);
		if (chosen.empty()) {
			error = "select the passes the subsystem should hold";
			return false;
		}
		std::unordered_map<uint32_t, NodeScope> scopes;
		for (const Edit &edit : current.Edits())
			if (edit.Kind == EditKind::AddNode) scopes[edit.Name.Id()] = edit.Scope;
		const std::string &first = *chosen.begin();
		for (const std::string &id : chosen) {
			const NodeScope here = scopes.at(names.Nodes.at(id).Id());
			const NodeScope there = scopes.at(names.Nodes.at(first).Id());
			if (here == there) continue;
			error = Tick(names.Nodes.at(first).Text()) + " runs per " + Describe(there) + " and " +
					Tick(names.Nodes.at(id).Text()) + " per " + Describe(here) +
					"; a subsystem holds one kind";
			return false;
		}

		const std::vector<FrameLayer> layers = LayersOf(current);
		for (const FrameLayer &layer : layers)
			for (const EffectPlace &effect : layer.Effects)
				for (const std::string &id : chosen)
					if (names.Nodes.at(id) == effect.Node) {
						error = Tick(effect.Node.Text()) + " was put into layer " + Tick(layer.Name.Text()) +
								", which wires it; a subsystem holds passes with wires of their own";
						return false;
					}
		// A layer is a place other work is put at, so one node cannot fill two of them.
		if (!layers.empty()) {
			const auto layerOf = [&](const std::string &id) { return LayerOf(current, names.Nodes.at(id)); };
			const auto stands = [](Name layer) {
				return layer.IsValid() ? "in layer " + Tick(layer.Text()) : std::string("above every layer");
			};
			const std::string *before = nullptr;
			for (const std::string &id : names.Order) {
				if (!chosen.contains(id)) continue;
				if (before != nullptr && layerOf(*before) != layerOf(id)) {
					error = Tick(names.Nodes.at(*before).Text()) + " is " + stands(layerOf(*before)) +
							" and " + Tick(names.Nodes.at(id).Text()) + " " + stands(layerOf(id)) +
							", and nothing could be put between the two any more; select passes of one layer";
					return false;
				}
				before = &id;
			}
		}

		std::map<std::string, int64_t> order{{RENDER_INPUTS, -1}};
		for (const std::string &id : names.Order)
			order.emplace(id, static_cast<int64_t>(order.size()));
		order.emplace(RENDER_OUTPUTS, static_cast<int64_t>(order.size()));

		const std::unordered_map<uint32_t, Edit> resources = ResourceEdits(current, set);
		std::vector<RenderPipelineBoundaryPort> inputs;
		std::vector<RenderPipelineBoundaryPort> outputs;
		// Port name to what it comes from, so two states of one resource are caught.
		std::map<std::string, std::string> sourceOf[2];
		const auto port = [&](bool input, Name resource, const std::string &source) {
			const auto [held, fresh] = sourceOf[input ? 0 : 1].emplace(resource.Text(), source);
			if (!fresh) {
				if (held->second == source) return true;
				error = "two states of " + Tick(resource.Text()) + (input ? " enter" : " leave") +
						" the selection; select the passes between them as well";
				return false;
			}
			RenderPipelineBoundaryPort made{.Name = resource};
			if (const auto found = resources.find(resource.Id()); found != resources.end()) {
				made.Kind = found->second.Resource;
				made.Format = found->second.Format;
			}
			(input ? inputs : outputs).push_back(made);
			return true;
		};

		ang::Graph outer = canvas;
		ang::Graph inner = canvas;
		std::vector<ang::Link> outerLinks;
		std::vector<ang::Link> innerLinks;
		std::vector<ang::edit::SetParam> outerReads;
		ang::NodeInstance composite{.Id = canvas.NewNodeId("subsystem"), .Def = RenderCompositeType(name)};
		composite.Params[RENDER_PIPELINE_LABEL] = ang::Value(std::string(name.Text()));
		for (const ang::Link &link : canvas.Links()) {
			const bool leaves = chosen.contains(link.FromNode);
			const bool enters = chosen.contains(link.ToNode);
			if (leaves == enters) continue;
			const Name resource = names.Resources.at({link.FromNode, link.FromPort});
			const std::string text(resource.Text());
			if (!port(enters, resource, link.FromNode + '\n' + link.FromPort)) return false;
			// A read that runs before its write is of the last frame. It cannot stay a
			// wire, so it keeps the resource by name.
			const bool backwards = order.at(link.FromNode) > order.at(link.ToNode);
			if (enters) {
				innerLinks.push_back({RENDER_INPUTS, text, link.ToNode, link.ToPort});
				if (backwards)
					composite.Params[NAMED_READ + text] = ang::Value(text);
				else
					outerLinks.push_back({link.FromNode, link.FromPort, composite.Id, text});
			} else {
				innerLinks.push_back({link.FromNode, link.FromPort, RENDER_OUTPUTS, text});
				if (backwards)
					outerReads.push_back({link.ToNode, NAMED_READ + link.ToPort, ang::Value(text)});
				else
					outerLinks.push_back({composite.Id, text, link.ToNode, link.ToPort});
			}
		}

		// Reads by name cross the selection when the other side has the resource too.
		const auto reads = [&](bool inside, Name resource) {
			std::vector<std::pair<std::string, std::string>> found;
			for (const ang::NodeInstance &node : canvas.Nodes()) {
				if (chosen.contains(node.Id) != inside) continue;
				for (const auto &[key, value] : node.Params) {
					if (!key.starts_with(NAMED_READ) || TextOf(node, key) != resource.Text()) continue;
					const std::string input = key.substr(std::string_view(NAMED_READ).size());
					if (std::none_of(
							canvas.Links().begin(), canvas.Links().end(), [&](const ang::Link &link) {
								return link.ToNode == node.Id && link.ToPort == input;
							}
						))
						found.emplace_back(node.Id, input);
				}
			}
			return found;
		};
		std::set<std::string> named;
		for (const ang::NodeInstance &node : canvas.Nodes())
			for (const auto &[key, value] : node.Params)
				if (key.starts_with(NAMED_READ)) named.insert(TextOf(node, key));
		for (const std::string &text : named) {
			const Name resource(text);
			if (!resource.IsValid() || text.empty()) continue;
			std::vector<std::pair<std::string, std::string>> writers[2];
			for (const auto &[output, written] : names.Resources)
				if (written == resource) writers[chosen.contains(output.first) ? 1 : 0].push_back(output);
			const auto inside = reads(true, resource);
			const auto outside = reads(false, resource);
			if (!inside.empty() && (!outside.empty() || !writers[0].empty())) {
				if (!port(true, resource, "named")) return false;
				composite.Params[NAMED_READ + text] = ang::Value(text);
				for (const auto &[node, input] : inside)
					innerLinks.push_back({RENDER_INPUTS, text, node, input});
			}
			if (!outside.empty() && !writers[1].empty()) {
				const auto &[node, output] = writers[1].back();
				const std::string source = node + '\n' + output;
				const bool fresh = !sourceOf[1].contains(text);
				if (!port(false, resource, source)) return false;
				if (fresh) innerLinks.push_back({node, output, RENDER_OUTPUTS, text});
			}
		}
		if (inputs.empty() && outputs.empty()) {
			error = "no wire crosses the selection, so nothing could use the subsystem";
			return false;
		}
		for (const RenderPipelineBoundaryPort &output : outputs)
			composite.Params[KEPT_RESOURCE + std::string(output.Name.Text())] =
				ang::Value(std::string(output.Name.Text()));

		// The subsystem takes the place of the last pass it holds.
		ang::Graph before;
		if (!LoadRenderPipelineGraph(basis, before, error, catalogue)) return false;
		for (size_t index = 0; index < before.Nodes().size(); index++)
			if (chosen.contains(before.Nodes()[index].Id))
				composite.Params[PLACE_HINT] = ang::Value(static_cast<double>(index));
		for (const std::string &id : chosen) {
			const engine::core::Vector2 at = canvas.FindNode(id)->Position;
			composite.Position.X += at.X / static_cast<float>(chosen.size());
			composite.Position.Y += at.Y / static_cast<float>(chosen.size());
		}

		const auto apply = [&](ang::Graph &graph, const std::vector<ang::Edit> &edits) {
			const ang::EditResult applied = graph.Apply(std::span<const ang::Edit>(edits));
			if (!applied.Ok) error = applied.Error;
			return applied.Ok;
		};
		std::vector<ang::Edit> edits;
		for (const ang::NodeInstance &node : canvas.Nodes())
			if (!chosen.contains(node.Id)) edits.push_back(ang::edit::RemoveNode{node.Id});
		for (const bool input : {true, false}) {
			const char *id = input ? RENDER_INPUTS : RENDER_OUTPUTS;
			edits.push_back(
				ang::edit::AddNode{
					{.Id = id,
					 .Def = id,
					 .Params = {{RENDER_BOUNDARY_PARAM, RenderBoundaryValue(input ? inputs : outputs)}}}
				}
			);
		}
		std::sort(innerLinks.begin(), innerLinks.end(), [](const ang::Link &left, const ang::Link &right) {
			return std::tie(left.FromNode, left.FromPort, left.ToNode, left.ToPort) <
				   std::tie(right.FromNode, right.FromPort, right.ToNode, right.ToPort);
		});
		innerLinks.erase(std::unique(innerLinks.begin(), innerLinks.end()), innerLinks.end());
		for (const ang::Link &link : innerLinks)
			edits.push_back(ang::edit::AddLink{link});
		PipelineDocument subgraph;
		if (!apply(inner, edits) || !SaveRenderPipelineGraph(inner, basis, subgraph, error, catalogue))
			return false;

		PipelineSet wider = set;
		wider.Set(name, std::move(subgraph));
		edits.clear();
		for (const std::string &id : chosen)
			edits.push_back(ang::edit::RemoveNode{id});
		edits.push_back(ang::edit::AddNode{composite});
		for (const ang::Link &link : outerLinks)
			if (const ang::Edit add = ang::edit::AddLink{link};
				std::find(outerLinks.begin(), outerLinks.begin() + (&link - outerLinks.data()), link) ==
				outerLinks.begin() + (&link - outerLinks.data()))
				edits.push_back(add);
		for (const ang::edit::SetParam &read : outerReads)
			edits.push_back(read);
		if (!apply(outer, edits) ||
			!SaveRenderPipelineGraph(outer, basis, document, error, RenderPipelineCatalogue(wider)))
			return false;
		// An effect beside one of the passes stays beside it: inside a subsystem a pass
		// keeps its name when nothing else has it.
		for (const FrameLayer &layer : layers)
			for (const EffectPlace &effect : layer.Effects) {
				if (std::none_of(chosen.begin(), chosen.end(), [&](const std::string &id) {
						return names.Nodes.at(id) == effect.Anchor;
					}))
					continue;
				PipelineDocument kept = document;
				PipelineExpansion expansion;
				PipelineDocumentError refused;
				std::string ignored;
				if (MoveEffect(kept, effect, ignored) &&
					ExpandDocument(kept, &wider, expansion, refused) == PipelineDocumentStatus::Ok)
					document = std::move(kept);
			}
		std::string broken;
		if (!Replays(document, wider, broken) && Replays(current, set, error)) {
			error = std::move(broken);
			return false;
		}
		set = std::move(wider);
		return true;
	}

	bool ExpandComposite(
		const PipelineDocument &authored,
		const PipelineSet &set,
		Name composite,
		PipelineDocument &document,
		std::string &error
	) {
		// Its nodes come from the subgraph as it is, so its lines have to as well.
		PipelineDocument source = authored;
		for (const SubgraphInstance &held : CompositesOf(authored))
			if (held.Path == composite && held.WiredFor != 0 &&
				!MigrateComposite(source, &set, composite, error))
				return false;
		const std::span<const Edit> edits = source.Edits();
		// The composite's lines, its ports' resources and its own state.
		size_t start = edits.size();
		std::vector<bool> own(edits.size(), false);
		Name graph;
		bool enabled = true;
		std::unordered_map<uint32_t, Name> bound;
		// What it gives its subgraph's parameters.
		std::unordered_map<uint32_t, std::string> given;
		bool open = false;
		std::unordered_set<uint32_t> declaredNodes;
		std::unordered_set<uint32_t> placedNodes;
		for (size_t index = 0; index < edits.size(); index++) {
			const Edit &edit = edits[index];
			if (edit.Kind == EditKind::AddNode) {
				declaredNodes.insert(edit.Name.Id());
				open = edit.Name == composite && edit.NodeKind == Name(COMPOSITE_KIND);
				if (open) {
					start = index;
					own[index] = true;
				}
			} else if (edit.Kind == EditKind::AddResource || edit.Kind == EditKind::Enable) {
				open = false;
			}
			if (edit.Kind == EditKind::Move) placedNodes.insert(edit.Name.Id());
			if (edit.Kind == EditKind::Enable && edit.Name == composite) enabled = edit.Enabled;
			if (edit.Kind == EditKind::Set && (edit.Name.IsValid() ? edit.Name == composite : open)) {
				own[index] = true;
				if (edit.Key == Name(COMPOSITE_GRAPH_SETTING))
					graph = Name(edit.Value);
				else
					given[edit.Key.Id()] = edit.Value;
			}
			if (!open) continue;
			if (edit.Kind == EditKind::Reads || edit.Kind == EditKind::Writes) {
				own[index] = true;
				if (edit.Target.IsValid())
					bound.emplace((edit.Key.IsValid() ? edit.Key : edit.Target).Id(), edit.Target);
			}
		}
		if (start == edits.size()) {
			error = Tick(composite.Text()) + " is not a composite of this pipeline";
			return false;
		}
		std::unordered_set<uint32_t> effects;
		for (const FrameLayer &layer : LayersOf(source))
			for (const EffectPlace &effect : layer.Effects)
				effects.insert(effect.Node.Id());
		if (effects.contains(composite.Id())) {
			error = Tick(composite.Text()) + " was put into a layer, which wires it as one; open it instead";
			return false;
		}
		const PipelineDocument *inside = set.Find(graph);
		if (inside == nullptr) inside = BuiltinSubgraph(graph);

		PipelineExpansion outer;
		PipelineExpansion part;
		PipelineDocumentError refused;
		if (ExpandDocument(source, &set, outer, refused) != PipelineDocumentStatus::Ok ||
			ExpandDocument(*inside, &set, part, refused) != PipelineDocumentStatus::Ok) {
			error = std::move(refused.Reason);
			return false;
		}

		// What the subgraph's names are in this document, read off the same nodes in
		// both expansions.
		std::unordered_set<uint32_t> absent;
		for (const Edit &edit : inside->Edits())
			if (edit.Kind == EditKind::Input && edit.Optional && !bound.contains(edit.Name.Id()))
				absent.insert(edit.Name.Id());
		std::unordered_map<uint32_t, Name> nodeNames;
		std::unordered_map<uint32_t, Name> resourceNames = bound;
		std::unordered_set<uint32_t> takenResources;
		for (const FlatBlock &block : BlocksOf(outer, {}))
			for (const FlatRow &row : block.Rows)
				takenResources.insert(row.Target.Id());
		const std::vector<FlatBlock> there = BlocksOf(outer, composite);
		const std::vector<FlatBlock> here = BlocksOf(part, {});
		for (size_t index = 0; index < here.size() && index < there.size(); index++) {
			nodeNames.emplace(here[index].Node.Id(), there[index].Node);
			size_t row = 0;
			for (const FlatRow &inner : here[index].Rows) {
				if (inner.Kind == EditKind::Reads && absent.contains(inner.Target.Id())) continue;
				if (row < there[index].Rows.size() && inner.Target.IsValid())
					resourceNames.emplace(inner.Target.Id(), there[index].Rows[row].Target);
				row++;
			}
		}
		std::unordered_set<uint32_t> takenNodes = declaredNodes;
		for (const FlatBlock &block : BlocksOf(outer, {}))
			takenNodes.insert(block.Node.Id());
		std::vector<Name> made;
		for (const Edit &edit : inside->Edits()) {
			if (edit.Kind == EditKind::AddNode) {
				if (edit.NodeKind == Name(COMPOSITE_KIND)) {
					Name free = edit.Name;
					for (std::string base(edit.Name.Text()); takenNodes.contains(free.Id());)
						free = Name(base = std::string(composite.Text()) + "/" + base);
					takenNodes.insert(free.Id());
					nodeNames[edit.Name.Id()] = free;
				}
				made.push_back(nodeNames.at(edit.Name.Id()));
			}
			if (edit.Kind == EditKind::AddResource && !resourceNames.contains(edit.Name.Id()))
				resourceNames.emplace(
					edit.Name.Id(),
					takenResources.contains(edit.Name.Id())
						? Name(std::string(composite.Text()) + "/" + std::string(edit.Name.Text()))
						: edit.Name
				);
		}

		// Where the canvas shows everything now.
		const RenderPipelineCatalogue catalogue(set);
		std::unordered_map<uint32_t, engine::core::Vector2> places;
		const auto placesOf = [&](const PipelineDocument &shown, auto add) {
			ang::Graph canvas;
			if (!LoadRenderPipelineGraph(shown, canvas, error, catalogue)) return false;
			for (const ang::NodeInstance &node : canvas.Nodes())
				if (!IsRenderBoundary(node.Def)) add(Name(TextOf(node, ORIGINAL_NAME)), node.Position);
			return true;
		};
		std::vector<std::pair<Name, engine::core::Vector2>> inner;
		if (!placesOf(source, [&](Name name, engine::core::Vector2 at) { places[name.Id()] = at; }) ||
			!placesOf(*inside, [&](Name name, engine::core::Vector2 at) { inner.emplace_back(name, at); }))
			return false;
		engine::core::Vector2 corner = inner.empty() ? engine::core::Vector2{} : inner.front().second;
		for (const auto &[name, at] : inner)
			corner = {std::min(corner.X, at.X), std::min(corner.Y, at.Y)};

		std::unordered_set<uint32_t> declaredResources;
		for (size_t index = 0; index < edits.size(); index++) {
			if (edits[index].Kind == EditKind::AddResource) declaredResources.insert(edits[index].Name.Id());
			if (index < start && edits[index].Kind == EditKind::Writes)
				declaredResources.insert(edits[index].Target.Id());
		}

		// The lines of the subgraph as lines of this document. `names` gives the new
		// names of nodes inside composites; without it, lines that name one are left
		// out.
		const auto build = [&](const std::unordered_map<uint32_t, Name> *names) {
			PipelineDocument out;
			std::unordered_set<uint32_t> written = declaredNodes;
			for (const Name name : made)
				written.insert(name.Id());
			const auto reach = [&](Name &name) {
				if (written.contains(name.Id())) return true;
				if (names == nullptr) return false;
				if (const auto found = names->find(name.Id()); found != names->end()) name = found->second;
				return true;
			};
			const auto driven = [&](const Edit &parameter) {
				const auto found = nodeNames.find(parameter.Target.Id());
				return found == nodeNames.end() ? parameter.Target : found->second;
			};
			const auto inline_ = [&] {
				Name kind;
				size_t slot[2] = {0, 0};
				for (Edit edit : inside->Edits()) {
					const auto node = [&](Name &name) {
						if (const auto found = nodeNames.find(name.Id()); found != nodeNames.end())
							name = found->second;
						return reach(name);
					};
					switch (edit.Kind) {
					case EditKind::AddResource:
						if (absent.contains(edit.Name.Id())) continue;
						edit.Name = resourceNames.at(edit.Name.Id());
						if (!declaredResources.contains(edit.Name.Id())) out.Record(std::move(edit));
						break;
					case EditKind::AddNode:
						kind = edit.NodeKind;
						slot[0] = slot[1] = 0;
						edit.Name = nodeNames.at(edit.Name.Id());
						out.Record(std::move(edit));
						break;
					case EditKind::Reads:
					case EditKind::Writes: {
						const bool read = edit.Kind == EditKind::Reads;
						const std::string port = BoundPort(
							kind,
							read ? PortDirection::Input : PortDirection::Output,
							edit.Key,
							edit.Target,
							slot[read ? 0 : 1]++
						);
						if (read && absent.contains(edit.Target.Id())) break;
						if (edit.Target.IsValid()) edit.Target = resourceNames.at(edit.Target.Id());
						edit.Key =
							kind == Name(COMPOSITE_KIND) && port == edit.Target.Text() ? Name{} : Name(port);
						out.Record(std::move(edit));
						break;
					}
					case EditKind::Enable:
					case EditKind::Comment:
					case EditKind::Mute:
						if (node(edit.Name)) out.Record(std::move(edit));
						break;
					case EditKind::Set:
						if (!edit.Name.IsValid() || node(edit.Name)) out.Record(std::move(edit));
						break;
					case EditKind::Group:
						if (node(edit.Target)) out.Record(std::move(edit));
						break;
					case EditKind::Preview:
						if (const auto found = resourceNames.find(edit.Target.Id());
							found != resourceNames.end()) {
							edit.Target = found->second;
							out.Record(std::move(edit));
						}
						break;
					case EditKind::Move:
					case EditKind::Input:
					case EditKind::Output:
					case EditKind::Version:
					case EditKind::Parameter:
					case EditKind::Migrate:
					// Of a frame, and this is a subgraph.
					case EditKind::Layer:
					case EditKind::At:
						break;
					}
				}
				for (const Edit &edit : inside->Edits())
					if (edit.Kind == EditKind::Parameter)
						if (const auto value = given.find(edit.Name.Id()); value != given.end())
							if (Name target = driven(edit); reach(target))
								out.Record(
									{.Kind = EditKind::Set,
									 .Name = target,
									 .Key = edit.Key,
									 .Value = value->second}
								);
			};

			for (size_t index = 0; index < edits.size(); index++) {
				if (index == start) inline_();
				if (own[index]) continue;
				Edit edit = edits[index];
				switch (edit.Kind) {
				case EditKind::Enable:
				case EditKind::Move:
				case EditKind::Comment:
				case EditKind::Mute:
					if (edit.Name == composite || !reach(edit.Name)) continue;
					break;
				case EditKind::Set:
					if (edit.Name.IsValid() && !reach(edit.Name)) continue;
					break;
				case EditKind::Parameter:
					if (edit.Target == composite) {
						for (const Edit &setting : inside->Edits())
							if (setting.Kind == EditKind::Parameter && setting.Name == edit.Key)
								if (Name target = driven(setting); reach(target))
									out.Record(
										{.Kind = EditKind::Parameter,
										 .Name = edit.Name,
										 .Target = target,
										 .Key = setting.Key}
									);
						continue;
					}
					if (!reach(edit.Target)) continue;
					break;
				case EditKind::At:
					if (Name beside(edit.Value); beside.IsValid() && !edit.Value.empty()) {
						const bool there = reach(beside);
						edit.Value = there ? std::string(beside.Text()) : std::string();
						if (!there) edit.Key = Name(Describe(LayerPoint::End));
					}
					break;
				case EditKind::Group:
					if (edit.Target == composite) {
						for (const Name name : made)
							out.Record({.Kind = EditKind::Group, .Name = edit.Name, .Target = name});
						continue;
					}
					if (!reach(edit.Target)) continue;
					break;
				default:
					break;
				}
				out.Record(std::move(edit));
			}
			// Last, because a composite that is off wins over every switch inside it.
			if (!enabled)
				for (const Name name : made)
					out.Record({.Kind = EditKind::Enable, .Name = name, .Enabled = false});
			for (const Edit &edit : edits)
				if (edit.Kind == EditKind::AddNode && edit.Name != composite &&
					!placedNodes.contains(edit.Name.Id())) {
					const engine::core::Vector2 at = places.at(edit.Name.Id());
					out.Record({.Kind = EditKind::Move, .Name = edit.Name, .X = at.X, .Y = at.Y});
				}
			const engine::core::Vector2 origin = places.at(composite.Id());
			for (const auto &[name, at] : inner)
				out.Record(
					{.Kind = EditKind::Move,
					 .Name = nodeNames.at(name.Id()),
					 .X = origin.X + at.X - corner.X,
					 .Y = origin.Y + at.Y - corner.Y}
				);
			return out;
		};

		// Nodes run in one order before and after, so the flat names pair up.
		PipelineDocument plain = build(nullptr);
		PipelineExpansion after;
		if (ExpandDocument(plain, &set, after, refused) != PipelineDocumentStatus::Ok) {
			error = std::move(refused.Reason);
			return false;
		}
		std::unordered_map<uint32_t, Name> flatNames;
		// An effect beside a node in here stands at the end of its layer until that node's
		// name is known, so effects are left out of both.
		const auto wired = [&](const PipelineExpansion &expansion) {
			std::vector<FlatBlock> blocks = BlocksOf(expansion, {});
			std::erase_if(blocks, [&](const FlatBlock &block) {
				const std::string path(expansion.CompositeOf(block.Node).Text());
				return effects.contains(block.Node.Id()) ||
					   effects.contains(Name(path.substr(0, path.find('/'))).Id());
			});
			return blocks;
		};
		const std::vector<FlatBlock> was = wired(outer);
		const std::vector<FlatBlock> is = wired(after);
		for (size_t index = 0; index < was.size() && index < is.size(); index++)
			flatNames.emplace(was[index].Node.Id(), is[index].Node);
		document = build(&flatNames);
		return Replays(document, set, error);
	}
}
