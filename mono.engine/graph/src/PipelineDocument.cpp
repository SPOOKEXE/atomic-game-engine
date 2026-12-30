#include "PipelineInternal.hpp"

#include <engine/ecs/Components.hpp>
#include <engine/graph/FrameLayers.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/Schedule.hpp>
#include <engine/world/RenderingProfile.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <unordered_map>

namespace engine::graph {

	using namespace graphcore::text;

	namespace {
		// The newest version, which is the one `Write` writes. A header's position
		// in its list is this minus its version.
		//
		// **The set's header is a different word rather than a flag on the same
		// one**, so a reader knows which shape it is holding from the first line
		// instead of from whether a `pipeline` line ever turns up.
		constexpr int NEWEST_VERSION = 4;
		// The last version whose nodes run passes the document does not name.
		constexpr int LAST_HIDING_VERSION = 3;
		constexpr std::string_view HEADERS[] = {
			"renderpipeline 4", "renderpipeline 3", "renderpipeline 2", "renderpipeline 1"
		};
		constexpr std::string_view SET_HEADERS[] = {
			"renderpipelines 4", "renderpipelines 3", "renderpipelines 2", "renderpipelines 1"
		};

		std::string_view ResourceText(ResourceKind kind) {
			switch (kind) {
			case ResourceKind::Colour:
				return "colour";
			case ResourceKind::Depth:
				return "depth";
			case ResourceKind::Texture:
				return "texture";
			case ResourceKind::Storage:
				return "storage";
			case ResourceKind::Buffer:
				return "buffer";
			case ResourceKind::Entities:
				return "entities";
			case ResourceKind::Camera:
				return "camera";
			}
			return "";
		}

		bool ResourceFromText(std::string_view text, ResourceKind &kind) {
			if (text == "colour") {
				kind = ResourceKind::Colour;
				return true;
			}
			if (text == "depth") {
				kind = ResourceKind::Depth;
				return true;
			}
			if (text == "texture") {
				kind = ResourceKind::Texture;
				return true;
			}
			if (text == "storage") {
				kind = ResourceKind::Storage;
				return true;
			}
			if (text == "buffer") {
				kind = ResourceKind::Buffer;
				return true;
			}
			if (text == "entities") {
				kind = ResourceKind::Entities;
				return true;
			}
			if (text == "camera") {
				kind = ResourceKind::Camera;
				return true;
			}
			return false;
		}

		// A canvas coordinate.
		//
		// **Read as an integer and written as one**, which is the whole reason
		// this is not `std::from_chars` over a float: a position is a pixel, a
		// document has to round-trip byte for byte, and a decimal expansion is
		// where that stops being true. Rounding a drag to the pixel it landed on
		// costs nothing anybody can see.
		bool TakeCoordinate(std::string_view &line, float &out) {
			int32_t whole = 0;
			if (!TakeInteger(line, whole)) {
				return false;
			}
			out = static_cast<float>(whole);
			return true;
		}

		std::string Rounded(float value) {
			return std::to_string(static_cast<int32_t>(std::lround(value)));
		}

		// A scope, by name.
		//
		// **A word rather than the boolean it replaced.** `perview no` said two
		// different things depending on which "no" was meant; `frame` and
		// `world` say which.
		bool ScopeFromText(std::string_view text, NodeScope &out) {
			for (const NodeScope candidate : {NodeScope::Frame, NodeScope::World, NodeScope::View}) {
				if (text == Describe(candidate)) {
					out = candidate;
					return true;
				}
			}
			return false;
		}

	}

	const char *Describe(EditKind kind) {
		switch (kind) {
		case EditKind::AddResource:
			return "resource";
		case EditKind::AddNode:
			return "node";
		case EditKind::Reads:
			return "reads";
		case EditKind::Writes:
			return "writes";
		case EditKind::Enable:
			return "enable";
		case EditKind::Set:
			return "set";
		case EditKind::Move:
			return "move";
		case EditKind::Group:
			return "group";
		case EditKind::Comment:
			return "comment";
		case EditKind::Mute:
			return "mute";
		case EditKind::Preview:
			return "preview";
		case EditKind::Input:
			return "input";
		case EditKind::Output:
			return "output";
		case EditKind::Version:
			return "version";
		case EditKind::Parameter:
			return "parameter";
		case EditKind::Migrate:
			return "migrate";
		case EditKind::Layer:
			return "layer";
		case EditKind::At:
			return "at";
		}
		return "unknown";
	}

	const char *Describe(PipelineDocumentStatus status) {
		switch (status) {
		case PipelineDocumentStatus::Ok:
			return "ok";
		case PipelineDocumentStatus::UnknownName:
			return "an edit names something this document has not declared";
		case PipelineDocumentStatus::Refused:
			return "the graph refused the edit";
		case PipelineDocumentStatus::Malformed:
			return "not a render pipeline document";
		case PipelineDocumentStatus::Invalid:
			return "the document builds a graph that will not compile";
		case PipelineDocumentStatus::Subgraph:
			return "the document is a subgraph and not a frame";
		case PipelineDocumentStatus::UnknownSubgraph:
			return "a composite names a subgraph nothing holds";
		case PipelineDocumentStatus::NotSubgraph:
			return "a composite names a pipeline with no boundary";
		case PipelineDocumentStatus::RecursiveSubgraph:
			return "a subgraph contains itself";
		case PipelineDocumentStatus::TooDeep:
			return "composites nest too deep";
		case PipelineDocumentStatus::UnboundInput:
			return "a composite leaves a required input unbound";
		case PipelineDocumentStatus::UnknownPort:
			return "a composite binds a port its subgraph does not have, or binds one twice";
		case PipelineDocumentStatus::ScopeMismatch:
			return "a composite's scope is not the scope of its nodes";
		case PipelineDocumentStatus::BadInput:
			return "a boundary line cannot be what it says";
		case PipelineDocumentStatus::BadSetting:
			return "a node cannot take a setting it is given";
		case PipelineDocumentStatus::PrecisionConflict:
			return "two nodes ask for different precisions of one resource";
		case PipelineDocumentStatus::NewerVersion:
			return "a composite is wired for a newer version of its subgraph";
		case PipelineDocumentStatus::BadParameter:
			return "a parameter or migration line cannot be what it says";
		case PipelineDocumentStatus::BadLayer:
			return "a layer or a place in one cannot be what it says";
		}
		return "unknown";
	}

