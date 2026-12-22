#include "RenderPipelineCanvas.hpp"

#include <engine/core/Chars.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <studio/RenderPipelineCatalogue.hpp>
#include <studio/RenderPipelineGraph.hpp>
#include <tuple>

namespace studio {

	namespace {
		using engine::core::Name;
		using namespace engine::graph;
		namespace ang = engine::ang;

		std::string_view ResourceTypeId(ResourceKind kind) {
			switch (kind) {
			case ResourceKind::Colour:
			case ResourceKind::Depth:
			case ResourceKind::Texture:
			case ResourceKind::Storage:
				return RENDER_IMAGE_TYPE;
			case ResourceKind::Buffer:
				return "render.buffer";
			case ResourceKind::Camera:
				return "render.camera";
			case ResourceKind::Entities:
				return "render.entities";
			}
			return ang::ANY_TYPE;
		}

		ang::ParamDef ToggleParam(std::string name, std::string label, bool fallback) {
			return {
				.Name = std::move(name),
				.Type = "bool",
				.Default = ang::Value(fallback),
				.Label = std::move(label),
				.Widget = "toggle"
			};
		}

		ang::ParamDef
		SelectParam(std::string name, std::string label, std::vector<std::string> choices, size_t chosen) {
			ang::Value fallback =
				chosen < choices.size() ? ang::Value(choices[chosen]) : ang::Value(std::string());
			return {
				.Name = std::move(name),
				.Type = "string",
				.Default = std::move(fallback),
				.Label = std::move(label),
				.Widget = "select",
				.Choices = std::move(choices)
			};
		}

		ang::ParamDef NumberParam(std::string name, std::string label, double fallback) {
			return {
				.Name = std::move(name),
				.Type = "number",
				.Default = ang::Value(fallback),
				.Label = std::move(label),
				.Widget = "number"
			};
		}

		ang::ParamDef TextParam(std::string name, std::string label, std::string fallback) {
			return {
				.Name = std::move(name),
				.Type = "string",
				.Default = ang::Value(std::move(fallback)),
				.Label = std::move(label),
				.Widget = "text"
			};
		}

		void DefineResourceTypes(ang::Registry &types) {
			const auto unpack = [](uint32_t hex) {
				return engine::core::Color3{
					static_cast<float>((hex >> 16) & 0xFF) / 255.0f,
					static_cast<float>((hex >> 8) & 0xFF) / 255.0f,
					static_cast<float>(hex & 0xFF) / 255.0f
				};
			};
			for (const auto &[id, label, tint] : std::array{
					 std::tuple{RENDER_IMAGE_TYPE, "IMAGE", 0xD07852u},
					 std::tuple{"render.buffer", "Buffer", 0xB39A58u},
					 std::tuple{"render.camera", "Camera", 0x53A7A0u},
					 std::tuple{"render.entities", "Entities", 0x73A856u},
				 }) {
				types.DefineType({.Id = id, .Label = label, .Wire = unpack(tint)});
			}
		}

		// The control a declared setting gets.
		ang::ParamDef AuthoredParam(const ParameterSpec &parameter) {
			const std::string key(parameter.Name.Text());
			switch (parameter.Widget) {
			case ParameterWidget::Text:
				break;
			case ParameterWidget::Number: {
				double fallback = 0.0;
				engine::core::FromChars(
					parameter.Default.data(), parameter.Default.data() + parameter.Default.size(), fallback
				);
				if (parameter.HasRange) fallback = std::clamp(fallback, parameter.Minimum, parameter.Maximum);
				ang::ParamDef made = NumberParam(key, parameter.Label, fallback);
				if (parameter.HasRange) {
					made.Minimum = parameter.Minimum;
					made.Maximum = parameter.Maximum;
				}
				return made;
			}
			case ParameterWidget::Toggle:
				return ToggleParam(key, parameter.Label, parameter.Default == "true");
			case ParameterWidget::Select: {
				const auto selected =
					std::find(parameter.Options.begin(), parameter.Options.end(), parameter.Default);
				return SelectParam(
					key,
					parameter.Label,
					parameter.Options,
					selected == parameter.Options.end()
						? 0
						: static_cast<size_t>(selected - parameter.Options.begin())
				);
			}
			}
			return TextParam(key, parameter.Label, parameter.Default);
		}

