#include "RenderPipelineDocumentAdapter.hpp"

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/graph/SubgraphAssets.hpp>
#include <engine/render/presentation/WorldFrame.hpp>

#include <algorithm>
#include <studio/RenderPipelineCatalogue.hpp>
#include <utility>

namespace studio::render_pipeline {

	namespace {
		// The port a `reads` or `writes` line is for. On a composite a line without
		// one is for the port called like the resource.
		engine::core::Name PortOf(const engine::graph::Edit &row, engine::core::Name kind) {
			return row.Key.IsValid() || kind.Text() != engine::graph::COMPOSITE_KIND ? row.Key : row.Target;
		}
	}

	std::vector<AuthoredNode> AuthoredNodes(const engine::graph::PipelineDocument &document) {
		using namespace engine::graph;
		std::vector<AuthoredNode> nodes;
		AuthoredNode *current = nullptr;
		for (const Edit &edit : document.Edits()) {
			switch (edit.Kind) {
			case EditKind::AddNode:
				nodes.push_back({});
				nodes.back().Name = edit.Name;
				nodes.back().Kind = edit.NodeKind;
				nodes.back().Scope = edit.Scope;
				current = &nodes.back();
				break;
			case EditKind::Reads:
			case EditKind::Writes:
				if (current != nullptr) {
					auto &bindings = edit.Kind == EditKind::Reads ? current->Reads : current->Writes;
					bindings.push_back({std::string(PortOf(edit, current->Kind).Text()), edit.Target});
				}
				break;
			case EditKind::Set:
				if (edit.Name.IsValid()) {
					for (AuthoredNode &node : nodes)
						if (node.Name == edit.Name) node.Parameters.push_back({edit.Key, edit.Value});
				} else if (current != nullptr) {
					current->Parameters.push_back({edit.Key, edit.Value});
				}
				break;
			case EditKind::Enable:
				for (AuthoredNode &node : nodes)
					if (node.Name == edit.Name) node.Enabled = edit.Enabled;
				current = nullptr;
				break;
			case EditKind::Move:
				for (AuthoredNode &node : nodes)
					if (node.Name == edit.Name) {
						node.X = edit.X;
						node.Y = edit.Y;
						node.Moved = true;
					}
				break;
			case EditKind::At:
				if (current != nullptr) {
					EffectPlace place{current->Name, edit.Target, {}, engine::core::Name(edit.Value)};
					ParseLayerPoint(edit.Key.Text(), place.Point);
					current->Place = place;
				}
				break;
			case EditKind::AddResource:
			case EditKind::Layer:
				current = nullptr;
				break;
			case EditKind::Group:
			case EditKind::Comment:
			case EditKind::Mute:
			case EditKind::Preview:
			case EditKind::Input:
			case EditKind::Output:
			case EditKind::Version:
			case EditKind::Parameter:
			case EditKind::Migrate:
				break;
			}
		}
		return nodes;
	}

	std::vector<engine::core::Name> FrameChoices(const engine::graph::PipelineSet &profiles) {
		std::vector<engine::core::Name> names = engine::graph::FrameNames(profiles);
		for (const engine::core::Name name : engine::graph::BuiltinFrames())
			if (profiles.Find(name) == nullptr) names.push_back(name);
		return names;
	}

	std::vector<engine::core::Name> FallbackChoices(const engine::graph::PipelineSet &profiles) {
		std::vector<engine::core::Name> names = FrameChoices(profiles);
		std::erase_if(names, [&](engine::core::Name name) {
			return engine::render::TracesRays(*engine::graph::FindFrame(profiles, name), &profiles);
		});
		return names;
	}