	void PipelineDocument::Record(Edit edit) {
		Records.push_back(std::move(edit));
	}

	bool PipelineDocument::Undo() {
		if (Records.empty()) {
			return false;
		}
		Records.pop_back();
		return true;
	}

	void PipelineDocument::Clear() {
		Records.clear();
	}

	namespace {
		// The nodes and resources of a flat document, before a graph holds them.
		struct Replayed {
			std::vector<ResourceDesc> Resources;
			// `Reads` and `Writes` hold positions in `Resources` plus one, which is
			// the id the graph will give each.
			std::vector<Node> Nodes;
		};

		const PortSpec *OutputAt(const NodeKindSpec &kind, core::Name port, size_t position) {
			if (!port.IsValid()) return position < kind.Outputs.size() ? &kind.Outputs[position] : nullptr;
			for (const PortSpec &output : kind.Outputs)
				if (output.Name == port) return &output;
			return nullptr;
		}

		// One output's request for a width.
		struct PrecisionRequest {
			core::Name Node;
			Precision Word = Precision::Float16;
			ResourceFormat Format = ResourceFormat::RGBA16F;
		};

		bool NamesPrecision(const Node &node) {
			return std::any_of(
				node.Parameters.begin(), node.Parameters.end(), [](const NodeParameter &setting) {
					const std::string_view key = setting.Key.Text();
					return key == PRECISION_SETTING || key.starts_with(PRECISION_PORT_SETTING);
				}
			);
		}

		std::string EveryPrecision() {
			std::string words(PRECISION_AUTO);
			for (uint8_t value = 0; value <= static_cast<uint8_t>(LAST_PRECISION); ++value)
				words += std::string(", ") + Describe(static_cast<Precision>(value));
			return words;
		}

		// Reads one node's settings into a request per output of its kind.
		PipelineDocumentStatus RequestsOf(
			const Node &node,
			const NodeKindSpec &kind,
			std::vector<std::optional<PrecisionRequest>> &requests,
			PipelineDocumentError &error
		) {
			const std::string who = "node " + Quoted(node.Name);
			requests.assign(kind.Outputs.size(), std::nullopt);
			std::optional<Precision> general;
			for (const NodeParameter &setting : node.Parameters) {
				const std::string_view key = setting.Key.Text();
				const bool every = key == PRECISION_SETTING;
				if (!every && !key.starts_with(PRECISION_PORT_SETTING)) continue;

				size_t output = kind.Outputs.size();
				if (!every) {
					const core::Name port(key.substr(PRECISION_PORT_SETTING.size()));
					for (size_t index = 0; index < kind.Outputs.size(); ++index)
						if (kind.Outputs[index].Name == port) output = index;
					if (output == kind.Outputs.size())
						return Refuse(
							error,
							PipelineDocumentStatus::BadSetting,
							node.Name,
							who + " has no output " + Quoted(port) + " to set a precision for"
						);
				}
				if (setting.Value == PRECISION_AUTO) continue;
				Precision word{};
				if (!ParsePrecision(setting.Value, word))
					return Refuse(
						error,
						PipelineDocumentStatus::BadSetting,
						node.Name,
						who + " sets \"" + std::string(key) + "\" to \"" + setting.Value +
							"\", which is not a precision; use one of " + EveryPrecision()
					);
				if (every) {
					general = word;
					continue;
				}
				ResourceFormat format{};
				std::string reason;
				if (!CheckPrecision(kind.Outputs[output], word, format, reason))
					return Refuse(error, PipelineDocumentStatus::BadSetting, node.Name, who + ": " + reason);
				requests[output] = PrecisionRequest{node.Name, word, format};
			}
			if (!general) return PipelineDocumentStatus::Ok;

			bool fits = false;
			std::string first;
			for (size_t index = 0; index < kind.Outputs.size(); ++index) {
				ResourceFormat format{};
				std::string reason;
				if (!CheckPrecision(kind.Outputs[index], *general, format, reason)) {
					if (first.empty()) first = reason;
					continue;
				}
				fits = true;
				if (!requests[index]) requests[index] = PrecisionRequest{node.Name, *general, format};
			}
			if (!fits)
				return Refuse(
					error,
					PipelineDocumentStatus::BadSetting,
					node.Name,
					who + " has no output that can be " + Describe(*general) +
						(first.empty() ? std::string() : ": " + first)
				);
			return PipelineDocumentStatus::Ok;
		}