		ang::NodeDef PassType(const NodeKindSpec &spec) {
			ang::NodeDef def;
			def.Id = std::string(RENDER_PASS_PREFIX) + spec.Declaration.Id;
			def.Label = spec.Label.empty() ? std::string(spec.Kind.Text()) : spec.Label;
			def.Category = Describe(spec.Category);
			for (const auto &port : spec.Declaration.Ports) {
				ResourceKind kind;
				if (!ResourceKindFromPortType(port.ValueType, kind)) continue;
				const bool input = port.Direction == engine::graphcore::PortDirection::Input;
				// Inputs are optional: an unlinked read names an external resource.
				(input ? def.Inputs : def.Outputs)
					.push_back(
						{.Name = port.Id,
						 .Type = std::string(ResourceTypeId(kind)),
						 .Dir = input ? ang::Direction::Input : ang::Direction::Output,
						 .Optional = input}
					);
			}
			if (!RenderPipelinePreviewPort(def.Id).empty()) {
				def.Params.push_back(ToggleParam("preview.enabled", "Preview", true));
				def.Params.push_back(ToggleParam("preview.reverse-spectrum", "Reverse spectrum", false));
			}
			def.Params.push_back(ToggleParam("enabled", "Enabled", true));
			def.Params.push_back(ToggleParam("profile", "Profile", true));
			def.Params.push_back(SelectParam(
				"scope",
				"Scope",
				{"world", "view", "frame"},
				spec.Scope == NodeScope::World	? 0
				: spec.Scope == NodeScope::View ? 1
												: 2
			));
			def.Params.push_back(
				SelectParam("queue", "Queue", {"auto", "cpu", "graphics", "compute", "transfer"}, 0)
			);
			def.Params.push_back(SelectParam("async", "Async", {"auto", "allow", "serial"}, 0));
			for (const ParameterSpec &parameter : spec.Params)
				def.Params.push_back(AuthoredParam(parameter));
			for (const PortSpec &port : spec.Outputs) {
				const std::string output(port.Name.Text());
				const auto setting = [&](std::string_view name) {
					return "resource." + output + "." + std::string(name);
				};
				def.Params.push_back(
					SelectParam(setting("lifetime"), output + " lifetime", {"transient", "external"}, 0)
				);
				def.Params.push_back(SelectParam(
					setting("resolution"),
					output + " resolution",
					{"full", "half", "quarter", "eighth", "fixed"},
					0
				));
				def.Params.push_back(NumberParam(setting("width"), output + " width", 1920));
				def.Params.push_back(NumberParam(setting("height"), output + " height", 1080));
			}
			return def;
		}

		std::vector<ang::PortDef> CanvasPorts(std::span<const PortSpec> ports, ang::Direction direction) {
			std::vector<ang::PortDef> made;
			for (const PortSpec &port : ports)
				made.push_back(
					{.Name = std::string(port.Name.Text()),
					 .Type = std::string(ResourceTypeId(port.Kind)),
					 .Dir = direction,
					 .Optional = direction == ang::Direction::Input}
				);
			return made;
		}

		// Every pass of the catalogue, registered once per process.
		const ang::Registry &PassTypes() {
			static const ang::Registry types = [] {
				RegisterRenderNodeKinds();
				ang::Registry made = ang::Registry::WithScalars();
				DefineResourceTypes(made);
				for (const NodeKindSpec &spec : NodeCatalogue::All())
					made.DefineNode(PassType(spec));
				return made;
			}();
			return types;
		}

		const PortSpec *PortOf(const std::vector<PortSpec> &ports, std::string_view name) {
			for (const PortSpec &port : ports)
				if (port.Name.Text() == name) return &port;
			return nullptr;
		}

		std::vector<PortSpec> BoundarySpecs(const ang::NodeInstance &node) {
			std::vector<PortSpec> ports;
			for (const RenderPipelineBoundaryPort &port : RenderBoundaryPorts(node))
				ports.push_back(
					{.Name = port.Name, .Kind = port.Kind, .Format = port.Format, .Required = !port.Optional}
				);
			return ports;
		}
	}

	const PortSpec *RenderPipelineNodeType::Input(std::string_view port) const {
		return PortOf(Inputs, port);
	}

	const PortSpec *RenderPipelineNodeType::Output(std::string_view port) const {
		return PortOf(Outputs, port);
	}