	EffectNodes FindEffectNodes(const engine::graph::PipelineSet &profiles, engine::core::Name profile) {
		EffectNodes found;
		const engine::graph::PipelineDocument *document = profiles.Find(profile);
		if (document == nullptr) return found;
		for (const AuthoredNode &node : AuthoredNodes(engine::graph::FlatDocument(*document, &profiles))) {
			bool visual = false;
			for (const engine::graph::NodeParameter &setting : node.Parameters)
				if (setting.Key.Text() == "attachment") visual = setting.Value == "visual";
			if (!node.Name.IsValid() || !node.Enabled || !visual) continue;
			if (node.Kind.Text() == "dispatch") found.Compute.push_back(node.Name);
			if (node.Kind.Text() == "raster") found.PostProcess.push_back(node.Name);
		}
		return found;
	}

	const EffectNodes &
	EffectNodeCache::For(const engine::graph::PipelineSet &profiles, engine::core::Name profile) {
		if (Revision != profiles.Revision() || Profile != profile) {
			Found = FindEffectNodes(profiles, profile);
			Profile = profile;
			Revision = profiles.Revision();
		}
		return Found;
	}

	namespace {
		using engine::core::Name;
		using engine::graph::Edit;
		using engine::graph::EditKind;
		using engine::graph::NodeKindSpec;
		using engine::graph::PipelineDocument;
		using engine::graph::PipelineSet;
		using engine::graph::PortSpec;

		const AuthoredNode *FindNode(const std::vector<AuthoredNode> &nodes, Name name) {
			for (const AuthoredNode &node : nodes)
				if (node.Name == name) return &node;
			return nullptr;
		}

		// A document's nodes with its composites expanded, under the names an edit
		// reaches them by. The authored nodes when it does not expand.
		std::vector<AuthoredNode> FlatNodes(const PipelineDocument &document, const PipelineSet &library) {
			engine::graph::PipelineExpansion expansion;
			engine::graph::PipelineDocumentError refused;
			const auto expanded = engine::graph::ExpandDocument(document, &library, expansion, refused);
			return AuthoredNodes(
				expanded == engine::graph::PipelineDocumentStatus::Ok ? expansion.Flat : document
			);
		}

		// Whether an `enable` or `move` line can name this: a node of the document,
		// a composite, or a node inside one.
		bool NamesNode(
			const PipelineDocument &document, const PipelineSet &library, Name name, std::string &error
		) {
			if (FindNode(AuthoredNodes(document), name) != nullptr ||
				FindNode(FlatNodes(document, library), name) != nullptr)
				return true;
			error = "no node named '" + std::string(name.Text()) + "'";
			return false;
		}

		// What a node of the document can be wired by: its kind's ports, or the
		// boundary of the subgraph a composite names.
		struct NodePorts {
			const AuthoredNode *Node = nullptr;
			// Null for a composite.
			const NodeKindSpec *Kind = nullptr;
			std::vector<PortSpec> Inputs;
			std::vector<PortSpec> Outputs;
		};

		const PipelineDocument *Subgraph(const PipelineSet &library, Name name) {
			const PipelineDocument *document = library.Find(name);
			if (document == nullptr) document = engine::graph::BuiltinSubgraph(name);
			return document != nullptr && engine::graph::IsSubgraph(*document) ? document : nullptr;
		}

		// False with a refusal naming what is missing. Ports of a node inside a
		// composite belong to its subgraph.
		bool FindPorts(
			const std::vector<AuthoredNode> &nodes,
			const PipelineSet &library,
			Name name,
			NodePorts &ports,
			std::string &error
		) {
			ports.Node = FindNode(nodes, name);
			if (ports.Node == nullptr) {
				error = "no node named '" + std::string(name.Text()) + "' on this canvas";
				return false;
			}
			if (ports.Node->Kind == Name(engine::graph::COMPOSITE_KIND)) {
				Name graph;
				for (const engine::graph::NodeParameter &setting : ports.Node->Parameters)
					if (setting.Key == Name(engine::graph::COMPOSITE_GRAPH_SETTING))
						graph = Name(setting.Value);
				const PipelineDocument *held = Subgraph(library, graph);
				if (held == nullptr) {
					error = "composite '" + std::string(name.Text()) + "' names no subgraph";
					return false;
				}
				RenderPipelineSubgraph read = ReadRenderPipelineSubgraph(graph, *held, library);
				ports.Inputs = std::move(read.Inputs);
				ports.Outputs = std::move(read.Outputs);
				return true;
			}
			ports.Kind = engine::graph::NodeCatalogue::Find(ports.Node->Kind);
			if (ports.Kind == nullptr) {
				error = "node '" + std::string(name.Text()) + "' has an unregistered kind";
				return false;
			}
			ports.Inputs = ports.Kind->Inputs;
			ports.Outputs = ports.Kind->Outputs;
			return true;
		}