		// Puts every precision setting onto the resource its output writes.
		PipelineDocumentStatus ResolvePrecision(Replayed &replayed, PipelineDocumentError &error) {
			if (std::none_of(replayed.Nodes.begin(), replayed.Nodes.end(), NamesPrecision))
				return PipelineDocumentStatus::Ok;

			std::vector<std::optional<PrecisionRequest>> asked(replayed.Resources.size());
			for (const Node &node : replayed.Nodes) {
				if (!node.Enabled || !NamesPrecision(node)) continue;
				const NodeKindSpec *kind = FindNodeKind(node.Kind);
				if (kind == nullptr)
					return Refuse(
						error,
						PipelineDocumentStatus::BadSetting,
						node.Name,
						"node " + Quoted(node.Name) + " sets a precision but its kind " + Quoted(node.Kind) +
							" is not registered, so its outputs are unknown"
					);
				std::vector<std::optional<PrecisionRequest>> requests;
				if (const auto read = RequestsOf(node, *kind, requests, error);
					read != PipelineDocumentStatus::Ok)
					return read;
				for (size_t index = 0; index < node.Writes.size(); ++index) {
					const PortSpec *port = OutputAt(*kind, node.WritePorts[index], index);
					if (port == nullptr) continue;
					const auto &request = requests[static_cast<size_t>(port - kind->Outputs.data())];
					if (!request) continue;
					auto &held = asked[node.Writes[index].Value - 1];
					if (held && held->Format != request->Format)
						return Refuse(
							error,
							PipelineDocumentStatus::PrecisionConflict,
							replayed.Resources[node.Writes[index].Value - 1].Name,
							"resource " + Quoted(replayed.Resources[node.Writes[index].Value - 1].Name) +
								" is " + Describe(held->Word) + " for node " + Quoted(held->Node) + " and " +
								Describe(request->Word) + " for node " + Quoted(request->Node) +
								"; give both one precision"
						);
					held = request;
				}
			}

			// The other passes that write the same target have to be able to as well.
			for (const Node &node : replayed.Nodes) {
				if (!node.Enabled) continue;
				const NodeKindSpec *kind = FindNodeKind(node.Kind);
				for (size_t index = 0; kind != nullptr && index < node.Writes.size(); ++index) {
					const auto &held = asked[node.Writes[index].Value - 1];
					const PortSpec *port = OutputAt(*kind, node.WritePorts[index], index);
					if (!held || held->Node == node.Name || port == nullptr) continue;
					ResourceFormat format{};
					std::string reason;
					if (!CheckPrecision(*port, held->Word, format, reason))
						return Refuse(
							error,
							PipelineDocumentStatus::PrecisionConflict,
							replayed.Resources[node.Writes[index].Value - 1].Name,
							"node " + Quoted(held->Node) + " asks for " + Describe(held->Word) +
								" and node " + Quoted(node.Name) + " writes the same resource: " + reason
						);
				}
			}

			for (size_t index = 0; index < asked.size(); ++index) {
				if (!asked[index]) continue;
				ResourceFormat &format = replayed.Resources[index].Format;
				// A declared format of that width already stays, which keeps sRGB targets sRGB.
				Precision own{};
				if (PrecisionOf(format, own) && own == asked[index]->Word &&
					NumericClassOf(format) == NumericClassOf(asked[index]->Format) &&
					ChannelCount(format) == ChannelCount(asked[index]->Format))
					continue;
				format = asked[index]->Format;
			}
			return PipelineDocumentStatus::Ok;
		}

		ResourceDesc DescOf(const Edit &edit) {
			return {
				.Name = edit.Name,
				.Kind = edit.Resource,
				.Format = edit.Format,
				.Width = edit.Width,
				.Height = edit.Height,
				.External = edit.External || edit.Lifetime != ResourceLifetime::Transient,
				.Divisor = edit.Divisor,
				.Access = edit.Access,
				.Samples = edit.Samples,
				.Depth = edit.Depth,
				.Layers = edit.Layers,
				.FirstMip = edit.FirstMip,
				.MipCount = edit.MipCount,
				.ColourSpace = edit.ColourSpace,
				.AlphaSpace = edit.AlphaSpace,
				.BufferStride = edit.BufferStride,
				.Lifetime = edit.Lifetime,
				.Owner = edit.Owner,
				.HistoryGeneration = edit.HistoryGeneration,
			};
		}

		// Reads a flat document's edits into nodes and resources.
		//
		// **A node is a run of edits**, because `RenderGraph::AddNode` takes a whole
		// node and the document states its reads, writes and settings as separate
		// lines. A `resource`, `node` or `enable` line ends the run.
		PipelineDocumentStatus
		Collect(const PipelineDocument &document, Replayed &out, PipelineDocumentError &error) {
			std::unordered_map<uint32_t, ResourceId> resources;
			std::unordered_map<uint32_t, size_t> nodes;
			bool building = false;
			// How many `writes` lines the open node has had, empty slots included.
			size_t written = 0;

			const auto declare = [&](const Edit &resource) {
				out.Resources.push_back(DescOf(resource));
				resources[resource.Name.Id()] = ResourceId{static_cast<uint32_t>(out.Resources.size())};
			};
			const auto noNode = [&](const Edit &edit, core::Name offender) {
				return Refuse(
					error,
					PipelineDocumentStatus::UnknownName,
					offender,
					std::string("a `") + Describe(edit.Kind) + "` line for " + Quoted(offender) +
						" has no node above it"
				);
			};
			const auto unknownNode = [&](core::Name name) {
				return Refuse(
					error,
					PipelineDocumentStatus::UnknownName,
					name,
					"no node " + Quoted(name) + " is declared above the line that names it"
				);
			};

			for (const Edit &edit : document.Edits()) {
				if (edit.Kind == EditKind::AddResource || edit.Kind == EditKind::AddNode ||
					edit.Kind == EditKind::Enable)
					building = false;

				switch (edit.Kind) {
				case EditKind::AddResource:
					if (!edit.Name.IsValid() || resources.contains(edit.Name.Id()))
						return Refuse(
							error,
							PipelineDocumentStatus::Refused,
							edit.Name,
							edit.Name.IsValid()
								? "resource " + Quoted(edit.Name) + " is already declared above this line"
								: std::string("a resource has no name")
						);
					declare(edit);
					break;
				case EditKind::AddNode:
					nodes[edit.Name.Id()] = out.Nodes.size();
					out.Nodes.push_back({});
					out.Nodes.back().Name = edit.Name;
					out.Nodes.back().Kind = edit.NodeKind;
					out.Nodes.back().Scope = edit.Scope;
					building = true;
					written = 0;
					break;
				case EditKind::Set: {
					if (!edit.Key.IsValid()) return noNode(edit, edit.Key);
					Node *node = building ? &out.Nodes.back() : nullptr;
					if (edit.Name.IsValid()) {
						const auto found = nodes.find(edit.Name.Id());
						if (found == nodes.end()) return unknownNode(edit.Name);
						node = &out.Nodes[found->second];
					}
					if (node == nullptr) return noNode(edit, edit.Key);

					const auto existing = std::find_if(
						node->Parameters.begin(), node->Parameters.end(), [&](const NodeParameter &setting) {
							return setting.Key == edit.Key;
						}
					);
					if (existing != node->Parameters.end())
						existing->Value = edit.Value;
					else
						node->Parameters.push_back({edit.Key, edit.Value});
					break;
				}
				case EditKind::Reads:
				case EditKind::Writes: {
					if (!building) return noNode(edit, edit.Target);
					Node &node = out.Nodes.back();
					const size_t position = edit.Kind == EditKind::Writes ? written++ : 0;

					// **An unnamed target is an empty slot, not a mistake.** An
					// editor's node has a fixed row of ports and some of them are
					// unwired; writing one line per row - empty ones included - is
					// what lets a reader put each binding back in the row it came
					// from, because a document has no slot index and position in
					// the list is the index. The runtime has no such notion, so
					// this is where the two part company.
					if (!edit.Target.IsValid()) break;
					auto found = resources.find(edit.Target.Id());
					if (found == resources.end() && edit.Kind == EditKind::Writes) {
						if (const std::optional<Edit> implied = DeclaredByPort(node.Kind, edit, position)) {
							declare(*implied);
							found = resources.find(edit.Target.Id());
						}
					}
					if (found == resources.end())
						return Refuse(
							error,
							PipelineDocumentStatus::UnknownName,
							edit.Target,
							"node " + Quoted(node.Name) +
								(edit.Kind == EditKind::Reads
									 ? " reads " + Quoted(edit.Target) +
										   ", which nothing above it declares or writes"
									 : " writes " + Quoted(edit.Target) +
										   ", which has no `resource` line and no output port of kind " +
										   Quoted(node.Kind) + " to declare it")
						);
					if (edit.Kind == EditKind::Reads) {
						node.Reads.push_back(found->second);
						node.ReadPorts.push_back(edit.Key);
					} else {
						node.Writes.push_back(found->second);
						node.WritePorts.push_back(edit.Key);
					}
					break;
				}
				case EditKind::Enable: {
					const auto found = nodes.find(edit.Name.Id());
					if (found == nodes.end()) return unknownNode(edit.Name);
					out.Nodes[found->second].Enabled = edit.Enabled;
					break;
				}
				case EditKind::Move:
					// **Ignored, and that is the whole point of it.** See `EditKind::Move`:
					// where a box sits must not be able to change what a frame computes.
				case EditKind::Group:
				case EditKind::Comment:
				case EditKind::Mute:
				case EditKind::Preview:
					// Authoring records survive text replay but cannot alter runtime work.
				case EditKind::Output:
				case EditKind::Version:
				case EditKind::Parameter:
				case EditKind::Migrate:
				case EditKind::Layer:
				case EditKind::At:
					break;
				case EditKind::Input:
					// Handled once every resource is known.
					break;
				}
			}

			// A subgraph on its own has nobody to hand it anything, so what it would
			// be given counts as already there.
			for (const Edit &edit : document.Edits()) {
				if (edit.Kind != EditKind::Input) continue;
				if (const auto found = resources.find(edit.Name.Id()); found != resources.end())
					out.Resources[found->second.Value - 1].External = true;
			}
			return PipelineDocumentStatus::Ok;
		}
	}

