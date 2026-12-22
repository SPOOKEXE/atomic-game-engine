#include <algorithm>
#include <optional>
#include <studio/RenderPipelineGraph.hpp>
#include <studio/RenderPipelineTrace.hpp>

namespace studio {

	namespace {
		using engine::core::Name;
		using namespace engine::graph;

		// Whether a composite path is `composite` or inside it.
		bool PathWithin(std::string_view path, std::string_view composite) {
			return path == composite || (path.size() > composite.size() && path.starts_with(composite) &&
										 path[composite.size()] == '/');
		}

		// The flat nodes of an expansion, as places in its node order.
		struct FlatNode {
			Name Flat;
			// The composite path, or nothing for a node of the document itself.
			std::string Path;
		};

		std::vector<FlatNode> FlatNodesOf(const PipelineExpansion &expansion) {
			std::vector<FlatNode> nodes;
			for (const Edit &edit : expansion.Flat.Edits()) {
				if (edit.Kind != EditKind::AddNode) continue;
				const auto path = expansion.CompositeOf.find(edit.Name.Id());
				nodes.push_back(
					{edit.Name,
					 path == expansion.CompositeOf.end() ? std::string() : std::string(path->second.Text())}
				);
			}
			return nodes;
		}

		// The last node of a subgraph that writes a resource, by place, and its port.
		std::optional<std::pair<size_t, Name>> LastWriter(const PipelineExpansion &expansion, Name resource) {
			std::optional<std::pair<size_t, Name>> found;
			RenderGraph graph;
			PipelineDocumentError ignored;
			if (ReplayDocument(expansion.Flat, nullptr, graph, ignored) != PipelineDocumentStatus::Ok)
				return found;
			for (uint32_t value = 1; value <= graph.Count(); value++) {
				const Node &node = *graph.Find(NodeId{value});
				for (size_t slot = 0; slot < node.Writes.size(); slot++)
					if (graph.FindResourceDesc(node.Writes[slot])->Name == resource)
						found = {value - 1, node.WritePorts[slot]};
			}
			return found;
		}
	}

	const ResourceDesc *RenderPipelineTrace::Output(const std::string &node, std::string_view port) const {
		const auto found = Outputs.find({node, std::string(port)});
		return found == Outputs.end() ? nullptr : Graph.FindResourceDesc(found->second);
	}

	bool TraceRenderPipeline(
		const PipelineDocument &frame,
		std::span<const Name> path,
		const PipelineDocument &shown,
		const engine::ang::Graph &canvas,
		const RenderPipelineNames &names,
		const RenderPipelineCatalogue &catalogue,
		RenderPipelineTrace &trace,
		std::string &error
	) {
		trace = {};
		const PipelineSet *library = &catalogue.Library();
		PipelineExpansion whole;
		PipelineExpansion part;
		PipelineDocumentError refused;
		if (ExpandDocument(frame, library, whole, refused) != PipelineDocumentStatus::Ok ||
			ExpandDocument(shown, library, part, refused) != PipelineDocumentStatus::Ok ||
			ReplayDocument(whole.Flat, nullptr, trace.Graph, refused) != PipelineDocumentStatus::Ok) {
			error = std::move(refused.Reason);
			return false;
		}
		Name offender;
		if (const GraphStatus status = trace.Graph.Compile(trace.Compiled, offender);
			status != GraphStatus::Ok) {
			error =
				std::string(engine::graph::Describe(status)) + ": \"" + std::string(offender.Text()) + "\"";
			return false;
		}
		trace.CompositeOf = whole.CompositeOf;

		// The nodes inside one composite are in the same order wherever its subgraph
		// is expanded, so a place in the shown document is a place in the frame.
		std::string prefix;
		for (const Name composite : path)
			prefix += (prefix.empty() ? "" : "/") + std::string(composite.Text());
		std::vector<NodeId> places;
		const std::vector<FlatNode> flat = FlatNodesOf(whole);
		for (size_t index = 0; index < flat.size(); index++)
			if (prefix.empty() || PathWithin(flat[index].Path, prefix))
				places.push_back(NodeId{static_cast<uint32_t>(index + 1)});
		const std::vector<FlatNode> own = FlatNodesOf(part);
		if (places.size() != own.size()) {
			error = "the frame does not hold the subgraph shown here";
			return false;
		}

		const auto output =
			[&](const std::string &canvasNode, std::string_view port, NodeId id, Name wanted) {
				const Node &node = *trace.Graph.Find(id);
				for (size_t slot = 0; slot < node.Writes.size(); slot++)
					if (node.WritePorts[slot] == wanted)
						trace.Outputs[{canvasNode, std::string(port)}] = node.Writes[slot];
			};
		std::unordered_map<uint32_t, PipelineExpansion> subgraphs;
		for (const engine::ang::NodeInstance &held : canvas.Nodes()) {
			const auto name = names.Nodes.find(held.Id);
			if (name == names.Nodes.end()) continue;
			const Name graph = RenderCompositeGraph(held.Def);
			std::vector<NodeId> nodes;
			for (size_t place = 0; place < own.size(); place++)
				if (graph.IsValid() ? PathWithin(own[place].Path, name->second.Text())
									: own[place].Path.empty() && own[place].Flat == name->second)
					nodes.push_back(places[place]);
			const RenderPipelineNodeType type = catalogue.TypeOf(held);
			if (!graph.IsValid()) {
				for (const PortSpec &port : type.Outputs)
					if (!nodes.empty()) output(held.Id, port.Name.Text(), nodes.front(), port.Name);
			} else if (const PipelineDocument *document = catalogue.Document(graph)) {
				const auto [expanded, fresh] = subgraphs.try_emplace(graph.Id());
				if (fresh) ExpandDocument(*document, library, expanded->second, refused);
				for (const PortSpec &port : type.Outputs)
					if (const auto writer = LastWriter(expanded->second, port.Name);
						writer.has_value() && writer->first < nodes.size())
						output(held.Id, port.Name.Text(), nodes[writer->first], writer->second);
			}
			trace.Nodes.emplace(held.Id, std::move(nodes));
		}
		return true;
	}
}