		const PortSpec *FindPort(const std::vector<PortSpec> &ports, Name port) {
			for (const PortSpec &spec : ports)
				if (spec.Name == port) return &spec;
			return nullptr;
		}

		bool HasResource(const PipelineDocument &document, Name name) {
			for (const Edit &edit : document.Edits())
				if ((edit.Kind == EditKind::AddResource && edit.Name == name) ||
					(edit.Kind == EditKind::Writes && edit.Target == name))
					return true;
			return false;
		}

		// Replaces `document` with `edits` when they replay, which is the one
		// check every edit below shares. A composite still waiting for an input is
		// taken as a pass with an empty row is: the wire comes next.
		bool Commit(
			PipelineDocument &document,
			const PipelineSet &library,
			const std::vector<Edit> &edits,
			std::string &error
		) {
			PipelineDocument next;
			for (const Edit &edit : edits)
				next.Record(edit);
			engine::graph::RenderGraph graph;
			engine::graph::PipelineDocumentError refused;
			using engine::graph::PipelineDocumentStatus;
			const PipelineDocumentStatus status =
				engine::graph::ReplayDocument(next, &library, graph, refused);
			if (status != PipelineDocumentStatus::Ok && status != PipelineDocumentStatus::UnboundInput) {
				error = "the edited document does not replay: " + refused.Reason;
				return false;
			}
			document = std::move(next);
			return true;
		}

		// Binds `port`'s row of `kind` on `node` to `target`, which may be the
		// invalid name for an empty row. A node's rows sit in the contiguous run
		// after its `AddNode`; a row that is missing is added at the end of it.
		std::vector<Edit>
		Bind(const PipelineDocument &document, Name node, EditKind kind, Name port, Name target) {
			std::vector<Edit> edits(document.Edits().begin(), document.Edits().end());
			size_t runEnd = edits.size();
			bool inRun = false;
			Name nodeKind;
			for (size_t index = 0; index < edits.size(); ++index) {
				Edit &edit = edits[index];
				if (edit.Kind == EditKind::AddNode) {
					if (inRun) {
						runEnd = index;
						inRun = false;
					}
					if (edit.Name == node) {
						inRun = true;
						nodeKind = edit.NodeKind;
						runEnd = index + 1;
					}
					continue;
				}
				const bool row = edit.Kind == EditKind::Reads || edit.Kind == EditKind::Writes ||
								 edit.Kind == EditKind::Set || edit.Kind == EditKind::At;
				if (!inRun) continue;
				if (!row) {
					inRun = false;
					continue;
				}
				runEnd = index + 1;
				if (edit.Kind == kind && PortOf(edit, nodeKind) == port) {
					edit.Key = port;
					edit.Target = target;
					return edits;
				}
			}
			Edit row;
			row.Kind = kind;
			row.Key = port;
			row.Target = target;
			edits.insert(edits.begin() + static_cast<ptrdiff_t>(runEnd), row);
			return edits;
		}