	std::optional<Edit> DeclaredByPort(core::Name kind, const Edit &write, size_t position) {
		const NodeKindSpec *spec = FindNodeKind(kind);
		const PortSpec *port = spec == nullptr ? nullptr : OutputAt(*spec, write.Key, position);
		if (port == nullptr) return std::nullopt;
		return Edit{
			.Kind = EditKind::AddResource,
			.Name = write.Target,
			.Resource = port->Kind,
			.Format = port->Format,
			.Lifetime = spec->Lifetime,
		};
	}

	static PipelineDocumentStatus
	ReplayFlat(const PipelineDocument &flat, RenderGraph &graph, PipelineDocumentError &error) {
		Replayed replayed;
		if (const auto collected = Collect(flat, replayed, error); collected != PipelineDocumentStatus::Ok)
			return collected;
		if (const auto resolved = ResolvePrecision(replayed, error); resolved != PipelineDocumentStatus::Ok)
			return resolved;

		for (const ResourceDesc &resource : replayed.Resources)
			if (!graph.AddResource(resource).IsValid())
				return Refuse(
					error,
					PipelineDocumentStatus::Refused,
					resource.Name,
					"the graph refused resource " + Quoted(resource.Name) + ": it holds at most " +
						std::to_string(RenderGraph::MAXIMUM_RESOURCES) +
						", samples, depth, layers and mips start at one, and an image is at most " +
						std::to_string(RenderGraph::MAXIMUM_IMAGE_EXTENT) + " on a side"
				);
		for (Node &node : replayed.Nodes) {
			const core::Name name = node.Name;
			const bool enabled = node.Enabled;
			const NodeId added = graph.AddNode(std::move(node));
			if (!added.IsValid())
				return Refuse(
					error,
					PipelineDocumentStatus::Refused,
					name,
					"the graph refused node " + Quoted(name) +
						": it needs a name, and a graph holds at most " +
						std::to_string(RenderGraph::MAXIMUM_NODES)
				);
			graph.SetEnabled(added, enabled);
		}
		return PipelineDocumentStatus::Ok;
	}

	PipelineDocumentStatus ReplayDocument(
		const PipelineDocument &document,
		const PipelineSet *library,
		RenderGraph &graph,
		PipelineDocumentError &error,
		PipelineExpansion *expanded
	) {
		PipelineExpansion own;
		PipelineExpansion &expansion = expanded != nullptr ? *expanded : own;
		if (const auto status = ExpandDocument(document, library, expansion, error);
			status != PipelineDocumentStatus::Ok)
			return status;
		// Past here a refusal names a flat node or resource, which the author may never
		// have written under that name.
		const PipelineDocumentStatus status = ReplayFlat(expansion.Flat, graph, error);
		if (status != PipelineDocumentStatus::Ok) error.Reason += SourceText(expansion, error.Offender);
		return status;
	}

	PipelineDocumentStatus
	ReplayDocument(const PipelineDocument &document, RenderGraph &graph, core::Name &offender) {
		PipelineDocumentError error;
		const PipelineDocumentStatus replayed = ReplayDocument(document, nullptr, graph, error);
		if (replayed != PipelineDocumentStatus::Ok) offender = error.Offender;
		return replayed;
	}