	RenderPipelineSubgraph
	ReadRenderPipelineSubgraph(Name name, const PipelineDocument &document, const PipelineSet &library) {
		RenderPipelineSubgraph made;
		made.Graph = name;
		made.BuiltIn = library.Find(name) == nullptr;
		PipelineExpansion expansion;
		PipelineDocumentError refused;
		if (ExpandDocument(document, &library, expansion, refused) != PipelineDocumentStatus::Ok)
			made.Error = std::move(refused.Reason);
		for (const Edit &edit : expansion.Flat.Edits())
			if (edit.Kind == EditKind::AddNode) {
				made.Scope = edit.Scope;
				break;
			}
		for (const BoundaryPort &port : BoundaryOf(document, &library))
			(port.Direction == PortDirection::Input ? made.Inputs : made.Outputs)
				.push_back(
					{.Name = port.Name, .Kind = port.Kind, .Format = port.Format, .Required = port.Required}
				);
		made.Parameters = ParametersOf(document, &library);
		made.Version = VersionOf(document);
		made.StatesVersion =
			std::any_of(document.Edits().begin(), document.Edits().end(), [](const Edit &edit) {
				return edit.Kind == EditKind::Version;
			});
		made.Revision = RevisionOf(document, &library);
		return made;
	}

	RenderPipelineCatalogue::RenderPipelineCatalogue(PipelineSet library) : Set(std::move(library)) {
		Rebuild();
	}

	void RenderPipelineCatalogue::SetLibrary(PipelineSet library) {
		Set = std::move(library);
		std::map<std::string, std::string> now;
		for (const Name name : Set.Names())
			if (const PipelineDocument &document = *Set.Find(name); IsSubgraph(document))
				now.emplace(name.Text(), Write(document));
		if (now != Read) Rebuild();
	}

	void RenderPipelineCatalogue::Rebuild() {
		Read.clear();
		Graphs.clear();
		for (const Name name : Set.Names()) {
			const PipelineDocument &document = *Set.Find(name);
			if (!IsSubgraph(document)) continue;
			Read.emplace(name.Text(), Write(document));
			Graphs.push_back(ReadRenderPipelineSubgraph(name, document, Set));
		}
		for (const Name name : BuiltinSubgraphs())
			if (Set.Find(name) == nullptr)
				Graphs.push_back(ReadRenderPipelineSubgraph(name, *BuiltinSubgraph(name), Set));
		std::sort(Graphs.begin(), Graphs.end(), [](const auto &left, const auto &right) {
			return left.Graph.Text() < right.Graph.Text();
		});

		Base = PassTypes();
		for (const RenderPipelineSubgraph &graph : Graphs) {
			ang::NodeDef def;
			def.Id = RenderCompositeType(graph.Graph);
			def.Label = graph.Graph.Text();
			def.Category = RENDER_SUBSYSTEM_CATEGORY;
			def.Inputs = CanvasPorts(graph.Inputs, ang::Direction::Input);
			def.Outputs = CanvasPorts(graph.Outputs, ang::Direction::Output);
			def.Params.push_back(ToggleParam("enabled", "Enabled", true));
			for (const SubgraphParameter &parameter : graph.Parameters)
				def.Params.push_back(AuthoredParam(parameter.Spec));
			Base.DefineNode(std::move(def));
		}
		ShowTypes();
	}

	void RenderPipelineCatalogue::ShowTypes() {
		Shown = Base;
		for (const ang::NodeDef &def : Boundary)
			Shown.DefineNode(def);
	}

	const RenderPipelineSubgraph *RenderPipelineCatalogue::Find(Name graph) const {
		for (const RenderPipelineSubgraph &held : Graphs)
			if (held.Graph == graph) return &held;
		return nullptr;
	}

	const PipelineDocument *RenderPipelineCatalogue::Document(Name name) const {
		const PipelineDocument *held = Set.Find(name);
		return held != nullptr ? held : BuiltinSubgraph(name);
	}