		// Nodes run in document order, so a node that feeds an earlier one moves in
		// front of it, unless it reads something made in between.
		std::vector<Edit> RunBefore(const PipelineDocument &document, Name first, Name second) {
			std::vector<Edit> edits(document.Edits().begin(), document.Edits().end());
			const auto start = [&](Name node) {
				return std::find_if(edits.begin(), edits.end(), [&](const Edit &edit) {
					return edit.Kind == EditKind::AddNode && edit.Name == node;
				});
			};
			const auto row = [](const Edit &edit) {
				return edit.Kind == EditKind::Reads || edit.Kind == EditKind::Writes ||
					   edit.Kind == EditKind::At || (edit.Kind == EditKind::Set && !edit.Name.IsValid());
			};
			const auto from = start(first);
			const auto to = start(second);
			if (from < to) return edits;
			const auto end = std::find_if_not(from + 1, edits.end(), row);
			const bool waits = std::any_of(from, end, [&](const Edit &read) {
				return read.Kind == EditKind::Reads && read.Target.IsValid() &&
					   std::any_of(to, from, [&](const Edit &edit) {
						   return edit.Kind == EditKind::Writes && edit.Target == read.Target;
					   });
			});
			if (!waits) std::rotate(to, from, end);
			return edits;
		}
	}

	bool AddNode(
		PipelineDocument &document,
		const PipelineSet &library,
		Name name,
		Name kind,
		float x,
		float y,
		std::string &error
	) {
		if (!name.IsValid()) {
			error = "a node needs a name";
			return false;
		}
		std::vector<AuthoredNode> nodes = FlatNodes(document, library);
		if (FindNode(nodes, name) != nullptr || FindNode(AuthoredNodes(document), name) != nullptr) {
			error = "a node named '" + std::string(name.Text()) + "' already exists";
			return false;
		}
		const NodeKindSpec *spec = engine::graph::NodeCatalogue::Find(kind);
		const PipelineDocument *graph = spec == nullptr ? Subgraph(library, kind) : nullptr;
		if (spec == nullptr && graph == nullptr) {
			error = "no node kind or subgraph named '" + std::string(kind.Text()) + "'";
			return false;
		}
		RenderPipelineSubgraph ports;
		if (graph != nullptr)
			ports = ReadRenderPipelineSubgraph(kind, *graph, library);
		else
			ports = {.Scope = spec->Scope, .Inputs = spec->Inputs, .Outputs = spec->Outputs};
		if (spec != nullptr && !spec->Repeatable)
			for (const AuthoredNode &node : nodes)
				if (node.Kind == kind) {
					error = "kind '" + std::string(kind.Text()) + "' may appear once, and '" +
							std::string(node.Name.Text()) + "' is already one";
					return false;
				}

		std::vector<Edit> edits(document.Edits().begin(), document.Edits().end());
		Edit add;
		add.Kind = EditKind::AddNode;
		add.Name = name;
		add.NodeKind = graph != nullptr ? Name(engine::graph::COMPOSITE_KIND) : kind;
		add.Scope = ports.Scope;
		edits.push_back(add);
		if (graph != nullptr)
			edits.push_back(
				{.Kind = EditKind::Set,
				 .Key = Name(engine::graph::COMPOSITE_GRAPH_SETTING),
				 .Value = std::string(kind.Text())}
			);
		for (const PortSpec &port : ports.Inputs) {
			Edit row;
			row.Kind = EditKind::Reads;
			row.Key = port.Name;
			edits.push_back(row);
		}
		for (const PortSpec &port : ports.Outputs) {
			Edit row;
			row.Kind = EditKind::Writes;
			row.Key = port.Name;
			edits.push_back(row);
		}
		Edit move;
		move.Kind = EditKind::Move;
		move.Name = name;
		move.X = x;
		move.Y = y;
		edits.push_back(move);
		return Commit(document, library, edits, error);
	}