	PipelineDocumentStatus Build(
		const PipelineDocument &document,
		const PipelineSet *library,
		RenderGraph &graph,
		PipelineDocumentError &error
	) {
		if (IsSubgraph(document))
			return Refuse(
				error,
				PipelineDocumentStatus::Subgraph,
				{},
				"this pipeline has `input` or `output` lines, so it is a part to place in a frame and "
				"not a frame"
			);
		PipelineExpansion expansion;
		const PipelineDocumentStatus replay = ReplayDocument(document, library, graph, error, &expansion);
		if (replay != PipelineDocumentStatus::Ok) return replay;

		// **Compiled here rather than left to the caller.** A document that
		// builds a graph nothing can run is a broken save file, and saying so at
		// load is the difference between a diagnostic naming the node and a
		// frame lit by whatever was in that memory.
		ExecutionSchedule schedule;
		const ScheduleStatus compiled = CompileSchedule(graph, schedule, error.Offender);
		if (compiled != ScheduleStatus::Ok) {
			error.Reason =
				Quoted(error.Offender) + ": " + Describe(compiled) + SourceText(expansion, error.Offender);
			return PipelineDocumentStatus::Invalid;
		}
		error = {};
		return PipelineDocumentStatus::Ok;
	}

	PipelineDocumentStatus Build(const PipelineDocument &document, RenderGraph &graph, core::Name &offender) {
		PipelineDocumentError error;
		const PipelineDocumentStatus built = Build(document, nullptr, graph, error);
		offender = error.Offender;
		return built;
	}

	std::unordered_map<uint32_t, std::pair<float, float>> PositionsOf(const PipelineDocument &document) {
		std::unordered_map<uint32_t, std::pair<float, float>> placed;

		// **Forwards, so the last `Move` wins.** A document is a record of what
		// somebody did and a drag is a sequence of them; replaying backwards to
		// stop early would be an optimisation that inverted the meaning.
		for (const Edit &edit : document.Edits()) {
			if (edit.Kind == EditKind::Move && edit.Name.IsValid()) {
				placed[edit.Name.Id()] = {edit.X, edit.Y};
			}
		}

		return placed;
	}

	namespace {
		// A resource field with a value of its own, as `key=value`.
		template <typename T> void AppendField(std::string &out, const char *key, T value, T usual) {
			if (value == usual) return;
			out += std::string(" ") + key + '=';
			if constexpr (std::is_same_v<T, uint32_t>)
				out += std::to_string(value);
			else
				out += Describe(value);
		}

		void AppendResource(std::string &out, const Edit &edit) {
			const Edit usual;
			out.push_back(' ');
			AppendQuoted(out, edit.Name.Text());
			out += ' ' + std::string(ResourceText(edit.Resource)) + ' ' + Describe(edit.Format);
			if (edit.Width != 0 || edit.Height != 0)
				out += " size=" + std::to_string(edit.Width) + 'x' + std::to_string(edit.Height);
			AppendField(out, "divisor", edit.Divisor, usual.Divisor);
			if (edit.External) out += " external=yes";
			AppendField(out, "access", edit.Access, usual.Access);
			AppendField(out, "samples", edit.Samples, usual.Samples);
			AppendField(out, "depth", edit.Depth, usual.Depth);
			AppendField(out, "layers", edit.Layers, usual.Layers);
			AppendField(out, "first-mip", edit.FirstMip, usual.FirstMip);
			AppendField(out, "mips", edit.MipCount, usual.MipCount);
			AppendField(out, "colour-space", edit.ColourSpace, usual.ColourSpace);
			AppendField(out, "alpha", edit.AlphaSpace, usual.AlphaSpace);
			AppendField(out, "stride", edit.BufferStride, usual.BufferStride);
			AppendField(out, "lifetime", edit.Lifetime, usual.Lifetime);
			if (edit.Owner.IsValid()) {
				out += " owner=";
				AppendQuoted(out, edit.Owner.Text());
			}
			AppendField(out, "generation", edit.HistoryGeneration, usual.HistoryGeneration);
		}

		// One edit per line, shared by the document and the set writer.
		void AppendEdits(std::string &out, const PipelineDocument &document) {
			const auto name = [&out](core::Name text) {
				out.push_back(' ');
				AppendQuoted(out, text.Text());
			};
			for (const Edit &edit : document.Edits()) {
				out += Describe(edit.Kind);

				switch (edit.Kind) {
				case EditKind::AddResource:
					AppendResource(out, edit);
					break;
				case EditKind::AddNode:
					name(edit.Name);
					if (edit.NodeKind != edit.Name) name(edit.NodeKind);
					out += ' ' + std::string(Describe(edit.Scope));
					break;
				case EditKind::Reads:
				case EditKind::Writes:
					name(edit.Target);
					if (edit.Key.IsValid()) name(edit.Key);
					break;
				case EditKind::Enable:
				case EditKind::Mute:
					name(edit.Name);
					out += ' ' + std::string(FlagText(edit.Enabled));
					break;
				case EditKind::Set:
					name(edit.Key);
					out.push_back(' ');
					AppendQuoted(out, edit.Value);
					if (edit.Name.IsValid()) name(edit.Name);
					break;
				case EditKind::Move:
					name(edit.Name);
					out += ' ' + Rounded(edit.X) + ' ' + Rounded(edit.Y);
					break;
				case EditKind::Group:
					name(edit.Name);
					name(edit.Target);
					break;
				case EditKind::Comment:
					name(edit.Name);
					out.push_back(' ');
					AppendQuoted(out, edit.Value);
					break;
				case EditKind::Preview:
					name(edit.Target);
					break;
				case EditKind::Input:
					name(edit.Name);
					if (edit.Optional) out += " optional";
					break;
				case EditKind::Output:
					name(edit.Name);
					break;
				case EditKind::Version:
					out += ' ' + std::to_string(edit.Number);
					break;
				case EditKind::Parameter:
					name(edit.Name);
					name(edit.Target);
					name(edit.Key);
					break;
				case EditKind::Migrate:
					out += ' ' + std::to_string(edit.Number) + ' ' + std::string(edit.Key.Text());
					name(edit.Name);
					if (edit.Target.IsValid()) name(edit.Target);
					break;
				case EditKind::Layer:
					name(edit.Name);
					if (edit.Key.IsValid() || edit.Target.IsValid()) {
						name(edit.Key);
						name(edit.Target);
					}
					if (!edit.Enabled) out += " hidden";
					if (edit.Optional) out += " closed";
					break;
				case EditKind::At:
					name(edit.Target);
					out += ' ' + std::string(edit.Key.Text());
					if (!edit.Value.empty()) {
						out.push_back(' ');
						AppendQuoted(out, edit.Value);
					}
					break;
				}

				out.push_back('\n');
			}
		}