	bool RenderPipelineCatalogue::ShowBoundary(const ang::Graph &graph) {
		std::string wanted;
		std::vector<ang::NodeDef> defs;
		for (const char *side : {RENDER_INPUTS, RENDER_OUTPUTS}) {
			const ang::NodeInstance *node = graph.FindNode(side);
			if (node == nullptr) continue;
			const bool inputs = node->Def == RENDER_INPUTS;
			ang::NodeDef def;
			def.Id = side;
			def.Label = inputs ? "Inputs" : "Outputs";
			def.Category = "Boundary";
			// What a caller hands in comes out of the node, and the other way round.
			auto &ports = inputs ? def.Outputs : def.Inputs;
			ports =
				CanvasPorts(BoundarySpecs(*node), inputs ? ang::Direction::Output : ang::Direction::Input);
			defs.push_back(std::move(def));
			wanted += std::string(side) + '\n' + render_pipeline::TextOf(*node, RENDER_BOUNDARY_PARAM) + '\n';
		}
		if (wanted == ShownBoundary) return false;
		ShownBoundary = std::move(wanted);
		Boundary = std::move(defs);
		ShowTypes();
		return true;
	}

	RenderPipelineNodeType RenderPipelineCatalogue::TypeOf(const ang::NodeInstance &node) const {
		RenderPipelineNodeType type;
		if (node.Def == RENDER_INPUTS) {
			type.Outputs = BoundarySpecs(node);
		} else if (node.Def == RENDER_OUTPUTS) {
			type.Inputs = BoundarySpecs(node);
		} else if (const Name graph = RenderCompositeGraph(node.Def); graph.IsValid()) {
			type.Subgraph = Find(graph);
			if (type.Subgraph != nullptr) {
				type.Inputs = type.Subgraph->Inputs;
				type.Outputs = type.Subgraph->Outputs;
			}
		} else if (node.Def.starts_with(RENDER_PASS_PREFIX)) {
			type.Pass =
				NodeCatalogue::Find(Name(std::string_view(node.Def).substr(RENDER_PASS_PREFIX.size())));
			if (type.Pass != nullptr) {
				type.Inputs = type.Pass->Inputs;
				type.Outputs = type.Pass->Outputs;
			}
		}
		return type;
	}

	const RenderPipelineCatalogue &BuiltinRenderPipelineCatalogue() {
		static const RenderPipelineCatalogue catalogue;
		return catalogue;
	}

	std::string RenderCompositeType(Name graph) {
		return std::string(RENDER_COMPOSITE_PREFIX) + std::string(graph.Text());
	}

	Name RenderCompositeGraph(std::string_view def) {
		return def.starts_with(RENDER_COMPOSITE_PREFIX) ? Name(def.substr(RENDER_COMPOSITE_PREFIX.size()))
														: Name{};
	}

	bool IsRenderBoundary(std::string_view def) {
		return def == RENDER_INPUTS || def == RENDER_OUTPUTS;
	}

	// The ports as document text: a `resource` line each, an `input` line whose
	// `optional` is the port's, and a `comment` line with the name it loaded under.
	ang::Value RenderBoundaryValue(std::span<const RenderPipelineBoundaryPort> ports) {
		PipelineDocument text;
		for (const RenderPipelineBoundaryPort &port : ports) {
			text.Record(
				{.Kind = EditKind::AddResource,
				 .Name = port.Name,
				 .Resource = port.Kind,
				 .Format = port.Format}
			);
			text.Record({.Kind = EditKind::Input, .Name = port.Name, .Optional = port.Optional});
			if (port.Loaded.IsValid())
				text.Record(
					{.Kind = EditKind::Comment, .Name = port.Name, .Value = std::string(port.Loaded.Text())}
				);
		}
		return ang::Value(Write(text));
	}

	std::vector<RenderPipelineBoundaryPort> RenderBoundaryPorts(const ang::NodeInstance &node) {
		std::vector<RenderPipelineBoundaryPort> ports;
		PipelineDocument document;
		PipelineDocumentError refused;
		if (engine::graph::Read(render_pipeline::TextOf(node, RENDER_BOUNDARY_PARAM), document, refused) !=
			PipelineDocumentStatus::Ok)
			return ports;
		for (const Edit &edit : document.Edits()) {
			if (edit.Kind == EditKind::AddResource)
				ports.push_back({.Name = edit.Name, .Kind = edit.Resource, .Format = edit.Format});
			else if (edit.Kind == EditKind::Input && !ports.empty())
				ports.back().Optional = edit.Optional;
			else if (edit.Kind == EditKind::Comment && !ports.empty())
				ports.back().Loaded = Name(edit.Value);
		}
		return ports;
	}

	ang::edit::SetParam
	SetRenderBoundaryPorts(std::string node, std::span<const RenderPipelineBoundaryPort> ports) {
		return {std::move(node), RENDER_BOUNDARY_PARAM, RenderBoundaryValue(ports)};
	}
}