	bool MoveNode(
		PipelineDocument &document,
		const PipelineSet &library,
		Name name,
		float x,
		float y,
		std::string &error
	) {
		if (!NamesNode(document, library, name, error)) return false;
		std::vector<Edit> edits(document.Edits().begin(), document.Edits().end());
		Edit move;
		move.Kind = EditKind::Move;
		move.Name = name;
		move.X = x;
		move.Y = y;
		edits.push_back(move);
		return Commit(document, library, edits, error);
	}

	bool SetNodeEnabled(
		PipelineDocument &document, const PipelineSet &library, Name name, bool enabled, std::string &error
	) {
		if (!NamesNode(document, library, name, error)) return false;
		std::vector<Edit> edits(document.Edits().begin(), document.Edits().end());
		Edit enable;
		enable.Kind = EditKind::Enable;
		enable.Name = name;
		enable.Enabled = enabled;
		edits.push_back(enable);
		return Commit(document, library, edits, error);
	}

	bool ConnectPorts(
		PipelineDocument &document,
		const PipelineSet &library,
		Name from,
		Name output,
		Name to,
		Name input,
		Name &resource,
		std::string &error
	) {
		const std::vector<AuthoredNode> nodes = AuthoredNodes(document);
		NodePorts source;
		NodePorts sink;
		if (!FindPorts(nodes, library, from, source, error) || !FindPorts(nodes, library, to, sink, error))
			return false;
		const PortSpec *out = FindPort(source.Outputs, output);
		if (out == nullptr) {
			error = "'" + std::string(from.Text()) + "' has no output '" + std::string(output.Text()) + "'";
			return false;
		}
		const PortSpec *in = FindPort(sink.Inputs, input);
		if (in == nullptr) {
			error = "'" + std::string(to.Text()) + "' has no input '" + std::string(input.Text()) + "'";
			return false;
		}
		if (out->Kind != in->Kind) {
			error = std::string("cannot wire a ") + engine::graph::Describe(out->Kind) + " output into a " +
					engine::graph::Describe(in->Kind) + " input";
			return false;
		}

		// The output's existing resource, so one output can feed many inputs.
		Name shared;
		for (const Binding &binding : source.Node->Writes)
			if (binding.Port == output.Text() && binding.Resource.IsValid()) shared = binding.Resource;

		PipelineDocument working = document;
		if (!shared.IsValid()) {
			const std::string base = std::string(from.Text()) + "." + std::string(output.Text());
			shared = Name(base);
			for (int suffix = 2; HasResource(working, shared); ++suffix)
				shared = Name(base + "." + std::to_string(suffix));
			std::vector<Edit> edits = Bind(working, from, EditKind::Writes, output, shared);
			// What a composite writes is declared inside its subgraph.
			if (source.Kind != nullptr)
				edits.insert(
					edits.begin(),
					{.Kind = EditKind::AddResource,
					 .Name = shared,
					 .Resource = out->Kind,
					 .Format = out->Format}
				);
			working = {};
			for (const Edit &edit : edits)
				working.Record(edit);
		}
		PipelineDocument bound;
		for (const Edit &edit : Bind(working, to, EditKind::Reads, input, shared))
			bound.Record(edit);
		if (!Commit(working, library, RunBefore(bound, from, to), error)) return false;
		document = std::move(working);
		resource = shared;
		return true;
	}

	bool DisconnectPort(
		PipelineDocument &document, const PipelineSet &library, Name node, Name port, std::string &error
	) {
		const std::vector<AuthoredNode> nodes = AuthoredNodes(document);
		NodePorts ports;
		if (!FindPorts(nodes, library, node, ports, error)) return false;
		const bool input = FindPort(ports.Inputs, port) != nullptr;
		const bool output = FindPort(ports.Outputs, port) != nullptr;
		const bool wired =
			std::any_of(ports.Node->Reads.begin(), ports.Node->Reads.end(), [&](const Binding &binding) {
				return binding.Port == port.Text() && binding.Resource.IsValid();
			});
		const EditKind kind = input && (wired || !output) ? EditKind::Reads : EditKind::Writes;
		if (!input && !output) {
			error = "'" + std::string(node.Text()) + "' has no port '" + std::string(port.Text()) + "'";
			return false;
		}
		return Commit(document, library, Bind(document, node, kind, port, Name{}), error);
	}