		// One line being read, which remembers the first thing it did not find.
		class LineReader {
		  public:
			explicit LineReader(std::string_view line) : Rest(line) {}

			bool Name(core::Name &out, const char *expected) {
				std::string text;
				if (!Need(TakeQuoted(Rest, text), expected)) return false;
				out = core::Name(text);
				return true;
			}
			bool Text(std::string &out, const char *expected) {
				return Need(TakeQuoted(Rest, out), expected);
			}
			bool Number(uint32_t &out, const char *expected) {
				return Need(TakeUnsigned(Rest, out), expected);
			}
			bool Coordinate(float &out, const char *expected) {
				return Need(TakeCoordinate(Rest, out), expected);
			}
			bool Flag(bool &out) {
				return Need(TakeFlag(Rest, out), "`yes` or `no`");
			}
			// The next word, through one of the `Parse...` functions.
			template <typename T, typename Parser> bool Word(T &out, Parser parse, const char *expected) {
				return Need(parse(TakeWord(Rest), out), expected);
			}
			std::string_view Word() {
				return TakeWord(Rest);
			}
			// Whether a quoted name comes next.
			bool AtName() {
				while (!Rest.empty() && Rest.front() == ' ')
					Rest.remove_prefix(1);
				return !Rest.empty() && Rest.front() == '"';
			}
			bool More() const {
				return !AtEnd(Rest);
			}
			bool Need(bool found, std::string_view expected) {
				if (!found && Expected.empty()) Expected = expected;
				return found;
			}

			std::string_view Rest;
			std::string Expected;
		};

		// The `key=value` fields that end a version 4 resource line.
		bool ReadResourceFields(LineReader &line, Edit &edit) {
			while (line.More()) {
				line.AtName();
				const size_t equals = line.Rest.find('=');
				const std::string key(line.Rest.substr(0, equals));
				if (!line.Need(
						equals != std::string_view::npos && key.find(' ') == std::string::npos,
						"`key=value` fields after the format"
					))
					return false;
				line.Rest.remove_prefix(equals + 1);
				if (key == "owner") {
					if (!line.Name(edit.Owner, "a quoted name after `owner=`")) return false;
					continue;
				}
				std::string_view value = line.Word();
				const auto number = [&](uint32_t &out) {
					std::string_view rest = value;
					return line.Need(
						TakeUnsigned(rest, out) && AtEnd(rest), "a whole number after `" + key + "=`"
					);
				};
				const auto word = [&](auto &out, auto parse, const char *expected) {
					return line.Need(parse(value, out), expected);
				};
				bool read = false;
				if (key == "size") {
					const size_t cross = value.find('x');
					std::string_view width = value.substr(0, cross);
					std::string_view height =
						cross == std::string_view::npos ? std::string_view{} : value.substr(cross + 1);
					read = line.Need(
						TakeUnsigned(width, edit.Width) && TakeUnsigned(height, edit.Height),
						"`size=` as WIDTHxHEIGHT"
					);
				} else if (key == "divisor") {
					read = number(edit.Divisor);
				} else if (key == "external") {
					read = line.Need(TakeFlag(value, edit.External), "`external=yes` or `external=no`");
				} else if (key == "access") {
					read =
						word(edit.Access, ParseResourceAccess, "an access: auto, read, write or read-write");
				} else if (key == "samples") {
					read = number(edit.Samples);
				} else if (key == "depth") {
					read = number(edit.Depth);
				} else if (key == "layers") {
					read = number(edit.Layers);
				} else if (key == "first-mip") {
					read = number(edit.FirstMip);
				} else if (key == "mips") {
					read = number(edit.MipCount);
				} else if (key == "colour-space") {
					read = word(
						edit.ColourSpace, ParseResourceColourSpace, "a colour space: auto, linear or srgb"
					);
				} else if (key == "alpha") {
					read = word(
						edit.AlphaSpace,
						ParseResourceAlphaSpace,
						"an alpha space: auto, opaque, straight or premultiplied"
					);
				} else if (key == "stride") {
					read = number(edit.BufferStride);
				} else if (key == "lifetime") {
					read = word(
						edit.Lifetime, ParseResourceLifetime, "a lifetime: transient, external or history"
					);
				} else if (key == "generation") {
					read = number(edit.HistoryGeneration);
				} else {
					line.Need(
						false,
						"a resource field and not `" + key +
							"`: size, divisor, external, access, samples, depth, layers, first-mip, mips, "
							"colour-space, alpha, stride, lifetime, owner or generation"
					);
				}
				if (!read) return false;
			}
			return true;
		}

		constexpr const char *SCOPE_WORDS = "a scope: world, view or frame";

		bool ReadResource(LineReader &line, int version, Edit &edit) {
			edit.Kind = EditKind::AddResource;
			if (!line.Name(edit.Name, "the resource's name in quotes") ||
				!line.Word(
					edit.Resource,
					ResourceFromText,
					"a resource kind: colour, depth, texture, storage, buffer, camera or entities"
				) ||
				!line.Word(edit.Format, ParseResourceFormat, "a format such as RGBA16F or D32F"))
				return false;
			if (version >= 4) return ReadResourceFields(line, edit);

			// Versions 1 to 3 state every field by position.
			if (!line.Number(edit.Width, "a width") || !line.Number(edit.Height, "a height") ||
				!line.Number(edit.Divisor, "a divisor"))
				return false;
			if (version == 1) return true;
			if (!line.Flag(edit.External)) return false;
			if (version == 2) {
				if (edit.External) edit.Lifetime = ResourceLifetime::External;
				return true;
			}
			return line.Word(edit.Access, ParseResourceAccess, "an access word") &&
				   line.Number(edit.Samples, "a sample count") && line.Number(edit.Depth, "a depth") &&
				   line.Number(edit.Layers, "a layer count") && line.Number(edit.FirstMip, "a first mip") &&
				   line.Number(edit.MipCount, "a mip count") &&
				   line.Word(edit.ColourSpace, ParseResourceColourSpace, "a colour space") &&
				   line.Word(edit.AlphaSpace, ParseResourceAlphaSpace, "an alpha space") &&
				   line.Number(edit.BufferStride, "a buffer stride") &&
				   line.Word(edit.Lifetime, ParseResourceLifetime, "a lifetime") &&
				   line.Name(edit.Owner, "an owner in quotes") &&
				   line.Number(edit.HistoryGeneration, "a history generation");
		}