	bool ChangeLayers(
		PipelineDocument &document,
		const PipelineSet &library,
		const std::function<bool(PipelineDocument &, std::string &)> &change,
		std::string &error
	) {
		PipelineDocument changed = document;
		if (!change(changed, error)) return false;
		const std::vector<Edit> edits(changed.Edits().begin(), changed.Edits().end());
		return Commit(document, library, edits, error);
	}

	bool SetNodeParameter(
		PipelineDocument &document,
		const PipelineSet &library,
		Name name,
		Name parameter,
		const std::string &value,
		std::string &error
	) {
		const std::vector<AuthoredNode> authored = AuthoredNodes(document);
		const bool own = FindNode(authored, name) != nullptr;
		const std::vector<AuthoredNode> nodes = own ? authored : FlatNodes(document, library);
		const AuthoredNode *node = FindNode(nodes, name);
		if (node == nullptr) {
			error = "no node named '" + std::string(name.Text()) + "'";
			return false;
		}
		const NodeKindSpec *spec = engine::graph::NodeCatalogue::Find(node->Kind);
		if (node->Kind == Name(engine::graph::COMPOSITE_KIND)) {
			Name graph;
			for (const engine::graph::NodeParameter &held : node->Parameters)
				if (held.Key == Name(engine::graph::COMPOSITE_GRAPH_SETTING)) graph = Name(held.Value);
			const PipelineDocument *inner = library.Find(graph);
			if (inner == nullptr) inner = engine::graph::BuiltinSubgraph(graph);
			const std::vector<engine::graph::SubgraphParameter> parameters =
				inner == nullptr ? std::vector<engine::graph::SubgraphParameter>{}
								 : engine::graph::ParametersOf(*inner, &library);
			if (std::none_of(parameters.begin(), parameters.end(), [&](const auto &known) {
					return known.Spec.Name == parameter;
				})) {
				error = "subgraph '" + std::string(graph.Text()) + "' has no parameter '" +
						std::string(parameter.Text()) + "'; set a node inside '" + std::string(name.Text()) +
						"' by its name";
				return false;
			}
		} else if (spec == nullptr ||
				   std::none_of(
					   spec->Params.begin(),
					   spec->Params.end(),
					   [&](const engine::graph::ParameterSpec &known) { return known.Name == parameter; }
				   )) {
			error = "kind '" + std::string(node->Kind.Text()) + "' has no parameter '" +
					std::string(parameter.Text()) + "'";
			return false;
		}
		// One line says it, wherever the document said it before.
		std::vector<Edit> edits;
		size_t at = 0;
		Name open;
		for (const Edit &edit : document.Edits()) {
			if (edit.Kind == EditKind::AddNode) open = edit.Name;
			const bool row = edit.Kind == EditKind::Reads || edit.Kind == EditKind::Writes ||
							 edit.Kind == EditKind::Set || edit.Kind == EditKind::At;
			if (edit.Kind == EditKind::Set && edit.Key == parameter &&
				(edit.Name.IsValid() ? edit.Name : open) == name)
				continue;
			if (edit.Kind != EditKind::AddNode && !row) open = {};
			edits.push_back(edit);
			if (open == name && (row ? !edit.Name.IsValid() : true)) at = edits.size();
		}
		if (!value.empty()) {
			if (own)
				edits.insert(
					edits.begin() + static_cast<ptrdiff_t>(at),
					{.Kind = EditKind::Set, .Key = parameter, .Value = value}
				);
			else
				edits.push_back({.Kind = EditKind::Set, .Name = name, .Key = parameter, .Value = value});
		}
		return Commit(document, library, edits, error);
	}
}