		bool ReadNode(LineReader &line, int version, Edit &edit) {
			edit.Kind = EditKind::AddNode;
			if (!line.Name(edit.Name, "the node's name in quotes")) return false;
			edit.NodeKind = edit.Name;
			if ((version < 4 || line.AtName()) && !line.Name(edit.NodeKind, "the node's kind in quotes"))
				return false;
			if (!line.Word(edit.Scope, ScopeFromText, SCOPE_WORDS)) return false;
			// Older lines end in a flag that never affected a schedule.
			bool ignored = false;
			return version >= 4 || line.Flag(ignored);
		}

		// One edit from one line of a document of any version. `expected` says what
		// was missing when it returns false.
		bool ParseEdit(std::string_view whole, int version, Edit &edit, std::string &expected) {
			LineReader line(whole);
			const std::string_view word = line.Word();
			constexpr const char *NODE = "a node's name in quotes";
			constexpr const char *RESOURCE = "a resource's name in quotes";

			bool parsed = false;
			if (word == "resource") {
				parsed = ReadResource(line, version, edit);
			} else if (word == "node") {
				parsed = ReadNode(line, version, edit);
			} else if (word == "reads" || word == "writes") {
				edit.Kind = word == "reads" ? EditKind::Reads : EditKind::Writes;
				parsed = line.Name(edit.Target, RESOURCE) &&
						 (!line.More() || line.Name(edit.Key, "a port name in quotes"));
			} else if (word == "set") {
				edit.Kind = EditKind::Set;
				parsed = line.Name(edit.Key, "the setting's name in quotes") &&
						 line.Text(edit.Value, "the setting's value in quotes") &&
						 (version < 4 || !line.More() || line.Name(edit.Name, NODE));
			} else if (word == "enable" || word == "mute") {
				edit.Kind = word == "enable" ? EditKind::Enable : EditKind::Mute;
				parsed = line.Name(edit.Name, NODE) && line.Flag(edit.Enabled);
			} else if (word == "move") {
				edit.Kind = EditKind::Move;
				parsed = line.Name(edit.Name, NODE) && line.Coordinate(edit.X, "a whole x in pixels") &&
						 line.Coordinate(edit.Y, "a whole y in pixels");
			} else if (word == "group") {
				edit.Kind = EditKind::Group;
				parsed = line.Name(edit.Name, NODE) && line.Name(edit.Target, "the group's name in quotes");
			} else if (word == "comment") {
				edit.Kind = EditKind::Comment;
				parsed = line.Name(edit.Name, NODE) && line.Text(edit.Value, "the comment in quotes");
			} else if (word == "preview") {
				edit.Kind = EditKind::Preview;
				parsed = line.Name(edit.Target, RESOURCE);
			} else if (version >= 4 && (word == "input" || word == "output")) {
				edit.Kind = word == "input" ? EditKind::Input : EditKind::Output;
				parsed = line.Name(edit.Name, RESOURCE);
				if (parsed && word == "input" && line.More())
					parsed = edit.Optional =
						line.Need(line.Word() == "optional", "`optional` or nothing after the input's name");
			} else if (version >= 4 && word == "version") {
				edit.Kind = EditKind::Version;
				parsed = line.Number(edit.Number, "a version number");
			} else if (version >= 4 && word == "parameter") {
				edit.Kind = EditKind::Parameter;
				parsed = line.Name(edit.Name, "the parameter's name in quotes") &&
						 line.Name(edit.Target, NODE) &&
						 line.Name(edit.Key, "the setting it drives in quotes");
			} else if (version >= 4 && word == "migrate") {
				edit.Kind = EditKind::Migrate;
				parsed = line.Number(edit.Number, "the version it starts from");
				const std::string_view side = parsed ? line.Word() : std::string_view{};
				parsed = parsed &&
						 line.Need(
							 side == "input" || side == "output" || side == "parameter",
							 "`input`, `output` or `parameter`"
						 ) &&
						 line.Name(edit.Name, "the old name in quotes") &&
						 (!line.More() || line.Name(edit.Target, "the new name in quotes"));
				if (parsed) edit.Key = core::Name(side);
			} else if (version >= 4 && word == "layer") {
				edit.Kind = EditKind::Layer;
				parsed = line.Name(edit.Name, "the layer's name in quotes") &&
						 (!line.AtName() || (line.Name(edit.Key, "the image it takes in quotes") &&
											 line.Name(edit.Target, "the image it makes in quotes")));
				while (parsed && line.More()) {
					const std::string_view flag = line.Word();
					parsed = line.Need(flag == "hidden" || flag == "closed", "`hidden`, `closed` or the end");
					if (flag == "hidden") edit.Enabled = false;
					if (flag == "closed") edit.Optional = true;
				}
			} else if (version >= 4 && word == "at") {
				edit.Kind = EditKind::At;
				parsed = line.Name(edit.Target, "the layer's name in quotes");
				const std::string_view point = parsed ? line.Word() : std::string_view{};
				LayerPoint known{};
				parsed = parsed && line.Need(
									   ParseLayerPoint(point, known),
									   "`start`, `end`, `before \"node\"` or `after \"node\"`"
								   );
				if (parsed && (known == LayerPoint::Before || known == LayerPoint::After))
					parsed = line.Text(edit.Value, NODE);
				if (parsed) edit.Key = core::Name(point);
			} else {
				line.Need(
					false,
					"a line that starts with resource, node, reads, writes, set, enable, input, output, "
					"version, parameter, migrate, layer, at, move, group, comment, mute or preview"
				);
			}

			// **Trailing text is a refusal, not something to ignore.** A line
			// with a spare word on it is somebody's misunderstanding of the
			// format, and accepting it silently would build something other than
			// what they wrote.
			parsed = parsed && line.Need(!line.More(), "the line to end there");
			expected = std::move(line.Expected);
			return parsed;
		}

		PipelineDocumentStatus Malformed(
			std::string_view text,
			std::string_view line,
			const std::string &expected,
			PipelineDocumentError &error
		) {
			const auto number = 1 + std::count(text.data(), line.data(), '\n');
			return Refuse(
				error,
				PipelineDocumentStatus::Malformed,
				core::Name(line),
				"line " + std::to_string(number) + ": expected " + expected + ", got: " + std::string(line)
			);
		}

		PipelineDocumentStatus NoHeader(std::string_view header, PipelineDocumentError &error) {
			return Refuse(
				error,
				PipelineDocumentStatus::Malformed,
				core::Name(header),
				"line 1: expected `" + std::string(header) + "`, or an older version of it"
			);
		}

		// Records parsed edits in order, renaming the one node kind saved
		// documents may still carry under an old name: `mirror-capture` is
		// `surface-capture`, which has no previous-frame input and no settings.
		class SavedEdits {
		  public:
			void RecordInto(PipelineDocument &document, Edit edit) {
				if (edit.Kind == EditKind::AddNode) {
					InMirrorCapture = edit.NodeKind == core::Name("mirror-capture");
					ReadCount = 0;
					if (InMirrorCapture) edit.NodeKind = core::Name("surface-capture");
				} else if (InMirrorCapture && edit.Kind == EditKind::Set) {
					return;
				} else if (InMirrorCapture && edit.Kind == EditKind::Reads) {
					// An unnamed read is positional, and the previous frame was the first slot.
					const bool first = ReadCount++ == 0;
					if (edit.Key == core::Name("last-frame") || (first && !edit.Key.IsValid())) return;
				}
				// It names a frame, and may do so as files before v0.28 did.
				if (edit.Kind == EditKind::Set && edit.Key.Text() == "camera-graph")
					edit.Value = world::FrameNameInFile(edit.Value).Text();
				document.Record(std::move(edit));
			}

		  private:
			size_t ReadCount = 0;
			bool InMirrorCapture = false;
		};
	}

	std::string Write(const PipelineDocument &document) {
		std::string out(HEADERS[0]);
		out.push_back('\n');
		AppendEdits(out, document);
		return out;
	}

	PipelineDocumentStatus
	Read(std::string_view text, PipelineDocument &document, PipelineDocumentError &error) {
		document.Clear();
		const std::string_view all = text;
		const int header = TakeHeader(text, HEADERS);
		if (header < 0) return NoHeader(HEADERS[0], error);
		SavedEdits saved;
		while (!text.empty()) {
			const std::string_view whole = NextLine(text);
			if (whole.empty()) continue;
			Edit edit;
			std::string expected;
			if (!ParseEdit(whole, NEWEST_VERSION - header, edit, expected))
				return Malformed(all, whole, expected, error);
			saved.RecordInto(document, std::move(edit));
		}
		if (NEWEST_VERSION - header <= LAST_HIDING_VERSION) StateHiddenPasses(document);
		return PipelineDocumentStatus::Ok;
	}

	PipelineDocumentStatus Read(std::string_view text, PipelineDocument &document, core::Name &offender) {
		PipelineDocumentError error;
		const PipelineDocumentStatus read = Read(text, document, error);
		if (read != PipelineDocumentStatus::Ok) offender = error.Offender;
		return read;
	}

	std::string Write(const PipelineSet &set) {
		std::string out(SET_HEADERS[0]);
		out.push_back('\n');
		for (const core::Name name : set.Names()) {
			AppendSection(out, name.Text());
			AppendEdits(out, *set.Find(name));
		}
		return out;
	}

	PipelineDocumentStatus Read(std::string_view text, PipelineSet &set, PipelineDocumentError &error) {
		set.Clear();
		const std::string_view all = text;
		const int header = TakeHeader(text, SET_HEADERS);
		if (header < 0) return NoHeader(SET_HEADERS[0], error);
		core::Name open;
		PipelineDocument document;
		SavedEdits saved;
		const auto flush = [&] {
			if (open.IsValid()) {
				if (NEWEST_VERSION - header <= LAST_HIDING_VERSION) StateHiddenPasses(document);
				set.Set(open, std::move(document));
			}
			document.Clear();
			saved = {};
		};
		std::string_view refused;
		std::string expected;
		const bool read = ReadSections(
			text,
			[&](std::string_view name) {
				flush();
				open = world::FrameNameInFile(name);
			},
			[&](std::string_view line) {
				Edit edit;
				if (!ParseEdit(line, NEWEST_VERSION - header, edit, expected)) return false;
				saved.RecordInto(document, std::move(edit));
				return true;
			},
			refused
		);
		if (!read) {
			if (expected.empty()) expected = "a `pipeline \"name\"` line first";
			return Malformed(all, refused, expected, error);
		}
		flush();
		return PipelineDocumentStatus::Ok;
	}

	PipelineDocumentStatus Read(std::string_view text, PipelineSet &set, core::Name &offender) {
		PipelineDocumentError error;
		const PipelineDocumentStatus read = Read(text, set, error);
		if (read != PipelineDocumentStatus::Ok) offender = error.Offender;
		return read;
	}

	// What each component is for, shown on hover in Studio and written into
	// `docs/engine/ECS_COMPONENTS.md` by `just components`. Hidden rows are
	// bookkeeping the Components panel leaves out unless asked.
	constexpr ecs::ComponentDoc GRAPH_COMPONENT_DOCS[] = {
		{"graph.PipelineSet",
		 "Per-world singleton holding the named render pipeline documents a game file carried. A legacy load "
		 "path: `game` reads it once and then removes it.",
		 true},
	};

	void RegisterPipelineComponents() {
		ecs::Components::Document(GRAPH_COMPONENT_DOCS);

		// No writer or reader: a pipeline set is authored content that travels
		// in the world document, not state that travels in a replication
		// snapshot. Registering it with serialisers would claim it belonged on
		// the wire.
		ecs::Components::Register<PipelineSet>("graph.PipelineSet");
	}
}
